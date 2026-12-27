#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Publish the runtime-only desktop export template after linking AERuntime."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import tempfile
from pathlib import Path

from package_engine import (
    PLUGINS_DIRECTORY, PackagingError, copy_linux_shared_libs, copy_windows_dlls, stage_shaders,
)

DESKTOP_RUNTIME = {"Linux": "ae_runtime", "Windows": "ae_runtime.exe"}


def stage_template(binary: Path, output_root: Path, platform: str, config: str) -> Path:
    if platform not in DESKTOP_RUNTIME or binary.name != DESKTOP_RUNTIME[platform]:
        raise PackagingError("expected a native Linux or Windows AERuntime binary")
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]*", config):
        raise PackagingError("invalid export template configuration")
    parent = output_root / platform
    parent.mkdir(parents=True, exist_ok=True)
    output = parent / config
    with tempfile.TemporaryDirectory(dir=parent, prefix=".staging-") as transaction:
        root = Path(transaction)
        stage, previous = root / "template", root / "previous"
        stage.mkdir()
        shutil.copy2(binary, stage / binary.name)
        stage_shaders(stage)
        plugins = binary.parent / PLUGINS_DIRECTORY
        for folder in sorted(plugins.glob("*/")):
            descriptor = next(iter(sorted([*folder.glob("*.aplug"), *folder.glob("*.plugin")])), None)
            if descriptor is None:
                continue
            metadata = json.loads(descriptor.read_text(encoding="utf-8"))
            if metadata.get("editorOnly", False):
                continue
            name = metadata.get("libraries", {}).get(platform.lower())
            if not name or Path(name).name != name or not (folder / name).is_file():
                raise PackagingError(f"runtime plugin binary missing for {platform}: {descriptor}")
            shutil.copytree(folder, stage / PLUGINS_DIRECTORY / folder.name)
        if platform == "Windows":
            copy_windows_dlls(stage)
        else:
            copy_linux_shared_libs(stage, with_plugins=True)
        if output.is_symlink() or (output.exists() and not output.is_dir()):
            raise PackagingError(f"not a template directory: {output}")
        if output.exists():
            output.rename(previous)
        try:
            stage.rename(output)
        except OSError:
            if previous.exists():
                previous.rename(output)
            raise
    return output


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output_root", type=Path)
    parser.add_argument("platform", choices=DESKTOP_RUNTIME)
    parser.add_argument("config")
    args = parser.parse_args()
    try:
        output = stage_template(args.binary, args.output_root, args.platform, args.config)
    except (OSError, ValueError, PackagingError) as error:
        parser.exit(1, f"Could not stage export template: {error}\n")
    print(f"[AEBT] Export template: {output}")


if __name__ == "__main__":
    main()
