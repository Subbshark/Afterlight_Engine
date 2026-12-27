#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Stage the portable, Release ARM64 Android game export template from CI's AEAndroid library."""

import argparse
import hashlib
import json
import shutil
import struct
import sys
import tempfile
from pathlib import Path

import build_apk as build
from export_apk import BUNDLE_CAPABILITY, BUNDLE_CAPABILITY_NAME

ABI = "arm64-v8a"
LIB = "libae_android.so"
TEMPLATE = "android-arm64-v8a"
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from package_notices import stage_notices  # noqa: E402


def require_arm64_library(path: Path) -> None:
    """Require ELF64/AArch64 ET_DYN and Android 16 KiB-compatible load segments."""
    with path.open("rb") as elf:
        raw = elf.read(64)
        if len(raw) != 64 or raw[:6] != b"\x7fELF\x02\x01":
            raise ValueError(f"Expected little-endian ELF64: {path}")
        kind, machine = struct.unpack_from("<HH", raw, 16)
        off = struct.unpack_from("<Q", raw, 32)[0]
        size, count = struct.unpack_from("<HH", raw, 54)
        if kind != 3 or machine != 183 or size != 56 or not 0 < count < 1024:
            raise ValueError(f"Expected an ARM64 shared library: {path}")
        elf.seek(off)
        loads = 0
        for _ in range(count):
            segment = elf.read(size)
            if len(segment) != size:
                raise ValueError(f"Truncated ELF program table: {path}")
            typ, flags, offset, address, phys, disk, mem, alignment = struct.unpack("<IIQQQQQQ", segment)
            if typ == 1:
                loads += 1
                if alignment < 16384 or offset % 16384 != address % 16384:
                    raise ValueError(f"Native LOAD segment is not 16 KiB aligned: {path}")
        if not loads:
            raise ValueError(f"No load segments in Android library: {path}")


def stage(sdk: Path, native: Path, output_root: Path, already_stripped: bool = False) -> Path:
    if native.name != LIB:
        raise ValueError(f"Expected the Release AEAndroid runtime: {LIB}")
    require_arm64_library(native)
    build_tools = sdk / "build-tools" / build.ANDROID_BUILD_TOOLS
    android_jar = sdk / "platforms" / build.ANDROID_PLATFORM / "android.jar"
    ndk = sdk / "ndk" / build.aebt.ANDROID_NDK_VERSION / "toolchains" / "llvm" / "prebuilt"
    strip = ndk / build.aebt.ANDROID_NDK_HOST_TAG / "bin" / "llvm-strip"
    output_root.mkdir(parents=True, exist_ok=True)
    destination = output_root / TEMPLATE
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        raise ValueError(f"Not an export template directory: {destination}")
    with tempfile.TemporaryDirectory(dir=output_root, prefix=".afterlight-android-template-") as staging:
        scratch = Path(staging)
        template = scratch / "template"
        template.mkdir()
        shutil.copy2(native, template / LIB)
        if not already_stripped:
            build.run(strip, "--strip-unneeded", template / LIB)
        with (template / LIB).open("rb") as library:
            digest = hashlib.file_digest(library, "sha256").hexdigest() if hasattr(hashlib, "file_digest") else ""
            if not digest:
                accumulator = hashlib.sha256()
                for block in iter(lambda: library.read(1024 * 1024), b""):
                    accumulator.update(block)
                digest = accumulator.hexdigest()
        (template / "runtime.sha256").write_text(digest + "\n", encoding="ascii")
        require_arm64_library(template / LIB)
        shutil.copy2(build.compile_java(scratch, build_tools, android_jar), template / build.DEX_FILE)
        build.run(build_tools / "aapt2", "compile", "--dir", build.REPO_ROOT.joinpath(*build.RESOURCES),
                  "-o", template / "resources.zip")
        manifest = build.REPO_ROOT.joinpath(*build.APPS["runtime"].manifest)
        shutil.copy2(manifest, template / "AndroidManifest.xml")
        assets = template / "assets"
        shutil.copytree(build.REPO_ROOT.joinpath(*build.BUILT_IN_SHADERS), assets / "shaders")
        stage_notices(build.REPO_ROOT, assets)
        # Only runtime plugins belong to the shipped game. Fail on an incomplete runtime plugin.
        plugins = native.parent / "Plugins"
        plugin_bin = scratch / "runtime-only"
        live_plugins = plugin_bin / "Plugins"
        if plugins.is_dir():
            for folder in sorted(plugins.iterdir()):
                if folder.is_symlink():
                    raise ValueError(f"Cannot stage a linked plugin bundle: {folder}")
                if not folder.is_dir():
                    continue
                descriptors = sorted([*folder.glob("*.aplug"), *folder.glob("*.plugin")])
                if not descriptors:
                    continue
                if len(descriptors) != 1:
                    raise ValueError(f"Expected a single Android plugin descriptor in {folder}")
                descriptor = descriptors[0]
                metadata = json.loads(descriptor.read_text(encoding="utf-8"))
                if metadata.get("editorOnly", False):
                    continue
                library = metadata.get("libraries", {}).get("android", "")
                if not library or Path(library).name != library or not (folder / library).is_file():
                    raise ValueError(f"Missing Android runtime plugin library: {descriptor}")
                require_arm64_library(folder / library)
                shutil.copytree(folder, live_plugins / folder.name, symlinks=True)
        build.stage_plugins(plugin_bin, assets, ABI)
        for script in ("export_apk.py", "android_apk_payload.py"):
            shutil.copy2(HERE / script, template / script)
        version = ".".join(map(str, build.read_source_version()))
        (template / "template.marker").write_text(f"afterlight.android.arm64.v1 {version}\n", encoding="ascii")
        (template / BUNDLE_CAPABILITY_NAME).write_bytes(BUNDLE_CAPABILITY.encode("ascii"))
        previous = scratch / "previous"
        if destination.exists():
            destination.rename(previous)
        try:
            template.rename(destination)
        except OSError:
            if previous.exists():
                previous.rename(destination)
            raise
    return destination


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--native-lib", type=Path, required=True)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("--already-stripped", action="store_true",
                        help="Use the exact Release runtime already stripped by engine CI")
    args = parser.parse_args()
    print(stage(args.sdk.resolve(), args.native_lib.resolve(), args.output_root.resolve(), args.already_stripped))
