#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Build one runtime-only export templates ZIP from matching desktop CI packages."""
import argparse
import json
import os
import re
import shutil
import stat
import tarfile
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

ANDROID = "android-arm64-v8a"
RUNTIMES = {"Windows": "ae_runtime.exe", "Linux": "ae_runtime"}
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+\+build\.[0-9]+")


def members(package, target):
    result = {}
    for item in package:
        name = item.name
        if item.isdir():
            continue
        if (not item.isfile() or not name or name.startswith("/") or "\\" in name or
                any(part in ("", ".", "..") for part in name.split("/")) or name in result):
            raise ValueError(f"Unsupported path in {target} engine package: {name}")
        result[name] = item
    return result


def read(package, item, limit=1 << 20):
    if item.size > limit:
        raise ValueError(f"Unexpected metadata size: {item.name}")
    with package.extractfile(item) as stream:
        return stream.read()


def collect(package, target):
    files = members(package, target)
    meta = json.loads(read(package, files["engine.json"]))
    if (meta.get("format") != "aeengine" or meta.get("schemaVersion") != 1 or
            meta["target"] != target.lower() or not VERSION.fullmatch(meta["version"])):
        raise ValueError(f"Wrong engine target or version for {target}")
    if RUNTIMES[target] not in files or "shaders/basic_3d.glsl" not in files:
        raise ValueError(f"Missing {target} runtime or shaders")
    excluded = set()
    for key, item in files.items():
        parts = PurePosixPath(key).parts
        if len(parts) == 3 and parts[0] == "Plugins" and key.endswith((".aplug", ".plugin")):
            if json.loads(read(package, item)).get("editorOnly", False):
                excluded.add(parts[1])
    desktop, android = {}, {}
    for name, item in files.items():
        path = PurePosixPath(name)
        parts = path.parts
        if name.startswith(f"ExportTemplates/{ANDROID}/"):
            android[name.split("/", 2)[2]] = item
        elif (name == RUNTIMES[target] or
              (len(parts) == 1 and target == "Windows" and path.suffix.lower() == ".dll") or
              (len(parts) > 1 and parts[0] in {"shaders", "lib", "AfterlightNotices"}) or
              (len(parts) > 2 and parts[0] == "Plugins" and parts[1] not in excluded)):
            desktop[name] = item
    return meta["version"], desktop, android


def entry(name, executable=False):
    info = zipfile.ZipInfo(name)
    info.create_system = 3
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = (stat.S_IFREG | (0o755 if executable else 0o644)) << 16
    return info


def write_entry(output, name, package, item):
    with package.extractfile(item) as src, output.open(entry(name, bool(item.mode & 0o111)), "w") as dst:
        shutil.copyfileobj(src, dst, 1 << 20)


def build(linux, windows, output, revision):
    if not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise ValueError("Expected an exact source commit SHA")
    with tarfile.open(linux, "r:gz") as lin, tarfile.open(windows, "r:gz") as win:
        version, lfiles, android = collect(lin, "Linux")
        other_version, wfiles, other_android = collect(win, "Windows")
        marker = f"afterlight.android.arm64.v1 {version.replace('+build.', '.')}"
        expected = {"template.marker", "libae_android.so", "runtime.sha256", "classes.dex",
                    "resources.zip", "AndroidManifest.xml", "export_apk.py", "bundle-export.marker",
                    "android_apk_payload.py", "assets/shaders/basic_3d.glsl"}
        if (version != other_version or not expected <= android.keys() or
                android.keys() != other_android.keys() or
                read(lin, android["template.marker"]).decode().strip() != marker or
                read(win, other_android["template.marker"]).decode().strip() != marker or
                read(lin, android["runtime.sha256"]) != read(win, other_android["runtime.sha256"])):
            raise ValueError("Desktop archives and Android kit do not match")
        output.mkdir(parents=True, exist_ok=True)
        target = output / f"afterlight-export-templates-{version}.atemp"
        with tempfile.TemporaryDirectory(dir=output) as work:
            temporary = Path(work) / target.name
            with zipfile.ZipFile(temporary, "w", allowZip64=False) as archive:
                archive.writestr(entry("templates.marker"), f"afterlight.export-templates.v1 {version}\n{revision}\n")
                for prefix, source, files in (("Windows", win, wfiles), ("Linux", lin, lfiles),
                                              (ANDROID, lin, android)):
                    for name, item in sorted(files.items()):
                        write_entry(archive, f"{prefix}/{name}", source, item)
            with zipfile.ZipFile(temporary) as archive:
                if archive.testzip() is not None:
                    raise ValueError("Could not verify the generated ZIP")
            os.replace(temporary, target)
        return target


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("linux", "windows", "output"):
        cli.add_argument(f"--{arg}", type=Path, required=True)
    cli.add_argument("--revision", required=True)
    args = cli.parse_args()
    try:
        path = build(args.linux, args.windows, args.output, args.revision)
    except (OSError, ValueError, KeyError, tarfile.TarError, zipfile.BadZipFile) as error:
        cli.exit(1, f"Could not build export templates: {error}\n")
    print(path)


if __name__ == "__main__":
    main()
