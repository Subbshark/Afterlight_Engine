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
