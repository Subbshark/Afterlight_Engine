#!/usr/bin/env python3
"""Compile and run Scene Finder's native plugin matcher smoke test."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    tests = Path(__file__).resolve().parent
    sdk_headers = tests.parents[3] / "PluginSDK" / "Expose"
    entry = tests.parent / "Modules" / "Library" / "Internal" / "scene_finder_entry.cpp"
    with tempfile.TemporaryDirectory(prefix="afterlight-scene-finder-") as directory:
        exe = Path(directory) / ("finder_smoke.exe" if os.name == "nt" else "finder_smoke")
        subprocess.run([
            *shlex.split(os.getenv("CXX", "g++")), "-std=c++23", "-Wall", "-Wextra", "-Werror",
            "-I", str(sdk_headers), str(tests / "finder_smoke.cpp"), str(entry), "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
