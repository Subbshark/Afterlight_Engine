# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""CI gate: build and inspect an authored ARM64 test APK using the distributed desktop engine."""

import argparse
import os
import re
import tarfile
import tempfile
import zipfile
from pathlib import Path

from verify_desktop_export import digest, require, run, tree_hashes


def verify(archive: Path, workload: Path, scratch: Path) -> None:
    expected = archive.with_name(archive.name + ".sha256").read_text().split()[0]
    require(digest(archive) == expected, "Desktop engine archive checksum differs")
    installed = scratch / "installed engine"
    installed.mkdir()
    with tarfile.open(archive, "r:gz") as tar:
        tar.extractall(installed, filter="data")
    env = dict(os.environ)
    env["ANDROID_USER_HOME"] = str(scratch / "android config")
    sdk = Path(env.get("ANDROID_HOME") or env.get("ANDROID_SDK_ROOT") or "")
    tools = sdk / "build-tools" / "35.0.0"
    suffix = ".exe" if os.name == "nt" else ""
    if os.name == "nt":
        env["PATH"] = str(installed) + os.pathsep + env.get("PATH", "")
    project_root = scratch / "authoring project"
    output = scratch / "game output"
    run(workload, "--create-smoke-fixture", project_root, cwd=scratch, env=env)
    source = tree_hashes(project_root)
    pack = installed / ("ae_pack" + suffix)
    template = installed / "ExportTemplates" / "android-arm64-v8a"
    args = ("--android-game", "--template", template, "--project", project_root / "sample.aeproject",
            "--output", output, "--application-id", "com.afterlight.ci.game", "--startup-level", "main.asset")
    run(pack, *args, cwd=scratch, env=env)
    apk = output / "Game-arm64-v8a.apk"
    require(apk.is_file(), "Desktop exporter did not publish the ARM64 game APK")
    require(tree_hashes(project_root) == source, "Android export modified the authoring project")
    with zipfile.ZipFile(apk) as package:
        names = set(package.namelist())
        native = "lib/arm64-v8a/libae_android.so"
        require({native, "assets/shaders/basic_3d.glsl", "assets/project-files.txt",
                 "assets/project/sample.aeproject", "assets/project/content/main.asset",
                 "assets/project-content.sha256"}.issubset(names), "APK is missing native runtime or authored project")
        require(package.getinfo(native).compress_type == zipfile.ZIP_STORED, "ELF is compressed in the APK")
        require(package.read("assets/project/content/main.asset") ==
                (project_root / "content" / "main.asset").read_bytes(), "APK level is not the authored fixture")
        require("assets/project/content/authoring.png" not in names, "APK includes authoring-only content")
        require(not any("ae_editor" in name or name.startswith("lib/x86") for name in names),
                "APK includes an editor binary or the wrong ABI")
    run(tools / ("zipalign" + suffix), "-c", "-P", "16", "4", apk, cwd=scratch, env=env)
    badging = run(tools / ("aapt2" + suffix), "dump", "badging", apk, cwd=scratch, env=env)
    require(re.search(r"^package: name='com\.afterlight\.ci\.game'", badging, re.MULTILINE) is not None,
            "APK does not use the requested application ID")
    require("android.permission.MANAGE_EXTERNAL_STORAGE" not in badging, "APK uses an unnecessary storage permission")
    java_home = env.get("JAVA_HOME")
    if java_home:
        java = Path(java_home) / "bin" / ("java" + suffix)
    else:
        java = Path("java" + suffix)
    run(java, "-jar", tools / "lib/apksigner.jar", "verify", "--print-certs", apk, cwd=scratch, env=env)
    before = tree_hashes(output)
    run(pack, *args, cwd=scratch, env=env, code=3)
    require(tree_hashes(output) == before, "Second export replaced an existing APK")
    print("Android test APK passed authored-content, app ID, signature, alignment and no-overwrite checks.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--workload", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ae-android-export-") as directory:
        verify(args.package.resolve(), args.workload.resolve(), Path(directory))
