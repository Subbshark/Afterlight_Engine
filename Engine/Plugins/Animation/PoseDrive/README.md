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

### Movement Stop (opt-in)

Pose Search still chooses the clip. For a grounded, non-looping **in-place**
stop, the optional **Movement Stop** field picks a better **entry frame**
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
and missing inputs, PoseDrive uses its ordinary chosen entry. The three-part
form is entry only. For optional continuous matching on Graph v7, insert a
maximum follow rate (0.01–16) before the curve, for example:
`jog_stop@12345; StopDistance; 2; 0:1.8, 0.5:0.6, 1:0`.
Update the prediction each physics step. The stop can slow or catch up without
seeking; if the revised distance would rewind the pose, it holds instead.
Invalid inputs or the end of the authored window return to ordinary playback.
Older hosts retain entry-only behavior. The host retains its existing rules for blends and
events; clip events earlier than the chosen entry are not replayed. Put
mandatory gameplay triggers outside any portion that the stop can skip.
Use Foot Plant after pose modifiers where contact correction is needed.

### Movement Start: additional setup and examples

Use a non-looping **in-place forward start** in the pose database. Pose Search
chooses the clip as usual. The optional **Movement Start** field then
drives that clip's playback rate without resetting its clock, fade, or events:

`clip ID; forward distance parameter; max play rate; source seconds:metres pairs`

For example, `jog_start@12345; StartTravel; 3; 0:0, 0.25:0.3, 0.75:1.2`.
Use the exact built clip ID and your own measured profile. Both seconds and
distance must increase starting at zero. End the profile at the authored
handoff, no later than the last sampled clip frame. The max rate is explicit
(0.01–16), and zero movement can hold the animation. A shorter path goes
through the same frames more slowly. A start accepted late but still inside the
authored window samples the beginning before catching up at the configured cap
so earlier events are not skipped by a seek.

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
  clip. Older Graph hosts retain ordinary playback. Graph service v7 adds a
  size-gated rate-only request; it does not change existing requests.


### Movement Auto Setup

On a Pose Search node, select one locomotion **Pose database** and set
**Movement Input → Auto (Player Controller)**. Pick one or more non-looping,
in-place movement clips in that database. This does not require a Blueprint
or graph parameters to drive the three movement actions.

- **Movement Start** matches its clip to distance actually travelled in the
  initial requested direction. Supply an increasing source-time-to-metres
  curve starting at `0:0`.
- **Movement Stop** uses the same grounded braking policy as the controller,
  then follows the estimated remaining distance without rewinding the clip.
  Supply a decreasing source-time-to-remaining-metres curve ending at zero.
- **Movement Pivot** uses the measured and requested direction from the same
  physics step. Set both left/right clips and the authored release time.
  This simple preset is for side cuts. For a full angle range use **Movement Turn Profiles** below.

During gameplay, Motion Matching with Player Controller input and Pose Search Auto run on the physics clock even when the driver is set to Frame. This applies to the whole graph. Use the stock Player rig with gameplay movement active and root motion not applied to the controller. Auto targets
flat static ground. A missing controller sample, airborne/blocked movement,
or a discontinuity won't start an Auto clip. Custom controllers may continue
using **Manual**. Existing graphs stay in Manual until explicitly switched;
switching back restores their saved manual settings. The node shows invalid
clip/curve settings and reports the controller status while playing.
The Auto input needs a Graph v9 engine and matching PoseDrive plugin.

### Looping idle and locomotion

Loop controls repetition. For in-place clips with similar baked motion, use
**Motion Rule → None / locomotion → Speed band** to separate clips. For example,
set idle to `0..0.5` and walk to `0.5..3` (metres per second). At 0.5 only
walk qualifies. Cover the full speed range, including sprint, and use **Save + Build**.
Player Controller uses measured planar speed. Graph Velocity uses the local
velocity parameter. Clips without a band remain eligible at every speed.

The [Xbot example schema](Documentation/xbot-locomotion.json) samples the
controller path and facing at −0.2, 0, 0.2 and 0.5 seconds. Adapt the hip and
foot joint names to your rig. The example uses a looping run at `3..15` m/s,
with sequencer autoplay and root motion off. In-place clips can still have
high path costs because their roots travel less than the controller.

In Play, record a **Live Trace** while holding and releasing forward. In
**Full Replay**, enable **Trajectories** and check both the predicted query
and actual travel alongside the Idle → Run → Idle clip timeline.

### Movement Turn Profiles (0° to 180°)

Use the same Pose Search Auto setup. Under **Walk Turn Profiles**,
**Run Turn Profiles**, or **Sprint Turn Profiles**, enter one or more
non-overlapping angle/speed windows for the clips in this database.
When any profile is supplied, it takes over from the simple Auto Pivot fields;
if all are empty, the saved Auto Pivot still works. Manual graphs are unchanged.

`min angle; max angle; min m/s; max m/s; left clip ID; right clip ID; plant seconds; release seconds`

For a running cut with no brake-plant timing, you can append two optional
columns: `leftTravel;rightTravel`. Each is a comma-separated `seconds:metres`
curve of cumulative planar distance from the original take, starting at
`0:0` and ending at that row's release time. Use `-` to keep the ordinary
clock on one side. Pose Search uses the distance the controller actually
covered to set playback rate, capped by **Turn rate cap**. This does not change the
controller trajectory or guarantee foot contact if the authored and actual
turn paths diverge. Older hosts without rate-only playback keep the ordinary
clock. Existing eight-column profiles and braking pivots are unchanged.

**Reusable Turn Profiles.** In the Pose Database editor, open **Clips →
Auto Setup Turn…** after building the database. Name a profile, choose
Walk/Run/Sprint and its angle/speed window, then pick the in-place playback
cuts and corresponding original travelling takes. The originals supply
measurement only. Enter their crop starts, a shared release time measured
from each crop start, moving joint and source up axis. The release must
fit both playback clips; the tool never changes contact markers. A blank
source leaves ordinary timing on that side.

Use **Preview profile** then **Add to Pose Database**. Reuse that name to add
another angle/speed window or gait. Exact replacement is opt-in; overlaps
are refused. Undo reverses the unsaved edit, and **Save** publishes it to
Pose Search without rebuilding the unchanged search index. On a Pose Search
node using that database and **Auto (Player Controller)**, select it in
**Turn Profile**. This hides the long turn fields without altering their saved
values. Choose **Legacy node settings** to use the original per-node setup;
Movement Start and Stop are independent of the picker.

Separate profiles in a field with `|`. For example, in **Run Turn Profiles**:

`35; 115; 1.8; 4.8; Cut_L@123; Cut_R@124; 0; 0.42 | 115; 180; 1.8; 4.8; Reverse_L@125; Reverse_R@126; 0.18; 0.64`

Use your own clip IDs and calibrate speeds/times to the character. Lowest
boundaries are inclusive, highest are exclusive, except 180° itself is included.
At 0° or any unassigned range, ordinary Pose Search continues; author small-angle
turn clips only if you want a discrete transition there. **Turn rearm angle** must
be lower than the smallest assigned angle. The fixed **Rear seam side** chooses
one side near 180° so tiny changes in input do not switch the clip. Set **plant**
to 0 for an ordinary cut. For a rear clip (window starting at 90° or higher),
a positive plant time uses measured braking to advance the clip toward that time,
then plays the authored push-off. It does not rewind or change the Player's
velocity. Place **Foot Plant** after Pose Search and author the matching foot
contact markers if you want a world-space foot lock. Turn profiles alone do not
lock feet, synthesize clips, or author the post-turn locomotion coverage.

When releasing movement during a profiled turn, **Turn settle (s)** controls
the visual handoff from the last sampled pose. Zero inherits the node's
**Blend** time; a zero Blend cuts. The controller starts braking the same
step with or without this feature. Before the plant, it leaves the turn's
pose without completing the reversal. After the plant, it carries a small
amount of the just-sampled rotation and fades only the authored contact
that was active at release. The outgoing clip cannot fire push-off events
after this switch. Physical foot locking still needs a terminal **Foot Plant**
node with matching `FootPlant_L/R` and `FootRelease_L/R` markers and a
reachable floor contact. With Graph v11, the displayed heading stays where
the turn was interrupted through both Stop and Idle. New movement eases
back to the locomotion graph's facing. This is a visual yaw adjustment for
the live grounded stock controller with root motion off; no collider, camera
or root displacement changes. The host prefers a recognized hips bone,
then a configured root-motion bone, then a unique rig root. Older hosts
retain their original playback (v10 pose settle or v9 blend).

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

A grounded change of direction while already moving. This is not the
stationary **Planted Turn** node. Assign left and right non-looping,
in-place cut clips in the PoseDrive database, authored with a braking
step, a planted change of direction and a push-off. This version
supports a 90°-style cut window, not a 180° reversal.

In the **Movement Pivot** field, enter:

`current; desired; grounded; left clip; right clip; release seconds; min speed; enter angle; rearm angle; max angle`

Example: `ActualVelocity; DesiredVelocity; Grounded; CutLeft@123; CutRight@456; 0.42; 0.8; 60; 35; 120`.

- Supply real post-movement velocity and requested velocity as Vector3s in
  a shared controller frame (+X right, +Z forward) and metres/second. Y is
  ignored. Bind Grounded to the engine's graph number or supply a 0/1 Float.
  A stationary camera/facing turn alone is not a movement pivot.
- Use the exact built clip IDs (name plus decimal GUID for normal builds).
  Mark the authored push-off/release in both clips at the configured seconds;
  it must be within the sampled database. A missing clip, unmet clip
  requirement or incompatible asset falls back to ordinary Pose Search.
- PoseDrive plays the designated side from its first frame and holds the
  selection through release, even if current speed dips during braking. It
  cancels on loss of ground, invalid input or no movement request. Real and
  desired headings have to align within the rearm angle before another cut.
  Movement Start/Stop do not take over during the held pivot.
- Keep the controller in charge of travel. Foot Plant, when used, stays
  directly before **Output**, with authored plant and release events. The
  pivot selector does not solve contact, animate feet on its own, query ground
  geometry, or modify the collider. Use a flat-ground fixture first.

Design references: Epic's [Game Animation Sample](https://dev.epicgames.com/documentation/unreal-engine/game-animation-sample-project-in-unreal-engine)
uses current/future direction divergence for pivot selection and prevents a
start from interrupting the pivot. Observed [90° cutting biomechanics](https://pmc.ncbi.nlm.nih.gov/articles/PMC10895398/)
support separate approach braking and final contact; the example graph
thresholds are tuning values, not biomechanics constants.
