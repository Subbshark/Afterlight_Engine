# Experimental macOS runtime compile

This is a native Apple Silicon **Debug developer build**, not an editor,
packager, export template, or game verification. It does not build Rust or
ship runtime plugins. The plugin host stays linked into the runtime.

Use a native Apple Silicon Mac with an active Xcode SDK and CMake:

```sh
./aebt build AERuntime MacOS Debug --macos-runtime-dev -j 2
runtime=.aebt/bin/MacOS/arm64/runtime-dev/Debug/ae_runtime
lipo -archs "$runtime"
vtool -show-build "$runtime"
otool -L "$runtime"
"$runtime" --help
```

The workflow **macOS experimental runtime compile** runs this lane for the
candidate commit. It checks arm64 Mach-O, a macOS 13.3 deployment target, system
library dependencies only, and that the loader reaches the CLI. The standalone
window probe retains its existing 13.0 build floor.

The guarded runtime uses the header-only
[fast_float v8.3.3](https://github.com/fastfloat/fast_float/tree/v8.3.3) decimal
parser so floating-point parsing does not import libc++ symbols that require
macOS 26. CI checks the pinned source archive and compiles a parser probe at
the 13.3 target. This adds no dynamic library. The dependency includes a
[Boost Software License](https://github.com/fastfloat/fast_float/blob/v8.3.3/LICENSE-BOOST);
include its notice when distributing a future runtime package.

macOS AEBT uses the header-only [fmt 12.1.0](https://github.com/fmtlib/fmt/tree/12.1.0)
for compatibility with recent Apple Clang. CI checks the source archive
checksum and compiles and runs the engine logging fallback at 13.3 before
the full build. Other platforms keep their existing fmt version.

A green workflow says nothing about a visible frame or an authored game.
Next verify a real saved level with a bounded headless launch and then a
visible OpenGL Compatibility run, checking meshes, materials, HUD, input,
audio and saves. Before enabling export, build the native packer and any
required Mach-O plugins, and validate a relocated signed .app launched from
Finder. Do not point the export template registry at the developer binary.
See the [macOS export release gate](MacOS.md).
