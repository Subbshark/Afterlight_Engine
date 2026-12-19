#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Regression tests for the source-tree export template layout."""

import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import stage_export_template as staging


class StageExportTemplateTest(unittest.TestCase):
    def test_linux_template_is_runtime_only_and_refreshes(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            runtime = bin_dir / "ae_runtime"
            runtime.write_text("first")
            (bin_dir / "ae_editor").write_text("not an export file")
            for editor_only in (False, True):
                plugin = bin_dir / "Plugins" / str(editor_only)
                plugin.mkdir(parents=True)
                (plugin / "plugin.plugin").write_text(json.dumps({
                    "editorOnly": editor_only, "libraries": {"linux": "libExample.so"},
                }))
                (plugin / "libExample.so").write_text("fixture")
            dest = root / "ExportTemplates"
            staged = staging.stage_template(runtime, dest, "Linux", "Release")
            self.assertEqual(staged, dest / "Linux" / "Release")
            self.assertEqual((staged / runtime.name).read_text(), "first")
            self.assertTrue((staged / "shaders" / "basic_3d.glsl").is_file())
            self.assertTrue((staged / "Plugins" / "False" / "libExample.so").is_file())
            self.assertFalse((staged / "Plugins" / "True").exists())
            self.assertFalse((staged / "ae_editor").exists())
            (staged / "stale").touch()
            runtime.write_text("second")
            (bin_dir / "Plugins" / "False" / "libExample.so").unlink()
            with self.assertRaises(staging.PackagingError):
                staging.stage_template(runtime, dest, "Linux", "Release")
            self.assertEqual((staged / runtime.name).read_text(), "first")
            (bin_dir / "Plugins" / "False" / "libExample.so").touch()
            staging.stage_template(runtime, dest, "Linux", "Release")
            self.assertEqual((staged / runtime.name).read_text(), "second")
            self.assertFalse((staged / "stale").exists())

    def test_windows_stages_only_windows_runtime(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            runtime = root / "ae_runtime.exe"
            runtime.touch()
            with mock.patch.object(staging, "copy_windows_dlls") as copy:
                staged = staging.stage_template(runtime, root / "ExportTemplates", "Windows", "Debug")
            copy.assert_called_once()
            self.assertTrue((staged / "ae_runtime.exe").is_file())
            self.assertFalse((staged / "ae_runtime").exists())
            with self.assertRaises(staging.PackagingError):
                staging.stage_template(runtime, root / "ExportTemplates", "Windows", "../other")
            with self.assertRaises(staging.PackagingError):
                staging.stage_template(runtime, root / "ExportTemplates", "Android", "Debug")


if __name__ == "__main__":
    unittest.main()
