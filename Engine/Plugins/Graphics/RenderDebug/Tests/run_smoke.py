#!/usr/bin/env python3
"""Build the real panel code against an in-process SDK test host."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    tests = Path(__file__).resolve().parent
    plugin = tests.parent
    sdk = plugin.parents[2] / "PluginSDK" / "Expose"
    source = plugin / "Modules" / "Library" / "Internal" / "render_debug_entry.cpp"
    compiler = shlex.split(os.getenv("CXX", "g++"))
    with tempfile.TemporaryDirectory(prefix="afterlight-render-debug-") as temp:
        executable = Path(temp) / ("render_debug_smoke.exe" if os.name == "nt" else "render_debug_smoke")
        subprocess.run(
            [*compiler, "-std=c++23", "-Wall", "-Wextra", "-Werror", "-I", str(sdk),
             str(tests / "render_debug_smoke.cpp"), str(source), "-o", str(executable)],
            check=True,
        )
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
