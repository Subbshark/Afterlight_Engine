# Engine/Build

Generated desktop game export templates are staged here after building `AERuntime`:

| Build | Template directory |
| --- | --- |
| `./aebt build AERuntime Linux Release` | `Engine/Build/ExportTemplates/Linux/Release/` |
| `./aebt build AERuntime Windows Release` | `Engine/Build/ExportTemplates/Windows/Release/` |

Use `Debug` in both places for a Debug build. Output is ignored by Git.
The template contains the game runtime, shaders, runtime plugins and bundled
dependencies, not the editor or any game project. Compiler outputs remain in
`.aebt/bin`. On Linux, install `patchelf` to make the bundled library paths
relative when exporting to another machine, as in CI.

A source-build editor tries the matching platform and build configuration in
this directory. Installed builds still use the runtime and data distributed next
to the editor, and don't require the source tree. **File → Package Game** shows
the separate destination for the finished game. Android is not a desktop export
template.

## Android ARM64

The optional kit lives at `Engine/Build/ExportTemplates/android-arm64-v8a/`
for a checkout, or `ExportTemplates/android-arm64-v8a/` beside an installed
desktop editor. CI stages it from the Android runtime built in the same
workflow and includes it in the desktop test archives. The SDK, JDK, Python
and debug key are not bundled with the kit.

On Windows or Linux, open a saved project and choose **File → Package Game →
Android**. Install Python 3.10+, JDK 17, and Android SDK Platform 35 plus
Build Tools 35.0.0. Set `ANDROID_HOME` to that SDK and restart the editor if
you changed its environment. Use **Refresh** after installing a kit. The
app uses the saved Android application ID in Project Settings or a
project-specific test ID. The output is a signed ARM64 **test APK** in a
new folder, not a Play Store AAB. The editor does not install it on a
device or upload it.

## Apple platforms

The asset cooker supports distinct macOS and iOS payloads. This does not make
a native app: packaging needs a matching macOS/iOS runtime, Apple tooling
and applicable signing. The editor keeps these targets unavailable until
there is a native Afterlight runtime and an end-to-end launch test. See
[the iOS exporter contract](../Tools/ios/README.md) for the Xcode handoff.
