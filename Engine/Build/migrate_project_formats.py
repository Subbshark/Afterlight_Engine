#!/usr/bin/env python3
"""Plan or stage a format-only upgrade of one existing Afterlight project.

Does not mutate the source, regenerate GUIDs, manage the Hub or publish anything.
Uses the same native AE envelope version and handles only recognized format changes.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import posixpath
import shutil
import struct
import sys
import tempfile

AE = struct.Struct("<4sIIIQ")
MAGIC = b"AE\0\0"
MAX_METADATA = 64 * 1024 * 1024
# Keep .asset for data, PoseDrive definitions and other generic types.
TYPED = {1: ".alevel", 2: ".aentity", 5: ".amodel", 6: ".atext", 7: ".ashd",
         8: ".astd", 11: ".audio", 12: ".acast", 13: ".arig", 14: ".alib",
         15: ".afont", 16: ".amcast", 17: ".amlib", 18: ".abp", 19: ".afx"}
# Only historical suffixes that have a specific replacement. The payload must match.
LEGACY = {".aescene": {1}, ".aent": {2}, ".apfb": {2}, ".aeprefab": {2},
          ".aemodel": {5}, ".amdl": {5}, ".aorm": {6}, ".aetex": {6},
          ".aeanim": {12}, ".aanm": {12}, ".aeskel": {13}, ".askl": {13},
          ".aeaudio": {11}, ".aaud": {11}, ".aebp": {18}, ".acpp": {2, 18},
          ".acast": {12, 14, 16, 17}, ".aefx": {19}, ".avfx": {19}}
JSON_SUFFIXES = {".aeproject", ".aesettings", ".aeassetdb", ".aeimport", ".aehierarchy",
                 ".plugin", ".aplug", ".json"}
TEXT_SUFFIXES = {".txt", ".ini", ".cfg", ".csv", ".tsv", ".xml", ".toml", ".yaml", ".yml",
                 ".lua", ".py", ".cpp", ".h", ".hpp", ".cs", ".glsl", ".vert", ".frag", ".comp"}
BINARY_KINDS = {5, 6, 11, 15}
KNOWN = {".asset", ".awg", ".albp", *TYPED.values(), *LEGACY}


class MigrationError(ValueError):
    pass


TEXT_ONLY_FIELDS = {"name", "displayName", "description", "label", "title", "bone", "clipId",
                   "skeletonId", "databaseId", "familyName", "parentKind", "projectId"}


def raise_walk_error(error):
    raise error


def signature(path: Path) -> tuple[int, int, int]:
    stat = path.stat()
    return stat.st_ino, stat.st_size, stat.st_mtime_ns


def inventory(root: Path) -> dict[Path, tuple[int, int, int]]:
    result = {}
    for directory, dirs, files in os.walk(root, followlinks=False, onerror=raise_walk_error):
        if Path(directory) == root:
            dirs[:] = [d for d in dirs if d not in {".git", ".aebt"}]
            files[:] = [f for f in files if f != ".git"]
        for name in dirs + files:
            path = Path(directory, name)
            if path.is_symlink():
                raise MigrationError(f"Symlink is not supported: {path.relative_to(root)}")
        for name in files:
            path = Path(directory, name)
            if not path.is_file():
                raise MigrationError(f"Not a regular file: {path.relative_to(root)}")
            result[path.relative_to(root)] = signature(path)
    return result


def metadata(path: Path) -> bytes:
    if path.stat().st_size > MAX_METADATA:
        raise MigrationError(f"Metadata exceeds the upgrade limit: {path.name}")
    return path.read_bytes()


def envelope(path: Path):
    with path.open("rb") as fp:
        header = fp.read(AE.size)
    if len(header) < AE.size or header[:4] != MAGIC:
        return None
    magic, version, kind, compression, length = AE.unpack(header)
    if version != 1 or compression != 0 or length != path.stat().st_size - AE.size:
        raise MigrationError(f"Unsupported or incomplete asset envelope: {path.name}")
    return magic, version, kind, compression, length


def typed_suffix(source: Path, old: Path, header) -> str | None:
    suffix = old.suffix.lower()
    if suffix == ".plugin" and old.parts[0].casefold() == "plugins":
        return ".aplug"
    if suffix not in {".asset", *LEGACY}:
        return None
    if header is None:
        if suffix == ".asset":
            raise MigrationError(f"Generic asset has no valid header: {old.as_posix()}")
        raise MigrationError(f"Cannot prove the type for {old.as_posix()}")
    kind = header[2]
    if suffix in LEGACY and kind not in LEGACY[suffix]:
        raise MigrationError(f"Type and legacy extension disagree: {old.as_posix()}")
    if kind not in TYPED:
        return None
    if kind == 2 and suffix == ".acpp":
        return ".awg"
    if kind == 2 and suffix == ".asset":
        doc = json.loads(metadata(source)[AE.size:])
        if isinstance(doc, dict) and "widgetGraph" in doc:
            return ".awg"
    if kind == 18 and suffix in {".asset", ".aebp"}:
        doc = json.loads(metadata(source)[AE.size:])
        if isinstance(doc, dict) and doc.get("parentKind") == "Level":
            return ".albp"
    return TYPED[kind]


def as_posix(path) -> str:
    return path.as_posix()


def make_resolver(root: Path, owner: Path, content: Path, paths, mapping):
    def resolve(value: str) -> str | None:
        base, separator, take = value.partition("#")
        normalized = base.replace("\\", "/")
        if not normalized or "://" in normalized:
            return None
        absolute_root = posixpath.normpath(root.as_posix())
        absolute = posixpath.isabs(normalized) or bool(re.match(r"^[A-Za-z]:/", normalized))
        if absolute:
            prefix = absolute_root.rstrip("/") + "/"
            if not normalized.casefold().startswith(prefix.casefold()):
                return None
            candidates = [(Path(), normalized[len(prefix):])]
        else:
            candidates = [(Path(), normalized), (content, normalized), (owner.parent, normalized)]
        hits = {}
        for anchor, relative in candidates:
            key = posixpath.normpath((anchor / relative).as_posix()).casefold()
            original = paths.get(key)
            if original is not None:
                hits.setdefault(original, set()).add(anchor)
        if not any(original in mapping for original in hits):
            return None
        if len(hits) != 1:
            raise MigrationError(f"Ambiguous path reference in {owner}: {value}")
        original, anchors = next(iter(hits.items()))
        new = mapping[original]
        answers = {posixpath.relpath(new.as_posix(), anchor.as_posix()) for anchor in anchors}
        if len(answers) != 1:
            raise MigrationError(f"Ambiguous path style in {owner}: {value}")
        rewritten = next(iter(answers))
        if normalized.startswith("./") and not rewritten.startswith("../"):
            rewritten = "./" + rewritten
        return rewritten + separator + take
    return resolve


def rewrite_document(value, resolve, owner, depth=0):
    if depth > 64:
        raise MigrationError(f"Metadata nesting exceeds upgrade limit: {owner}")
    changed = False
    if isinstance(value, dict):
        out = {}
        for key, child in value.items():
            if key in TEXT_ONLY_FIELDS:
                out[key] = child
                continue
            val, match = rewrite_document(child, resolve, owner, depth + 1)
            out[key] = val
            changed |= match
        return out, changed
    if isinstance(value, list):
        out = []
        for child in value:
            val, match = rewrite_document(child, resolve, owner, depth + 1)
            out.append(val)
            changed |= match
        return out, changed
    if not isinstance(value, str):
        return value, False
    direct = resolve(value)
    if direct is not None:
        return direct, True
    # Some engine graph fields use JSON text inside a JSON envelope (e.g. widgetGraph).
    if value.lstrip().startswith(("{", "[")):
        try:
            nested = json.loads(value)
        except (ValueError, RecursionError):
            return value, False
        converted, match = rewrite_document(nested, resolve, owner, depth + 1)
        if match:
            return json.dumps(converted, ensure_ascii=False, separators=(",", ":")), True
    return value, False


def upgrade(project: Path, destination: Path | None) -> dict:
    project = project.absolute()
    if project.is_symlink() or project.suffix.lower() != ".aeproject" or not project.is_file():
        raise MigrationError("Select an existing .aeproject file.")
    project = project.resolve()
    root = project.parent
    state = inventory(root)
    manifest = json.loads(metadata(project))
    content = Path(manifest.get("contentRoot", "content"))
    if content.is_absolute() or not content.parts or ".." in content.parts or not (root / content).is_dir():
        raise MigrationError("Project content root must be a directory inside the project.")
    if destination is not None:
        if destination.is_symlink():
            raise MigrationError("Output cannot be a symlink.")
        destination = destination.resolve()
        if destination.exists() or destination.is_relative_to(root) or not destination.parent.is_dir():
            raise MigrationError("Output must be a new folder outside the source project.")

    mapping, headers, final_names = {}, {}, {}
    for old in sorted(state):
        source = root / old
        scope = old.is_relative_to(content) or old.is_relative_to(Path("DerivedData/Imported"))
        suffix = old.suffix.lower()
        header = envelope(source) if scope and suffix in KNOWN else None
        headers[old] = header
        target = typed_suffix(source, old, header) if scope or suffix == ".plugin" else None
        new = old.with_suffix(target) if target and target != old.suffix else old
        normalized = as_posix(new).casefold()
        if normalized in final_names:
            raise MigrationError(f"Upgrade destination collision: {old} and {final_names[normalized]}")
        final_names[normalized] = old
        if new != old:
            mapping[old] = new

    writes = {}
    paths = {old.as_posix().casefold(): old for old in state}
    if mapping:
        for old in state:
            source = root / old
            suffix = old.suffix.lower()
            hdr = headers[old]
            if (suffix in JSON_SUFFIXES or old.name == ".aeassetdb") or (hdr and hdr[2] not in BINARY_KINDS):
                data = metadata(source)
                raw = data[AE.size:] if hdr else data
                try:
                    json_data = json.loads(raw)
                except (ValueError, UnicodeError, RecursionError) as exc:
                    # .ashd graph text and other opaque native documents cannot be guessed.
                    if hdr and any(as_posix(p).encode("utf-8") in raw for p in mapping):
                        raise MigrationError(f"Unrewritable native references: {old}") from exc
                    if not hdr and (suffix == ".aeproject" or old.name == ".aeassetdb"):
                        raise MigrationError(f"Invalid project metadata: {old}") from exc
                    continue
                rewritten, changed = rewrite_document(json_data, make_resolver(root, old, content, paths, mapping), old)
                if changed:
                    payload = json.dumps(rewritten, ensure_ascii=False, separators=(",", ":"),
                                         allow_nan=False).encode("utf-8")
                    writes[old] = (AE.pack(*hdr[:4], len(payload)) if hdr else b"") + payload
            elif suffix in TEXT_SUFFIXES:
                try:
                    original = metadata(source).decode("utf-8")
                except UnicodeError:
                    continue
                resolve = make_resolver(root, old, content, paths, mapping)
                if any(resolve(match.group(2)) is not None for match in
                       re.finditer(r'''(["'])([^"'\n\r]{1,4096})\1''', original)):
                    raise MigrationError(f"This source file has paths that need a manual edit: {old}")
    if destination is not None:
        with tempfile.TemporaryDirectory(prefix=".afterlight-format-", dir=destination.parent) as temp:
            stage = Path(temp) / "project"
            stage.mkdir()
            for directory, dirs, _ in os.walk(root, followlinks=False, onerror=raise_walk_error):
                if Path(directory) == root:
                    dirs[:] = [d for d in dirs if d not in {".git", ".aebt"}]
                (stage / Path(directory).relative_to(root)).mkdir(parents=True, exist_ok=True)
            for old in state:
                target = stage / mapping.get(old, old)
                if target.is_dir():
                    raise MigrationError(f"File collides with destination directory: {old}")
                target.parent.mkdir(parents=True, exist_ok=True)
                if old in writes:
                    target.write_bytes(writes[old])
                    shutil.copymode(root / old, target)
                else:
                    shutil.copy2(root / old, target)
            if inventory(root) != state:
                raise MigrationError("Source project changed during upgrade; close the editor and retry.")
            if destination.exists():
                raise MigrationError("Output appeared during upgrade; refusing to replace it.")
            stage.rename(destination)
    return {"project": project.name, "renames": {as_posix(k): as_posix(v) for k, v in mapping.items()},
            "rewritten": sorted(as_posix(p) for p in writes),
            "output": str(destination) if destination is not None else None}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--plan", action="store_true")
    mode.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(upgrade(args.project, args.output), indent=2, ensure_ascii=False))
        return 0
    except (OSError, ValueError, TypeError) as error:
        print(f"Format upgrade stopped: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
