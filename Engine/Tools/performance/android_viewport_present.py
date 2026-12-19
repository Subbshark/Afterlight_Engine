#!/usr/bin/env python3
"""Measure idle and pad motion on a physical Android phone via SurfaceFlinger.

Use 'adb -s SERIAL shell dumpsys SurfaceFlinger --list' to find the exact editor
buffer layer (often SurfaceView or BLAST). Warm up the large Lit viewport. Record
the effective profile, scene, camera pose, viewport pixels, preview, shadows and
power/display settings in --workload. Reset to this pose before each repetition.

--pad sends an Android touchscreen swipe in physical screen pixels. Choose two
points slightly past the movement stick's 8% dead zone on the same side. Repeat
one point for a steady hold. Make sure the camera moves and the meshes remain in
view throughout. Synthetic input and polling can affect timing. Repeat with the
same gesture on both builds. This measures new layer presentations, including
any UI-only updates. It cannot certify scene content, GPU time or sustained FPS.

If the device exposes no reliable layer timestamps, use a device FrameTimeline
trace instead. This tool never substitutes editor frame counts or display Hz.
"""

import argparse
import concurrent.futures
import json
from pathlib import Path
import shlex
import statistics
import subprocess
import time


def latency(text):
    """Read one layer's desired-present, actual-present, frame-ready triples."""
    lines = text.strip().splitlines()
    if not lines or not lines[0].isdigit() or int(lines[0]) <= 0:
        raise ValueError('missing SurfaceFlinger refresh period')
    presents = []
    for row in lines[1:]:
        _, actual, _ = map(int, row.split())
        # Unused slots and fences whose actual presentation is still pending.
        if actual in (0, -1, 2**63 - 1):
            continue
        if actual < 0 or (presents and actual < presents[-1]):
            raise ValueError('invalid or unordered actual presentation timestamps')
        if not presents or actual != presents[-1]:
            presents.append(actual)
    if not presents:
        raise ValueError('no actual presentation timestamps for this layer')
    return int(lines[0]), presents


def summarize(snapshots, elapsed):
    """Join overlapping history windows. Exclude every frame in the initial dump."""
    period, first = snapshots[0]
    latest = first[-1]
    times = []
    for current, stamps in snapshots[1:]:
        if current != period:
            raise ValueError('refresh changed during capture')
        if latest not in stamps:
            raise ValueError('layer history lost between polls')
        times.extend(stamps[stamps.index(latest) + 1:])
        latest = stamps[-1]
    if len(times) < 21:
        raise ValueError('too few new presentation timestamps')
    seconds = (times[-1] - times[0]) / 1e9
    intervals = [(b - a) / 1e6 for a, b in zip(times, times[1:])]
    median = statistics.median(intervals)
    # Allow a frame at each edge plus some adb jitter. An initial or terminal
    # stall beyond this would disappear from the first-to-last frame average.
    if abs(seconds - elapsed) > min(0.1 * elapsed, 0.05 + 2 * median / 1000):
        raise ValueError('presentation history does not cover the capture window')
    fps = len(intervals) / seconds
    if fps > 1.02e9 / period:
        raise ValueError('layer presentations exceed reported refresh rate')
    return {'refresh_period_ns': period, 'actual_present_ns': times,
            'measured_seconds': seconds, 'displayed_fps': fps,
            'median_ms': median,
            'p95_ms': statistics.quantiles(intervals, n=100, method='inclusive')[94],
            'max_ms': max(intervals)}


def capture(shell, layer, seconds):
    def snapshot():
        return latency(shell('dumpsys', 'SurfaceFlinger', '--latency', layer))

    # The layer history is a short ring. Poll well within its capacity at 90 Hz.
    snapshots = [snapshot()]
    start = time.monotonic()
    deadline = start + seconds
    while time.monotonic() < deadline:
        time.sleep(max(0, min(0.35, deadline - time.monotonic())))
        snapshots.append(snapshot())
    elapsed = time.monotonic() - start
    if elapsed > seconds + 0.5:
        raise ValueError('slow adb poll exceeded the measurement window')
    return summarize(snapshots, elapsed)


def measure(args, report):
    def shell(*command):
        # adb passes its command through a shell on Android. Layer names often
        # contain spaces, parentheses or a hash sign.
        return subprocess.run([args.adb, '-s', args.serial, 'shell', shlex.join(command)],
                              timeout=args.seconds + 8 if command[0] == 'input' else 5,
                              check=True, capture_output=True, text=True).stdout.strip()

    if (args.serial.startswith('emulator-') or shell('getprop', 'ro.kernel.qemu') == '1'
            or shell('getprop', 'ro.boot.qemu') == '1'
            or shell('getprop', 'ro.hardware') in ('goldfish', 'ranchu', 'cutf_cvm')):
        raise ValueError('emulator target excluded from device measurements')
    report['model'] = shell('getprop', 'ro.product.model')
    report['android'] = shell('getprop', 'ro.build.version.release')
    if shell('dumpsys', 'SurfaceFlinger', '--list').splitlines().count(args.layer) != 1:
        raise ValueError('expected one exact SurfaceFlinger layer match')

    report['idle'] = capture(shell, args.layer, args.seconds)
    # Bracket the measured window with one extra second of touch at each end.
    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
        swipe = pool.submit(shell, 'input', 'touchscreen', 'swipe',
                            *map(str, args.pad), str((args.seconds + 2) * 1000))
        time.sleep(1)
        motion = capture(shell, args.layer, args.seconds)
        if swipe.done():
            swipe.result()
            raise ValueError('pad gesture ended before capture finished')
        swipe.result()
    if motion['refresh_period_ns'] != report['idle']['refresh_period_ns']:
        raise ValueError('refresh changed between idle and pad')
    report['pad'] = motion


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--adb', default='adb')
    parser.add_argument('--serial', required=True)
    parser.add_argument('--layer', required=True)
    parser.add_argument('--build', required=True, help='Installed engine commit')
    parser.add_argument('--workload', required=True, help='Comparable scene, profile, dimensions and settings')
    parser.add_argument('--pad', nargs=4, type=int, required=True, metavar=('X0', 'Y0', 'X1', 'Y1'))
    parser.add_argument('--seconds', type=int, default=8, help='Seconds per phase, 4 to 120 (default 8)')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if min(args.pad) < 0 or not 4 <= args.seconds <= 120:
        parser.error('use nonnegative pad coordinates and 4 to 120 seconds')
    report = {'source': 'SurfaceFlinger --latency actualPresentTime', 'build': args.build,
              'workload': args.workload, 'layer': args.layer, 'pad_px': args.pad,
              'seconds_per_phase': args.seconds, 'idle': None, 'pad': None}
    try:
        measure(args, report)
        report['status'] = 'captured'
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report.update(status='unavailable', error=str(error))
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for phase in ('idle', 'pad'):
        if report[phase]:
            print(phase, '{displayed_fps:.2f} FPS  median {median_ms:.2f} ms  p95 {p95_ms:.2f} ms'
                  .format(**report[phase]))
    if report['status'] != 'captured':
        print('Unavailable:', report['error'])
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
