#!/usr/bin/env python3
"""Exercise Scene Budget scan, bounded metadata and preset ranking."""
import os
import shlex
import subprocess
import tempfile
from pathlib import Path


def main() -> None:
    tests = Path(__file__).resolve().parent
    engine = tests.parents[3]
    cxx = shlex.split(os.getenv("CXX", "g++"))
    with tempfile.TemporaryDirectory(prefix="afterlight-scene-budget-") as tmp:
        exe = Path(tmp) / ("scene_budget.exe" if os.name == "nt" else "scene_budget")
        subprocess.run(cxx + [
            "-std=c++23", "-Wall", "-Wextra", "-Werror",
            "-I", str(engine / "Editor" / "PluginServices" / "Internal"),
            "-I", str(engine / "PluginSDK" / "Expose"),
            "-I", str(tests.parent / "Modules" / "Library" / "Internal"),
            "-isystem", str(engine.parent / "ThirdParty" / "nlohmann_json" / "include"),
            str(tests / "scene_budget_smoke.cpp"), "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)
        ui_test = Path(tmp) / ("scene_budget_ui.exe" if os.name == "nt" else "scene_budget_ui")
        subprocess.run(cxx + [
            "-std=c++23", "-Wall", "-Wextra", "-Werror",
            "-I", str(engine / "PluginSDK" / "Expose"),
            str(tests / "scene_budget_plugin_smoke.cpp"),
            str(tests.parent / "Modules" / "Library" / "Internal" / "scene_budget_entry.cpp"),
            "-o", str(ui_test),
        ], check=True)
        subprocess.run([str(ui_test)], check=True)


if __name__ == "__main__":
    main()
