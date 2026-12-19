# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Cooked Android asset layout shared by the engine builder and the installed export template."""
import hashlib
import json
import shutil
from pathlib import Path

MAX_COOKED_FILES = 100000
MAX_COOKED_INDEX_BYTES = 16 * 1024 * 1024
MAX_COOKED_FILE_BYTES = 512 * 1024 * 1024
MAX_COOKED_TOTAL_BYTES = 1024 * 1024 * 1024
COOKED_INDEX = "project-files.txt"
COOKED_REQUIRED = "afterlight-cooked-game.required"
COOKED_ASSETS = "project"


def stage_cooked_project(manifest: Path, assets: Path) -> list[str]:
    """Copies a cooked project's runtime files under assets/project and writes the index."""
    source_root = manifest.parent
    if not manifest.is_file() or not (source_root / "cooked.json").is_file():
        raise ValueError("--cooked-project must name a cooked project manifest")
    metadata = json.loads((source_root / "cooked.json").read_text(encoding="utf-8"))
    if not isinstance(metadata, dict) or metadata.get("schema") != 1 or metadata.get("target") != "android":
        raise ValueError("Cook an Android project before building an APK.")
    names = metadata.get("runtimeFiles", [])
    if (not isinstance(names, list) or not names or not all(isinstance(name, str) for name in names)
            or len(names) != len(set(names)) or len(names) > MAX_COOKED_FILES
            or manifest.name not in names or "\r" in manifest.name or "\n" in manifest.name):
        raise ValueError("Missing or invalid cooked runtime file index; recook the project")
    index = (manifest.name + "\n" + "\n".join(sorted(names)) + "\n").encode("utf-8")
    if len(index) > MAX_COOKED_INDEX_BYTES:
        raise ValueError("Cooked APK file index exceeds the Android extractor's 16 MiB limit.")
    total = 0
    lines = []
    digest = hashlib.sha256(manifest.name.encode("utf-8") + b"\0")
    for name in sorted(names):
        relative = Path(name)
        if (relative.is_absolute() or not relative.parts or "\\" in name or ":" in name
                or relative.as_posix() != name or any(part in {".", ".."} for part in relative.parts)):
            raise ValueError("Invalid cooked runtime file path")
        path = source_root / relative
        if not path.is_file() or path.is_symlink() or not path.resolve().is_relative_to(source_root.resolve()):
            raise ValueError("Missing or escaping cooked runtime file")
        if "\n" in name or "\r" in name:
            raise ValueError("Invalid cooked asset path")
        size = path.stat().st_size
        total += size
        if size > MAX_COOKED_FILE_BYTES or total > MAX_COOKED_TOTAL_BYTES:
            raise ValueError("Cooked APK content exceeds extraction bounds")
        destination = assets / COOKED_ASSETS / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, destination)
        digest.update(relative.as_posix().encode("utf-8") + b"\0")
        digest.update(destination.stat().st_size.to_bytes(8, "big"))
        with destination.open("rb") as staged:
            while chunk := staged.read(1024 * 1024):
                digest.update(chunk)
        lines.append(relative.as_posix())
    (assets / COOKED_INDEX).write_bytes(index)
    (assets / COOKED_REQUIRED).write_text("1\n", encoding="ascii")
    (assets / "project-content.sha256").write_text(digest.hexdigest(), encoding="ascii")
    return lines
