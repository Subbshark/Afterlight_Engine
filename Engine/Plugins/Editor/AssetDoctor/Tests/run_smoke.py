#!/usr/bin/env python3
"""Build the saved-scene Asset Doctor scanner test with the engine's JSON dependency."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    tests = Path(__file__).resolve().parent
    engine = tests.parents[3]
    service = engine / "Editor" / "PluginServices" / "Internal"
    compiler = shlex.split(os.getenv("CXX", "g++"))
    with tempfile.TemporaryDirectory(prefix="afterlight-asset-doctor-") as directory:
        exe = Path(directory) / ("asset_doctor_smoke.exe" if os.name == "nt" else "asset_doctor_smoke")
        subprocess.run([
            *compiler, "-std=c++23", "-Wall", "-Wextra", "-Werror",
            "-I", str(service), "-I", str(engine / "PluginSDK" / "Expose"),
            "-isystem", str(engine.parent / "ThirdParty" / "nlohmann_json" / "include"),
            str(tests / "asset_doctor_scan_smoke.cpp"), "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
