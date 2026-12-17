#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Assemble a previously cooked project and a version-matched template into a signed test APK."""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

# AEBT's caller runs isolated (-I); import only from our trusted installed template.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from android_apk_payload import COOKED_ASSETS, stage_cooked_project  # noqa: E402

ABI = "arm64-v8a"
BUILD_TOOLS = "35.0.0"
ANDROID_XML = "http://schemas.android.com/apk/res/android"
ANDROID = "{" + ANDROID_XML + "}"
LOCAL_KEY_ALIAS = "afterlight-test"
APK_ID_PATTERN = r"[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+"


def run(*command: str | Path) -> str:
    args = [str(part) for part in command]
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, encoding="utf-8", errors="replace", check=False)
    if result.returncode:
        raise ValueError(f"{Path(args[0]).name} failed ({result.returncode}): {result.stdout[-2800:].strip()}")
    return result.stdout


def android_metadata(project: dict) -> tuple[str, str, str]:
    info = project.get("productMetadata", {})
    name = info.get("name") or project["displayName"]
    version = info.get("version") or "1.0.0"
    version_match = re.fullmatch(r"(\d{1,2})\.(\d{1,2})\.(\d{1,2})(?:[-+][A-Za-z0-9.+-]+)?", version)
    if not version_match:
        raise ValueError("Android requires a numeric major.minor.patch product version (optionally with a suffix).")
    major, minor, patch = map(int, version_match.groups())
    build = info.get("buildNumber", 0)
    if type(build) is not int or not 0 <= build <= 9999:
        raise ValueError("Android build number must be between 0 and 9999.")
    code = max(1, major * 100_000_000 + minor * 1_000_000 + patch * 10_000 + build)
    if code > 2_100_000_000:
        raise ValueError("Android versionCode exceeds 2100000000. Select a lower product version.")
    if not name or any(ord(c) < 32 for c in name):
        raise ValueError("The Android product name cannot contain control characters.")
    return name, version, str(code)


def write_manifest(source: Path, dest: Path, application_id: str, name: str,
                   version: str, code: str, orientations: list[str]) -> None:
    if (not re.fullmatch(APK_ID_PATTERN, application_id) or len(application_id) > 128
            or application_id in {"com.afterlight.runtime", "com.afterlight.hub"}):
        raise ValueError("Use a valid Android game application ID, not Afterlight Runtime or Hub.")
    ET.register_namespace("android", ANDROID_XML)
    tree = ET.parse(source)
    root = tree.getroot()
    root.set("package", application_id)
    # An explicit manifest attribute wins over AAPT2's fallback version flags.
    root.set(ANDROID + "versionCode", code)
    root.set(ANDROID + "versionName", version)
    # Cooked games use private app storage. A project chooser or broad storage access
    # from the generic test runtime is neither required nor appropriate here.
    storage = {"MANAGE_EXTERNAL_STORAGE", "READ_EXTERNAL_STORAGE", "WRITE_EXTERNAL_STORAGE"}
    for entry in root.findall("uses-permission"):
        if entry.attrib[ANDROID + "name"].removeprefix("android.permission.") in storage:
            root.remove(entry)
    app = root.find("application")
    if app is None:
        raise ValueError("Android template has no application element.")
    app.attrib.pop(ANDROID + "requestLegacyExternalStorage", None)
    label = name.replace("\\", "\\\\").replace("'", "\\'").replace('"', '\\"')
    if label.startswith(("@", "?")):
        label = "\\" + label
    app.set(ANDROID + "label", label)
    activity = app.find("activity")
    if activity is None:
        raise ValueError("Android template has no launch activity.")
    orientation = set(orientations)
    if orientation == {"portrait"}:
        activity.set(ANDROID + "screenOrientation", "sensorPortrait")
    elif orientation == {"landscape"}:
        activity.set(ANDROID + "screenOrientation", "sensorLandscape")
    elif orientation == {"portrait", "landscape"}:
        activity.set(ANDROID + "screenOrientation", "fullSensor")
    elif orientation:
        raise ValueError("Unknown Android orientation in project application settings.")
    # The generic launcher's vendor-specific landscape hint must not override the game policy.
    for meta in app.findall("meta-data"):
        if meta.get(ANDROID + "name") == "notch.config":
            app.remove(meta)
    tree.write(dest, encoding="utf-8", xml_declaration=True)


def test_key(path: Path, keytool: Path) -> Path:
    if path.is_symlink():
        raise ValueError("The Android test keystore cannot be a symbolic link.")
    if path.is_file():
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent, prefix=".afterlight-key-") as tmp:
        stage = Path(tmp) / "test.keystore"
        run(keytool, "-genkeypair", "-keystore", stage, "-storetype", "PKCS12", "-storepass", "android",
            "-keypass", "android", "-alias", LOCAL_KEY_ALIAS, "-dname", "CN=Afterlight Local Test,O=Afterlight",
            "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000", "-noprompt")
        stage.chmod(0o600)
        try:
            # Atomic, non-replacing publish; concurrent exports use the same existing key.
            os.link(stage, path)
        except FileExistsError:
            if path.is_symlink() or not path.is_file():
                raise ValueError("The selected test keystore location is not a regular file.") from None
    return path


def assemble(args: argparse.Namespace) -> None:
    template = args.template.resolve()
    fingerprint = hashlib.sha256()
    with (template / "libae_android.so").open("rb") as library:
        for block in iter(lambda: library.read(1024 * 1024), b""):
            fingerprint.update(block)
    if fingerprint.hexdigest() != (template / "runtime.sha256").read_text(encoding="ascii").strip():
        raise ValueError("Android runtime fingerprint does not match the installed export template.")
    tools = args.sdk / "build-tools" / BUILD_TOOLS
    exe = ".exe" if os.name == "nt" else ""
    aapt2 = tools / ("aapt2" + exe)
    zipalign = tools / ("zipalign" + exe)
    signer = [args.java, "-jar", tools / "lib" / "apksigner.jar"]
    jar = args.sdk / "platforms/android-35/android.jar"
    project = json.loads(args.project.read_text(encoding="utf-8"))
    name, version, code = android_metadata(project)
    orientations = project.get("applicationSettings", {}).get("allowedOrientations", [])
    if args.output.exists() or args.output.is_symlink():
        raise ValueError("Choose a fresh APK path; the exporter does not replace existing packages.")
    with tempfile.TemporaryDirectory(dir=args.output.parent.parent, prefix=".apk-work-") as tmp:
        build = Path(tmp)
        assets = build / "assets"
        shutil.copytree(template / "assets", assets, symlinks=True)
        cooked = stage_cooked_project(args.project, assets)
        manifest = build / "AndroidManifest.xml"
        write_manifest(template / manifest.name, manifest, args.app_id, name, version, code, orientations)
        unsigned = build / "unsigned.apk"
        run(aapt2, "link", "-I", jar, "--manifest", manifest, "-R", template / "resources.zip",
            "--auto-add-overlay", "--version-code", code, "--version-name", version, "-o", unsigned)
        with zipfile.ZipFile(unsigned, "a", compression=zipfile.ZIP_STORED) as apk:
            apk.write(template / "classes.dex", "classes.dex")
            apk.write(template / "libae_android.so", f"lib/{ABI}/libae_android.so")
            for asset in sorted(assets.rglob("*")):
                if asset.is_symlink():
                    raise ValueError(f"Linked Android template assets are not supported: {asset}")
                if asset.is_file():
                    apk.write(asset, "assets/" + asset.relative_to(assets).as_posix())
            indexed = set(apk.namelist())
            if any(f"assets/{COOKED_ASSETS}/{name}" not in indexed for name in cooked):
                raise ValueError("The APK does not contain all cooked project files.")
        aligned, signed = build / "aligned.apk", build / "verified.apk"
        run(zipalign, "-f", "-P", "16", "4", unsigned, aligned)
        key = test_key(args.key, args.keytool)
        run(*signer, "sign", "--ks", key, "--ks-key-alias", LOCAL_KEY_ALIAS,
            "--ks-pass", "pass:android", "--key-pass", "pass:android", "--out", signed, aligned)
        run(*signer, "verify", "--verbose", signed)
        run(zipalign, "-c", "-P", "16", "4", signed)
        info = run(aapt2, "dump", "badging", signed)
        package_info = next((line for line in info.splitlines() if line.startswith("package: ")), "")
        if (f"name='{args.app_id}'" not in package_info or f"versionCode='{code}'" not in package_info
                or f"versionName='{version}'" not in package_info or f"native-code: '{ABI}'" not in info):
            raise ValueError("Signed APK metadata does not match the selected Android application, version or ABI.")
        with signed.open("rb") as src, args.output.open("xb") as dst:
            shutil.copyfileobj(src, dst)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("template", "sdk", "java", "keytool", "key", "project", "output", "error-log"):
        parser.add_argument("--" + flag, type=Path, required=True)
    parser.add_argument("--app-id", required=True)
    args = parser.parse_args()
    try:
        assemble(args)
        return 0
    except (OSError, ValueError, KeyError, TypeError, ET.ParseError, zipfile.BadZipFile) as error:
        # Private staging log: report the actual tool diagnostic back to the editor.
        args.error_log.write_text(str(error)[:4000], encoding="utf-8")
        return 1


if __name__ == "__main__":
    sys.exit(main())
