# Copyright (c) 2026 Westward Studio. All Rights Reserved.
import io
import json
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

from export_templates import ANDROID, RUNTIMES, build

VER = "0.6.5+build.0"
SHA = "a" * 40


def fixture(path, platform, version=VER, runtime_digest="runtime", extra=None):
    entries = {
        "engine.json": json.dumps({"format": "aeengine", "schemaVersion": 1, "version": version, "target": platform.lower()}),
        RUNTIMES[platform]: "game runtime",
        "ae_editor.exe": "not a template",
        "ae_editor": "not a template",
        "ae_pack": "not a template",
        "lib/test.so": "dependency",
        "test.dll": "dependency",
        "shaders/basic_3d.glsl": "shader",
        "AfterlightNotices/notice.txt": "licenses",
        "Plugins/Editor/Editor.plugin": '{"editorOnly": true}',
        "Plugins/Editor/editor.dll": "editor",
        "Plugins/Runtime/Runtime.plugin": '{}',
        "Plugins/Runtime/runtime.dll": "runtime",
    }
    for name in ("libae_android.so", "classes.dex", "resources.zip", "AndroidManifest.xml", "export_apk.py",
                 "android_apk_payload.py", "assets/shaders/basic_3d.glsl"):
        entries[f"ExportTemplates/{ANDROID}/{name}"] = name
    entries[f"ExportTemplates/{ANDROID}/template.marker"] = "afterlight.android.arm64.v1 0.6.5.0\n"
    entries[f"ExportTemplates/{ANDROID}/runtime.sha256"] = runtime_digest
    entries[f"ExportTemplates/{ANDROID}/bundle-export.marker"] = "afterlight.android.aab.v1\n"
    entries.update(extra or {})
    with tarfile.open(path, "w:gz") as archive:
        for name, value in entries.items():
            data = value.encode()
            item = tarfile.TarInfo(name)
            item.size = len(data)
            item.mode = 0o755 if name == RUNTIMES[platform] else 0o644
            archive.addfile(item, io.BytesIO(data))


class ExportTemplatesTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.linux = self.root / "linux"
        self.windows = self.root / "windows"
        self.output = self.root / "dist"
        fixture(self.linux, "Linux")
        fixture(self.windows, "Windows")

    def test_one_zip_contains_runtime_only_and_one_android_kit(self):
        result = build(self.linux, self.windows, self.output, SHA)
        self.assertEqual(list(self.output.iterdir()), [result])
        self.assertEqual(result.suffix, ".atemp")
        with zipfile.ZipFile(result) as archive:
            self.assertEqual(archive.read("templates.marker").decode(),
                             f"afterlight.export-templates.v1 {VER}\n{SHA}\n")
            names = archive.namelist()
            self.assertEqual({name.split("/")[0] for name in names},
                             {"templates.marker", "Windows", "Linux", ANDROID})
            for name in ("Windows/ae_runtime.exe", "Linux/ae_runtime", "Windows/test.dll",
                         "Linux/lib/test.so", "Linux/AfterlightNotices/notice.txt",
                         f"{ANDROID}/libae_android.so", "Linux/Plugins/Runtime/Runtime.plugin"):
                self.assertIn(name, names)
            self.assertFalse(any("ae_editor" in name or "ae_pack" in name or "Plugins/Editor/" in name
                                 for name in names))
            self.assertTrue((archive.getinfo("Linux/ae_runtime").external_attr >> 16) & 0o111)
            self.assertIsNone(archive.testzip())

    def test_new_plugin_descriptor_is_used_for_runtime_filtering(self):
        fixture(self.linux, "Linux", extra={
            "Plugins/NewRuntime/NewRuntime.aplug": "{}",
            "Plugins/NewRuntime/libnew.so": "runtime",
            "Plugins/NewEditor/NewEditor.aplug": '{"editorOnly": true}',
            "Plugins/NewEditor/libnew_editor.so": "editor",
        })
        result = build(self.linux, self.windows, self.output, SHA)
        with zipfile.ZipFile(result) as archive:
            names = archive.namelist()
            self.assertIn("Linux/Plugins/NewRuntime/NewRuntime.aplug", names)
            self.assertNotIn("Linux/Plugins/NewEditor/NewEditor.aplug", names)
            self.assertNotIn("Linux/Plugins/NewEditor/libnew_editor.so", names)

    def test_mismatched_desktop_versions_do_not_publish(self):
        fixture(self.windows, "Windows", "0.6.6+build.0")
        with self.assertRaisesRegex(ValueError, "do not match"):
            build(self.linux, self.windows, self.output, SHA)
        self.assertFalse(self.output.exists())

    def test_android_runtimes_must_match(self):
        fixture(self.windows, "Windows", runtime_digest="different")
        with self.assertRaisesRegex(ValueError, "do not match"):
            build(self.linux, self.windows, self.output, SHA)

    def test_unsafe_archive_path_is_rejected(self):
        fixture(self.windows, "Windows", extra={"../escape": "invalid"})
        with self.assertRaisesRegex(ValueError, "Unsupported path"):
            build(self.linux, self.windows, self.output, SHA)

    def test_existing_bundle_survives_invalid_input(self):
        result = build(self.linux, self.windows, self.output, SHA)
        prior = result.read_bytes()
        fixture(self.windows, "Windows", version="0.6.6+build.0")
        with self.assertRaises(ValueError):
            build(self.linux, self.windows, self.output, "b" * 40)
        self.assertEqual(result.read_bytes(), prior)
