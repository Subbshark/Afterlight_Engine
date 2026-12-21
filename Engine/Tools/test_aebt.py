#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Unit tests for the platform rules in Engine/Tools/AEBT/aebt.py."""

import io
import os
import subprocess
import json
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent / "AEBT"))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Build" / "android"))

import aebt  # noqa: E402
import build_apk  # noqa: E402


class BuildCacheTest(unittest.TestCase):
    def test_object_requires_matching_command_and_dependency_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source, obj, deps = (root / name for name in ("mesh.cpp", "mesh.o", "mesh.d"))
            source.touch()
            obj.touch()
            deps.write_text(f"{obj}: {source}\n")
            cache = aebt.BuildCache(root / "cache.json")
            self.assertFalse(cache.is_action_up_to_date(obj, source, deps, "compile"))
            cache.record_action(obj, source, "compile")
            self.assertTrue(cache.is_action_up_to_date(obj, source, deps, "compile"))
            deps.unlink()
            self.assertFalse(cache.is_action_up_to_date(obj, source, deps, "compile"))


class SelectForPlatformTest(unittest.TestCase):
    ENTRIES = ["z", "linux:X11", "win:ole32", "android:log", "desktop:AE_HAS_DESKTOP_GL=1", "Internal/a:b.cpp"]

    def test_each_platform_keeps_its_own_entries(self) -> None:
        self.assertEqual(aebt.select_for_platform(self.ENTRIES, "Linux"),
                         ["z", "X11", "AE_HAS_DESKTOP_GL=1", "Internal/a:b.cpp"])
        self.assertEqual(aebt.select_for_platform(self.ENTRIES, "Windows"),
                         ["z", "ole32", "AE_HAS_DESKTOP_GL=1", "Internal/a:b.cpp"])
        self.assertEqual(aebt.select_for_platform(self.ENTRIES, "Android"), ["z", "log", "Internal/a:b.cpp"])

    def test_build_cs_reads_platform_rules(self) -> None:
        window = Path(__file__).resolve().parents[1] / "Runtime" / "Window" / "Window.Build.cs"
        linux = {p.name for p in aebt.CSharpParser.parse_build_cs(window, "Linux").source_files}
        android = {p.name for p in aebt.CSharpParser.parse_build_cs(window, "Android").source_files}
        self.assertIn("window_manager.cpp", linux)
        self.assertNotIn("android_window_manager.cpp", linux)
        self.assertIn("android_window_manager.cpp", android)
        self.assertNotIn("window_manager.cpp", android)


class MacOSWindowProbeToolchainTest(unittest.TestCase):
    def test_apple_fmt_cache_does_not_reuse_other_platform_headers(self) -> None:
        for platform in ("MacOS", "Linux", "Windows", "Android"):
            with self.subTest(platform=platform):
                tc = mock.Mock(is_macos=platform == "MacOS")
                expected = ("fmt-12.1.0", "12.1.0") if platform == "MacOS" else ("fmt", "11.0.2")
                self.assertEqual(aebt.EngineBuilder.fmt_dependency(tc), expected)

    def test_mac_selects_desktop_sources_and_frameworks_not_linux_libs(self) -> None:
        window = Path(__file__).resolve().parents[1] / "Runtime" / "Window" / "Window.Build.cs"
        module = aebt.CSharpParser.parse_build_cs(window, "MacOS")
        source_names = {p.name for p in module.source_files}
        self.assertIn("window_manager.cpp", source_names)
        self.assertNotIn("android_window_manager.cpp", source_names)
        self.assertNotIn("android_glfw.cpp", source_names)
        self.assertNotIn("android_activity.cpp", source_names)
        self.assertNotIn("X11", module.public_sys_libs)
        flags = aebt.system_link_flags(module.public_sys_libs, "MacOS")
        self.assertIn("OpenGL", flags)
        self.assertIn("Cocoa", flags)
        self.assertIn("IOKit", flags)
        self.assertIn("CoreFoundation", flags)
        self.assertIn("QuartzCore", flags)
        self.assertEqual(flags[::2], ["-framework"] * 5)
        self.assertEqual(aebt.system_link_flags(["GL", "X11"], "Linux"), ["-lGL", "-lX11"])

    def test_mac_does_not_fall_back_to_linux_or_intel_toolchains(self) -> None:
        for os_name, machine in (("linux", "aarch64"), ("darwin", "x86_64")):
            with (self.subTest(os_name=os_name, machine=machine),
                  mock.patch.object(aebt.sys, "platform", os_name),
                  mock.patch.object(aebt.host_platform, "machine", return_value=machine),
                  mock.patch.object(aebt.Toolchain, "_xcrun") as xcrun):
                with self.assertRaisesRegex(RuntimeError, "native Apple Silicon"):
                    aebt.Toolchain("MacOS")
                xcrun.assert_not_called()

    def test_mac_selects_native_sdk_and_architecture(self) -> None:
        with tempfile.TemporaryDirectory(prefix="mac sdk ") as temporary:
            sdk = Path(temporary) / "macOS SDK"
            (sdk / "System" / "Library" / "Frameworks" / "OpenGL.framework").mkdir(parents=True)
            cc, cxx, ar = (Path(temporary) / name for name in ("clang", "clang++", "ar"))
            with (mock.patch.object(aebt.sys, "platform", "darwin"),
                  mock.patch.object(aebt.host_platform, "machine", return_value="arm64"),
                  mock.patch.object(aebt.Toolchain, "_xcrun", side_effect=[sdk, cxx, cc, ar]) as xcrun):
                toolchain = aebt.Toolchain("MacOS")
            self.assertEqual(xcrun.call_args_list, [mock.call("--show-sdk-path"), mock.call("--find", "clang++"),
                                                    mock.call("--find", "clang"), mock.call("--find", "ar")])
            self.assertEqual(toolchain.output_dir, "MacOS/arm64")
            self.assertEqual(toolchain.target_flags, ["-arch", "arm64", "-isysroot", str(sdk),
                                                      "-mmacosx-version-min=13.0"])
            self.assertIn("-DCMAKE_OSX_ARCHITECTURES=arm64", toolchain.cmake_toolchain_args())
            self.assertIn(f"-DCMAKE_OSX_SYSROOT={sdk}", toolchain.cmake_toolchain_args())

    def test_probe_link_closure_excludes_full_runtime_and_editor(self) -> None:
        root = Path(__file__).resolve().parents[2]
        builder = aebt.EngineBuilder(root)
        builder.discover("MacOS")
        target = builder.targets[aebt.MACOS_WINDOW_PROBE]
        names = {m.name for m in builder.resolve_host_modules(target, white_box_tests=False)}
        self.assertEqual(names, {"WindowProbeApp", "Window", "Platform", "Input", "Events", "Logging", "Math", "RHIShaderDialect", "RHI"})
        with mock.patch.object(aebt, "Toolchain") as toolchain:
            with self.assertRaisesRegex(RuntimeError, "builds AEWindowProbe only"):
                builder.build_target("AERuntime", "MacOS")
            toolchain.assert_not_called()


class MacOSRuntimeDevTest(unittest.TestCase):
    def setUp(self):
        self.builder = aebt.EngineBuilder(Path(__file__).resolve().parents[2])
        self.builder.discover("MacOS")

    def test_opt_in_is_limited_to_debug_runtime_and_pack_before_toolchain_setup(self):
        for target, platform, configuration in (("AEditor", "MacOS", "Debug"),
                                                ("AERuntime", "MacOS", "Release"),
                                                ("AERuntime", "Linux", "Debug"),
                                                ("AEPack", "MacOS", "Release"),
                                                ("AEPack", "Linux", "Debug"),
                                                ("AEWindowProbe", "MacOS", "Debug")):
            with (self.subTest(target=target, platform=platform, configuration=configuration),
                  mock.patch.object(aebt, "Toolchain") as toolchain):
                with self.assertRaisesRegex(RuntimeError, "only for AERuntime or AEPack MacOS Debug"):
                    self.builder.build_target(target, platform, configuration, macos_runtime_dev=True)
                toolchain.assert_not_called()

    def test_opt_in_reaches_native_toolchain_without_enabling_production_rust(self):
        with (mock.patch.dict(os.environ, {"AEBT_REQUIRE_RUST": "0"}),
              mock.patch.object(aebt, "Toolchain", side_effect=RuntimeError("native toolchain reached")) as toolchain):
            with self.assertRaisesRegex(RuntimeError, "native toolchain reached"):
                self.builder.build_target("AERuntime", "MacOS", macos_runtime_dev=True)
            toolchain.assert_called_once_with("MacOS", macos_runtime_dev=True)
            toolchain.reset_mock()
            with self.assertRaisesRegex(RuntimeError, "native toolchain reached"):
                self.builder.build_target("AEPack", "MacOS", macos_runtime_dev=True)
            toolchain.assert_called_once_with("MacOS", macos_runtime_dev=True)
        with (mock.patch.dict(os.environ, {"AEBT_REQUIRE_RUST": "1"}),
              mock.patch.object(aebt, "Toolchain") as toolchain):
            with self.assertRaisesRegex(RuntimeError, "does not support AEBT_REQUIRE_RUST"):
                self.builder.build_target("AERuntime", "MacOS", macos_runtime_dev=True)
            toolchain.assert_not_called()

    def test_runtime_sdk_minimum_and_cache_cannot_contaminate_the_probe(self):
        with tempfile.TemporaryDirectory(prefix="mac sdk ") as temporary:
            sdk = Path(temporary)
            (sdk / "System/Library/Frameworks/OpenGL.framework").mkdir(parents=True)
            cc, cxx, ar = (sdk / name for name in ("clang", "clang++", "ar"))
            with (mock.patch.object(aebt.sys, "platform", "darwin"),
                  mock.patch.object(aebt.host_platform, "machine", return_value="arm64"),
                  mock.patch.object(aebt.Toolchain, "_xcrun", side_effect=[sdk, cxx, cc, ar])):
                toolchain = aebt.Toolchain("MacOS", macos_runtime_dev=True)
        self.assertEqual(toolchain.output_dir, "MacOS/arm64/runtime-dev")
        self.assertIn("-mmacosx-version-min=13.3", toolchain.target_flags)
        self.assertIn("-DCMAKE_OSX_DEPLOYMENT_TARGET=13.3", toolchain.cmake_toolchain_args())

    def test_runtime_builds_real_engine_modules_not_window_probe_or_editor(self):
        target = self.builder.targets["AERuntime"]
        names = {m.name for m in self.builder.resolve_host_modules(target, white_box_tests=False)}
        self.assertTrue({"EngineApp", "Engine", "Window", "RHIOpenGL", "Asset", "Pack", "Prism"} <= names)
        self.assertFalse({"WindowProbeApp", "EditorCore"} & names)

    def test_opted_in_packer_uses_native_pack_not_editor_or_runtime_entry_point(self):
        target = self.builder.targets["AEPack"]
        names = {m.name for m in self.builder.resolve_host_modules(target, white_box_tests=False)}
        self.assertTrue({"PackApp", "Pack", "Engine", "Asset"} <= names)
        self.assertFalse({"WindowProbeApp", "EditorCore", "EngineApp"} & names)


class PluginBoundaryTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="plugin sdk ")
        self.addCleanup(temp.cleanup)
        self.builder = aebt.EngineBuilder(Path(temp.name))
        self.root = self.builder.repo_root / "Engine"
        self.sdk = self.root / "PluginSDK" / "Expose"
        self.sdk.mkdir(parents=True)
        for name in ("ae_plugin_abi.h", "ae_plugin.hpp", "native_plugin_host.h"):
            (self.sdk / name).write_text("", encoding="utf-8")
        self.plugin = self.root / "Plugins" / "Example"
        self.plugin.mkdir(parents=True)
        (self.plugin / "Example.plugin").write_text("{}", encoding="utf-8")
        self.library = aebt.ModuleInfo("ExampleLibrary", self.plugin / "Library", "Plugin")
        self.core = aebt.ModuleInfo("ExampleCore", self.plugin / "Core", "PluginCore")
        self.builder.modules[self.core.name] = self.core
        self.library.public_includes = [self.sdk]
        self.library.private_deps = [self.core.name]
        self.core.public_includes = [self.core.directory / "Expose"]
        self.staged = self.builder.stage_plugin_sdk(self.builder.repo_root / ".aebt")

    def test_plugin_only_gets_staged_public_sdk_and_its_own_core(self):
        paths = self.builder.plugin_include_paths(self.library, self.staged)
        self.assertIn(self.staged, paths)
        self.assertNotIn(self.sdk, paths)
        self.assertIn(self.core.public_includes[0], paths)
        self.assertEqual({p.name for p in self.staged.iterdir()},
                         {"ae_plugin_abi.h", "ae_plugin.hpp"})

    def test_direct_editor_include_path_is_rejected(self):
        self.library.private_includes = [self.root / "Editor" / "EditorCore" / "Expose"]
        with self.assertRaisesRegex(RuntimeError, "outside its plugin and SDK"):
            self.builder.plugin_include_paths(self.library, self.staged)

    def test_transitive_engine_dependency_is_rejected(self):
        editor = aebt.ModuleInfo("EditorCore", self.root / "Editor" / "EditorCore")
        self.builder.modules[editor.name] = editor
        self.core.private_deps = [editor.name]
        with self.assertRaisesRegex(RuntimeError, "cannot depend on EditorCore"):
            self.builder.plugin_include_paths(self.library, self.staged)

    def test_game_cannot_link_plugin_core_but_white_box_tests_can(self):
        game = aebt.TargetInfo("Game", self.plugin / "Game.Target.cs")
        game.extra_modules = [self.core.name]
        with self.assertRaisesRegex(RuntimeError, "cannot link plugin module ExampleCore"):
            self.builder.resolve_host_modules(game, white_box_tests=False)
        tests = aebt.TargetInfo("AETests", self.plugin / "Tests.Target.cs", "Test")
        tests.extra_modules = [self.core.name]
        self.assertEqual(self.builder.resolve_host_modules(tests, white_box_tests=True), [self.core])

    def test_private_host_header_in_actual_dependency_file_is_rejected(self):
        src = self.library.directory / "entry.cpp"
        dep = self.plugin / "entry.d"
        quote = lambda p: p.as_posix().replace(" ", r"\ ")
        dep.write_text(f"entry.o: {quote(src)} {quote(self.staged / 'ae_plugin_abi.h')}\n", encoding="utf-8")
        self.builder.validate_plugin_compiler_deps(self.library, self.plugin, src, dep, self.staged)
        dep.write_text(f"entry.o: {quote(src)} {quote(self.sdk / 'native_plugin_host.h')}\n", encoding="utf-8")
        with self.assertRaisesRegex(RuntimeError, "must reach the engine via the PluginSDK"):
            self.builder.validate_plugin_compiler_deps(self.library, self.plugin, src, dep, self.staged)


class ShipPluginsTest(unittest.TestCase):
    def test_a_plugin_under_a_category_ships_flat_with_its_manifest_and_config(self) -> None:
        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw)
            plugin = root / "Engine" / "Plugins" / "Animation" / "Thing"
            (plugin / "Config").mkdir(parents=True)
            (plugin / "Source").mkdir()
            (plugin / "plugin.plugin").write_text("{}")
            (plugin / "Config" / "thing.json").write_text("{}")
            (plugin / "Source" / "code.cpp").write_text("")
            fixture = root / "Engine" / "Plugins" / "Tests" / "Fixtures" / "Bad"
            fixture.mkdir(parents=True)
            (fixture / "plugin.plugin").write_text("{}")
            builder = aebt.EngineBuilder.__new__(aebt.EngineBuilder)
            builder.repo_root = root
            binary = root / "bin"
            builder.ship_plugins(binary)
            self.assertTrue((binary / "Plugins" / "Thing" / "plugin.plugin").is_file())
            self.assertTrue((binary / "Plugins" / "Thing" / "Config" / "thing.json").is_file())
            self.assertFalse((binary / "Plugins" / "Thing" / "Source").exists(), "sources are not shipped")
            self.assertFalse((binary / "Plugins" / "Bad").exists(), "test fixtures are not shipped")


    def test_plugin_descriptor_is_shipped(self) -> None:
        with tempfile.TemporaryDirectory() as raw:
            root = Path(raw)
            plugin = root / "Engine" / "Plugins" / "Animation" / "PoseDrive"
            plugin.mkdir(parents=True)
            (plugin / "PoseDrive.plugin").write_text('{"id":"ae.posedrive"}')
            builder = aebt.EngineBuilder.__new__(aebt.EngineBuilder)
            builder.repo_root = root
            binary = root / "bin"
            builder.ship_plugins(binary)
            shipped = binary / "Plugins" / "PoseDrive" / "PoseDrive.plugin"
            self.assertTrue(shipped.is_file())
            self.assertFalse((shipped.parent / "plugin.plugin").exists())


class MotionRigBuildWiringTest(unittest.TestCase):
    def test_core_tests_discover_solver_tests_but_not_the_benchmark_main(self) -> None:
        module = Path(__file__).resolve().parents[1] / "Tests" / "CoreTests.Build.cs"
        for platform in ("Linux", "Windows"):
            source_names = {p.name for p in aebt.CSharpParser.parse_build_cs(module, platform).source_files}
            self.assertIn("motionrig_tests.cpp", source_names)
            self.assertNotIn("motionrig_benchmark.cpp", source_names)

    def test_manifest_names_match_link_outputs(self) -> None:
        plugin = Path(__file__).resolve().parents[1] / "Plugins" / "Animation" / "MotionRig"
        manifest = aebt.plugin_manifest(plugin)
        self.assertEqual(manifest, plugin / "MotionRig.plugin")
        libraries = json.loads(manifest.read_text(encoding="utf-8"))["libraries"]
        for platform in ("Linux", "Windows", "Android"):
            self.assertEqual(libraries[platform.lower()], aebt.plugin_library_filename("MotionRigLibrary", platform))


class AndroidPluginStagingTest(unittest.TestCase):
    @staticmethod
    def _write_plugin(root: Path, machine: int = 183) -> Path:
        plugin = root / "Plugins" / "PoseDrive"
        plugin.mkdir(parents=True)
        (plugin / "PoseDrive.plugin").write_text(
            '{"id":"ae.posedrive","libraries":{"android":"libPoseDriveLibrary.so"}}',
            encoding="utf-8",
        )
        header = bytearray(20)
        header[:4] = b"\x7fELF"
        header[4] = 2
        header[5] = 1
        header[18:20] = machine.to_bytes(2, "little")
        (plugin / "libPoseDriveLibrary.so").write_bytes(header)
        return plugin

    def test_stages_plugin_manifest_and_abi_matched_library(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            self._write_plugin(root)
            assets = root / "assets"
            assets.mkdir()
            names = build_apk.stage_plugins(root, assets, "arm64-v8a")
            self.assertEqual(names, ["PoseDrive/PoseDrive.plugin", "PoseDrive/libPoseDriveLibrary.so"])
            self.assertTrue((assets / "Plugins" / names[0]).is_file())
            self.assertTrue((assets / "Plugins" / names[1]).is_file())
            self.assertEqual(
                (assets / "plugins-files.txt").read_text(encoding="utf-8"),
                "\n".join(names) + "\n",
            )

    def test_rejects_plugin_library_for_another_android_abi(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            self._write_plugin(root, machine=62)
            assets = root / "assets"
            assets.mkdir()
            with self.assertRaisesRegex(RuntimeError, "does not match arm64-v8a"):
                build_apk.stage_plugins(root, assets, "arm64-v8a")


class PluginModuleTargetTest(unittest.TestCase):
    def test_android_in_process_editor_builds_standalone_plugins(self) -> None:
        from types import SimpleNamespace
        target = SimpleNamespace(name="AEditorAndroid", target_type="Program")
        toolchain = SimpleNamespace(is_android=True)
        self.assertTrue(aebt.should_build_plugin_modules(target, toolchain))

    def test_android_runtime_and_editor_programs_build_plugins(self) -> None:
        from types import SimpleNamespace
        toolchain = SimpleNamespace(is_android=True)
        for name in ("AEAndroid", "AEditorAndroid"):
            self.assertTrue(aebt.should_build_plugin_modules(
                SimpleNamespace(name=name, target_type="Program"), toolchain
            ))

    def test_desktop_game_editor_and_test_targets_build_plugins(self) -> None:
        from types import SimpleNamespace
        toolchain = SimpleNamespace(is_android=False)
        for kind in ("Game", "Editor", "Test"):
            self.assertTrue(aebt.should_build_plugin_modules(
                SimpleNamespace(name="Desktop", target_type=kind), toolchain
            ))

    def test_unrelated_program_targets_do_not_build_plugins(self) -> None:
        from types import SimpleNamespace
        for is_android in (False, True):
            self.assertFalse(aebt.should_build_plugin_modules(
                SimpleNamespace(name="AEPack", target_type="Program"),
                SimpleNamespace(is_android=is_android),
            ))


class NestedPluginModuleTest(unittest.TestCase):
    """A folder with a a .plugin descriptor is a plugin root: the module that contains it must not swallow it."""

    BUILD_CS = (
        "using AEBuildTool;\n"
        "public class {name}Module : ModuleRules\n"
        "{{\n"
        "    public {name}Module(ReadOnlyTargetRules Target) : base(Target)\n"
        "    {{\n"
        "        Type = ModuleType.StaticLibrary;\n"
        "    }}\n"
        "}}\n"
    )

    @staticmethod
    def _write(path: Path, text: str = "") -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def _make_tree(self, root: Path, with_marker: bool) -> tuple[Path, Path]:
        parent = root / "Parent"
        self._write(parent / "Parent.Build.cs", self.BUILD_CS.format(name="Parent"))
        self._write(parent / "Internal" / "parent.cpp")
        self._write(parent / "Expose" / "parent.h")
        plugin = parent / "Category" / "Plug"
        if with_marker:
            self._write(plugin / "plugin.plugin", "{}")
        child = plugin / "Modules" / "Runtime"
        self._write(child / "Child.Build.cs", self.BUILD_CS.format(name="Child"))
        self._write(child / "Internal" / "child.cpp")
        self._write(child / "Expose" / "child.h")
        return parent, child

    def test_parent_module_does_not_take_a_nested_plugins_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            parent, child = self._make_tree(Path(tmp), with_marker=True)
            parent_mod = aebt.CSharpParser.parse_build_cs(parent / "Parent.Build.cs")
            child_mod = aebt.CSharpParser.parse_build_cs(child / "Child.Build.cs")
            self.assertEqual({p.name for p in parent_mod.source_files}, {"parent.cpp"})
            self.assertEqual([p.parent.name for p in parent_mod.public_includes], ["Parent"])
            self.assertTrue(all(child.resolve() not in p.parents for p in parent_mod.public_includes + parent_mod.private_includes))
            self.assertEqual({p.name for p in child_mod.source_files}, {"child.cpp"})
            self.assertEqual({p.parent for p in child_mod.public_includes}, {child.resolve()})

    def test_module_under_symlinked_workspace_discovers_relative_sources(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            real = root / "real"
            real.mkdir()
            alias = root / "alias"
            try:
                alias.symlink_to(real, target_is_directory=True)
            except (OSError, NotImplementedError) as exc:
                self.skipTest(f"Directory links unavailable: {exc}")
            parent, _ = self._make_tree(real, with_marker=True)
            module = aebt.CSharpParser.parse_build_cs(alias / parent.name / "Parent.Build.cs")
            self.assertEqual(module.source_files, [(parent / "Internal" / "parent.cpp").resolve()])

    def test_without_a_plugin_json_a_parent_still_owns_everything_below_it(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            parent, _ = self._make_tree(Path(tmp), with_marker=False)
            parent_mod = aebt.CSharpParser.parse_build_cs(parent / "Parent.Build.cs")
            self.assertEqual({p.name for p in parent_mod.source_files}, {"parent.cpp", "child.cpp"})

    def test_a_module_inside_a_plugin_is_not_pruned_from_its_own_walk(self) -> None:
        self.assertFalse(aebt.is_nested_plugin_path(Path("/a/b"), Path("/a/b")))
        with tempfile.TemporaryDirectory() as tmp:
            _, child = self._make_tree(Path(tmp), with_marker=True)
            self.assertFalse(aebt.is_nested_plugin_path(child / "Internal", child))
            self.assertTrue(aebt.is_nested_plugin_path(child / "Internal", child.parents[2]))


class FindNdkTest(unittest.TestCase):
    def make_ndk(self, root: Path, revision: str) -> Path:
        ndk = root / revision
        ndk.mkdir(parents=True)
        (ndk / "source.properties").write_text(f"Pkg.Desc = Android NDK\nPkg.Revision = {revision}\n")
        return ndk

    def test_ignores_another_release_named_by_the_environment(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            other = self.make_ndk(Path(scratch) / "other", "27.3.13750724")
            sdk = Path(scratch) / "sdk"
            pinned = self.make_ndk(sdk / "ndk", aebt.ANDROID_NDK_VERSION)
            saved = dict(os.environ)
            try:
                os.environ.update(ANDROID_NDK_HOME=str(other), ANDROID_HOME=str(sdk))
                os.environ.pop("ANDROID_NDK_ROOT", None)
                os.environ.pop("ANDROID_SDK_ROOT", None)
                self.assertEqual(aebt.Toolchain._find_ndk(), pinned)
                os.environ["ANDROID_HOME"] = str(Path(scratch) / "empty")
                with self.assertRaises(RuntimeError):
                    aebt.Toolchain._find_ndk()
            finally:
                os.environ.clear()
                os.environ.update(saved)


class GuiAppTargetTest(unittest.TestCase):
    def test_gui_targets_opt_into_windows_subsystem(self) -> None:
        targets_dir = Path(__file__).resolve().parents[1] / "Source" / "Targets"
        for gui_target in ("AEditor", "AERuntime"):
            info = aebt.CSharpParser.parse_target_cs(targets_dir / f"{gui_target}.Target.cs")
            self.assertTrue(info.is_gui_app, f"{gui_target}.Target.cs should set IsGuiApp = true")
        for cli_target in ("AEPack", "AEAssetWorkload"):
            info = aebt.CSharpParser.parse_target_cs(targets_dir / f"{cli_target}.Target.cs")
            self.assertFalse(info.is_gui_app, f"{cli_target}.Target.cs must stay a console tool")


class GitClonePublicTest(unittest.TestCase):
    def test_clears_github_extraheader_and_runs_in_tempdir(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            dest = Path(scratch) / "googletest"
            with mock.patch.object(aebt.subprocess, "run") as run_mock:
                aebt.git_clone_public("https://github.com/google/googletest.git", "v1.15.2", dest)
            run_mock.assert_called_once()
            args, kwargs = run_mock.call_args
            cmd = args[0]
            self.assertIn("http.https://github.com/.extraheader=", cmd)
            self.assertIn("credential.helper=", cmd)
            self.assertEqual(kwargs["cwd"], tempfile.gettempdir())
            self.assertEqual(kwargs["env"]["GIT_TERMINAL_PROMPT"], "0")

    def test_falls_back_to_github_tag_tarball_on_clone_403(self) -> None:
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w:gz") as tar:
            payload = b"#pragma once\n"
            info = tarfile.TarInfo("googletest-1.15.2/googletest/include/gtest/gtest.h")
            info.size = len(payload)
            tar.addfile(info, io.BytesIO(payload))
        tar_bytes = buf.getvalue()

        class FakeResponse(io.BytesIO):
            def __enter__(self):
                return self

            def __exit__(self, *exc):
                self.close()

        with tempfile.TemporaryDirectory() as scratch:
            dest = Path(scratch) / "googletest"
            err = subprocess.CalledProcessError(128, ["git", "clone"])
            with mock.patch.object(aebt.subprocess, "run", side_effect=err), \
                 mock.patch.object(aebt.urllib.request, "urlopen", return_value=FakeResponse(tar_bytes)) as open_mock:
                aebt.git_clone_public("https://github.com/google/googletest.git", "v1.15.2", dest, retries=2)
            req = open_mock.call_args[0][0]
            self.assertEqual(req.full_url, "https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz")
            self.assertTrue((dest / "googletest" / "include" / "gtest" / "gtest.h").is_file())


if __name__ == "__main__":
    unittest.main()
