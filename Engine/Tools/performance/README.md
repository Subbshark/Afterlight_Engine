# Process performance measurements

Linux process runtime and peak resident memory, measured separately for each run with wait4.
This measures startup, the requested workload and shutdown together. It does not measure
frame-time percentiles, GPU memory, Android performance, or readiness for 3 GB devices.
Use a fixed workload and the same build, machine and settings when comparing reports.
Inherited child-process output stays in the caller's terminal; JSON contains no environment dump.

```sh
python3 Engine/Tools/performance/measure_process.py --runs 3 --timeout 60 --output /tmp/editor-process.json -- build/Engine/App/ae_editor --headless --frames 300
python3 -m unittest discover -s Engine/Tools/performance -p 'test_*.py'
```

An optional `--max-peak-mib` rejects a run whose peak process RSS exceeds a chosen budget.
There is deliberately no default device budget: available application memory is not the
same as total device RAM. Timeout, a failed child, or exceeding the budget produces exit
code 1 and a failed report. All processes in the workload's process group are stopped at
completion or timeout. Do not use this tool for workloads that deliberately daemonize.

## Frame-time percentiles

`frame_report.py` measures frame time rather than process runtime. The engine writes one CSV
row per frame when `AE_FRAME_TRACE` names a path (bounded by `AE_FRAME_TRACE_MAX`, default
20000 rows, written once at shutdown); the tool runs the command, collects those rows and
reports p50/p95/p99, 1% low FPS and hitches over 2x the median. The FPS and hitch gates
use raw monotonic intervals between frame starts, including pacing and waits; the first frame
has no interval. The separate `frame_ms` and update/late update/render data measure CPU-side
work. Neither is a hardware GPU or display-present timestamp. Older traces still report work
times but cannot pass interval gates. Pooled percentiles are descriptive; each repetition
must pass any requested budget independently and have at least 100 measured intervals
(configurable with `--min-interval-samples`).

```sh
python3 Engine/Tools/performance/frame_report.py --runs 3 --warmup-frames 60 --min-fps 60 \
  --output /tmp/frame-time.json -- build/Engine/App/ae_runtime --headless --frames 1200
python3 Engine/Tools/performance/frame_report.py --runs 1 --output /tmp/after.json \
  --workload floor-cube-mobile-gl-957x288 --baseline /tmp/before.json --max-regression-percent 10 -- <command>
```

`--warmup-frames` drops startup frames (shader compilation, asset streaming) so the percentiles
describe steady state. Before comparing, first generate a passing reference with the same
`--workload` and no `--baseline`. Use a workload name including the scene, verified effective
profile, backend and viewport dimensions. A different name, platform, invalid baseline or a
legacy report cannot pass the regression gate. Each new run is checked against the
slowest matching baseline p95 and p99 across its runs, not a pooled percentile. The name is supplied by the test runner, not
auto-detected. Compare reports from the same build configuration and machine;
the null render device measures CPU frame cost only and software GL measures neither GPU nor
device behaviour.

For a sustained run, set `--min-sample-seconds` to require measured coverage after warmup.
This gate fails if the trace reaches the capture cap, since it may have missed the end of
the run. At 60 intervals per second, 15 minutes is about 54,000 rows plus warmup and
headroom; increase `--maximum-frames` accordingly. Use actual presentation timestamps
and device thermal information for an on-phone sustained release claim.

## Comparing the Level viewport on Compatibility, Mobile, and Forward+

Generate identical asset-free Level fixtures for each renderer. Use `one-cube` → `two-cubes` →
`one-cube` on the same build and device to test the cost of adding an identical small mesh.
The reference cube, default camera, preview lighting, and project settings stay fixed.
Use `floor-cube` separately to test larger screen coverage, and `empty` to establish the
viewport's idle cost. Do not mistake the cost of filling pixels with a floor for a cost per mesh:

```sh
python3 Engine/Tools/performance/prepare_viewport_fixture.py \
  --engine-manifest /path/to/staged/engine.json --profile mobile --scene floor-cube \
  --output /tmp/viewport-mobile
# Starts the matching editor with /tmp/viewport-mobile/viewport.aeproject.
```

To reproduce a single large mesh, use `--scene flat-box` (one cube scaled to 100 × 0 × 100).
Compare it with `flat-plane` (one plane, same scale) and `thin-box` (100 × 0.1 × 100).
All three keep the top at y = 0. Use `empty` and `one-cube` as controls. Open a fresh copy
for each run because the editor consumes the starter file when it saves the first Level.

On a phone, close the Profiler and select **Preview > Render profiling > Measure 8 s**
in the Level editor. After a two-second lead-in, the editor samples frame-start intervals
for eight seconds. Repeat one action continuously until the result appears. Run idle,
orbit, thumb pad movement, box selection and divider dragging separately. Reopen Preview
for the effective profile, FPS, p50/p95/p99 intervals, mean Level CPU wall time (including
driver waits), and the number of reused frames. The last frame shows target size, display
rate when available, mesh and primitive draws, triangles and selected scene passes.
A reused frame has zero scene draws. The shell still handles UI, camera input and gizmos.

### Android editor power checks

During **Measure**, the editor keeps drawing so the sample measures rendering throughput.
For an idle power comparison, close the profiler, stop capture and playback, finish imports,
then leave each window untouched for 10 seconds. After 600 ms without input the Android
event loop can wait up to 100 ms between redraws. Check frame presentation in a system
trace and verify that touching a control wakes the editor without waiting for the timeout.
Repeat in Level, Entity, Material Graph, Montage, VFX, Retarget and a plugin viewport.
Cover a playing preview with another full page and check that the covered preview stops
submitting draws. Reopen it and check playback and pointer alignment in both orientations.

Compare the same scene, brightness and refresh rate from a similar starting temperature.
Record Android thermal status alongside frame times. On devices reporting thermal status,
the editor limits active editing to 60 FPS at moderate, 30 at severe and 15 at critical
or above. These are ceilings. Play and the Game workspace use their usual timing.
Stop testing if the device warns about overheating.

On Compatibility and Mobile, toggle **Lightweight grid** in the Level preview settings.
Compare orbit time, grid visibility behind geometry, axis colours and snapping at different
zoom levels. The line grid uses hardware lines, so widths and edge smoothing can differ
from the analytic grid. Forward+ keeps the analytic grid.

For an Android A/B comparison, switch **Disable idle cache** on in an empty Level.
Move the camera, change the grid and preview sun, add a cube and undo. Check that every
change appears immediately. Isolate sky, grid, scene submission, host depth, composite,
SSAO/bloom and post-AA one switch at a time. Keep the idle cache disabled while isolating
passes and restore all switches before comparing profiles. These controls are session-only.

With **Adaptive motion resolution** enabled, three late moving frames (over 115% of
the detected display interval) reduce each render dimension to 80% of idle for Compatibility
or 85% for Mobile and Forward+, subject to minimum interaction DPI. The UI stays at native
size. Check that picking still aligns and the original resolution returns 200 ms after
motion stops. Without a usable refresh rate, the editor retains the idle size.

Generate fresh fixtures for `compatibility`, `mobile`, and `forward_plus`. Use a fixed
camera/viewpoint, viewport dimensions, and display/power mode. Record the requested profile, the **effective** profile and the graphics
backend separately. A fallback run belongs to its effective profile. It is not a pass on the
requested profile. Track the sustained runs for each device and profile independently.
For a synthetic desktop test, the editor's `--prism-demo-object` adds a box and directional light;
`--prism-demo-grid 16` adds an overlapping-geometry stress case. Do not compare either synthetic
case with an empty scene and attribute the whole difference to shadows.
On builds accepting editor command-line arguments, use `--prism-demo-cubes 100` and
`--prism-demo-cubes 1000` on separate disposable empty projects to measure batching.
The switches create actual Level objects. Keep the grid of cubes in the camera frustum
and compare triangle counts as well as draw counts.

1. Record frame intervals with the Profiler dock closed. For timing comparisons, warm shaders first
   and alternate control/treatment/control rather than comparing the first run to the last.
2. Use the Sun inspector's shadow setting for one variable. For another, keep shadows unchanged and
   use **Preview > Render profiling > Skip FXAA / sharpening**. This session-only switch does not
   change render size, shadow quality, MSAA, other previews, Play-in-Editor, or project files.
3. In a separate diagnostic run, click the Profiler's **Begin capture**, not the Timeline's
   Recording toggle. Compare the `Level viewport: scene submission`,
   `Level viewport: composite and overlays`, `Level viewport: resolve and post-AA`,
   `Editor shell (CPU)`, and `EngineCore::Present (CPU wait)` scopes. The shell includes the
   viewport scopes, so do not add them to its total. These scopes measure CPU wall time, not GPU
   execution or when the frame was displayed; the graphics driver can defer work to Present.
4. During measurement, Android polls optional disjoint timer queries for shell GPU time
   and EGL display timestamps for mean presentation intervals. Both can arrive several
   frames late. Missing samples show as `n/a`. Treat GPU time as an estimate and validate
   with a device trace. Desktop only issues timer queries while the Profiler is visible.
5. On physical Adreno and Mali devices, repeat each warmed empty idle and orbit test
   three times at each available 60, 90 and 120 Hz mode. Use the actual active refresh rate.
   Target at least 95% of that FPS and p95 at most 110% of one refresh interval (18.33,
   12.22 or 9.17 ms). Cross-check presented frames in a platform trace. Repeat after
   15 minutes of sustained use, logging thermal state and any display mode changes.
   Keep the heavier mesh workloads and desktop results separate from the empty Level gate.

Verify with the same manipulation sequence on all three profiles: orbit; show grid and selection;
toggle the comparison switch on and off; move a dock divider; return to Play-in-Editor and check
that the HUD still overlays the resolved view. Check Android on physical devices; software GL and
headless tests do not predict mobile GPU frame rates.
