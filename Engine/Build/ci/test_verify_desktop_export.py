# Copyright (c) 2026 Westward Studio. All Rights Reserved.

import errno
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from verify_desktop_export import relocate_directory


def windows_error(code: int) -> OSError:
    error = PermissionError(errno.EACCES, "test Windows handle denial")
    error.winerror = code
    return error


class DirectoryRelocationTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.source = Path(directory.name) / "Source Directory"
        self.source.mkdir()
        self.destination = self.source.with_name("Relocated Directory")

    def test_rename_really_hides_the_original_path(self):
        relocate_directory(self.source, self.destination)
        self.assertFalse(self.source.exists())
        self.assertTrue(self.destination.is_dir())

    def test_transient_windows_errors_retry_then_relocate(self):
        original = type(self.source).rename
        attempts = []

        def temporarily_denied(path, destination):
            attempts.append(path)
            if len(attempts) <= 2:
                raise windows_error(5 if len(attempts) == 1 else 32)
            return original(path, destination)

        with patch.object(type(self.source), "rename", temporarily_denied), patch(
                "verify_desktop_export.time.sleep") as sleep:
            relocate_directory(self.source, self.destination)

        self.assertEqual(len(attempts), 3)
        self.assertEqual(sleep.call_count, 2)
        self.assertFalse(self.source.exists())
        self.assertTrue(self.destination.is_dir())

    def test_persistent_lock_fails_without_claiming_isolation(self):
        with patch.object(type(self.source), "rename", side_effect=windows_error(33)) as rename, patch(
                "verify_desktop_export.time.sleep") as sleep:
            with self.assertRaises(PermissionError):
                relocate_directory(self.source, self.destination)
        self.assertEqual(rename.call_count, sleep.call_count + 1)
        self.assertLessEqual(rename.call_count, 10)
        self.assertTrue(self.source.exists())
        self.assertFalse(self.destination.exists())

    def test_non_windows_error_fails_immediately(self):
        with patch.object(type(self.source), "rename", side_effect=OSError(errno.EIO, "test failure")) as rename, patch(
                "verify_desktop_export.time.sleep") as sleep:
            with self.assertRaises(OSError):
                relocate_directory(self.source, self.destination)
        rename.assert_called_once()
        sleep.assert_not_called()


if __name__ == "__main__":
    unittest.main()
