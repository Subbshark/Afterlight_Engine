# macOS game export foundation

macOS is **not a supported Package Game target yet**. The portable cooker can
produce a macOS payload. A finished application additionally needs a real,
compatible macOS Afterlight runtime; this repository does not yet produce that
runtime or test its renderer on macOS. Do not create a template by renaming a
Linux executable or an iOS/Simulator build.

## Native template and bundle

A future native runtime build must publish a runtime-only template under
`Engine/Build/ExportTemplates/MacOS/<configuration>/`. It is a trusted engine
build artifact, not a project asset or an arbitrary downloaded folder. The
template contract is:

- `export-template.json`: schema `1`, bootProtocol `1`, kind
  `afterlight-game-runtime`, target `macos`, architecture `arm64` or
  `x86_64`, and engineVersion in the engine's full version format (for example
  `0.6.5+build.0`). This is a loader compatibility check, not artifact provenance.
- `ae_runtime`: native Mach-O game runtime, one standard CPU slice matched to
  the running Mac build; universal, Catalyst, iOS and Simulator templates are
  rejected. The runtime must use the macOS bundle boot path.
- `shaders/`: matching game shaders including `basic_3d.glsl`.
- Optional `Frameworks/`: flat, matching-CPU `.dylib` files with
  `@rpath/<name>` install names. Link the runtime with
  `@executable_path/../Frameworks` if it uses private dylibs. System imports
  must use standard Apple paths. The exporter rejects missing/transitively
  nonportable libraries, arbitrary search paths, and foreign platform code.
- Optional `Plugins/`: packaged runtime plugin descriptors, resources and
  `libraries.macos` dylibs. The exporter ships dylibs under
  `Contents/Frameworks`, and leaves intra-bundle relative links beside their
  resources; it excludes editor-only plugins and fails if required runtime
  plugins are missing. Native plugins must still pass engine/plugin ABI and
  launch checks.

The project needs a unique macOS application ID (for example
`com.studio.game`) and a numeric three-part version. Portable user data is not
supported for signed macOS bundles; saves, logs and caches live in the usual
per-user Application Support location. The app has an Info.plist, the game
binary in `Contents/MacOS`, and the saved/cooked project and shaders in
`Contents/Resources`. No editor or SDK goes into the output.

On a Mac, the backend ad-hoc signs private dylibs first and then the app, checks
the signature, and atomically publishes only to a new `.app`. It cannot
publish an app on Linux or Windows. Ad-hoc signing is for development on the
Mac, not Developer ID distribution, App Store submission, or notarization.
See Apple's [bundle layout](https://developer.apple.com/documentation/bundleresources/placing-content-in-a-bundle)
and [distribution signing](https://developer.apple.com/documentation/xcode/creating-distribution-signed-code-for-the-mac)
guides.

## Release gate

1. Build a native Afterlight runtime, packer, and runtime plugins with a supported
   Apple SDK. Bundle their full relocatable library closure, with matching
   shaders. Record exact runtime build provenance and CPU in the artifact.
2. Verify the exported `.app` with `plutil -lint` and
   `codesign --verify --deep --strict`. Test failure for wrong architecture,
   missing runtime, missing dependency, cancellation, and an existing output.
3. Move the real exported app into a new directory with the source project and
   engine tree unavailable. Launch from Finder on the intended Mac CPU and
   confirm the authored scene, UI/input, shaders, runtime plugins and persistent
   user data. A headless boot or a format fixture is not renderer verification.
4. Enable the editor target only after native artifact smoke and visible
   rendering pass. Distribution additionally needs an explicit Developer ID /
   App Store signing and verification flow and, where applicable, notarization.

## Native window prerequisite (developer only)

The project now has a narrow `AEWindowProbe` tool target. It uses Afterlight's
actual `WindowManager` and GLFW 3.4, not an independent pretend runtime. It
requires an Apple silicon Mac, macOS 13 or later, the active Apple Clang/SDK from
Xcode Command Line Tools, CMake, and a graphical session to test rendering. It
does no game export and carries no editor or plugin code.

```sh
test "$(uname -m)" = arm64
xcrun --sdk macosx --show-sdk-version
AEBT_WERROR=1 ./aebt build AEWindowProbe MacOS Debug -j 2
probe=.aebt/bin/MacOS/arm64/Debug/ae_window_probe
test "$(lipo -archs "$probe")" = arm64
otool -L "$probe"
"$probe"
"$probe" --check-runtime-shaders Engine/Runtime/RHI/Shader/built_in
"$probe" --check-original-shaders Engine/Runtime/RHI/Shader/built_in
```

Expected first-stage evidence: native arm64 Mach-O, system framework dependencies,
a real OpenGL window, a reported 4.1 context on Apple Silicon, and
`AE_WINDOW_FRAMEBUFFER_OK` after a pixel read from the rendered framebuffer.
The runtime-shader probe uses the shared translator to compile and link 11
GLSL 4.10 graphics programs, covering basic and textured meshes, game and
PRISM UI, Compatibility lighting (including opaque and UBO instancing
variants), shadow depth, fullscreen quad, sky and the CPU sprite fallback.
An exit code of `4` means a required source, stage or link failed. It does not
prove game rendering, material graphs, input or asset loading.

The last command is a **separate negative diagnostic for unmodified GLSL
sources**, not a test of a ported Afterlight shader translator. Its exit code
`4` indicates a source exceeds the reported GLSL version or failed compilation.
The version check does not trust a permissive driver to reject newer shaders.
GLSL 4.30 remains unchanged on Linux or Windows contexts that support it.

On [GitHub's standard arm64 macos-15 runner](https://docs.github.com/en/actions/reference/runners/github-hosted-runners),
use `runs-on: macos-15` and a checkout of the exact candidate SHA with
`permissions: contents: read` and a 15-minute timeout. Run the framebuffer
and translated shader checks, not the negative original-shader diagnostic.
This needs no credentials beyond
repository read. Separate compile/architecture from window evidence: if the
runner has no graphical session, run the pixel test on a logged-in Mac rather
than substituting a headless exit. Upload logs as private workflow artifacts if
needed; never publish a probe as an export template.

A real Mac renderer port still needs the engine GL header/proc-table include
surface, full renderer integration, camera/widget/asset coverage, and native
validation of CPU fallbacks where compute is absent. The shader manager
selects GLSL 4.10 for negotiated desktop GL 4.1/4.2, gates the built-in
early-fragment qualifier, and rejects compute stages in that mode. This does
not turn a newer renderer profile or custom shader into a compatible one;
the probe deliberately uses Compatibility program variants. Apple documents
[OpenGL 4.1 on Apple silicon](https://developer.apple.com/videos/play/wwdc2020/10631/).
For a later Vulkan/MoltenVK port, a dylib filename in the loader is not evidence
of portability extension support or a working renderer. Game plug-ins still
need native arm64 builds, relocatable dylib paths and runtime ABI verification.
The full AERuntime and editor export target remain disabled for macOS.
