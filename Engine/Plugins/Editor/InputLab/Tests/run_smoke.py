#!/usr/bin/env python3
"""Run the engine input tests and the public SDK plugin entry separately."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    tests = Path(__file__).resolve().parent
    engine = tests.parents[3]
    module = tests.parent / "Modules/Library/Internal"
    cxx = shlex.split(os.environ.get("CXX", "g++"))
    flags = ["-std=c++23", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
             "-I", engine / "PluginSDK/Expose", "-I", module]
    with tempfile.TemporaryDirectory(prefix="ae-input-lab-") as tmp:
        for name in ("plugin", "sources"):
            exe = Path(tmp) / (name + (".exe" if os.name == "nt" else ""))
            cmd = [*cxx, *flags, tests / f"input_lab_{name}_smoke.cpp"]
            if name == "plugin":
                cmd.append(module / "input_lab_entry.cpp")
            else:
                cmd.extend(["-I", engine / "Editor/PluginServices/Internal"])
                for folder in ["Events", "Input", "Core/Math", "Gameplay"]:
                    cmd.extend(["-I", engine / "Runtime" / folder / "Expose"])
                for source in ["Events/Internal/event_system", "Input/Internal/input_system",
                               "Input/Internal/gamepad_input_system", "Input/Internal/input_names",
                               "Gameplay/Internal/gameplay_input"]:
                    cmd.append(engine / "Runtime" / (source + ".cpp"))
            subprocess.run([*cmd, "-o", exe], check=True)
            subprocess.run([exe], check=True)
            print(f"Input Lab {name} passed", flush=True)


if __name__ == "__main__":
    main()
