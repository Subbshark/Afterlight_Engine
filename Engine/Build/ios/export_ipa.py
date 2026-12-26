#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Archive and locally export an iOS game from a matching native Xcode template."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import plistlib
import re
import shutil
import stat
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from xml.parsers.expat import ExpatError
from zipfile import BadZipFile, ZipFile

TEMPLATE_METADATA = "afterlight-ios-template.json"
COOK_REPORT = "cooked.json"
PAYLOAD_DIRECTORY = "AfterlightGame"
BOOT_FILE = "afterlight-game.boot"
REVISION = re.compile(r"[0-9a-f]{40}")
TEAM_ID = re.compile(r"[A-Z0-9]{10}")
SCHEME = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_. -]*")
BUNDLE_ID = re.compile(r"[A-Za-z0-9]+(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z0-9]+(?:-[A-Za-z0-9]+)*)+")
LOCAL_METHODS = {"debugging", "release-testing", "app-store-connect",
                 "development", "ad-hoc", "app-store", "enterprise"}
# Engine/Runtime/Asset/Expose/ae_file_envelope.h and its native reader:
# magic, version, asset kind, compression and payload length (little endian).
AE_FILE_HEADER = struct.Struct("<4sIIIQ")
AE_SCENE_KIND = 1
AE_MAX_PAYLOAD_BYTES = 512 * 1024 * 1024


class ExportError(Exception):
    pass


def local_path(value: object) -> PurePosixPath:
    # Refuse drive syntax and paths whose spelling changes across file systems.
    if (not isinstance(value, str) or not value or "\\" in value or ":" in value
            or any(ord(ch) < 32 or ord(ch) == 127 for ch in value)
            or any(part in {"", ".", ".."} for part in value.split("/"))):
        raise ExportError(f"Non-portable or escaping path: {value!r}")
    return PurePosixPath(value)


def plain_path(root: Path, relative: PurePosixPath, *, directory: bool = False) -> Path:
    path = root
    for part in relative.parts:
        path /= part
        if path.is_symlink():
            raise ExportError(f"Symbolic link is not allowed: {path}")
    if not (path.is_dir() if directory else path.is_file()):
        raise ExportError(f"Required {'directory' if directory else 'file'} missing: {path}")
    return path


def json_object(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ExportError(f"Expected a JSON object: {path}")
    return data


def _invalid_scene_constant(value: str) -> None:
    raise ValueError(f"Not a JSON constant: {value}")


def validate_startup_scene(path: Path, relative: PurePosixPath) -> None:
    # Modern scenes are typed .asset files. A legacy .aescene can still be
    # copied by the cooker as the selected startup file and read by the runtime.
    if relative.suffix.lower() not in {".alevel", ".asset", ".aescene"}:
        raise ExportError(f"Startup scene must be a cooked .alevel or legacy .asset/.aescene: {relative}")
    with path.open("rb") as stream:
        header = stream.read(AE_FILE_HEADER.size)
        if len(header) != AE_FILE_HEADER.size:
            raise ExportError(f"Startup scene has a truncated Afterlight envelope: {relative}")
        magic, version, kind, compression, payload_bytes = AE_FILE_HEADER.unpack(header)
        file_size = os.fstat(stream.fileno()).st_size
        if (magic != b"AE\0\0" or version != 1 or kind != AE_SCENE_KIND or compression != 0
                or file_size > AE_FILE_HEADER.size + AE_MAX_PAYLOAD_BYTES
                or not 0 < payload_bytes <= file_size - AE_FILE_HEADER.size):
            raise ExportError(f"Startup scene is not a valid uncompressed Afterlight Scene envelope: {relative}")
        # Match the native reader's trailing-byte compatibility and parse only
        # the declared payload. Entity/component validation stays with the runtime.
        payload = stream.read(payload_bytes)
    if len(payload) != payload_bytes:
        raise ExportError(f"Startup scene has a truncated payload: {relative}")
    try:
        scene = json.loads(payload.decode("utf-8-sig"), parse_constant=_invalid_scene_constant)
    except (ValueError, RecursionError) as error:
        raise ExportError(f"Startup scene payload is not valid UTF-8 JSON: {relative}") from error
    if not isinstance(scene, dict) or not isinstance(scene.get("entities"), list):
        raise ExportError(f"Startup scene payload is missing its entities array: {relative}")


def load_template(template: Path, revision: str) -> tuple[PurePosixPath, str, set[str]]:
    metadata_path = template / TEMPLATE_METADATA
    if metadata_path.is_symlink() or not metadata_path.is_file():
        raise ExportError(f"No matching iOS runtime template: expected {metadata_path}.")
    metadata = json_object(metadata_path)
    if (type(metadata.get("schema")) is not int or metadata["schema"] != 1
            or metadata.get("platform") != "ios-device"
            or metadata.get("engineRevision") != revision):
        raise ExportError("The template is not an iOS device template for this engine revision.")
    project = local_path(metadata.get("project"))
    scheme = metadata.get("scheme")
    runtime_plugins = metadata.get("runtimePlugins")
    if project.suffix != ".xcodeproj" or not isinstance(scheme, str) or not SCHEME.fullmatch(scheme):
        raise ExportError("Template must name an Xcode project and a shared app scheme.")
    if (not isinstance(runtime_plugins, list) or
            not all(isinstance(value, str) and value for value in runtime_plugins)):
        raise ExportError("Template must declare its built-in runtime plugins.")
    plain_path(template, project / "project.pbxproj")
    plain_path(template, project / "xcshareddata" / "xcschemes" / f"{scheme}.xcscheme")
    if os.path.lexists(template / PAYLOAD_DIRECTORY):
        raise ExportError("The template must not contain a prior AfterlightGame payload.")
    for entry in template.rglob("*"):
        if entry.is_symlink() or not (entry.is_file() or entry.is_dir()):
            raise ExportError(f"Template entries must be regular files or directories: {entry}")
    return project, scheme, set(runtime_plugins)


def load_cook(root: Path, plugins: set[str]) -> tuple[dict[PurePosixPath, Path], str, str, str]:
    report = json_object(plain_path(root, PurePosixPath(COOK_REPORT)))
    if type(report.get("schema")) is not int or report["schema"] != 1 or report.get("target") != "ios":
        raise ExportError("Expected a cooked iOS project from ae_pack --cook-only --cook ios.")
    runtime_files = report.get("runtimeFiles")
    if not isinstance(runtime_files, list):
        raise ExportError("Cook report is missing its runtime file list.")
    files = {}
    folded = set()
    for value in runtime_files:
        relative = local_path(value)
        identity = str(relative).casefold()
        if identity == BOOT_FILE or identity in folded:
            raise ExportError(f"Conflicting runtime path: {relative}")
        folded.add(identity)
        files[relative] = plain_path(root, relative)
    if PurePosixPath(COOK_REPORT) not in files:
        raise ExportError("Cook report is not listed in its own runtime file list.")
    manifests = [path for path in files if len(path.parts) == 1 and path.suffix == ".aeproject"]
    if len(manifests) != 1:
        raise ExportError("Cook must contain exactly one root .aeproject manifest.")
    manifest = json_object(files[manifests[0]])
    if manifest.get("format") != "aeproject":
        raise ExportError("Invalid cooked project manifest.")
    startup = local_path(manifest.get("contentRoot")) / local_path(manifest.get("startupScenePath"))
    catalog = local_path(manifest.get("assetDatabasePath"))
    if startup not in files or catalog not in files:
        raise ExportError("The cooked project is missing its startup scene or asset catalog.")
    validate_startup_scene(files[startup], startup)
    selection = files.get(PurePosixPath("Plugins/plugins.json"))
    if selection is not None:
        enabled = json_object(selection).get("enabled", [])
        if not isinstance(enabled, list) or not all(isinstance(value, str) for value in enabled):
            raise ExportError("Cooked project plugin selection is invalid.")
        missing = set(enabled) - plugins
        if missing:
            raise ExportError("Runtime plugins not included in the iOS template: " + ", ".join(sorted(missing)))
    product = manifest.get("productMetadata", {})
    if not isinstance(product, dict):
        raise ExportError("Cooked project product metadata is invalid.")
    version, build = product.get("version", "1.0.0"), product.get("buildNumber", 0)
    if not isinstance(version, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ExportError("Set a numeric Major.Minor.Patch version in Project Settings for iOS.")
    if type(build) is not int or not 0 <= build <= 4294967295:
        raise ExportError("Project build number must be a non-negative integer.")
    # 0 is the editor's "not set" default; an iOS version needs a positive build number.
    return files, manifests[0].name, version, str(max(1, build))


def build_command(*args: str, cwd: Path, capture: bool = False) -> str:
    result = subprocess.run(args, cwd=cwd, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE if capture else sys.stderr,
                            stderr=subprocess.STDOUT, text=True, check=False)
    if result.returncode != 0:
        if capture and result.stdout:
            print(result.stdout.strip(), file=sys.stderr)
        raise ExportError(f"{Path(args[0]).name} {args[1]} failed (exit {result.returncode}).")
    return result.stdout or ""


def digest(path: Path) -> str:
    sha = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def verify_ipa(ipa: Path, output: Path, bundle_id: str, team_id: str, version: str, build: str,
               expected_resources: dict[PurePosixPath, str]) -> None:
    payload = output / "Payload"
    with ZipFile(ipa) as archive:
        seen = set()
        for info in archive.infolist():
            path = local_path(info.filename[:-1] if info.is_dir() else info.filename)
            if path.parts[0] != "Payload":
                continue  # SwiftSupport, Symbols, etc. are not executed or unpacked here.
            identity = str(path).casefold()
            mode = (info.external_attr >> 16) & 0xFFFF
            if identity in seen or stat.S_IFMT(mode) not in (0, stat.S_IFDIR, stat.S_IFREG):
                raise ExportError(f"Unexpected IPA payload entry: {path}")
            seen.add(identity)
            destination = output.joinpath(*path.parts)
            if info.is_dir():
                destination.mkdir(parents=True, exist_ok=True)
                continue
            destination.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(info) as source, destination.open("xb") as target:
                shutil.copyfileobj(source, target)
            if mode:
                destination.chmod(mode & 0o777)
    if not payload.is_dir():
        raise ExportError("Xcode export does not contain an iOS app payload.")
    apps = list(payload.iterdir())
    if len(apps) != 1 or not apps[0].is_dir() or apps[0].suffix != ".app":
        raise ExportError("Xcode export must contain one iOS app.")
    app = apps[0]
    with (app / "Info.plist").open("rb") as file:
        info = plistlib.load(file)
    if (not isinstance(info, dict) or info.get("CFBundleIdentifier") != bundle_id
            or info.get("CFBundleSupportedPlatforms") != ["iPhoneOS"]
            or info.get("CFBundlePackageType") != "APPL"
            or info.get("CFBundleShortVersionString") != version or info.get("CFBundleVersion") != build):
        raise ExportError("Exported bundle identity, version, or device platform is incorrect.")
    executable = local_path(info.get("CFBundleExecutable"))
    if len(executable.parts) != 1:
        raise ExportError("iOS app executable name must be a basename.")
    binary = plain_path(app, executable)
    archs = build_command("/usr/bin/xcrun", "lipo", "-archs", str(binary), cwd=output, capture=True)
    platforms = build_command("/usr/bin/xcrun", "vtool", "-show-build", str(binary), cwd=output, capture=True)
    platform_names = re.findall(r"^\s*platform\s+(\S+)\s*$", platforms, re.MULTILINE)
    if archs.strip() != "arm64" or not platform_names or set(platform_names) != {"IOS"}:
        raise ExportError("Exported binary is not an arm64 iOS device executable.")
    for relative, expected in expected_resources.items():
        packaged = plain_path(app, PurePosixPath(PAYLOAD_DIRECTORY) / relative)
        if digest(packaged) != expected:
            raise ExportError(f"Xcode export changed cooked resource: {relative}")
    actual_resources = {PurePosixPath(path.relative_to(app / PAYLOAD_DIRECTORY).as_posix())
                        for path in (app / PAYLOAD_DIRECTORY).rglob("*") if path.is_file()}
    if actual_resources != set(expected_resources):
        raise ExportError("Xcode exported unexpected files inside the game payload.")
    build_command("/usr/bin/codesign", "--verify", "--deep", "--strict", str(app), cwd=output)
    signing = build_command("/usr/bin/codesign", "-d", "--verbose=4", str(app), cwd=output, capture=True)
    if f"TeamIdentifier={team_id}" not in signing.splitlines():
        raise ExportError("Exported signature does not use the requested development team.")


def export(template: Path, revision: str, cooked: Path, output: Path, bundle_id: str,
           team_id: str, export_options: Path) -> Path:
    if not REVISION.fullmatch(revision):
        raise ExportError("Engine revision must be a full lowercase Git commit SHA.")
    if len(bundle_id) > 255 or not BUNDLE_ID.fullmatch(bundle_id):
        raise ExportError("Use a reverse-DNS iOS bundle identifier such as com.example.mygame.")
    if not TEAM_ID.fullmatch(team_id):
        raise ExportError("Use your 10-character Apple Developer Team ID.")
    template, cooked = template.resolve(), cooked.resolve()
    if template == cooked or template in cooked.parents or cooked in template.parents:
        raise ExportError("Keep the native template and cooked project in separate folders.")
    project, scheme, plugins = load_template(template, revision)
    files, manifest, version, build = load_cook(cooked, plugins)
    if output.suffix.lower() != ".ipa" or not output.parent.is_dir():
        raise ExportError("Choose a new .ipa filename in an existing directory.")
    output = output.parent.resolve(strict=True) / output.name
    if os.path.lexists(output) or template in output.parents or cooked in output.parents:
        raise ExportError("IPA must be a new file outside the source template and cooked project.")
    with export_options.open("rb") as file:
        options = plistlib.load(file)
    if (not isinstance(options, dict) or options.get("destination") != "export"
            or not isinstance(options.get("method"), str) or options["method"] not in LOCAL_METHODS
            or options.get("teamID") != team_id):
        raise ExportError("Export options must specify a local export method, destination=export, and the same teamID.")
    if sys.platform != "darwin":
        raise ExportError("iOS device export requires macOS with Xcode and a configured Apple signing team.")
    build_command("/usr/bin/xcodebuild", "-version", cwd=output.parent)
    build_command("/usr/bin/xcrun", "--sdk", "iphoneos", "--show-sdk-path", cwd=output.parent)
    with TemporaryDirectory(prefix=".afterlight-ios-", dir=output.parent) as transaction:
        stage = Path(transaction)
        work = stage / "template"
        shutil.copytree(template, work)
        resources = work / PAYLOAD_DIRECTORY
        resources.mkdir()
        expected = {}
        for relative, source in files.items():
            staged = resources.joinpath(*relative.parts)
            staged.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, staged)
            expected[relative] = digest(staged)
        boot = resources / BOOT_FILE
        boot.write_text(manifest, encoding="utf-8")
        expected[PurePosixPath(BOOT_FILE)] = digest(boot)
        options_file = stage / "ExportOptions.plist"
        options["manageAppVersionAndBuildNumber"] = False
        with options_file.open("wb") as file:
            plistlib.dump(options, file)
        archive, exported = stage / "Game.xcarchive", stage / "export"
        build_command("/usr/bin/xcodebuild", "-project", str(work / project), "-scheme", scheme,
                      "-configuration", "Release", "-sdk", "iphoneos", "-destination", "generic/platform=iOS",
                      "-archivePath", str(archive), "-derivedDataPath", str(stage / "DerivedData"),
                      "-disableAutomaticPackageResolution", "PRODUCT_BUNDLE_IDENTIFIER=" + bundle_id,
                      "DEVELOPMENT_TEAM=" + team_id, "MARKETING_VERSION=" + version,
                      "CURRENT_PROJECT_VERSION=" + build, "ARCHS=arm64", "archive", cwd=work)
        build_command("/usr/bin/xcodebuild", "-exportArchive", "-archivePath", str(archive),
                      "-exportPath", str(exported), "-exportOptionsPlist", str(options_file), cwd=work)
        ipas = list(exported.glob("*.ipa"))
        if len(ipas) != 1 or ipas[0].is_symlink() or not ipas[0].is_file():
            raise ExportError("Xcode did not export exactly one local IPA file.")
        verify_ipa(ipas[0], stage / "verify", bundle_id, team_id, version, build, expected)
        # Unlike rename/replace, the atomic hard link cannot overwrite a concurrently-created file.
        os.link(ipas[0], output)
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--template", required=True, type=Path)
    parser.add_argument("--engine-revision", required=True)
    parser.add_argument("--cooked-project", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--bundle-id", required=True)
    parser.add_argument("--team-id", required=True)
    parser.add_argument("--export-options", required=True, type=Path)
    args = parser.parse_args()
    try:
        path = export(args.template, args.engine_revision, args.cooked_project, args.output,
                      args.bundle_id, args.team_id, args.export_options)
    except (ExportError, BadZipFile, OSError, ValueError, OverflowError, ExpatError,
            plistlib.InvalidFileException) as error:
        print(f"iOS export failed: {error}", file=sys.stderr)
        return 1
    print(path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
