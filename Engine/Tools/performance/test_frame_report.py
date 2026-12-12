"""Checks for the frame-time report tool, against synthetic traces and real child processes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).parent))
import frame_report  # noqa: E402


def write_trace(path, frame_ms_values):
    lines = [','.join(frame_report.COLUMNS)]
    for index, milliseconds in enumerate(frame_ms_values):
        lines.append(f'{index + 1},{milliseconds:.6f},{milliseconds:.6f},'
                     f'{1000.0 / milliseconds:.6f},0.5,0.5,0.5,{milliseconds if index else 0.0:.6f}')
    Path(path).write_text('\n'.join(lines) + '\n')


class SummaryChecks(unittest.TestCase):
    def test_percentile_interpolates_between_ranks(self):
        self.assertEqual(frame_report.percentile([], 0.95), 0.0)
        self.assertEqual(frame_report.percentile([7.0], 0.99), 7.0)
        self.assertAlmostEqual(frame_report.percentile([0.0, 10.0], 0.5), 5.0)
        self.assertAlmostEqual(frame_report.percentile([0.0, 10.0], 0.95), 9.5)

    def test_parse_drops_warmup_rows(self):
        with tempfile.TemporaryDirectory() as temporary:
            trace = Path(temporary) / 'trace.csv'
            write_trace(trace, [1.0, 2.0, 3.0])
            self.assertEqual([row['frame_ms'] for row in frame_report.parse_trace(trace)],
                             [1.0, 2.0, 3.0])
            self.assertEqual([row['frame_ms'] for row in frame_report.parse_trace(trace, 2)],
                             [3.0])

    def test_summary_counts_hitches_over_twice_the_median(self):
        with tempfile.TemporaryDirectory() as temporary:
            trace = Path(temporary) / 'trace.csv'
            write_trace(trace, [8.0] * 99 + [40.0])
            summary = frame_report.summarize(frame_report.parse_trace(trace))
            self.assertEqual(summary['frames'], 100)
            self.assertEqual(summary['hitches']['count'], 1)
            self.assertAlmostEqual(summary['frame_ms']['p50'], 8.0)
            self.assertAlmostEqual(summary['fps']['median'], 125.0)
            self.assertEqual(summary['interval_ms']['samples'], 99)
            self.assertLess(summary['fps']['one_percent_low'], summary['fps']['median'])

    def test_nonfinite_and_negative_rows_fail_even_in_warmup(self):
        with tempfile.TemporaryDirectory() as temporary:
            trace = Path(temporary) / 'trace.csv'
            for value in ('nan', 'inf', '-1'):
                trace.write_text(','.join(frame_report.COLUMNS) +
                                 f'\n1,8,8,125,1,1,{value},0\n2,8,8,125,1,1,1,8\n')
                with self.subTest(value=value), self.assertRaises(ValueError):
                    frame_report.parse_trace(trace, 1)


class CliChecks(unittest.TestCase):
    @staticmethod
    def _child(write_trace_rows, interval=None, legacy=False):
        return (
            'import os\n'
            "path = os.environ['AE_FRAME_TRACE']\n"
            f'lines = [{",".join(frame_report.LEGACY_COLUMNS if legacy else frame_report.COLUMNS)!r}]\n'
            + ('for index in range(min(120, int(os.environ["AE_FRAME_TRACE_MAX"]))):\n'
               '    milliseconds = 8.0 if index % 40 else 40.0\n'
               f'    interval = {interval!r} if {interval is not None} else milliseconds\n'
               '    row = f"{index + 1},{milliseconds},{milliseconds},{1000.0 / milliseconds},1,1,1"\n'
               + ('    row += f",{interval if index else 0}"\n' if not legacy else '')
               + '    lines.append(row)\n'
               if write_trace_rows else '')
            + 'open(path, "w").write("\\n".join(lines) + "\\n")\n'
        )

    def _run(self, temporary, child, extra):
        output = Path(temporary) / 'report.json'
        runner = Path(__file__).with_name('frame_report.py')
        result = subprocess.run([sys.executable, str(runner), '--runs', '1',
                                 '--timeout', '30', '--output', str(output), *extra,
                                 '--', sys.executable, '-c', child],
                                capture_output=True, text=True, timeout=60, check=False)
        return result, json.loads(output.read_text())

    def test_passing_run_reports_percentiles(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(True), ['--min-fps', '20'])
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(report['passed'])
            self.assertEqual(report['measurement'], 'frame-time-percentiles')
            self.assertEqual(report['frames'], 120)
            self.assertGreater(report['fps']['one_percent_low'], 20.0)

    def test_frame_budget_gate_fails_the_run(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(True), ['--min-fps', '120'])
            self.assertEqual(result.returncode, 1)
            self.assertFalse(report['passed'])
            self.assertFalse(report['min_fps_passed'])

    def test_missing_trace_fails_with_an_error(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(False), [])
            self.assertEqual(result.returncode, 1)
            self.assertIn('error', report)

    def test_slow_intervals_cannot_pass_based_on_fast_cpu_work(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(True, interval=100.0), ['--min-fps', '60'])
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertEqual(report['fps']['one_percent_low'], 10.0)
            self.assertLess(report['frame_ms']['p99'], 100.0)
            self.assertEqual(report['interval_ms']['samples'], 119)

    def test_legacy_trace_reports_work_but_cannot_pass_fps_gate(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(True, legacy=True), [])
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIsNone(report['fps'])
            result, report = self._run(temporary, self._child(True, legacy=True), ['--min-fps', '60'])
            self.assertEqual(result.returncode, 1)
            self.assertIn('raw frame intervals', report['runs'][0]['gate_error'])

    def test_baseline_regression_and_workload_mismatch_fail(self):
        with tempfile.TemporaryDirectory() as temporary:
            options = ['--workload', 'floor-plus-cube-mobile-gles-957x288']
            result, baseline_report = self._run(temporary, self._child(True, interval=8.0), options)
            self.assertEqual(result.returncode, 0, result.stderr)
            baseline = Path(temporary) / 'baseline.json'
            baseline.write_text(json.dumps(baseline_report))
            gate = ['--baseline', str(baseline), '--max-regression-percent', '10']
            result, report = self._run(temporary, self._child(True, interval=8.5), options + gate)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(report['baseline']['passed'])
            result, report = self._run(temporary, self._child(True, interval=12.0), options + gate)
            self.assertEqual(result.returncode, 1)
            self.assertFalse(report['baseline']['passed'])
            result, report = self._run(temporary, self._child(True, interval=8.0),
                                       ['--workload', 'forward_plus'] + gate)
            self.assertEqual(result.returncode, 1)
            self.assertIn('same platform and workload', report['baseline']['error'])

    def test_empty_and_nonfinite_baselines_do_not_pass(self):
        with tempfile.TemporaryDirectory() as temporary:
            baseline = Path(temporary) / 'baseline.json'
            opts = ['--workload', 'fixture', '--baseline', str(baseline)]
            for invalid in ('null', '{}', '{"interval_ms": {"p95": NaN, "p99": Infinity}}'):
                baseline.write_text(invalid)
                result, report = self._run(temporary, self._child(True), opts)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertFalse(report['baseline']['passed'])

    def test_pooled_percentile_cannot_hide_a_bad_repetition(self):
        child = '''
import os
from pathlib import Path
p = Path(os.environ['AE_FRAME_TRACE'])
slow = p.stem == 'run-2'
with p.open('w') as stream:
    print('frame,frame_ms,delta_ms,fps,update_ms,lateupdate_ms,render_ms,interval_ms', file=stream)
    for index in range(1201):
        interval = 120 if slow and 1 <= index <= 24 else 16
        print(f'{index + 1},4,10,100,1,1,1,{interval if index else 0}', file=stream)
'''
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, child, ['--runs', '3', '--min-fps', '60'])
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertEqual(report['interval_ms']['p99'], 16.0)
            self.assertEqual([r['min_fps_passed'] for r in report['runs']], [True, True, False])
            self.assertEqual(report['runs'][2]['interval_ms']['p99'], 120.0)

    def test_short_and_capped_samples_cannot_pass_sustained_gate(self):
        with tempfile.TemporaryDirectory() as temporary:
            result, report = self._run(temporary, self._child(True, interval=100.0),
                                       ['--min-sample-seconds', '20'])
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('less than 20 seconds', report['runs'][0]['gate_error'])
            result, report = self._run(temporary, self._child(True, interval=100.0),
                                       ['--maximum-frames', '110', '--min-sample-seconds', '10'])
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertTrue(report['runs'][0]['trace_at_cap'])
            self.assertIn('reached its frame cap', report['runs'][0]['gate_error'])
            result, report = self._run(temporary, self._child(True, interval=8.0),
                                       ['--warmup-frames', '21', '--min-fps', '60'])
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('fewer than 100', report['runs'][0]['gate_error'])


if __name__ == '__main__':
    unittest.main()
