# Level Bookmarks

Enable **Level Bookmarks** in **Window → Plugins**. In the Level viewport, click the camera icon beside Level Diff, or choose **Tools → Level Bookmarks**. On narrow layouts the toolbar hides the text label.

1. Open a saved Level in Edit mode. Frame the shot, enter a unique name, and press Enter or **Save View**.
2. Search by part of the name. Press Enter in search to recall the selected result. In the list, use the arrow keys and Enter, double-click a row, or click **Restore**.
3. Select a bookmark and choose **Rename** to edit its name in the top field. Press Enter or **Apply**. **Delete** shows the selected name and requires **Confirm Delete**. **Cancel** leaves it unchanged.

A bookmark holds the editor camera's orbit target, yaw, pitch, distance, vertical field of view, projection and axis facing. Orbiting out of an automatic axis view returns to perspective. Explicit orthographic mode stays orthographic. The current viewport size determines the aspect ratio. The existing numeric shortcuts still use their separate session slots.

Only the live Level viewport is supported. Camera preview, flight transitions and Play are unavailable. A Level must have loaded or saved successfully and its file must still exist. You can bookmark a dirty Level without saving its edits. Restoring a view never opens a different Level.

## Personal storage

The plugin uses **Afterlight/LevelBookmarks** under the platform's per-user data root (normally XDG_DATA_HOME or ~/.local/share on Linux and LOCALAPPDATA on Windows). There is no project or portable-save fallback. The editor's usual plugin enablement is separate from the bookmark files.

The key combines the canonical project file and saved Level paths. Standalone `--scene` sessions use the editor's working directory, which owns the standalone asset registry, in place of a project file. Moving or renaming either path starts a separate list. Reusing both paths reuses the list. A filename hash locates the JSON file and both paths are checked inside it.

Each Level can have 64 names of up to 80 UTF-8 bytes each. Search and uniqueness ignore ASCII case. Files are limited to 64 KiB. Invalid or unreadable files are left alone. Close the panel, back up and repair or move the affected JSON file, then reopen the panel. A failed write leaves the current list intact. Writes check for an intervening change and replace the file via a temporary sibling. Avoid simultaneous edits from multiple editor processes.

## Verification

After AEBT prepares the JSON dependency, run `python3 Engine/Plugins/Editor/LevelBookmarks/Tests/run_smoke.py` from the repository root.

For a native check, record hashes of two saved Levels and the project registry. Save an off-axis perspective close-up and a Top view. Close and restart the editor, recall each, wait for several frames and compare framing and the toolbar label. Check that orbiting out of the recalled automatic Top view returns to perspective. During Camera3D preview and its fly-out, recall must be unavailable. Open the second Level and check its separate list. Recheck all three hashes.
