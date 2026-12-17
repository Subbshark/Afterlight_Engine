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
