# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Run a GoogleTest program and reject a test run that did not exercise tests."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree


def verify_report(report: Path, required_suites: tuple[str, ...]) -> tuple[int, int]:
    root = ElementTree.parse(report).getroot()
    if root.tag not in {"testsuites", "testsuite"}:
        raise ValueError("unexpected GoogleTest report format")
    suites = [root] if root.tag == "testsuite" else root.findall("testsuite")
    present = set()
    ran = skipped = 0
    for suite in suites:
        completed = 0
        for test in suite.findall("testcase"):
            if test.find("failure") is not None or test.find("error") is not None:
                raise ValueError(f"GoogleTest report contains a failure in {suite.get('name')}.{test.get('name')}")
            if test.get("result") == "skipped" or test.find("skipped") is not None:
                skipped += 1
            elif test.get("status") == "run" and test.get("result") == "completed":
                completed += 1
        if completed:
            name = suite.get("name")
            if name:
                present.add(name)
            ran += completed
    if not ran:
        raise ValueError("GoogleTest did not execute any non-skipped tests")
    missing = sorted(set(required_suites) - present)
    if missing:
        raise ValueError("required GoogleTest suites did not run: " + ", ".join(missing))
    return ran, skipped


def run(command: list[str], test_filter: str, required_suites: tuple[str, ...]) -> int:
    env = dict(os.environ)
    # An inherited empty GTEST_FILTER means "match nothing", not "run everything".
    env.pop("GTEST_FILTER", None)
    custom_filter = test_filter.strip()
    with tempfile.TemporaryDirectory(prefix="afterlight-gtest-") as directory:
        report = Path(directory) / "test.xml"
        args = [*command, f"--gtest_filter={custom_filter or '*'}", f"--gtest_output=xml:{report}"]
        completed = subprocess.run(args, env=env, check=False)
        if completed.returncode:
            return completed.returncode if completed.returncode > 0 else 1
        ran, skipped = verify_report(report, () if custom_filter and custom_filter != "*" else required_suites)
    print(f"Verified GoogleTest execution: {ran} ran, {skipped} skipped.", flush=True)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--filter", default="")
    parser.add_argument("--require-suite", action="append", default=[])
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("add a test command after --")
    try:
        return run(command, args.filter, tuple(args.require_suite))
    except (OSError, ElementTree.ParseError, ValueError) as error:
        print(f"GoogleTest CI: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
