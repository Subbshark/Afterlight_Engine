# Package a desktop game

Open a saved project in the desktop editor and choose **File → Package Game**.
The editor selects the native desktop target. Choose the startup level and a destination outside
the project and engine directories, and select **Package Game**. The destination is a
new folder; an existing export is never overwritten. **Run Game** starts the
packaged launcher. **Open Folder** opens the folder you can move or share. Keep
the launcher and its neighboring files together.

- Windows packages Windows games on Windows; Linux packages Linux games on Linux.
  The export uses the native runtime shipped alongside the editor, not a compiler
  for other operating systems. Platform graphics drivers and the distribution's
  system runtime are still required.
- The optional startup level selection changes only the exported project manifest.
  Packaging reads saved assets, not the editor's unsaved Play state.
- An export contains the cooked project, native game launcher, bundled shaders,
  and runtime dependencies from the engine layout. No editor installation or copy
  of the source project is needed to launch it.
- Android, macOS, and iOS are not supported by this desktop export. An Afterlight
  engine package for the Hub is also not a standalone game export.

For CI or command-line integrations, the same backend is available via
`ae_pack --project project.aeproject --runtime <installed ae_runtime> --output <new-folder> --desktop-game`.
Keep other packer modes separate: `--cook` selects an asset-cooking profile, not
another target runtime. To smoke-test an exported game, move the entire output,
make the source unavailable and launch the game from the moved folder. A
headless run confirms startup and dependency resolution, not visual correctness.
