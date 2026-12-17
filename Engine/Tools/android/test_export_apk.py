#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.

import json
import pathlib
import tempfile
import unittest
import xml.etree.ElementTree as ET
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


if __name__ == "__main__":
    unittest.main()
