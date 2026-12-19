#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Host tests for the exported-game smoke harness (no connected device required)."""

import contextlib
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import smoke_runtime

GAME = 'dev.example.echo.qa'
BADGING = (f"package: name='{GAME}' versionCode='100000004' versionName='1.0.0'\n"
           "launchable-activity: name='com.afterlight.app.AEActivity' label='Echo' icon=''\n"
           "native-code: 'arm64-v8a'\n")


class ExportedGameSmokeTest(unittest.TestCase):
    def test_guard_checks_exact_id_activity_and_abi(self):
        self.assertEqual(smoke_runtime.validate_exported_game_badging(BADGING, GAME), 100000004)
        for badging, expected in ((BADGING, 'dev.example.other'),
                                  (BADGING, 'com.afterlight.runtime'),
                                  (BADGING.replace('AEActivity', 'Other'), GAME),
                                  (BADGING.replace('arm64-v8a', 'x86_64'), GAME),
                                  (BADGING.replace("'arm64-v8a'", "'arm64-v8a' 'x86_64'"), GAME)):
            with self.subTest(badging=badging, expected=expected), self.assertRaises(ValueError):
                smoke_runtime.validate_exported_game_badging(badging, expected)

    def run_smoke(self, badging=BADGING, reject=False):
        with tempfile.TemporaryDirectory() as temp:
            apk = Path(temp) / 'game.apk'
            apk.write_bytes(b'smoke test artifact')
            output = Path(temp) / 'smoke.json'
            argv = ['smoke_runtime.py', '--adb', 'adb', '--aapt2', 'aapt2',
                    '--serial', 'fake-device', '--apk', str(apk),
                    '--exported-game-id', GAME, '--report', str(output)]
            events, commands = [], []
            # Non-blue high-contrast framebuffer, unlike the sample fixture.
            pixels = (b'\xf0\x10\x10\xff' * 11 + b'\x10\x10\x10\xff' * 11) * 6
            raw = struct.pack('<III', 11, 12, 1) + pixels

            def run(cmd, **options):
                commands.append(cmd)
                if cmd[0] == 'aapt2':
                    return subprocess.CompletedProcess(cmd, 0, stdout=badging)
                tail = cmd[3:]
                if tail[:2] == ['shell', 'getprop']:
                    result = {'sys.boot_completed': '1', 'ro.product.model': 'fake',
                              'ro.build.version.sdk': '36'}[tail[2]]
                elif tail[:3] == ['shell', 'am', 'start']:
                    if not events:
                        events.extend(['AE_ANDROID_RESUMED', 'AE_ANDROID_INITIALIZED',
                                       'AE_ANDROID_COOKED_PROJECT_REJECTED' if reject else
                                       'AE_ANDROID_COOKED_PROJECT_LOADED', 'AE_ANDROID_RENDERED'])
                    else:
                        events.extend(['AE_ANDROID_RESUMED', 'AE_ANDROID_RENDERED'])
                    result = ''
                elif tail[:3] == ['shell', 'input', 'keyevent']:
                    events.append('AE_ANDROID_PAUSED')
                    result = ''
                elif tail[:2] == ['shell', 'pidof']:
                    result = '321'
                elif tail[:2] == ['shell', 'getconf']:
                    result = '16384'
                elif tail[:2] == ['logcat', '-d']:
                    result = '\n'.join(events)
                elif tail[:2] == ['exec-out', 'screencap']:
                    return subprocess.CompletedProcess(cmd, 0, stdout=raw)
                else:
                    result = ''
                return subprocess.CompletedProcess(cmd, 0, stdout=result.encode())

            with patch.object(smoke_runtime.subprocess, 'run', side_effect=run), \
                    patch('sys.argv', argv), contextlib.redirect_stdout(io.StringIO()):
                exit_code = smoke_runtime.main()
            return exit_code, json.loads(output.read_text()), commands

    def test_game_uses_export_identity_and_not_blue_cube_contract(self):
        code, report, commands = self.run_smoke()
        self.assertEqual(code, 0)
        self.assertTrue(report['passed'])
        self.assertFalse(report['gameplay_verified'])
        self.assertFalse(report['performance_verified'])
        self.assertEqual(report['apk_sha256'], hashlib.sha256(b'smoke test artifact').hexdigest())
        self.assertEqual(report['page_size_bytes'], '16384')
        self.assertIn('AE_ANDROID_SCREEN_WITH_CONTENT', report['checks'])
        self.assertNotIn('AE_ANDROID_PERSISTENT_DATA_PRESERVED', report['checks'])
        self.assertTrue(any(c[-1] == f'{GAME}/com.afterlight.app.AEActivity' for c in commands))
        self.assertTrue(any('--pid=321' in c for c in commands))
        self.assertFalse(any('run-as' in c or c[-2:] == ['logcat', '-c'] for c in commands))

    def test_wrong_apk_stops_before_adb(self):
        code, report, commands = self.run_smoke(BADGING.replace(GAME, 'dev.example.wrong'))
        self.assertEqual(code, 1)
        self.assertFalse(report['passed'])
        self.assertEqual(len(commands), 1)

    def test_native_rejection_cannot_pass_smoke(self):
        code, report, _ = self.run_smoke(reject=True)
        self.assertEqual(code, 1)
        self.assertIn('rejected the cooked project', report['error'])


if __name__ == '__main__':
    unittest.main()
