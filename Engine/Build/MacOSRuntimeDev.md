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
library dependencies only, and that the loader reaches the CLI. The 13.3 floor
is for the runtime's floating-point `<charconv>` use; the standalone window
probe retains its existing 13.0 build floor. See [Apple's C++ availability
table](https://developer.apple.com/xcode/cpp/).

A green workflow says nothing about a visible frame or an authored game.
Next verify a real saved level with a bounded headless launch and then a
visible OpenGL Compatibility run, checking meshes, materials, HUD, input,
audio and saves. Before enabling export, build the native packer and any
required Mach-O plugins, and validate a relocated signed .app launched from
Finder. Do not point the export template registry at the developer binary.
See the [macOS export release gate](MacOS.md).
