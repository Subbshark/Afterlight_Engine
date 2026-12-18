#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Package a cooked Android game as a local test APK or an unsigned App Bundle."""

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
from android_apk_payload import COOKED_ASSETS, COOKED_INDEX, COOKED_REQUIRED, stage_cooked_project  # noqa: E402

ABI = "arm64-v8a"
BUILD_TOOLS = "35.0.0"
BUNDLE_BUILD_TOOLS = "36.0.0"
BUNDLE_TARGET_SDK = 36
BUNDLE_CAPABILITY_NAME = "bundle-export.marker"
BUNDLE_CAPABILITY = "afterlight.android.aab.v1\n"
PAGE_ALIGNMENT_16K = "PAGE_ALIGNMENT_16K"
ANDROID_XML = "http://schemas.android.com/apk/res/android"
ANDROID = "{" + ANDROID_XML + "}"
LOCAL_KEY_ALIAS = "afterlight-test"
APK_ID_PATTERN = r"[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+"


def run(*command: str | Path) -> str:
    args = [str(part) for part in command]
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, encoding="utf-8", errors="replace", check=False)
    if result.returncode:
        detail = (result.stdout + "\n" + result.stderr)[-2800:].strip()
        raise ValueError(f"{Path(args[0]).name} failed ({result.returncode}): {detail}")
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
                   version: str, code: str, orientations: list[str], target_sdk: int | None = None) -> None:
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
    if target_sdk is not None:
        sdk = root.find("uses-sdk")
        if sdk is None:
            raise ValueError("Android template has no SDK policy.")
        sdk.set(ANDROID + "targetSdkVersion", str(target_sdk))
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


def stage_assets(source: Path, assets: Path, project: Path) -> list[str]:
    # Reject linked files before writing the project data: a linked `project`
    # directory or index from a malformed template must not redirect writes.
    if source.is_symlink() or not source.is_dir():
        raise ValueError("Template assets must be a real directory.")
    for asset in source.rglob("*"):
        if asset.is_symlink():
            raise ValueError(f"Linked Android template assets are not supported: {asset}")
    for reserved in (COOKED_ASSETS, COOKED_INDEX, COOKED_REQUIRED, "project-content.sha256"):
        if (source / reserved).exists():
            raise ValueError(f"Android runtime template must not contain cooked project data: {reserved}")
    shutil.copytree(source, assets)
    return stage_cooked_project(project, assets)


def add_assets(archive: zipfile.ZipFile, assets: Path, cooked: list[str], kind: str) -> None:
    for asset in sorted(assets.rglob("*")):
        if asset.is_file():
            archive.write(asset, "assets/" + asset.relative_to(assets).as_posix())
    indexed = set(archive.namelist())
    if any(f"assets/{COOKED_ASSETS}/{name}" not in indexed for name in cooked):
        raise ValueError(f"The {kind} does not contain all cooked project files.")


def write_base_module(proto: Path, base: Path, template: Path, assets: Path, cooked: list[str]) -> None:
    with zipfile.ZipFile(proto) as source, zipfile.ZipFile(base, "w", compression=zipfile.ZIP_DEFLATED) as module:
        names = source.namelist()
        if len(names) != len(set(names)) or not {"AndroidManifest.xml", "resources.pb"}.issubset(names):
            raise ValueError("AAPT2 did not produce the expected protobuf resource package.")
        for name in names:
            parts = name.split("/")
            if ("\\" in name or ":" in name or any(part in {"", ".", ".."} for part in parts)
                    or (name not in {"AndroidManifest.xml", "resources.pb"} and not name.startswith("res/"))):
                raise ValueError("Unexpected file in the AAPT2 protobuf resource package.")
            dest = "manifest/AndroidManifest.xml" if name == "AndroidManifest.xml" else name
            with source.open(name) as src, module.open(dest, "w") as dst:
                shutil.copyfileobj(src, dst)
        module.write(template / "classes.dex", "dex/classes.dex")
        module.write(template / "libae_android.so", f"lib/{ABI}/libae_android.so")
        add_assets(module, assets, cooked, "bundle module")


def validate_bundle_metadata(config: str, manifest: str, app_id: str, version: str, code: str) -> None:
    try:
        settings = json.loads(config).get("optimizations", {}).get("uncompressNativeLibraries", {})
        aligned = settings.get("enabled") is True and settings.get("alignment") == PAGE_ALIGNMENT_16K
    except (AttributeError, ValueError) as error:
        raise ValueError("Could not read bundletool's App Bundle configuration.") from error
    if not aligned:
        raise ValueError("The Android App Bundle does not require 16 KiB native library alignment.")
    root = ET.fromstring(manifest)
    sdk = root.find("uses-sdk")
    if (root.get("package") != app_id or root.get(ANDROID + "versionCode") != code
            or root.get(ANDROID + "versionName") != version or sdk is None
            or sdk.get(ANDROID + "targetSdkVersion") != str(BUNDLE_TARGET_SDK)):
        raise ValueError("App Bundle metadata does not match the selected Android application, version or target SDK.")


def build_bundle(args: argparse.Namespace, build: Path, template: Path,
                 manifest: Path, assets: Path, cooked: list[str], version: str, code: str) -> Path:
    exe = ".exe" if os.name == "nt" else ""
    aapt2 = args.sdk / "build-tools" / BUNDLE_BUILD_TOOLS / ("aapt2" + exe)
    jar = args.sdk / "platforms" / f"android-{BUNDLE_TARGET_SDK}" / "android.jar"
    if not aapt2.is_file() or not jar.is_file():
        raise ValueError("App Bundle export requires Android SDK platform android-36 and build-tools 36.0.0.")
    proto = build / "proto.apk"
    run(aapt2, "link", "--proto-format", "-I", jar, "--manifest", manifest, "-R", template / "resources.zip",
        "--auto-add-overlay", "--version-code", code, "--version-name", version, "-o", proto)
    base = build / "base.zip"
    write_base_module(proto, base, template, assets, cooked)
    config = build / "BundleConfig.json"
    config.write_text(json.dumps({"optimizations": {"uncompressNativeLibraries": {
        "enabled": True, "alignment": PAGE_ALIGNMENT_16K}}}), encoding="utf-8")
    bundle = build / "verified.aab"
    cli = (args.java, "-jar", args.bundletool)
    run(*cli, "build-bundle", "--modules=" + str(base), "--output=" + str(bundle), "--config=" + str(config))
    bundle_flag = "--bundle=" + str(bundle)
    run(*cli, "validate", bundle_flag)
    validate_bundle_metadata(run(*cli, "dump", "config", bundle_flag),
                             run(*cli, "dump", "manifest", bundle_flag, "--module=base"),
                             args.app_id, version, code)
    required = {"BundleConfig.pb", "base/manifest/AndroidManifest.xml", "base/dex/classes.dex",
                f"base/lib/{ABI}/libae_android.so", f"base/assets/{COOKED_INDEX}",
                f"base/assets/{COOKED_REQUIRED}", "base/assets/project-content.sha256"}
    required.update(f"base/assets/{COOKED_ASSETS}/{name}" for name in cooked)
    with zipfile.ZipFile(bundle) as archive:
        if not required.issubset(archive.namelist()):
            raise ValueError("The App Bundle is missing a required runtime or cooked project file.")
    return bundle


def check_export_arguments(args: argparse.Namespace, template: Path) -> None:
    if args.format == "aab":
        if not args.output.is_absolute() or not args.java.is_absolute() or not args.sdk.is_absolute():
            raise ValueError("App Bundle export requires absolute output, Java executable and SDK paths.")
        if args.output.suffix.lower() != ".aab":
            raise ValueError("App Bundle export output must end in .aab.")
        capability = template / BUNDLE_CAPABILITY_NAME
        if not capability.is_file() or capability.read_text(encoding="ascii") != BUNDLE_CAPABILITY:
            raise ValueError("Installed Android template does not support App Bundle export; install an updated template.")
        if (args.bundletool is None or not args.bundletool.is_absolute() or args.bundletool.suffix.lower() != ".jar"
                or not args.bundletool.is_file()):
            raise ValueError("App Bundle export requires an absolute path to the installed bundletool JAR.")
        if args.key is not None or args.keytool is not None:
            raise ValueError("App Bundle export is unsigned and does not accept signing arguments.")
    elif args.key is None or args.keytool is None or args.bundletool is not None:
        raise ValueError("Test APK export requires --key and --keytool, and does not use bundletool.")
    if args.output.exists() or args.output.is_symlink():
        kind = "App Bundle" if args.format == "aab" else "APK"
        raise ValueError(f"Choose a fresh {kind} path; the exporter does not replace existing packages.")


def publish(source: Path, output: Path) -> None:
    # Exclusive creation avoids clobbering even if another export appeared while we ran.
    created = False
    with source.open("rb") as src:
        try:
            with output.open("xb") as dst:
                created = True
                shutil.copyfileobj(src, dst)
        except OSError:
            if created:
                output.unlink(missing_ok=True)
            raise


def assemble(args: argparse.Namespace) -> None:
    template = args.template.resolve()
    check_export_arguments(args, template)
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
    with tempfile.TemporaryDirectory(dir=args.output.parent.parent, prefix=".android-work-") as tmp:
        build = Path(tmp)
        assets = build / "assets"
        cooked = stage_assets(template / "assets", assets, args.project)
        manifest = build / "AndroidManifest.xml"
        target_sdk = BUNDLE_TARGET_SDK if args.format == "aab" else None
        write_manifest(template / manifest.name, manifest, args.app_id, name, version, code, orientations, target_sdk)
        if args.format == "aab":
            publish(build_bundle(args, build, template, manifest, assets, cooked, version, code), args.output)
            return
        unsigned = build / "unsigned.apk"
        run(aapt2, "link", "-I", jar, "--manifest", manifest, "-R", template / "resources.zip",
            "--auto-add-overlay", "--version-code", code, "--version-name", version, "-o", unsigned)
        with zipfile.ZipFile(unsigned, "a", compression=zipfile.ZIP_STORED) as apk:
            apk.write(template / "classes.dex", "classes.dex")
            apk.write(template / "libae_android.so", f"lib/{ABI}/libae_android.so")
            add_assets(apk, assets, cooked, "APK")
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
        publish(signed, args.output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("template", "sdk", "java", "project", "output", "error-log"):
        parser.add_argument("--" + flag, type=Path, required=True)
    for flag in ("keytool", "key", "bundletool"):
        parser.add_argument("--" + flag, type=Path)
    parser.add_argument("--format", choices=("apk", "aab"), default="apk")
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
