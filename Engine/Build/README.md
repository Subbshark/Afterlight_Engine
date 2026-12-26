# Engine/Build

The game packaging source lives here. `Editor/` contains the Package Game window
and options; `Pack/` contains the native cooker, packagers and launcher support;
`android/` and `ios/` contain platform exporters and their tests; `ci/` contains
package verification. See [desktop packaging](PackageGame.md) for the workflow.

## Upgrade formats without a new project

Close the editor before running an upgrade. Preview the exact files and references
that will change:

```sh
python3 Engine/Build/migrate_project_formats.py --project /path/to/Game.aeproject --plan
```

To verify the result, stage a copy into a new sibling folder:

```sh
python3 Engine/Build/migrate_project_formats.py --project /path/to/Game.aeproject --output /path/to/Game-upgraded
```

Open the staged copy's original-named .aeproject with the new editor. It retains
the project ID, GUIDs and payloads; path-bearing metadata is adjusted. No project
is recreated, no original files are renamed or deleted, and the copy is not
automatically registered in the Hub. Generic assets without a typed replacement
remain unchanged. The planner stops for ambiguous paths, collisions and detected
references in source files that it cannot safely rewrite. Keep the original
until Play and export pass. Repository metadata and build outputs in .git and
.aebt are not copied.

## Shared export templates bundle

Install one `afterlight-export-templates-<engine-version>.atemp` from the
**Unified export templates bundle** CI artifact or the matching development
release. A bundle is already a ZIP. Do not extract it, and do not download the
engine packages again just to get templates.

1. Open a project in the Windows or Linux editor.
2. Choose **File → Package Game → Install Export Templates…** and select the bundle.
3. Pick the target and package the game normally. The editor finds the installed
   templates automatically. Existing bundled runtimes remain a fallback.

The one package contains Windows x64, Linux x86-64, and Android ARM64 game
runtimes and export files, not editors or games. Desktop exports still run on
their native host; installing the bundle does not enable cross-desktop exports.
Android still needs its platform tools. macOS and iOS are unavailable and are
not included. The installer uses a per-user location and checks the exact
engine version before activation. The same installer is available as
`ae_pack --install-export-templates <file.atemp>`.

## Source build staging

`ExportTemplates/` below is a generated staging folder, not committed source.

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
the separate destination for the finished game. Android uses its own kit,
now distributed in the same shared bundle as the desktop templates.

## Android ARM64

The optional kit lives at `Engine/Build/ExportTemplates/android-arm64-v8a/`
for a checkout, or `ExportTemplates/android-arm64-v8a/` beside an installed
desktop editor. CI stages it from the Android runtime built in the same
workflow and includes it in the desktop test archives. The SDK, JDK, Python
and debug key are not bundled with the kit.

On Windows or Linux, open a saved project and choose **File → Package Game →
Android**. Select the output that matches your goal:

- **Test APK** produces a locally test-signed, installable ARM64 APK. Use
  Python 3.10+, JDK 17, SDK Platform 35 and Build Tools 35.0.0.
- **App Bundle (unsigned .aab)** uses SDK Platform 36, Build Tools 36.0.0 and
  bundletool. See the [App Bundle guide](AndroidAppBundle.md). It cannot be
  sideloaded, and the editor does not production-sign or upload it.

Set `ANDROID_HOME` and restart the editor if you change its environment. Use
**Refresh** after installing a kit. Both formats use your saved Android
application ID or a project-specific test ID. The completed game goes in
your selected **Output Folder**, not inside the template staging folder.

## Apple platforms

The asset cooker supports distinct macOS and iOS payloads. This does not make
a native app: packaging needs a matching macOS/iOS runtime, Apple tooling
and applicable signing. The editor keeps these targets unavailable until
there is a native Afterlight runtime and an end-to-end launch test. See
[the iOS exporter contract](ios/README.md) for the Xcode handoff.

### macOS graphical prerequisite

The hosted PR job always builds the native Apple Silicon window probe. If an
independent AppKit check reports that the runner cannot select an accelerated
OpenGL 4.1 pixel format, the job reports **graphics not tested**, not a rendering
pass. Unexpected probe errors still fail CI. A manual workflow dispatch requires
graphics and fails if the host cannot run the check.

On a graphical Apple Silicon Mac, from the source root, run:

```sh
./aebt build AEWindowProbe MacOS Debug
.aebt/bin/MacOS/arm64/Debug/ae_window_probe \
  --check-runtime-shaders Engine/Runtime/RHI/Shader/built_in
```

Require `AE_WINDOW_FRAMEBUFFER_OK` and
`AE_GL410_COMPATIBILITY_SHADER_PROGRAMS_OK` from that run. These are prerequisites,
not evidence that an exported game is ready to ship.
