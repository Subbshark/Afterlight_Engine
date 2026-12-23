"""Offline checks for android_viewport_present.py using synthetic layer histories."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).parent))
import android_viewport_present as viewport  # noqa: E402


PERIOD = 11_111_111
LAYER = 'SurfaceView (test) #7'


class LayerTiming(unittest.TestCase):
    def test_only_completed_distinct_actual_present_times_count(self):
        history = f'{PERIOD}\n0 0 0\n3 -1 5\n8 9 10\n11 9 12\n13 16 17\n18 {2**63 - 1} 20\n'
        self.assertEqual(viewport.latency(history), (PERIOD, [9, 16]))

    def test_reject_unavailable_malformed_or_reversed_times(self):
        for history in ('', '0\n1 3 2', 'denied', '42\n0 0 0', '42\n1 2', '42\n1 3 2\n1 2 3'):
            with self.subTest(history=history), self.assertRaises(ValueError):
                viewport.latency(history)

    def test_overlapping_snapshots_ignore_history_but_preserve_dropped_frames(self):
        # 18 frames one period apart plus two stalls, covering 26 periods in 20 intervals.
        times = [PERIOD * n for n in [*range(1, 22), 24, 29]]
        windows = [(PERIOD, times[:2]), (PERIOD, times[1:16]), (PERIOD, times[12:])]
        result = viewport.summarize(windows, 26 * PERIOD / 1e9)
        self.assertEqual(result['actual_present_ns'], times[2:])
        self.assertAlmostEqual(result['displayed_fps'], 20e9 / (26 * PERIOD))
        self.assertAlmostEqual(result['median_ms'], PERIOD / 1e6)
        self.assertAlmostEqual(result['p95_ms'], 3.1 * PERIOD / 1e6)
        self.assertAlmostEqual(result['max_ms'], 5 * PERIOD / 1e6)

    def test_missing_overlap_refresh_change_stale_or_incomplete_history(self):
        stamps = [n * PERIOD for n in range(1, 93)]
        for window in ((PERIOD, stamps[1:]), (PERIOD + 1, stamps), (PERIOD, stamps[:1]),
                       (PERIOD, stamps[:40]), (PERIOD, [t // 2 for t in stamps])):
            with self.subTest(window=window), self.assertRaises(ValueError):
                viewport.summarize([(PERIOD, stamps[:1]), window], 1.0)

    def test_sustained_present_rate_cannot_exceed_refresh(self):
        stamps = [n * PERIOD // 2 for n in range(1, 183)]
        with self.assertRaisesRegex(ValueError, 'exceed reported refresh'):
            viewport.summarize([(PERIOD, stamps[:1]), (PERIOD, stamps)], 1.0)

    def test_capture_discards_history_and_keeps_a_visible_stall(self):
        # Simulate 4 s with a 100 ms stall between polls at a 10 ms refresh.
        clock = [0.0]

        def sleep(seconds):
            clock[0] += seconds

        def shell(*command):
            self.assertEqual(command, ('dumpsys', 'SurfaceFlinger', '--latency', LAYER))
            end = 200 + round(100 * clock[0])
            rows = [f'0 {n * 10_000_000} 0' for n in range(end - 126, end + 1) if not 300 < n < 310]
            return '\n'.join(['10000000', *rows])

        with patch.object(viewport.time, 'monotonic', lambda: clock[0]), patch.object(viewport.time, 'sleep', sleep):
            result = viewport.capture(shell, LAYER, 4)
        self.assertEqual(len(result['actual_present_ns']), 391)
        self.assertEqual(result['max_ms'], 100)
        self.assertAlmostEqual(result['displayed_fps'], 390 / 3.99)

    def test_layer_must_match_exactly_once_before_touch(self):
        args = argparse.Namespace(adb='adb', serial='physical-test', layer=LAYER, seconds=8)
        for layers in (LAYER + '0', LAYER + '\n' + LAYER):
            with patch.object(subprocess, 'run', return_value=argparse.Namespace(stdout=layers)) as adb:
                with self.assertRaisesRegex(ValueError, 'exact'):
                    viewport.measure(args, {})
                self.assertFalse(any('input' in call.args[0][-1] for call in adb.call_args_list))

    def test_emulator_emits_unavailable_without_timings(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / 'result.json'
            result = subprocess.run([sys.executable, viewport.__file__, '--serial', 'emulator-5554',
                                     '--layer', LAYER, '--pad', '2', '4', '2', '4', '--build', 'test',
                                     '--workload', 'synthetic', '--output', str(output)],
                                    capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 1)
            report = json.loads(output.read_text())
            self.assertEqual(report['status'], 'unavailable')
            self.assertIsNone(report['idle'])
            self.assertIsNone(report['pad'])
            self.assertNotIn('FPS', result.stdout)


if __name__ == '__main__':
    unittest.main()
