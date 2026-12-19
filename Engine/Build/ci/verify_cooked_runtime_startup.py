# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Boot a relocated cooked fixture without a display or shipping an app."""

import argparse
import os
from pathlib import Path
import shutil
import tempfile

from verify_desktop_export import relocate_directory, require, run, tree_hashes


def verify(runtime: Path, fixture: Path, scratch: Path, macos_bundle: bool) -> None:
    # The checked-in fixture has portable cooked assets. This does not test
    # a native cook, a distributable app, Finder launch, or gameplay.
    original = tree_hashes(fixture)
    staged = scratch / ("Staged Runtime.app" if macos_bundle else "Staged Runtime")
    relocated = scratch / ("Relocated Runtime.app" if macos_bundle else "Relocated Runtime")
    exe_relative = Path("Contents/MacOS/Play-Afterlight") if macos_bundle else Path("Play-Afterlight")
    resources_relative = Path("Contents/Resources") if macos_bundle else Path(".")
    game = staged / (resources_relative / "Game" if macos_bundle else resources_relative)
    game.mkdir(parents=True)
    executable = staged / exe_relative
    executable.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(runtime, executable)
    # Linux release executables resolve their relative lib directory.
    support = runtime.parent / "lib"
    if not macos_bundle and support.is_dir():
        shutil.copytree(support, staged / "lib")
    for name in ("sample.aeproject", "cooked.json", ".aeassetdb"):
        shutil.copyfile(fixture / name, game / name)
    shutil.copytree(fixture / "content", game / "content")
    descriptor = resources_relative / "afterlight-game.boot"
    (staged / descriptor).write_text("sample.aeproject", encoding="utf-8")

    scene = relocated / game.relative_to(staged) / "content/main.asset"
    relocate_directory(staged, relocated)
    neutral = scratch / "Unrelated Working Directory"
    neutral.mkdir()
    env = os.environ.copy()
    for name in ("LD_LIBRARY_PATH", "LD_PRELOAD", "DYLD_LIBRARY_PATH",
                 "DYLD_FALLBACK_LIBRARY_PATH", "DYLD_INSERT_LIBRARIES", "AE_PLUGIN_PATH"):
        env.pop(name, None)
    exe = relocated / exe_relative
    options = ("--headless", "--frames", "3")
    output = run(exe, *options, cwd=neutral, env=env)
    require("EngineCore: shutdown complete" in output, "Runtime did not shut down normally")

    # Ensure we did not pass by loading a default/demo scene instead.
    missing = scene.with_suffix(".withheld")
    scene.rename(missing)
    output = run(exe, *options, cwd=neutral, env=env, code=1)
    require("startup scene" in output.lower() and "main.asset" in output, "Wrong missing-scene failure")
    missing.rename(scene)
    (relocated / descriptor).unlink()
    output = run(exe, *options, cwd=neutral, env=env, code=2)
    require("standalone launch descriptor is missing" in output, "Wrong missing-descriptor failure")
    require(tree_hashes(fixture) == original, "Original cooked fixture was modified")
    print("AE_RELOCATED_COOKED_RUNTIME_SMOKE_PASSED", flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--macos-bundle", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="afterlight-runtime-smoke-") as temporary:
        verify(args.runtime.resolve(strict=True), args.fixture.resolve(strict=True),
               Path(temporary), args.macos_bundle)


if __name__ == "__main__":
    main()
