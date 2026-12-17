# PoseDrive

Animation search and movement intelligence for Afterlight Engine. Plan, audit and roadmap: `Documentation/Audit.md`.

```
PoseDrive/
  PoseDrive.plugin   Afterlight plugin descriptor; its presence makes this folder a plugin root (AEBT never gives its
                       files to the "Plugins" module that contains it)
  Config/              data files: posedrive.config.json (search cache, database limits, per-platform tiers)
  Rust/                the Rust search core (and StaticLib/, the plugin's own staticlib)
  Modules/
    Runtime/           PoseDriveRuntime (PluginCore): schema, database, builder, search, the Pose Search node's
                       decisions and the Pose Database document; built against the plugin SDK only
    Library/           PoseDriveLibrary (Plugin): the shared library. Its graph node (ae.graph), its editor (asset type,
                       windows, entity tab; ae.assets / ae.ui / ae.windows / ae.viewport) and the entry point
  Tests/               GoogleTest files, compiled into AETests through CoreTests.Build.cs
  Benchmarks/          the search benchmark gate: check_benchmark_gate.py, its baseline and its tests
  Documentation/
```

PoseDrive talks to the engine only through the plugin SDK (`Engine/PluginSDK`).

## What it does

- **Pose search**: a Pose Database (cooked from clips by a schema) is searched by a Rust core (scalar, AVX2 and NEON
  kernels; linear scan, KD-tree and VP-tree, chosen by measurement). The Pose Search graph node, the Pose Router and the
  traversal node use it. Numbers: `Documentation/Benchmarks.md`.

## Choose clips, assign tags, and build

1. Open a **Pose Database** asset and choose its animation library under **Clips**.
2. Check the animation’s **Select** column, then choose **Edit tags…**. A tap on the clip name can still select a single animation. If there are no tag names yet, the editor takes you to **Details → Tags** to define them.
3. To tag a group on touch, check individual animations or filter the list and use **Select all → Edit tags…**. Select all affects only visible animations and does not change build inclusion. Each tag shows its current count; **Keep** preserves differences, **Add to all** and **Remove from all** change only that tag. **Cancel** leaves the document unchanged.
4. **Apply** updates the document. **Save** writes the editable asset; **Save + Build** also rebuilds the searchable database. A run-only database does not require a "run" tag unless a search filter expects one.

**Pose Search** is for previewing and inspecting rather than assigning tags. **Clips** picks an animation, **Inspect** compares tags and similar poses, and **Movement** edits classification rules. On Android the clip list and preview have separate pages so movement controls do not cover the viewport. **Live Trace** is for a running graph, not the clip preview.

On Android, Pose Database also keeps **Preview** and **Analysis** on separate pages. Preview holds playback and overlays; Analysis holds channels, statistics, and similar-pose search. To compare a pose, pause it in Preview, choose **Analysis → Search → Find similar**, then return to Preview to see the ghosts.

## Inspect a live Pose Search decision

1. Start **Play** on a scene with an active Animation Graph whose output is driven by a Pose Search node.
2. Release the game mouse with **Esc** if needed. Open **Window > Pose Search...** in the Level Editor and choose a database (or use **Pose Search** beside Save in its Database editor), choose **Live Trace**, select the graph entity and node, and
   press **Start capture**. The stream ID distinguishes separate evaluator instances, even if an entity/node pair is reused.
3. Compare the requested and active Router rule/database, then inspect the playing, continuing, candidate and selected poses.
   Channel costs are the squared contributions from that decision's actual search; an em dash means unavailable, not zero.
4. Turn off **Follow latest** by stepping back with **Previous**, or use **Stop capture** to freeze the history. Only the
   newest 256 decisions are retained and the panel reports how many aged out. Leaving the panel stops recording, and
   stopping or pausing Play disconnects the source without discarding the inspectable history. Preview-only graphs cannot
   become live sources.

When testing a standalone game, build each used Pose Database before cooking. Cooking includes the .pddb search image beside
its typed .asset descriptor; stray .pddb files do not ship. The runtime discovers the pair without opening the editor.
The project’s plugin selection also ships in the cooked content. The destination still needs the matching PoseDrive binary
from the engine’s plugin bundle.
A cooked Android payload can be validated on a desktop host for content completeness, but that does not measure performance
or verify playback on an Android device.

## Canonical asset formats

- `.asset`: general engine assets; the envelope AssetKind distinguishes scenes, prefabs, meshes, textures, audio, VFX, data tables and PoseDrive data.
- `.arig`: rig and bone hierarchy.
- `.acast`: animation clips, animation libraries, motion montages and montage libraries, distinguished by AssetKind.
- `.astd`: standard materials.
- `.aorm`: packed occlusion/roughness/metallic texture data.
- `.ashd`: shaders and shader graphs.
- `.acpp`: C++-authored Blueprint graphs.
- `.plugin`: plugin manifest.
- **Movement, traversal and interaction**: typed `.asset` data files. Their internal asset kinds keep Pose Database,
  Pose Router, Traversal Rules, Environment Profile and Interaction data distinct without inventing per-feature extensions.

## Current interaction runtime note

The current directed-interaction implementation (still named Takedown in this branch pending the approved consolidation) needs no animation and no node on the characters: PoseDrive plays the row's clips on both of them over
`ae.character.v1`, places them, and hands them over (release or ragdoll, `ae.ragdoll.v1`) as the row says. The game
calls plugin commands (`ae.commands.v1`); a Blueprint or script calls them with the **Call Plugin Command** node
(`plugin.call` in script) and reads the answer with the Plugins nodes. The characters are named by their entity id
(**Get Entity Id** on an object).

| command (`ae.posedrive.takedown.` + ) | arguments | answer |
|---|---|---|
| `start` | `{"set","row"?,"attacker","victim","library"}` | `{"ok":true,"id","row"}` |
| `interrupt` | `{"id","reason"?}` | `{"ok":true}` |
| `state` | `{"id"}` or `{}` | state, finished, reason, ... or the number running |
| `recording` | `{"id"}` | the takedown's recording (JSON) |
| `explain` | `{"id"}` | the recording as lines to read |

Without `row`, the best row that fits where the two characters stand is played. Every answer is one JSON object with
`ok`; a refusal carries `error`.

## When a takedown goes wrong

Each takedown keeps a recording of every call it made to the world with the answer it got (the last 32 are kept).
`explain` tells it frame by frame (what was ordered, what the world refused). The recording is a bug report: load it
with `ParseTakedownRecording` and `ReplayTakedown` it against the set; the replay names the first call where today's code
differs from the recorded run, so a fix can be proved against the run that failed.

## Testing and gates

- `AETests` holds the plugin's tests (the Rust crate's own: `cargo test` in `Rust/`); `posedrive_fuzz_tests.cpp`
  mutates the cooked database, recordings and command arguments and expects a refusal, never a crash.
- `Benchmarks/check_benchmark_gate.py` compares a benchmark report with the recorded baseline (see `Documentation/Benchmarks.md`).

## Platforms

Linux x86-64 remains the continuously tested desktop target. The Windows library is declared, but its plugin binary still depends on the Windows CI link result. The Rust core has scalar, AVX2 and NEON kernels; NEON is selected only on AArch64 and the scalar path remains available as a fallback.

Android is an opt-in plugin target on the same Android ABI matrix as Afterlight: `arm64-v8a` and `x86_64`. AEBT builds the plugin's Rust static library for the selected Android Rust target and links the plugin shared object into `Plugins/PoseDrive/libPoseDriveLibrary.so`; the Android package step validates the ELF machine against the package ABI. The CI Android release job is the build/package gate for both ABIs. This does not claim physical-device validation: the plugin must still be exercised on real Android hardware before declaring device-level verification complete.

PoseDrive is disabled by default. A project must explicitly enable it in the Plugins window; it is not loaded merely because its library is present.

### Movement Start distance (opt-in)

Use a non-looping **in-place forward start** in the pose database. Pose Search
chooses the clip as usual. Use distinct clip IDs for start and stop. The optional **Movement Start distance** field then
drives that clip's playback rate without resetting its clock, fade, or events:

`clip ID; forward distance parameter; max play rate; source seconds:metres pairs`

For example, `jog_start@12345; StartTravel; 3; 0:0, 0.25:0.3, 0.75:1.2`.
Use the exact built clip ID and your own measured profile. Both seconds and
distance must increase starting at zero. End the profile at the authored
handoff, no later than the last sampled clip frame. The max rate is explicit
(0.01–16), and zero movement can hold the animation. A shorter path goes
through the same frames more slowly, rather than replaying the start event.

- Bind a script-sourced Float to cumulative actual forward **metres** since
  the start request. Sample the grounded controller's post-movement world
  displacement, projected onto the start direction. Do not use input speed,
  raw acceleration, or total distance since the level loaded. Reset it at each
  start, and set it negative for teleport, airborne, turn or rejected starts.
- Use the normal PoseDrive transition/requirements to choose the jog;
  put Stride Warp downstream to manage moving strides. This setting does not
  add transitions or change actor or capsule motion.
- Missing, decreasing or invalid input releases to normal playback; no
  backward seek is issued. The setting is inactive for a different or looping
  clip. Older Graph hosts retain ordinary playback. A supported Host advertises the
  optional rate-only request on each size-gated Graph step; existing requests
  and the Graph service version are unchanged.

Pose Search opens a separate desktop window. On Android it uses an editor page on the existing app surface, not a second Activity. **File > Close Pose Search** returns to the previous view and prompts before discarding unsaved changes. Opening a database asset itself still opens the Database editor.

### Movement Stop distance entry (opt-in)

Pose Search still chooses the clip. For a grounded, non-looping **in-place**
stop, the optional **Movement Stop entry** field picks a better **entry frame**
from the controller's predicted metres remaining. It does not move the controller.

Use `clip ID; distance parameter; seconds:metres pairs`, for example
`jog_stop; StopDistance; 0:1.8, 0.5:0.6, 1:0`.

- Use the exact authored clip ID in the database, not its display label.
  Use an in-place clip; the project owns controller motion.
- Set the script-sourced Float when requesting a grounded stop. Leave it
  absent or set it negative for airborne or invalid predictions.
- Author increasing source clip seconds and strictly decreasing remaining
  metres. Put zero at the intended final plant, no later than the last
  sampled database frame. The example is not a per-rig default.

While unconfigured, when the chosen clip doesn't match, or for out-of-range
and missing inputs, PoseDrive uses its ordinary chosen entry. It does not
force distance zero, select another clip, seek on every tick, or adjust
playback after entry. The host retains its existing rules for blends and
events; clip events earlier than the chosen entry are not replayed. Put
mandatory gameplay triggers outside any portion that the stop can skip.
Use Foot Plant after pose modifiers where contact correction is needed.

### Movement Turn Profiles (explicit graph inputs)

For profiled turns rather than the single side cut below, begin the same
**Movement Pivot / Turn Profiles** field with:

`profiles; current velocity; desired velocity; grounded; rearm degrees; rear seam degrees; Left or Right; maximum rate`

Bind current and desired Vector3s in the same **fixed planar frame** across
the turn (world X/Z works). Current must report achieved motion; desired is
the requested motion. Bind a grounded boolean. These are opt-in graph
inputs: the node does not automatically read the controller or write movement,
facing or root motion. Existing simple pivot fields are unchanged.

Follow the inputs with one or more non-overlapping angle/speed profile rows
separated by `|`. Each profile row is:

`Walk, Run or Sprint; min angle; max angle; min m/s; max m/s; left clip ID; right clip ID; plant seconds; release seconds`

For example: `profiles; CurrentVelocity; DesiredVelocity; IsGrounded; 25; 8; Left; 4 | Run; 35; 115; 1.8; 4.8; Cut_L; Cut_R; 0; .42 | Run; 115; 180; 1.8; 4.8; Reverse_L; Reverse_R; .18; .64`.
All windows are lower-inclusive and upper-exclusive, except 180° itself is
included. Give each side its own native non-looping, non-mirrored clip at
source speed; profile clips cannot also be Movement Start or Stop takes.
Different gait fields still cannot overlap: gait labels the row while
approach speed selects it, not a hidden gait state. Rear seam chooses a fixed
side near 180°. The rearm angle must be below every configured minimum.

A zero plant time plays an ordinary authored cut. On a host with rate-only
playback, a positive plant time in a rear window drives the clip clock forward
with measured braking until the plant, then restores the authored playback
rate. Older hosts play the clip normally. The turn exits on release, missing
ground/input, reversal of the requested exit, a replaced clip or a clock
discontinuity. If it owned a rate, it restores the rate without seeking and
lets ordinary Pose Search choose again. This does not implement foot locks,
pose settle, heading preservation, controller travel matching, or automatic
database-authored turn presets.

### Movement Pivot (opt-in)

Pivot chooses a left or right cut while the character is grounded and already
moving. It is not Turn in Place, an airborne turn, or a 180° reversal. Include
authored non-looping, in-place left and right cuts in the database alongside
ordinary locomotion. Use different clips for each direction and do not reuse a
Movement Start or Movement Stop clip as a pivot.

Set **Movement Pivot** to:

`current; desired; grounded; left clip; right clip; release seconds; min speed; enter angle; rearm angle; max angle`

Example: `ActualVelocity; DesiredVelocity; Grounded; CutLeft@123; CutRight@456; 0.42; 0.8; 60; 35; 120`.

- Supply measured current and requested velocities as Vector3s in the same
  frame (+X right, +Z forward), in metres per second. Y is ignored. Supply the
  controller's Grounded number/switch. The selector does not create these inputs.
- Use the actual database clip IDs. The release time needs to fit inside both
  sampled takes and should match the authored push-off. Configured pivot clips
  are excluded from ordinary searches; selection stops issuing requests once
  the cut begins, so the existing host owns its playback clock.
- During the cut, a short stop in measured speed does not throw the animation
  away. Loss of ground, missing movement intent or stale clip time lets
  ordinary Pose Search resume. Real and requested motion must realign inside
  the rearm angle before another cut can trigger. If no ordinary clip is
  eligible, the host's existing non-looping playback completes on its own.
- This selector does not modify character trajectory, physics, root motion,
  clip speed continuity or foot contact. No Movement Start, Movement Stop,
  Terrain Foot IK, Foot Plant or new Graph API is required. Those features can
  be integrated separately; combine them only after testing the same fixture.
