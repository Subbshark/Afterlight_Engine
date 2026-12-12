# Render Debug Panel

A read-only panel for the PRISM Level Viewport. It does not change renderer settings, save project data or add render passes. Experimental and off by default.

## Try it on Windows

1. Run `aebt.bat build AEditor Windows Debug` in the engine's configured build environment.
2. Launch `.aebt/bin/Windows/Debug/ae_editor.exe` with a disposable project. Enable **Render Debug Panel** in the editor's Plugins manager and restart if prompted.
3. Open **Window → Render Debug**. Compare the active backend with the editor log and the requested and effective profiles with the project settings. Refresh after opening or resizing the Level Viewport. The size is the composited viewport target, not the internal 3D render resolution.
4. Close or switch away from the Level Viewport, let a few frames elapse, and refresh. The panel should say **No frame yet** rather than show stale dimensions. A received texture is not proof that the GPU presented a visible scene.
5. Close and reopen the panel, then disable the plugin and restart if prompted. The menu and panel should no longer be present.

If the engine doesn't offer the SDK service, the panel says diagnostics are unavailable. A profile fallback reason is shown only when the renderer provides one; the backend selection is reported separately.
