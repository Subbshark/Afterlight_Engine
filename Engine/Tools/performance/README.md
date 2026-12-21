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
thumb pad movement, box selection and divider dragging separately. The result shows the
effective profile, average FPS and p95 interval in milliseconds. Reopen Preview to read it
again. These intervals include pacing and waits. Use device presentation timings to
verify smoothness on screen. Repeat at a larger viewport size with the same settings.

Generate fresh fixtures for `compatibility`, `mobile`, and `forward_plus`. Use a fixed
camera/viewpoint, viewport dimensions, and display/power mode. Record the requested profile, the **effective** profile and the graphics
backend separately. A fallback run belongs to its effective profile. It is not a pass on the
requested profile. Track the sustained runs for each device and profile independently.
For a synthetic desktop test, the editor's `--prism-demo-object` adds a box and directional light;
`--prism-demo-grid 16` adds an overlapping-geometry stress case. Do not compare either synthetic
case with an empty scene and attribute the whole difference to shadows.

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
4. The Android editor shell's GPU field is intentionally unavailable until it has a validated
   device-side measurement. The desktop shell only issues timer queries while the Profiler is
   visible. Use platform-level actual presentation timings for release checks and keep Android
   Adreno, Android Mali, and desktop Forward+ results separate. Record p50/p95/p99 separately for
   each warmed workload and repeat a sustained run before interpreting peak FPS.

Verify with the same manipulation sequence on all three profiles: orbit; show grid and selection;
toggle the comparison switch on and off; move a dock divider; return to Play-in-Editor and check
that the HUD still overlays the resolved view. Check Android on physical devices; software GL and
headless tests do not predict mobile GPU frame rates.
