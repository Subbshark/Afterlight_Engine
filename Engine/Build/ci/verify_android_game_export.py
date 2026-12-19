# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""CI gate: build and inspect authored Android packages using the distributed desktop engine."""

import argparse
import json
import os
import re
import tarfile
import tempfile
import zipfile
from pathlib import Path

from verify_desktop_export import digest, require, run, tree_hashes


def verify(archive: Path, workload: Path, scratch: Path, verify_bundle: bool = False) -> None:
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
    notice_path = "assets/AfterlightNotices/THIRD_PARTY_NOTICES.md"
    notice_source = template / notice_path
    require(notice_source.is_file(), "Android export template is missing runtime notices")
    notices = notice_source.read_bytes()
    require(bool(notices), "Android runtime notices are empty")
    args = ("--android-game", "--template", template, "--project", project_root / "sample.aeproject",
            "--output", output, "--application-id", "com.afterlight.ci.game", "--startup-level", "main.asset")
    run(pack, *args, cwd=scratch, env=env)
    apk = output / "Game-arm64-v8a.apk"
    require(apk.is_file(), "Desktop exporter did not publish the ARM64 game APK")
    require(tree_hashes(project_root) == source, "Android export modified the authoring project")
    with zipfile.ZipFile(apk) as package:
        names = set(package.namelist())
        require(package.read(notice_path) == notices, "APK changed or omitted runtime notices")
        native = "lib/arm64-v8a/libae_android.so"
        require({native, "assets/shaders/basic_3d.glsl", "assets/project-files.txt",
                 "assets/afterlight-cooked-game.required",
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

    if not verify_bundle:
        return
    bundletool = Path(env["AFTERLIGHT_BUNDLETOOL_JAR"])
    bundle_output = scratch / "bundle output"
    key = Path(env["ANDROID_USER_HOME"]) / "afterlight-test.keystore"
    key_before = digest(key)
    bundle_args = ("--android-aab", "--template", template, "--project", project_root / "sample.aeproject",
                   "--output", bundle_output, "--application-id", "com.afterlight.ci.bundle",
                   "--startup-level", "main.asset")
    run(pack, *bundle_args, cwd=scratch, env=env)
    bundle = bundle_output / "Game-arm64-v8a.aab"
    require(bundle.is_file(), "Desktop exporter did not publish the App Bundle")
    require(tree_hashes(project_root) == source and digest(key) == key_before,
            "Bundle export changed the source project or test key")
    with zipfile.ZipFile(bundle) as package:
        names = set(package.namelist())
        require(package.read("base/" + notice_path) == notices, "App Bundle changed or omitted runtime notices")
        require("base/manifest/AndroidManifest.xml" in names and "base/dex/classes.dex" in names
                and "base/lib/arm64-v8a/libae_android.so" in names and "base/resources.pb" in names,
                "Bundle is missing its manifest, Android code, native runtime or resources")
        require(not any(n.startswith("META-INF/") and n.endswith((".SF", ".RSA", ".DSA", ".EC"))
                        for n in names), "Bundle was unexpectedly signed")
        require(package.read("base/assets/project/content/main.asset") ==
                (project_root / "content" / "main.asset").read_bytes(), "Bundle level differs from the authored fixture")
    bt = ("-jar", bundletool)
    run(java, *bt, "validate", f"--bundle={bundle}", cwd=scratch, env=env)
    cfg = json.loads(run(java, *bt, "dump", "config", f"--bundle={bundle}", cwd=scratch, env=env))
    require(cfg["optimizations"]["uncompressNativeLibraries"]["alignment"] == "PAGE_ALIGNMENT_16K",
            "Bundle does not request 16 KiB native alignment")
    manifest = run(java, *bt, "dump", "manifest", f"--bundle={bundle}", "--module=base", cwd=scratch, env=env)
    require('package="com.afterlight.ci.bundle"' in manifest and 'android:targetSdkVersion="36"' in manifest,
            "Bundle must use the requested ID and target Android 36")
    devices = scratch / "arm64-api36.json"
    devices.write_text(json.dumps({"supportedAbis": ["arm64-v8a"], "supportedLocales": ["en"],
                                  "screenDensity": 420, "sdkVersion": 36}), encoding="utf-8")
    apk_set = scratch / "qa.apks"
    run(java, *bt, "build-apks", f"--bundle={bundle}", f"--output={apk_set}", f"--device-spec={devices}",
        f"--ks={key}", "--ks-key-alias=afterlight-test", "--ks-pass=pass:android", "--key-pass=pass:android",
        cwd=scratch, env=env)
    bundle_tools = sdk / "build-tools" / "36.0.0"
    split = scratch / "verify-split.apk"
    saw_native = False
    saw_notices = False
    with zipfile.ZipFile(apk_set) as split_archive:
        for name in split_archive.namelist():
            if not name.endswith(".apk"):
                continue
            split.write_bytes(split_archive.read(name))
            run(bundle_tools / ("zipalign" + suffix), "-c", "-P", "16", "4", split, cwd=scratch, env=env)
            run(java, "-jar", bundle_tools / "lib/apksigner.jar", "verify", split, cwd=scratch, env=env)
            with zipfile.ZipFile(split) as apk_zip:
                if notice_path in apk_zip.namelist():
                    saw_notices = True
                    require(apk_zip.read(notice_path) == notices, "APK split changed runtime notices")
                native = "lib/arm64-v8a/libae_android.so"
                if native in apk_zip.namelist():
                    saw_native = True
                    require(apk_zip.getinfo(native).compress_type == zipfile.ZIP_STORED, "Split runtime is compressed")
    require(saw_native, "No generated split contains the ARM64 runtime")
    require(saw_notices, "No generated split contains the runtime notices")
    before_bundle = tree_hashes(bundle_output)
    run(pack, *bundle_args, cwd=scratch, env=env, code=3)
    require(tree_hashes(bundle_output) == before_bundle, "Second export replaced an App Bundle")
    print("Android App Bundle passed API 36, authored content, unsigned output, and signed 16 KiB-aligned QA split checks.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--workload", type=Path, required=True)
    parser.add_argument("--verify-bundle", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ae-android-export-") as directory:
        verify(args.package.resolve(), args.workload.resolve(), Path(directory), args.verify_bundle)
