# Pose Warping

**Orientation Warp** adjusts facing in an animated pose to match the direction
the character already moves. It is a single-input Animation Graph node, separate
from Motion Warping (which can adjust root travel). This node never moves the
actor or capsule, replaces a clip, or changes the motion root, local translations,
or bone lengths. Use reverse walk clips for backward travel.

## Quick preview

1. Enable **Pose Warping** in the project and reopen it if the plugin manager
   requests it. Open a character Entity with an Animation Graph.
2. Connect `Walk Clip → Orientation Warp → Output`. Use **Map Stance** to
   bind the conformed humanoid hips and chest, or pick the pelvis below the
   motion root and the chest further down that same spine. The solver does not
   assume that the bones' own local forward axes all point the same way.
3. Start Preview. For a forward clip on the conformed humanoid, leave **Clip
   heading** at 0. Sweep **Travel heading** from 0 to -40 and +40, or compare
   **Weight** 0 vs 1 on the same clip. The pelvis and legs turn; the chest
   keeps its animated facing with **Chest follow** at 0. Its position can still
   follow the hips because it remains part of the same skeleton.
4. The limits, reverse fade, yaw rate, and weight are editable. Use a separate
   backward clip for near-reverse movement; the warp blends out there rather
   than twisting a forward clip by 180°.

## Drive it from locomotion

- **No script:** make two Float parameters with sources **Character Direction**
  and **Character Speed**, and bind them on the node. Direction is relative to
  the controller's facing (positive to its right). **Facing heading** tells
  the node where that same facing is in the skeleton; leave it at 0 for a
  forward-aligned +Z humanoid. **Clip heading** describes the input clip in
  that same frame, so a strafe clip can supply its own source heading.
- **Custom movement:** bind a Vector3 containing already-converted
  skeleton-space velocity, in metres/sec. +Z is zero, +X is +90 degrees; the
  vertical component is ignored. Don't pass raw world velocity to this pin.
  Leave Character Direction empty in this mode.
- A weight parameter can fade the correction out on idle, turns in place,
  traversal, or airborne states. With Character Speed or custom velocity,
  the configurable idle threshold also removes the correction as motion stops.

The yaw is computed in +Y-up skeleton space. Only the mapped pelvis/spine chain
receives new local rotations; the motion root remains untouched even when a rig
has an animated root. The host owns animation evaluation, Inspector and undo;
the opt-in plugin only uses the public Graph SDK. Ambiguous bones, unsupported
nonuniform/negative scales on the mapped chain, and bad parameter bindings
preserve the input pose. Add Foot Plant after both warps for flat-ground contacts.

## Stride Warp

**Stride Warp** changes how far the feet reach along the travel direction while
leaving the animation clock, actor speed, capsule and root motion untouched.
The graph still needs a walk/run blend or a suitable source clip when desired
speed is far from the authored speed.

1. Connect `Walk Clip → Stride Warp → Output`. Select **Map Stance** to bind
   the weighted humanoid thigh, shin and foot on both sides, or pick those
   six bones yourself. Each thigh must be below the motion root, each shin
   its direct child and each foot a direct child of that shin.
2. In Preview, try **Stride scale** at 0.7, 1 and 1.4 on the same clip. A
   value of 1 is neutral. **Travel heading** is 0 along +Z and +90 toward +X
   in skeleton space. **Weight** 0 gives the unchanged pose for comparison.
3. For runtime, create a Float with source **Character Speed** and bind it.
   Enter the clip's authored speed (m/s) at its actual play rate. The node
   divides character speed by clip speed, bounds the result and blends to
   neutral when standing still. Change **Minimum scale**, **Maximum scale**,
   **Stride blend rate** or **Idle speed** to suit the gait.
4. If direction changes in play, optionally bind a Float with source
   **Character Direction** and set **Facing heading** as for Orientation
   Warp. To use both nodes, connect `Clip → Orientation Warp → Stride Warp →
   Output`. Add Foot Plant immediately before Output for grounded locomotion.

The leg solve uses animated knee planes where available. It adjusts each ankle
target along the travel axis, clamps to the leg's reach without changing bone
lengths or pulling the foot sideways/up, and preserves animated ankle facing.
Both legs are committed together. Invalid chains or bindings keep the input
pose. Feet can still slide against the world with Stride alone.

## Procedural Lean

Place **Procedural Lean** after **Stride Warp**. Put **Look At** after Lean
to keep the gaze on target. Give **Foot Plant** the final input to Output.
Lean writes two local rotations. It leaves the hips, motion root, legs,
translations, scale, controller and playback clocks to their existing owners.

### Preview a rig

1. In the Entity Editor, add **Pose Warping → Procedural Lean** and wire its
   output to **Output**. Use **Map Stance** or pick an upright hips reference,
   lower spine and descendant chest. The hips are read only. Intermediate
   joints can have arbitrary axes. Use unique names, parent-first order,
   positive uniform scales and at most 256 bones.
2. Turn on **Manual Preview**. On the current Graph v6 Host the input can be
   empty. Each evaluation starts from the authored rest pose or the incoming
   clip. Adjust **Preview X** from −6 to +6 m/s², then try **Preview Z** at
   −6 for braking. The result updates even when paused.
3. Adjust **Spine share** for the proportion on the lower joint. The chest
   gets the remaining rotation. Use **Weight** 0 and 1 to compare.
   **Turn Manual Preview off before Play.** It is a saved, immediate override
   of the runtime bindings. The pose callback has no Play/Preview discriminator.
   Older Hosts need a connected pose.

### Drive Parameter mode

Create a script-sourced Vector3 named `Acceleration`, or specify its name in
**Acceleration parameter**. In the locomotion driver, sample actual velocity
after movement in a stable world frame. Difference consecutive planar samples
over their elapsed seconds, then rotate that acceleration by the inverse of
the current rig-to-world yaw, including the mesh facing offset. Use the
unwarped rig frame. Differencing velocities already expressed in a turning
frame loses the inward acceleration at constant speed.

Send the result in m/s² through **Set Anim Vector**. On the reference rig
+Y is up, +Z is forward and +X is the character's left. Lean tilts toward X
and Z and ignores finite Y. Negative Z uses **Brake limit**, including when
accelerating backward. A stationary body facing a wall and a constant velocity
straight run both settle to neutral. There is no automatic controller sampling.

**Dead zone** removes small per-axis noise. **Strength** scales the tilt from
`atan2(acceleration, 9.81)` before per-axis limits and a 35° combined cap.
**Turn gain**, **Acceleration gain** and **Brake gain** tune each response
independently. All default to 1 so existing Lean nodes keep their look.
**Response** and **Recovery** are time constants in Graph seconds. One time
constant closes about 63% of the gap. Zero is immediate on a running tick.
A paused parameter evaluation holds its filtered angle.

Bind **Weight parameter** to an optional 0–1 multiplier. Fade to zero before
leaving supported locomotion. For a teleport, landing, seek or driver change,
discard the old velocity sample and assert **Reset parameter** for the first
new tick. Keep it high to bypass during unsupported movement. No contact
snapshot is requested. A missing or invalid binding, zero effective weight,
invalid rig, reversed time or a gap over 250 ms clears history and passes the
input through. A cloned graph starts neutral. Check the node hint for the reason.

### Check a change

Run the MotionRig headless harness on Linux. Its LeanGraphTest cases load the
shared plugin and exercise the actual Graph and paused Preview entry points.
Compare turn, reversal, braking and recovery at aligned 30, 60 and 120 Hz samples
within 1°. The full-chain FootPlantGraphTest compares both feet, marker events,
clip time, root motion and gaze, with at most 1 mm of additional world-space foot
displacement. Also replay one Player in Level Play with identical input at zero
and full weight. Check capsule travel, gaze, stance and release on the actual rig.

## Foot Plant on static, flat ground

1. Place **Foot Plant** as the final modifier, wired directly to **Output**.
   The complete path is walk/run blend → Orientation Warp → Stride Warp →
   Procedural Lean → Look At → Foot Plant → Output. Enable position, rotation and scale channels. Set
   the driver to **Physics** and use a grounded Character3D on a static,
   axis-aligned box. Use in-place locomotion or apply extracted root motion
   directly to the controller, which consumes it as velocity on the next tick.
2. On each contributing clip, add the timeline events `FootPlant_L`,
   `FootRelease_L`, `FootPlant_R`, `FootRelease_R` at actual sole contact
   and lift-off. Names are case sensitive. Each side needs alternating,
   strictly ordered pairs. A loop may start mid-stance. For example, a 1 s
   loop can use left 0–0.44 s and right 0.50–0.94 s. A linear blend samples
   each clip at its own evaluated time and blends contact weights. A foot
   locks at 0.75 and starts releasing at 0.35. Normal clip events still fire.
3. Choose **Map Stance** or map both direct thigh → shin → foot chains.
   Use Preview to move the sole guide from the ankle to the contact point,
   in foot-local metres. Toggle **Edit right sole** for the other side.
   Recalibrate offsets for different shoes or proportions. Use positive
   uniform scales. Up to 256 bones are supported.
4. In Level Play compare **Weight** 0 and 1, or bind a float for a live
   fade. The default 45 ms plant starts within 25 mm of the floor. The
   sole stays fixed in world space, preserving the animated foot facing.
   On lift-off the last correction fades over 90 ms. A turn over 35 degrees
   or a correction over 12% of leg length starts an early release. Shorten
   the stride mismatch if the rig reaches this limit. No leg stretch,
   pelvis translation, root travel, controller or clip-clock writes occur.
5. Select the node for the graph toolbar hint. Enable **Log bypass** for
   one Host log message per reason per instance, including missing markers,
   unavailable support, bad mappings and reach limits. Preview has no live
   support. Use Play to test the actual lock.

The Host takes a read-only snapshot of the controller's current support and
the skeleton transform in this scene. Only opted-in graph v4 modifiers get
this evaluation-scoped data. A v3 Host hides Foot Plant in the palette and
passes through saved nodes. Existing Orientation and Stride remain available.

Missing timing on either foot, more than 128 clip events, reversed or frozen
playback, loss of ground, ragdoll, active slot overrides, direct transform
root travel, moving bodies and slopes bypass flat-mode correction. Invalid input
clears the lock immediately. Ordinary authored lift-off eases out. For
unmarked idle, jump or traversal transitions, fade Weight out in advance.
Keep lower-body blends upstream of the node. Use the animated leg bend
plane when possible. A straight leg falls back to skeleton +Z.

### Pivot Foot Lock (static, flat ground)

Enable **Pivot Foot Lock** on the terminal Foot Plant for authored turns.
It uses the same foot contact events and sole calibration. For a
forefoot pivot, place the sole guide under the ball of the foot rather than
at the ankle. Unlike standard Foot Plant, yaw alone does not release the
anchor. The solver checks the planted point against the actual hip-to-ankle
reach. **Reach fraction** is the acceptable overreach before releasing
instead of the maximum difference from the authored ankle. The target is
always constrained to the original leg lengths. Where a clipped transition
provides no new markers, the last correction fades out without grabbing a
new support point. The node does not move the pelvis, controller, or collider.
Do not use this mode to keep an impossible contact through a full stride.
Terrain IK has its own per-foot support policy and ignores this setting.

### Terrain Foot IK (static walking, Host Graph v5)

Enable **Terrain Foot IK** on the same final Foot Plant node. Do not add
another leg solver after it. Use in-place, controller-driven walking for
initial setup. Keep the clip's authored contacts and use Map Stance. Set the
sole gizmo at the middle of the shoe; the footprint extends along local
Z (heel/toe) and X (sides). Match footprint dimensions to the rig, and set
rise/drop, slope and plane-tolerance limits for the scene. This mode is off
by default; existing graphs retain the original level-box behaviour.

Each foot casts vertically using the controller's collision layers. Centre,
heel, toe and side samples must share one reachable, approximately planar
support: the solver never constructs a plane over a step edge or hole. The
engine's narrow phase supplies normals from static primitive boxes, spheres,
capsules and heightfields; rendered mesh without collision does not count.
A briefly projected swing-foot sample can lift clearance for a low rise.
This is a bounded look-ahead, not a search for alternative footholds.

The marked contact blends to a fixed world anchor while keeping authored
ankle rotation on top of the slope correction. On lift-off or loss of support
it fades the last correction; it will not replant midway through that stance.
The knee plane and leg lengths are preserved. Physics Play is required.
The v5 callback is evaluation-scoped, lazily backs onto the live scene's
read-only raycast session, and has a per-evaluation request cap. The rest of
the pose, controller, root travel, and animation clock remain untouched.

Not covered: moving platforms, balance/pelvis translation, dedicated
heel/toe-roll markers or weight-shift authoring, a general footstep planner,
or traversal. Large ledges and steep slopes require a different clip or
traversal. Enable **Log bypass** to check the first successful terrain
contact and why samples were declined during Play.

### Regression check

With ThirdParty populated, build `MotionRigTests` from
`Engine/Plugins/Animation/MotionRig/Tests` using CMake on Linux. Run
`ctest --test-dir <build-dir> --output-on-failure`. The tests load the
actual shared library, compare to a graph with both upstream warps, and
measure world drift and release increments on two sets of leg proportions.
Also check the same marked clip and controller in Level Play on each
shipping platform. A headless graph check cannot validate scene binding.
