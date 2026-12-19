# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Verify the opt-in, ad-hoc-signed macOS development exporter."""

import argparse
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import sys
import tempfile

from verify_desktop_export import relocate_directory, require, run, tree_hashes

BUNDLE_ID = "dev.afterlight.runtime-smoke"


def prepare(runtime: Path, packer: Path, fixture: Path, shaders: Path, scratch: Path,
            env: dict[str, str]) -> tuple[Path, Path]:
    version = run(packer, "--version", cwd=scratch, env=env).strip()
    require(re.fullmatch(r"\d+\.\d+\.\d+\+build\.\d+", version) is not None,
            "Packer did not report its engine version")
    source, template = scratch / "Source Project", scratch / "Development Template"
    shutil.copytree(fixture, source)
    template.mkdir()
    shutil.copy2(runtime, template / "ae_runtime")
    shutil.copytree(shaders, template / "shaders")
    marker = dict(schema=1, bootProtocol=1, kind="afterlight-game-runtime",
                  target="macos", architecture="arm64", engineVersion=version)
    (template / "export-template.json").write_text(json.dumps(marker), encoding="utf-8")
    project = source / "sample.aeproject"
    manifest = json.loads(project.read_text(encoding="utf-8"))
    settings = manifest["applicationSettings"]
    settings["portableUserData"] = False
    settings["applicationIdentifiersByTarget"]["macos"] = BUNDLE_ID
    project.write_text(json.dumps(manifest), encoding="utf-8")
    return project, template


def verify(runtime: Path, packer: Path, fixture: Path, shaders: Path, scratch: Path) -> None:
    env = os.environ.copy()
    for name in ("DYLD_LIBRARY_PATH", "DYLD_FALLBACK_LIBRARY_PATH", "DYLD_INSERT_LIBRARIES",
                 "AE_PLUGIN_PATH"):
        env.pop(name, None)
    home = scratch / "Test Home"
    home.mkdir()
    env["HOME"] = str(home)
    original_fixture = tree_hashes(fixture)
    project, template = prepare(runtime, packer, fixture, shaders, scratch, env)
    project_before, template_before = tree_hashes(project.parent), tree_hashes(template)
    app = scratch / "Exported Development Game.app"
    args = ("--macos-app", "--project", project, "--template", template, "--output", app)
    run(packer, *args, cwd=scratch, env=env)
    require(project_before == tree_hashes(project.parent), "Export modified the project")
    require(template_before == tree_hashes(template), "Export modified the development template")
    initial_app = tree_hashes(app)
    rejected = run(packer, *args, cwd=scratch, env=env, code=3)
    require("destination already exists" in rejected and initial_app == tree_hashes(app),
            "A repeated export did not safely reject the existing output")

    relocated = scratch / "Relocated Development Game.app"
    relocate_directory(app, relocated)
    relocate_directory(project.parent, scratch / "Source Away")
    relocate_directory(template, scratch / "Template Away")
    neutral = scratch / "Unrelated Working Directory"
    neutral.mkdir()
    contents = relocated / "Contents"
    run(Path("/usr/bin/plutil"), "-lint", contents / "Info.plist", cwd=neutral, env=env)
    signature = run(Path("/usr/bin/codesign"), "-d", "--verbose=4", relocated, cwd=neutral, env=env)
    require("Signature=adhoc" in signature, "Expected only ad-hoc signing, never a distribution identity")
    run(Path("/usr/bin/codesign"), "--verify", "--deep", "--strict", relocated, cwd=neutral, env=env)
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    require(info["CFBundleExecutable"] == "Play-Afterlight" and info["CFBundleIdentifier"] == BUNDLE_ID,
            "Info.plist does not match the requested project identity")
    resources = contents / "Resources"
    require((resources / "afterlight-game.boot").read_text() == "sample.aeproject", "Wrong boot descriptor")
    cook = json.loads((resources / "Game/cooked.json").read_text(encoding="utf-8"))
    require(cook["target"] == "macos" and (resources / "Game/content/main.asset").is_file(),
            "The bundle does not contain the expected native cook")
    output = run(contents / "MacOS/Play-Afterlight", "--headless", "--frames", "3", cwd=neutral, env=env)
    require("EngineCore: shutdown complete" in output, "The exported game did not shut down normally")
    require(original_fixture == tree_hashes(fixture), "The checked-in fixture changed")
    print("AE_NATIVE_MAC_DEVELOPMENT_APP_VERIFIED", flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("runtime", "packer", "fixture", "shaders"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    args = parser.parse_args()
    require(sys.platform == "darwin", "This smoke requires a native Mac")
    with tempfile.TemporaryDirectory(prefix="afterlight-export-dev-mac-") as temporary:
        verify(args.runtime.resolve(strict=True), args.packer.resolve(strict=True),
               args.fixture.resolve(strict=True), args.shaders.resolve(strict=True), Path(temporary))


if __name__ == "__main__":
    main()
