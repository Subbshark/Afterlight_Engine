# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Boot a standalone project exported using binaries from the actual release archive."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import time


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def tree_hashes(root: Path) -> dict[str, str]:
    return {
        path.relative_to(root).as_posix(): digest(path)
        for path in root.rglob("*")
        if path.is_file()
    }


def run(program: Path, *arguments: str, cwd: Path, env: dict[str, str], code: int = 0) -> str:
    command = [str(program), *map(str, arguments)]
    result = subprocess.run(command, cwd=cwd, env=env, stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, encoding="utf-8", errors="replace", timeout=120)
    if result.stdout:
        print(result.stdout, end="", flush=True)
    require(result.returncode == code, f"{program.name} exited {result.returncode}; expected {code}")
    return result.stdout


def relocate_directory(source: Path, destination: Path) -> None:
    # Windows can briefly deny renaming a just-executed or extracted directory while
    # another process still has a handle. Never leave the old location available.
    delays = (0.1, 0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 5.0)
    for attempt in range(len(delays) + 1):
        try:
            source.rename(destination)
            break
        except OSError as error:
            if getattr(error, "winerror", None) not in (5, 32, 33) or attempt == len(delays):
                raise
            if attempt == 0:
                print(f"Waiting for Windows to release handles on {source.name}.", flush=True)
            time.sleep(delays[attempt])
    require(not source.exists() and destination.is_dir(),
            f"Relocation did not hide {source.name}: {destination}")


def verify(archive: Path, workload: Path, scratch: Path) -> None:
    expected, name = archive.with_name(archive.name + ".sha256").read_text().split(maxsplit=1)
    require(name.strip() == archive.name and digest(archive) == expected, "Release checksum mismatch")
    engine = scratch / "Extracted Engine"
    engine.mkdir()
    with tarfile.open(archive, "r:gz") as package:
        package.extractall(engine, filter="data")

    os_env = os.environ.copy()
    env = os_env.copy()
    windows = os.name == "nt"
    platform = "windows" if windows else "linux"
    suffix = ".exe" if windows else ""
    if windows:
        # Windows os.environ is case-insensitive; its plain dict copy is not.
        windows_dir = Path(os.environ["SystemRoot"])
        env["PATH"] = os.pathsep.join(map(str, (windows_dir / "System32", windows_dir)))
    for variable in ("LD_LIBRARY_PATH", "LD_PRELOAD", "AE_PLUGIN_PATH"):
        env.pop(variable, None)

    neutral = scratch / "Unrelated Working Directory"
    neutral.mkdir()
    source = scratch / "Test Project"
    run(workload, "--create-smoke-fixture", source, cwd=neutral, env=os_env)
    # A known non-default startup level and an opt-in runtime plugin exercise the installed payload.
    alternate = "package-test.asset"
    shutil.copyfile(source / "content/main.asset", source / "content" / alternate)
    manifest = source / "sample.aeproject"
    project = json.loads(manifest.read_text(encoding="utf-8"))
    project["startupScenePath"] = alternate
    manifest.write_text(json.dumps(project), encoding="utf-8")
    (source / "Plugins").mkdir()
    (source / "Plugins/plugins.json").write_text('{"enabled":["ae.motionwarping"]}', encoding="utf-8")
    original = tree_hashes(source)

    runtime = engine / ("ae_runtime" + suffix)
    packer = engine / ("ae_pack" + suffix)
    run(engine / ("ae_editor" + suffix), "--bridge-stdio", cwd=neutral, env=env)
    legacy = scratch / "Legacy Cook"
    if windows:
        # Preserve coverage of the existing cook mode, independent of the new launcher format.
        run(packer, "--project", manifest, "--runtime", runtime, "--output", legacy,
            "--cook", "windows", cwd=neutral, env=env)
    game = scratch / "Exported Game"
    run(packer, "--project", manifest, "--runtime", runtime, "--output", game,
        "--desktop-game", cwd=neutral, env=env)
    require(tree_hashes(source) == original, "Export modified the project source")
    launcher_name = "Play-sample" + suffix
    require(digest(game / launcher_name) == digest(runtime), "Game launcher differs from the release runtime")
    require((game / "afterlight-game.boot").read_text() == "sample.aeproject", "Wrong launch descriptor")
    packaged = json.loads((game / "sample.aeproject").read_text(encoding="utf-8"))
    require(packaged["startupScenePath"] == alternate, "Wrong packaged startup level")
    require((game / "content" / alternate).is_file(), "The startup level was not packaged")
    require(not (game / "content/authoring.png").exists(), "A source-only asset was packaged")
    for stem in ("ae_editor", "ae_runtime", "ae_pack", "ae_asset_workload"):
        require(not (game / (stem + suffix)).exists(), f"Unexpected tool in export: {stem}")
    require(not (game / "prism_assets").exists(), "Unexpected editor assets")
    notice = Path("AfterlightNotices/THIRD_PARTY_NOTICES.md")
    require((engine / notice).is_file() and (game / notice).is_file()
            and tree_hashes(engine / notice.parent) == tree_hashes(game / notice.parent),
            "Standalone export did not preserve its installed engine notices")

    plugin_root = engine / "Plugins"
    shipped = sorted([*plugin_root.glob("*/*.aplug"), *plugin_root.glob("*/*.plugin")])
    require(bool(shipped), "No bundled plugins to exercise")
    for descriptor in shipped:
        metadata = json.loads(descriptor.read_text(encoding="utf-8"))
        relative = descriptor.relative_to(engine)
        exported = game / relative
        if metadata.get("editorOnly", False):
            require(not exported.parent.exists(), f"Editor plugin was exported: {relative}")
        else:
            library = metadata["libraries"][platform]
            require(digest(exported) == digest(descriptor), f"Plugin descriptor differs: {relative}")
            require(digest(exported.parent / library) == digest(descriptor.parent / library),
                    f"Runtime plugin differs: {relative}")

    relocate_directory(source, scratch / "Original Source Not Available")
    relocate_directory(engine, scratch / "Original Engine Not Available")
    relocated = scratch / "Relocated Standalone Game"
    relocate_directory(game, relocated)
    launcher = relocated / launcher_name
    if windows:
        run(legacy / "ae_runtime.exe", "--headless", "--project", legacy / "sample.aeproject",
            "--frames", "3", cwd=neutral, env=env)
    run(launcher, "--headless", "--frames", "3", cwd=neutral, env=env)
    log = relocated / "asset-workload/logs/ae_engine.log"
    require(any("EngineCore: plugin ae.motionwarping " in line and " loaded" in line
                for line in log.read_text(encoding="utf-8", errors="replace").splitlines()),
            "The opt-in runtime plugin did not load")

    # Negative test: success must depend on the packaged project, not a default/demo launch.
    (relocated / "afterlight-game.boot").unlink()
    output = run(launcher, "--headless", "--frames", "3", cwd=neutral, env=env, code=2)
    require("standalone launch descriptor is missing" in output, "Unexpected launch failure")
    print("Verified the relocated standalone game from the release archive.", flush=True)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--workload", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="afterlight-export-") as directory:
        verify(args.package.resolve(), args.workload.resolve(), Path(directory))


if __name__ == "__main__":
    main()
