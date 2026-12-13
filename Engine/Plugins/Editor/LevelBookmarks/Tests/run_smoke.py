#!/usr/bin/env python3
"""Build and run the Level Bookmarks store test in a disposable user directory."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    tests = Path(__file__).resolve().parent
    engine = tests.parents[3]
    with tempfile.TemporaryDirectory(prefix="afterlight-level-bookmarks-") as directory:
        exe = Path(directory) / ("bookmark_smoke.exe" if os.name == "nt" else "bookmark_smoke")
        subprocess.run([
            *shlex.split(os.getenv("CXX", "g++")), "-std=c++23", "-Wall", "-Wextra", "-Werror",
            "-I", str(engine / "PluginSDK" / "Expose"),
            "-isystem", str(engine.parent / "ThirdParty" / "nlohmann_json" / "include"),
            str(tests / "bookmark_smoke.cpp"), "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], cwd=directory, check=True)


if __name__ == "__main__":
    main()
