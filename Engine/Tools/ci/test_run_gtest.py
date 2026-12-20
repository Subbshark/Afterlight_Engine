# Copyright (c) 2026 Westward Studio. All Rights Reserved.
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import run_gtest


class RunGoogleTestTest(unittest.TestCase):
    def validate(self, body, *required):
        with tempfile.TemporaryDirectory() as directory:
            report = Path(directory) / "test.xml"
            report.write_text(
                f'<testsuites><testsuite name="Package">{body}</testsuite></testsuites>',
                encoding="utf-8",
            )
            return run_gtest.verify_report(report, required)

    def test_empty_skipped_and_failed_reports_rejected(self):
        for body, message in [
            ("", "did not execute"),
            ('<testcase status="notrun" result="suppressed" />', "did not execute"),
            ('<testcase status="run" result="skipped"><skipped /></testcase>', "did not execute"),
            ('<testcase status="run" result="completed"><failure /></testcase>', "contains a failure"),
        ]:
            with self.subTest(body=body), self.assertRaisesRegex(ValueError, message):
                self.validate(body)

    def test_full_run_requires_named_suites(self):
        complete = '<testcase status="run" result="completed" />'
        self.assertEqual(self.validate(complete, "Package"), (1, 0))
        with self.assertRaisesRegex(ValueError, "Other"):
            self.validate(complete, "Other")

    def test_empty_environment_falls_back_to_all(self):
        def invoke(command, env, check):
            self.assertNotIn("GTEST_FILTER", env)
            self.assertIn("--gtest_filter=*", command)
            self.assertFalse(check)
            report = next(arg.removeprefix("--gtest_output=xml:") for arg in command
                          if arg.startswith("--gtest_output=xml:"))
            Path(report).write_text(
                '<testsuites><testsuite name="Package"><testcase status="run" result="completed" />'
                "</testsuite></testsuites>", encoding="utf-8",
            )
            return subprocess.CompletedProcess(command, 0)

        with mock.patch.dict(os.environ, {"GTEST_FILTER": ""}), mock.patch.object(
            run_gtest.subprocess, "run", side_effect=invoke
        ):
            self.assertEqual(run_gtest.run(["aetests"], "", ("Package",)), 0)

    def test_nonzero_exit_is_not_hidden(self):
        with mock.patch.object(run_gtest.subprocess, "run", return_value=subprocess.CompletedProcess([], 7)):
            self.assertEqual(run_gtest.run(["aetests"], "*", ()), 7)


if __name__ == "__main__":
    unittest.main()
