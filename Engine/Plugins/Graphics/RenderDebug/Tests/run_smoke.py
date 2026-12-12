#!/usr/bin/env python3
"""Build the real panel code against an in-process SDK test host."""

import argparse
import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows-dll", type=Path, help="Test the staged Windows plugin instead of compiling its source")
    args = parser.parse_args()
    if args.windows_dll and (os.name != "nt" or not args.windows_dll.is_file()):
        parser.error("--windows-dll requires Windows and an existing plugin DLL")
    tests = Path(__file__).resolve().parent
    plugin = tests.parent
    sdk = plugin.parents[2] / "PluginSDK" / "Expose"
    source = plugin / "Modules" / "Library" / "Internal" / "render_debug_entry.cpp"
    compiler = shlex.split(os.getenv("CXX", "g++"))
    with tempfile.TemporaryDirectory(prefix="afterlight-render-debug-") as temp:
        executable = Path(temp) / ("render_debug_smoke.exe" if os.name == "nt" else "render_debug_smoke")
        build_input = ["-DAE_TEST_WINDOWS_DLL", "-municode"] if args.windows_dll else [str(source)]
        subprocess.run(
            [*compiler, "-std=c++23", "-Wall", "-Wextra", "-Werror", "-I", str(sdk),
             str(tests / "render_debug_smoke.cpp"), *build_input, "-o", str(executable)],
            check=True,
        )
        argv = [str(executable)]
        if args.windows_dll:
            argv.append(str(args.windows_dll.resolve()))
        subprocess.run(argv, check=True)


if __name__ == "__main__":
    main()
