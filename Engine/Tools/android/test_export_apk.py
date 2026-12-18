#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.

import argparse
import json
import pathlib
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from unittest.mock import patch

import android_apk_payload as payload
import export_apk
import stage_export_template as stage


class ExportApkTests(unittest.TestCase):
    def test_package_identity_and_private_storage(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "AndroidManifest.xml"
            source = stage.build.REPO_ROOT.joinpath(*stage.build.APPS["runtime"].manifest)
            export_apk.write_manifest(source, path, "dev.afterlight.echo_round", "Echo's Relay & Co.", "1.2.3", "102030000", ["portrait"])
            root = ET.parse(path).getroot()
            self.assertEqual(root.get("package"), "dev.afterlight.echo_round")
            app = root.find("application")
            ns = export_apk.ANDROID
            self.assertEqual(app.attrib[ns + "label"], "Echo\\'s Relay & Co.")
            self.assertEqual(app.find("activity").attrib[ns + "name"], "com.afterlight.app.AEActivity")
            self.assertEqual(app.attrib[ns + "debuggable"], "false")
            self.assertEqual(root.attrib[ns + "versionName"], "1.2.3")
            self.assertEqual(root.attrib[ns + "versionCode"], "102030000")
            self.assertEqual(app.find("activity").attrib[ns + "screenOrientation"], "sensorPortrait")
            permissions = [node.attrib[ns + "name"] for node in root.findall("uses-permission")]
            self.assertEqual(permissions, ["android.permission.INTERNET"])
            for bad in ("com.afterlight.runtime", "com.afterlight.hub", "notdotted", "net.1bad", "net..typo", "net.bad-name"):
                with self.subTest(bad=bad), self.assertRaises(ValueError):
                    export_apk.write_manifest(source, path, bad, "Bad", "1.0.0", "100000000", [])

    def test_project_version_not_engine_version(self):
        self.assertEqual(export_apk.android_metadata({"displayName": "Old", "productMetadata": {
            "name": "Echo Relay", "version": "1.2.3-beta", "buildNumber": 4}}),
            ("Echo Relay", "1.2.3-beta", "102030004"))
        for invalid in ("hello", "21.1.2", "3.2"):
            with self.assertRaises(ValueError):
                export_apk.android_metadata({"displayName": "Game", "productMetadata": {"version": invalid}})

    def test_cooked_index_keeps_dotfiles_and_rejects_traversal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            cook = root / "cooked"
            cook.mkdir()
            manifest = cook / "Test Game.aeproject"
            manifest.write_text("{}", encoding="utf-8")
            (cook / ".aeassetdb").write_text("{}", encoding="utf-8")
            index = cook / "cooked.json"
            index.write_text(json.dumps({"schema": 1, "target": "android", "runtimeFiles": [manifest.name, ".aeassetdb"]}), encoding="utf-8")
            result = payload.stage_cooked_project(manifest, root / "assets")
            self.assertIn(".aeassetdb", result)
            self.assertTrue((root / "assets/project/.aeassetdb").is_file())
            self.assertTrue((root / "assets/project-content.sha256").is_file())
            self.assertEqual((root / "assets" / payload.COOKED_REQUIRED).read_text(encoding="ascii"), "1\n")
            for bad in ("../bad", ".\\bad", "C:/bad", "nested//bad", "new\nline"):
                index.write_text(json.dumps({"schema": 1, "target": "android", "runtimeFiles": [manifest.name, bad]}), encoding="utf-8")
                with self.assertRaises(ValueError):
                    payload.stage_cooked_project(manifest, root / "test")

    def test_share_a_stable_signing_key_without_replacing_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = pathlib.Path(tmp) / "local/afterlight-test.keystore"

            def create_key(*args):
                pathlib.Path(args[args.index("-keystore") + 1]).write_text("fixed", encoding="utf-8")

            with patch.object(export_apk, "run", side_effect=create_key) as keytool:
                self.assertEqual(export_apk.test_key(dest, pathlib.Path("/unused")), dest)
                self.assertEqual(export_apk.test_key(dest, pathlib.Path("/unused")), dest)
                keytool.assert_called_once()
                self.assertEqual(dest.read_text(encoding="utf-8"), "fixed")

    def test_never_accepts_a_desktop_library_as_android_template(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "libae_android.so"
            path.write_bytes(b"MZ" + bytes(62))
            with self.assertRaises(ValueError):
                stage.require_arm64_library(path)


class ExportBundleTests(unittest.TestCase):
    def test_target_sdk_and_alignment_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "AndroidManifest.xml"
            source = stage.build.REPO_ROOT.joinpath(*stage.build.APPS["runtime"].manifest)
            export_apk.write_manifest(source, path, "dev.afterlight.test", "Test", "1.2.0", "102000000", [],
                                      export_apk.BUNDLE_TARGET_SDK)
            xml = path.read_text(encoding="utf-8")
            sdk = ET.fromstring(xml).find("uses-sdk")
            self.assertEqual(sdk.get(export_apk.ANDROID + "minSdkVersion"), "28")
            self.assertEqual(sdk.get(export_apk.ANDROID + "targetSdkVersion"), "36")
            config = {"optimizations": {"uncompressNativeLibraries":
                      {"enabled": True, "alignment": "PAGE_ALIGNMENT_16K"}}}
            export_apk.validate_bundle_metadata(json.dumps(config), xml, "dev.afterlight.test", "1.2.0", "102000000")
            with self.assertRaisesRegex(ValueError, "target SDK"):
                export_apk.validate_bundle_metadata(json.dumps(config), xml.replace('targetSdkVersion="36"',
                                                                                      'targetSdkVersion="35"'),
                                                    "dev.afterlight.test", "1.2.0", "102000000")
            config["optimizations"]["uncompressNativeLibraries"]["alignment"] = "PAGE_ALIGNMENT_4K"
            with self.assertRaisesRegex(ValueError, "16 KiB"):
                export_apk.validate_bundle_metadata(json.dumps(config), xml, "dev.afterlight.test", "1.2.0", "102000000")

    def test_module_preserves_cooked_bytes_and_reserved_lib_and_dex_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            proto, base = root / "proto.apk", root / "base.zip"
            assets = root / "assets"
            (assets / "project").mkdir(parents=True)
            (assets / "project/.aeassetdb").write_bytes(b"db")
            (root / "classes.dex").write_bytes(b"dex")
            (root / "libae_android.so").write_bytes(b"native")
            with zipfile.ZipFile(proto, "w") as res:
                res.writestr("AndroidManifest.xml", b"manifest")
                res.writestr("resources.pb", b"resources")
                res.writestr("res/drawable/icon.png", b"icon")
            export_apk.write_base_module(proto, base, root, assets, [".aeassetdb"])
            with zipfile.ZipFile(base) as module:
                self.assertEqual(module.read("assets/project/.aeassetdb"), b"db")
                self.assertEqual(module.read("manifest/AndroidManifest.xml"), b"manifest")
                self.assertEqual(module.read("lib/arm64-v8a/libae_android.so"), b"native")
                self.assertEqual(module.read("dex/classes.dex"), b"dex")
                self.assertEqual(module.read("resources.pb"), b"resources")
                self.assertEqual(module.read("res/drawable/icon.png"), b"icon")
            with zipfile.ZipFile(proto, "a") as res:
                res.writestr("res/../dex/classes.dex", b"replacement")
            with self.assertRaisesRegex(ValueError, "Unexpected file"):
                export_apk.write_base_module(proto, base, root, assets, [".aeassetdb"])

    def test_unsigned_export_requires_explicit_tool_and_capability(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            args = argparse.Namespace(format="aab", java=root / "java", sdk=root / "sdk", output=root / "game.aab",
                                      key=None, keytool=None, bundletool=None)
            with self.assertRaisesRegex(ValueError, "updated template"):
                export_apk.check_export_arguments(args, root)
            (root / export_apk.BUNDLE_CAPABILITY_NAME).write_text(export_apk.BUNDLE_CAPABILITY, encoding="ascii")
            with self.assertRaisesRegex(ValueError, "bundletool"):
                export_apk.check_export_arguments(args, root)
            args.bundletool = root / "bundletool.jar"
            args.bundletool.touch()
            export_apk.check_export_arguments(args, root)
            args.key = root / "test-keystore.p12"
            with self.assertRaisesRegex(ValueError, "unsigned"):
                export_apk.check_export_arguments(args, root)
            self.assertFalse(args.key.exists())
            args.key = None
            args.output.write_bytes(b"existing package")
            with self.assertRaisesRegex(ValueError, "does not replace"):
                export_apk.check_export_arguments(args, root)
            self.assertEqual(args.output.read_bytes(), b"existing package")

    def test_rejects_linked_template_assets_before_cooking(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "assets").mkdir()
            (root / "unrelated").mkdir()
            try:
                (root / "assets/project").symlink_to(root / "unrelated", target_is_directory=True)
            except (NotImplementedError, OSError):
                self.skipTest("symlink creation unavailable")
            with self.assertRaisesRegex(ValueError, "Linked Android template assets"):
                export_apk.stage_assets(root / "assets", root / "stage", root / "game.aeproject")
            self.assertEqual(list((root / "unrelated").iterdir()), [])


if __name__ == "__main__":
    unittest.main()
