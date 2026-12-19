#!/usr/bin/env python3
"""Exercise the native runtime on an already booted Android test device/emulator."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import struct
import time

# The runtime APK's package and the activity it starts in (Engine/App/Android/AndroidManifest.xml).
RUNTIME_PACKAGE = 'com.afterlight.runtime'
RUNTIME_ACTIVITY_CLASS = 'com.afterlight.app.AEActivity'
APP_ID = re.compile(r'[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+')

def validate_exported_game_badging(badging, expected_package):
    package = re.search(r"^package: name='([^']+)' versionCode='([0-9]+)'", badging, re.M)
    activity = re.search(r"^launchable-activity: name='([^']+)'", badging, re.M)
    if not APP_ID.fullmatch(expected_package) or expected_package == RUNTIME_PACKAGE:
        raise ValueError('Use a distinct exported game application ID, not the engine sample ID')
    if not package or package[1] != expected_package:
        raise ValueError('APK application ID does not match the requested QA game')
    if not activity or activity[1] != RUNTIME_ACTIVITY_CLASS:
        raise ValueError('APK does not launch the Afterlight runtime activity')
    if not re.search(r"^native-code: 'arm64-v8a' *$", badging, re.M):
        raise ValueError('Expected a single-ABI ARM64 game APK')
    return int(package[2])



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adb', required=True)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--apk', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--timeout', type=float, default=120)
    parser.add_argument('--screenshot', type=Path)
    parser.add_argument('--expect-cooked-project', action='store_true')
    parser.add_argument('--exported-game-id', help='Expected application ID of a disposable ARM64 game export')
    parser.add_argument('--aapt2', help='Android build-tools aapt2; required with --exported-game-id')
    parser.add_argument('--game-tap', type=int, nargs=2, metavar=('X', 'Y'),
                        help='Optional safe touch location in the authored game, in physical screenshot pixels')
    parser.add_argument('--memory-report', type=Path)
    parser.add_argument('--label', default='', help='Name for annotations, e.g. demo or cooked')
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error('--timeout must be positive')
    exported_game = args.exported_game_id is not None
    if exported_game != bool(args.aapt2):
        parser.error('--exported-game-id and --aapt2 must be supplied together')
    if exported_game and args.expect_cooked_project:
        parser.error('--expect-cooked-project is for the blue-cube fixture; use --exported-game-id instead')
    if args.game_tap is not None and (not exported_game or min(args.game_tap) < 0):
        parser.error('--game-tap requires --exported-game-id and nonnegative coordinates')
    package_name = args.exported_game_id if exported_game else RUNTIME_PACKAGE
    activity = f'{package_name}/{RUNTIME_ACTIVITY_CLASS}'
    paths = [path.resolve() for path in (args.apk, args.report, args.screenshot, args.memory_report)
             if path is not None]
    if len(set(paths)) != len(paths):
        parser.error('APK and evidence outputs must have distinct paths')
    args.report.unlink(missing_ok=True)
    report = {'passed': False, 'checks': [], 'device': args.serial,
              'performance_verified': False}
    report['application_id'] = package_name
    report['gameplay_verified'] = False
    pid = None
    verified_artifact = not exported_game
    label = args.label or args.apk.name

    def annotate(level, message):
        """Make the failure readable where somebody is already looking.

        The job log is the long version, but a red check with "Process completed with exit code 1"
        and nothing else is how a black screen stays unexplained through three CI runs. The reason,
        whether the app was even alive, and the end of the device log go into the annotation.
        """
        if not os.environ.get('GITHUB_ACTIONS'):
            return
        # Annotations are one line; GitHub escapes newlines but a wall of them is unreadable.
        text = ' '.join(str(message).split())
        if len(text) > 3500:
            text = text[:3500] + ' ...'
        print(f'::{level} title={label} apk smoke::{text}', flush=True)

    def process_is_running():
        try:
            return bool(adb('shell', 'pidof', package_name).strip())
        except (subprocess.SubprocessError, OSError):
            return False

    def adb(*command, timeout=None):
        return subprocess.run([args.adb, '-s', args.serial, *command], check=True,
                              capture_output=True,
                              timeout=args.timeout if timeout is None else timeout).stdout.decode(errors='replace')

    def logs():
        if exported_game and pid is None:
            return ''
        selector = (f'--pid={pid}',) if exported_game else ()
        return adb('logcat', '-d', *selector, '-s', 'AfterlightEngine:I', '*:S')

    def wait_for(marker, minimum=1):
        deadline = time.monotonic() + args.timeout
        while time.monotonic() < deadline:
            text = logs()
            # A rejected cooked project still starts - the runtime falls back to its own scene - so
            # waiting for the loaded marker would sit here until the timeout with the answer already
            # on the device. Fail on it now, with the reason the runtime gave.
            if 'AE_ANDROID_COOKED_PROJECT_REJECTED' in text:
                reason = next(line for line in text.splitlines()
                              if 'AE_ANDROID_COOKED_PROJECT_REJECTED' in line)
                raise RuntimeError('The runtime rejected the cooked project: ' + reason.strip())
            # Same reasoning for a stopped runtime: waiting out the timeout for a marker that
            # cannot arrive turns "startup failed, here is why" into "something is missing".
            if marker != 'AE_ANDROID_FAILED' and 'AE_ANDROID_FAILED' in text:
                reason = next(line for line in text.splitlines() if 'AE_ANDROID_FAILED' in line)
                raise RuntimeError('The runtime stopped: ' + reason.strip())
            if text.count(marker) >= minimum:
                print(marker, flush=True)
                report['checks'].append(marker)
                return text
            time.sleep(1)
        raise RuntimeError(f'Missing native evidence: {marker}')

    def sample_screen():
        """Return (width, height, pixel reader) for a fresh device screenshot, or None."""
        raw = subprocess.run([args.adb, '-s', args.serial, 'exec-out', 'screencap'],
                             capture_output=True, check=True, timeout=30).stdout
        if len(raw) < 12:
            return None
        width, height, pixel_format = struct.unpack_from('<III', raw)
        header = len(raw) - width * height * 4
        if width <= 0 or height <= 0 or pixel_format not in (1, 2) or header not in (12, 16):
            return None

        def pixel(x, y):
            offset = header + (y * width + x) * 4
            return raw[offset], raw[offset + 1], raw[offset + 2]

        return width, height, pixel

    def screen_samples():
        """Read the device framebuffer.

        Returns (luminance of a 10x10 sample grid, centre pixel) or None when the screencap cannot be
        parsed. Format 1 is RGBA_8888 and 2 is RGBX_8888; anything else, or a header that does not
        match the payload size, means this device's screencap is not something we can read.
        """
        frame = sample_screen()
        if frame is None:
            return None
        width, height, sample = frame
        grid = []
        for row in range(1, 11):
            for column in range(1, 11):
                red, green, blue = sample(width * column // 11, height * row // 11)
                grid.append((red * 299 + green * 587 + blue * 114) // 1000)
        return grid, sample(width // 2, height // 2)

    def wait_for_screen_with_content():
        """Fail when the device is showing an empty frame.

        This is the shape of the report that started all of it: every lifecycle marker present, the
        engine ticking, and the phone showing nothing. Brightness alone cannot detect that, because a
        frame containing only the scene's clear colour is uniformly dark-but-not-black and would pass
        any threshold. Contrast can: a frame with geometry in it has pixels that differ from the
        background, an empty one does not. So the check asks for range, not for brightness.

        The blue-cube fixture has one more property worth asserting - its cube is blue - so that run
        also requires the centre pixel to stay blue-dominant. That is the check the sample exists
        for, and it is skipped for the demo, whose scene is a neutral default cube.
        """
        deadline = time.monotonic() + min(args.timeout, 60)
        darkest, brightest = 255, 0
        readable = 0
        while time.monotonic() < deadline:
            frame = screen_samples()
            if frame is not None:
                readable += 1
                grid, centre = frame
                darkest, brightest = min(grid), max(grid)
                # 32/255 of range is roughly 12% - far more than dithering or a gradient in the
                # clear colour can produce, and far less than a lit cube against the background.
                if brightest >= 24 and brightest - darkest >= 32:
                    red, green, blue = centre
                    if args.expect_cooked_project:
                        if not (blue > green + 10 and green > red + 10 and blue > 80):
                            time.sleep(1)
                            continue
                        report['checks'].append('AE_ANDROID_VISIBLE_PIXELS')
                    report['checks'].append('AE_ANDROID_SCREEN_WITH_CONTENT')
                    print(f'AE_ANDROID_SCREEN_WITH_CONTENT range={brightest - darkest}', flush=True)
                    return
            time.sleep(1)
        if not readable:
            # A screencap that never parsed is a broken check, not a black screen; saying so is the
            # difference between fixing the emulator and chasing a rendering bug that does not exist.
            raise RuntimeError('Device screencaps could not be read; cannot judge what is on screen')
        raise RuntimeError('The device screen has no content: '
                           f'luminance {darkest}..{brightest} over a 10x10 sample grid')

    def assert_no_failure_marker():
        text = logs()
        failure_tokens = ('AE_ANDROID_FAILED', 'AE_ANDROID_COOKED_PROJECT_REJECTED', 'AE_ANDROID_LEVEL_REJECTED')
        reason = next((line for line in text.splitlines() if any(token in line for token in failure_tokens)), None)
        if reason is not None:
            raise RuntimeError('The runtime reported a startup failure: ' + reason.strip())
        report['checks'].append('AE_ANDROID_NO_FAILURE')

    try:
        if exported_game:
            digest = hashlib.sha256()
            with args.apk.open('rb') as apk_file:
                for chunk in iter(lambda: apk_file.read(1024 * 1024), b''):
                    digest.update(chunk)
            report['apk_sha256'] = digest.hexdigest()
            badging = subprocess.run([args.aapt2, 'dump', 'badging', str(args.apk.resolve())],
                                     check=True, capture_output=True, text=True,
                                     timeout=30).stdout
            report['version_code'] = validate_exported_game_badging(badging, package_name)
            verified_artifact = True
        if adb('shell', 'getprop', 'sys.boot_completed').strip() != '1':
            report['blocked'] = 'Android boot has not completed'
            return 2
        adb('install', '--no-incremental', '-r', str(args.apk.resolve()), timeout=max(60, args.timeout))
        adb('shell', 'am', 'force-stop', package_name)
        if not exported_game:
            # Fresh test log for the dedicated engine sample CI session only.
            adb('logcat', '-c')
        adb('shell', 'am', 'start', '-n', activity)
        if exported_game:
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                try:
                    value = adb('shell', 'pidof', package_name).strip()
                    if value.isascii() and value.isdecimal():
                        pid = int(value)
                        break
                except subprocess.CalledProcessError:
                    pass
                time.sleep(0.25)
            if pid is None:
                raise RuntimeError('Exported game process did not stay up after launch')
            report['device_model'] = adb('shell', 'getprop', 'ro.product.model').strip()
            report['android_sdk'] = adb('shell', 'getprop', 'ro.build.version.sdk').strip()
            report['page_size_bytes'] = adb('shell', 'getconf', 'PAGE_SIZE').strip()
        wait_for('AE_ANDROID_INITIALIZED')
        if args.expect_cooked_project or exported_game:
            wait_for('AE_ANDROID_COOKED_PROJECT_LOADED')
        wait_for('AE_ANDROID_RENDERED')
        if not exported_game or args.game_tap is not None:
            x, y = args.game_tap if exported_game else (160, 300)
            if exported_game:
                screen = sample_screen()
                if screen is None or not (x < screen[0] and y < screen[1]):
                    raise RuntimeError('Game tap must be inside the readable device screen')
            adb('shell', 'input', 'swipe', str(x), str(y), str(x), str(y), '1500')
            wait_for('AE_ANDROID_TOUCH action=0')
            wait_for('AE_ANDROID_TOUCH action=1')
            wait_for('AE_ANDROID_TOUCH_APPLIED active=1')
            wait_for('AE_ANDROID_TOUCH_APPLIED active=0')
        adb('shell', 'input', 'keyevent', 'KEYCODE_HOME')
        wait_for('AE_ANDROID_PAUSED')
        adb('shell', 'am', 'start', '-n', activity)
        wait_for('AE_ANDROID_RESUMED', 2)
        text = wait_for('AE_ANDROID_RENDERED', 2)
        if text.count('AE_ANDROID_INITIALIZED') != 1:
            raise RuntimeError('Engine was recreated instead of retaining its scene')
        # Android does not have to destroy the window when the app goes home. On a device that keeps
        # it, the surface was never detached, so "wait for the reattach" is waiting for an event the
        # platform is entitled not to send - which is exactly how this smoke failed once while the
        # runtime was doing nothing wrong. What has to be true is conditional: if the surface went
        # away it must come back, and either way the resumed scene has to draw again (the wait above
        # is what proves the drawing).
        if 'AE_ANDROID_SURFACE_DETACHED' in text:
            if text.rfind('AE_ANDROID_SURFACE_ATTACHED') <= text.rfind('AE_ANDROID_SURFACE_DETACHED'):
                raise RuntimeError('The surface was detached on pause and never reattached')
            report['checks'].append('AE_ANDROID_SURFACE_ATTACHED')
        else:
            report['checks'].append('AE_ANDROID_SURFACE_KEPT')
        assert_no_failure_marker()
        wait_for_screen_with_content()
        if args.memory_report:
            memory = adb('shell', 'dumpsys', 'meminfo', package_name)
            if 'TOTAL' not in memory:
                raise RuntimeError('Native process memory report unavailable')
            args.memory_report.parent.mkdir(parents=True, exist_ok=True)
            args.memory_report.write_text(memory, encoding='utf-8')
            report['memory_measurement'] = 'Android dumpsys meminfo; emulator/device as supplied'
        if args.screenshot:
            shot = subprocess.run([args.adb, '-s', args.serial, 'exec-out', 'screencap', '-p'],
                                  capture_output=True, check=True, timeout=30).stdout
            if not shot.startswith(b'\x89PNG\r\n\x1a\n'):
                raise RuntimeError('Device screenshot is not a PNG')
            args.screenshot.parent.mkdir(parents=True, exist_ok=True)
            args.screenshot.write_bytes(shot)
        if args.expect_cooked_project:
            # The extracted content is replaced on process startup; application data must survive.
            marker = 'files/user-data/cooked-smoke-marker'
            adb('shell', 'run-as', package_name, 'touch', marker)
            adb('shell', 'am', 'force-stop', package_name)
            adb('shell', 'am', 'start', '-n', activity)
            wait_for('AE_ANDROID_COOKED_PROJECT_LOADED', 2)
            wait_for('AE_ANDROID_RENDERED', 3)
            adb('shell', 'run-as', package_name, 'cat', marker)
            report['checks'].append('AE_ANDROID_PERSISTENT_DATA_PRESERVED')
        if not exported_game:
            adb('shell', 'input', 'keyevent', 'KEYCODE_BACK')
            wait_for('AE_ANDROID_DESTROYED')
        report['passed'] = True
        annotate('notice', f'passed {len(report["checks"])} checks, screen lit')
        return 0
    except (subprocess.SubprocessError, OSError, RuntimeError, ValueError) as error:
        report['error'] = str(error)
        running = process_is_running() if verified_artifact else False
        report['process_running'] = running
        try:
            report['native_log_tail'] = logs()[-6000:]
            print(report['native_log_tail'], flush=True)
        except (subprocess.SubprocessError, OSError):
            report['native_log_tail'] = ''
        annotate('error', f'{error} | app running: {running} | log tail: '
                          f'{report["native_log_tail"][-1200:]}')
        return 1
    finally:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    raise SystemExit(main())
