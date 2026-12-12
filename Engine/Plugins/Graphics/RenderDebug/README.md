# Render Debug Panel

A read-only panel for the PRISM Level Viewport. It does not change renderer settings, save project data or add render passes. Experimental and off by default.

## Try it on Windows

1. Run `aebt.bat build AEditor Windows Debug` in the engine's configured build environment.
2. Launch `.aebt/bin/Windows/Debug/ae_editor.exe` with a disposable project. Enable **Render Debug Panel** in the editor's Plugins manager and restart if prompted.
3. Open **Window → Render Debug**. Compare the active backend with the editor log and the requested and effective profiles with the project settings. Refresh after opening or resizing the Level Viewport. The size is the composited viewport target, not the internal 3D render resolution.
4. The panel samples four times a second while **Auto-refresh** is on. Switch away from the Level Viewport and let a few frames elapse: the panel should say **Waiting for a frame** rather than show stale dimensions. Turn Auto-refresh off to freeze the snapshot, or select **Refresh now** to sample once. A received texture is not proof that the GPU presented a visible scene.
5. Close and reopen the panel, then disable the plugin and restart if prompted. The menu and panel should no longer be present.

If the engine doesn't offer the SDK service, the panel says diagnostics are unavailable. A profile fallback reason is shown only when the renderer provides one; the backend selection is reported separately.

**CPU Render** measures the elapsed wall time inside the Level Viewport render call for the latest successful frame, including any blocking by the graphics driver. It is not GPU execution time, total editor frame time, or frame rate. The reading clears when no fresh frame is available or when the editor uses the original diagnostics snapshot.

## Regression smoke test

Run `python3 Engine/Plugins/Graphics/RenderDebug/Tests/run_smoke.py` with a C++23 compiler (GCC by default; set `CXX` to override). Ubuntu CI runs this before the full build. It exercises the real plugin entry point with a fake renderer/SDK host: rate limiting, stale readouts, pause/manual refresh, and callbacks after window close/reopen. It does not replace a graphical editor check.

On Windows, the CI job runs the same checks against the DLL built and staged by AEBT. To repeat it in the UCRT64 build shell after a Debug build, run `python Engine/Plugins/Graphics/RenderDebug/Tests/run_smoke.py --windows-dll .aebt/bin/Windows/Debug/Plugins/RenderDebug/RenderDebugLibrary.dll`.
