#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Host-neutral tests of the iOS exporter; Apple tools are mocked, never a device proof."""

import json
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest import mock
from zipfile import ZipFile

import export_ipa as ios

REVISION = "a" * 40
TEAM = "TESTTEAM12"
BUNDLE = "com.example.sample"
STARTUP = "Content/Startup.asset"
SCENE_PAYLOAD = b'{"entities":[{"localId":0,"components":{}}]}'


def native_asset(payload=SCENE_PAYLOAD, *, magic=b"AE\0\0", version=1, kind=1, compression=0, length=None):
    # Match the engine writer independently of the exporter under test.
    return struct.pack("<4sIIIQ", magic, version, kind, compression,
                       len(payload) if length is None else length) + payload


class ExportTest(unittest.TestCase):
    def setUp(self):
        scratch = TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.template = self.root / "template"
        self.cooked = self.root / "cook"
        self.template.mkdir()
        self.cooked.mkdir()
        project = self.template / "Game.xcodeproj"
        (project / "xcshareddata/xcschemes").mkdir(parents=True)
        (project / "xcshareddata/xcschemes/Game.xcscheme").touch()
        (project / "project.pbxproj").touch()
        self.metadata = self.template / ios.TEMPLATE_METADATA
        self.metadata.write_text(json.dumps({
            "schema": 1, "platform": "ios-device", "engineRevision": REVISION,
            "project": project.name, "scheme": "Game", "runtimePlugins": [],
        }))
        (self.cooked / "Content").mkdir()
        (self.cooked / STARTUP).write_bytes(native_asset())
        (self.cooked / "project.assets.json").write_text("{}")
        (self.cooked / "Sample.aeproject").write_text(json.dumps({
            "format": "aeproject", "contentRoot": "Content", "startupScenePath": Path(STARTUP).name,
            "assetDatabasePath": "project.assets.json", "productMetadata": {"version": "1.2.3", "buildNumber": 8},
        }))
        self.runtime_files = [STARTUP, "project.assets.json", "Sample.aeproject", ios.COOK_REPORT]
        self.write_report()
        self.options = self.root / "options.plist"
        self.options.write_bytes(plistlib.dumps({"destination": "export", "teamID": TEAM, "method": "debugging"}))
        self.output = self.root / "Sample.ipa"
        self.archive_commands = []
        self.platform = "IOS"
        self.archive_failure = False
        self.tamper_output = False

    def write_report(self, target="ios"):
        (self.cooked / ios.COOK_REPORT).write_text(json.dumps({
            "schema": 1, "target": target, "runtimeFiles": self.runtime_files,
        }))

    def export(self):
        return ios.export(self.template, REVISION, self.cooked, self.output, BUNDLE, TEAM, self.options)

    def fake_apple(self, *args, cwd, capture=False):
        self.archive_commands.append(args)
        command = args[1]
        if args[-1] == "archive":
            if self.archive_failure:
                raise ios.ExportError("archive failed in fixture")
            self.assertIn("generic/platform=iOS", args)
            self.assertIn("PRODUCT_BUNDLE_IDENTIFIER=" + BUNDLE, args)
            self.assertIn("MARKETING_VERSION=1.2.3", args)
            self.assertIn("CURRENT_PROJECT_VERSION=8", args)
            self.assertNotIn("-allowProvisioningUpdates", args)
        elif command == "-exportArchive":
            exported = Path(args[args.index("-exportPath") + 1])
            exported.mkdir()
            resources = cwd / ios.PAYLOAD_DIRECTORY
            app = "Payload/Game.app/"
            with ZipFile(exported / "Game.ipa", "w") as package:
                package.writestr(app + "Info.plist", plistlib.dumps({
                    "CFBundleIdentifier": BUNDLE, "CFBundlePackageType": "APPL", "CFBundleExecutable": "Game",
                    "CFBundleSupportedPlatforms": ["iPhoneOS"],
                    "CFBundleShortVersionString": "1.2.3", "CFBundleVersion": "8",
                }))
                package.writestr(app + "Game", b"fixture; not a native program")
                for path in resources.rglob("*"):
                    if not path.is_file():
                        continue
                    data = path.read_bytes()
                    if self.tamper_output and path.relative_to(resources).as_posix() == STARTUP:
                        data = b"wrong cooked scene"
                    package.writestr(app + ios.PAYLOAD_DIRECTORY + "/" + path.relative_to(resources).as_posix(), data)
        elif command == "lipo":
            return "arm64\n"
        elif command == "vtool":
            return f"      platform {self.platform}\n"
        elif command == "-d":
            return f"TeamIdentifier={TEAM}\n"
        return ""

    def assert_nothing_published(self):
        self.assertFalse(ios.os.path.lexists(self.output))
        self.assertEqual([], list(self.root.glob(".afterlight-ios-*")))
        self.assertFalse((self.template / ios.PAYLOAD_DIRECTORY).exists())

    def test_missing_template_via_cli(self):
        self.metadata.unlink()
        result = self.cli()
        self.assertEqual(1, result.returncode)
        self.assertIn("No matching iOS runtime template", result.stderr)
        self.assert_nothing_published()

    @unittest.skipIf(sys.platform == "darwin", "The non-native host check is Linux/Windows only")
    def test_non_apple_host_via_cli(self):
        result = self.cli()
        self.assertEqual(1, result.returncode)
        self.assertIn("requires macOS with Xcode", result.stderr)
        self.assert_nothing_published()

    def cli(self):
        return subprocess.run(
            [sys.executable, ios.__file__, "--template", str(self.template), "--engine-revision", REVISION,
             "--cooked-project", str(self.cooked), "--output", str(self.output), "--bundle-id", BUNDLE,
             "--team-id", TEAM, "--export-options", str(self.options)],
            capture_output=True, text=True, check=False,
        )

    def test_wrong_template_revision(self):
        self.metadata.write_text(self.metadata.read_text().replace(REVISION, "b" * 40))
        with self.assertRaisesRegex(ios.ExportError, "engine revision"):
            self.export()
        self.assert_nothing_published()

    def test_wrong_asset_cook_target(self):
        self.write_report("android")
        with self.assertRaisesRegex(ios.ExportError, "cooked iOS project"):
            self.export()
        self.assert_nothing_published()

    def test_traversal_and_duplicate_paths(self):
        for path, message in [("../foreign", "escaping path"), ("COOKED.JSON", "Conflicting runtime path")]:
            self.runtime_files.append(path)
            self.write_report()
            with self.assertRaisesRegex(ios.ExportError, message):
                self.export()
            self.runtime_files.pop()
        self.assert_nothing_published()

    def test_startup_must_be_listed(self):
        self.runtime_files.remove(STARTUP)
        self.write_report()
        with self.assertRaisesRegex(ios.ExportError, "missing its startup scene"):
            self.export()
        self.assert_nothing_published()

    def test_startup_reference_must_stay_under_content(self):
        manifest_path = self.cooked / "Sample.aeproject"
        manifest = json.loads(manifest_path.read_text())
        manifest["startupScenePath"] = "../Startup.asset"
        manifest_path.write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ios.ExportError, "escaping path"):
            self.export()
        self.assert_nothing_published()

    def test_rejects_wrong_kind_format_and_payload_size(self):
        for invalid in (native_asset(kind=2), native_asset(kind=6), native_asset(version=2),
                        native_asset(compression=1), native_asset(magic=b"ROG!"),
                        native_asset(length=len(SCENE_PAYLOAD) + 1),
                        native_asset(length=512 * 1024 * 1024 + 1)):
            with self.subTest(header=invalid[:24].hex()):
                (self.cooked / STARTUP).write_bytes(invalid)
                with self.assertRaisesRegex(ios.ExportError, "not a valid uncompressed Afterlight Scene envelope"):
                    self.export()
                self.assert_nothing_published()

    def test_truncated_startup_header(self):
        (self.cooked / STARTUP).write_bytes(native_asset()[:20])
        with self.assertRaisesRegex(ios.ExportError, "truncated Afterlight envelope"):
            self.export()
        self.assert_nothing_published()

    def test_rejects_malformed_scene_payload(self):
        for invalid in (b'{"entities":[NaN]}', b'{"entities":["\xff"]}', b'{'):
            with self.subTest(payload=invalid):
                (self.cooked / STARTUP).write_bytes(native_asset(invalid))
                with self.assertRaisesRegex(ios.ExportError, "not valid UTF-8 JSON"):
                    self.export()
                self.assert_nothing_published()
        for invalid in (b'{}', b'[]', b'{"entities":{}}'):
            with self.subTest(payload=invalid):
                (self.cooked / STARTUP).write_bytes(native_asset(invalid))
                with self.assertRaisesRegex(ios.ExportError, "missing its entities array"):
                    self.export()
                self.assert_nothing_published()

    def test_accepts_valid_legacy_scene_but_rejects_untyped_legacy_bytes(self):
        legacy = "Content/Startup.aescene"
        (self.cooked / STARTUP).rename(self.cooked / legacy)
        manifest_path = self.cooked / "Sample.aeproject"
        manifest = json.loads(manifest_path.read_text())
        manifest["startupScenePath"] = Path(legacy).name
        manifest_path.write_text(json.dumps(manifest))
        self.runtime_files[0] = legacy
        self.write_report()
        files, _, _, _ = ios.load_cook(self.cooked, set())
        self.assertIn(legacy, {path.as_posix() for path in files})
        (self.cooked / legacy).write_bytes(b"an untyped placeholder")
        with self.assertRaisesRegex(ios.ExportError, "Afterlight envelope"):
            self.export()
        self.assert_nothing_published()

    def test_accepts_typed_alevel_startup(self):
        level = "Content/Startup.alevel"
        (self.cooked / STARTUP).rename(self.cooked / level)
        manifest_path = self.cooked / "Sample.aeproject"
        manifest = json.loads(manifest_path.read_text())
        manifest["startupScenePath"] = Path(level).name
        manifest_path.write_text(json.dumps(manifest))
        self.runtime_files[0] = level
        self.write_report()
        files, _, _, _ = ios.load_cook(self.cooked, set())
        self.assertIn(level, {path.as_posix() for path in files})

    def test_canonical_extension_is_case_insensitive_and_matches_native_trailing_compatibility(self):
        uppercase = "Content/Startup.ASSET"
        (self.cooked / uppercase).write_bytes(native_asset() + b"ignored by the native reader")
        manifest_path = self.cooked / "Sample.aeproject"
        manifest = json.loads(manifest_path.read_text())
        manifest["startupScenePath"] = Path(uppercase).name
        manifest_path.write_text(json.dumps(manifest))
        self.runtime_files[0] = uppercase
        self.write_report()
        files, _, _, _ = ios.load_cook(self.cooked, set())
        self.assertIn(uppercase, {path.as_posix() for path in files})

    def test_symlink_in_runtime_files_is_not_followed(self):
        outside = self.root / "outside"
        outside.write_text("not part of this asset cook")
        asset = self.cooked / STARTUP
        asset.unlink()
        asset.symlink_to(outside)
        with self.assertRaisesRegex(ios.ExportError, "Symbolic link"):
            self.export()
        self.assert_nothing_published()

    def test_plugin_not_in_template(self):
        (self.cooked / "Plugins").mkdir()
        (self.cooked / "Plugins/plugins.json").write_text(json.dumps({"enabled": ["test.runtime"]}))
        self.runtime_files.append("Plugins/plugins.json")
        self.write_report()
        with self.assertRaisesRegex(ios.ExportError, "Runtime plugins not included"):
            self.export()
        self.assert_nothing_published()

    def test_upload_options_rejected(self):
        self.options.write_bytes(plistlib.dumps({"destination": "upload", "teamID": TEAM, "method": "app-store-connect"}))
        with self.assertRaisesRegex(ios.ExportError, "local export method"):
            self.export()
        self.assert_nothing_published()

    def test_existing_output_is_preserved(self):
        self.output.write_bytes(b"existing build")
        with self.assertRaisesRegex(ios.ExportError, "new file"):
            self.export()
        self.assertEqual(self.output.read_bytes(), b"existing build")

    def test_archive_and_export_are_checked_and_published(self):
        (self.cooked / "unlisted.txt").write_text("never staged")
        with mock.patch.object(ios.sys, "platform", "darwin"), mock.patch.object(ios, "build_command", self.fake_apple):
            self.assertEqual(self.export(), self.output)
        with ZipFile(self.output) as result:
            base = "Payload/Game.app/AfterlightGame/"
            self.assertEqual(b"Sample.aeproject", result.read(base + ios.BOOT_FILE))
            self.assertEqual(native_asset(), result.read(base + STARTUP))
            self.assertNotIn(base + "unlisted.txt", result.namelist())
        self.assertEqual([], list(self.root.glob(".afterlight-ios-*")))

    def test_archive_failure_does_not_publish(self):
        self.archive_failure = True
        with mock.patch.object(ios.sys, "platform", "darwin"), mock.patch.object(ios, "build_command", self.fake_apple):
            with self.assertRaisesRegex(ios.ExportError, "archive failed"):
                self.export()
        self.assert_nothing_published()

    def test_wrong_macho_platform_does_not_publish(self):
        self.platform = "IOSSIMULATOR"
        with mock.patch.object(ios.sys, "platform", "darwin"), mock.patch.object(ios, "build_command", self.fake_apple):
            with self.assertRaisesRegex(ios.ExportError, "not an arm64 iOS device executable"):
                self.export()
        self.assert_nothing_published()

    def test_wrong_resource_does_not_publish(self):
        self.tamper_output = True
        with mock.patch.object(ios.sys, "platform", "darwin"), mock.patch.object(ios, "build_command", self.fake_apple):
            with self.assertRaisesRegex(ios.ExportError, "changed cooked resource"):
                self.export()
        self.assert_nothing_published()


if __name__ == "__main__":
    unittest.main()
