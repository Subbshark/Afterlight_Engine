# Pose Warping

**Orientation Warp** adjusts facing in an animated pose to match the direction
the character already moves. It is a single-input Animation Graph node, separate
from Motion Warping (which can adjust root travel). This node never moves the
actor or capsule, replaces a clip, or changes the motion root, local translations,
or bone lengths. It is not a Foot Plant or a replacement for reverse walk clips.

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
preserve the input pose. Actual terrain contact and planted-foot locks belong
in a later pass, after Orientation Warp.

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
   Output`, then add any future Foot Plant pass after the warps.

The leg solve uses animated knee planes where available. It adjusts each ankle
target along the travel axis, clamps to the leg's reach without changing bone
lengths or pulling the foot sideways/up, and preserves animated ankle facing.
Both legs are committed together; invalid chains or bindings keep the input
pose. This is **not** a foot lock or terrain interaction; feet can still slide
against the world. Foot Plant and Slope Warp remain separate work.

## Procedural Lean

Place **Procedural Lean** after **Stride Warp**. Put **Look At** after Lean
to keep the gaze on target.
Lean writes two local rotations. It leaves the hips, motion root, legs,
translations, scale, controller and playback clocks to their existing owners.

### Preview a rig

1. In the Entity Editor, add **Pose Warping → Procedural Lean** and wire its
   output to **Output**. Use **Map Stance** or pick an upright hips reference,
   lower spine and descendant chest. The hips are read only. Intermediate
   joints can have arbitrary axes. Use unique names, parent-first order,
   positive uniform scales and at most 256 bones.
2. Turn on **Manual Preview**. On a Host with rest-pose support, the input can be
   empty. Each evaluation starts from the authored rest pose or the incoming
   clip. Adjust **Preview X** from −6 to +6 m/s², then try **Preview Z** at
   −6 for braking. The result updates even when paused.
3. Adjust **Spine share** for the proportion on the lower joint. The chest
   gets the remaining rotation. Use **Weight** 0 and 1 to compare.
   **Turn Manual Preview off before Play.** It is a saved, immediate override
   of the runtime bindings. The pose callback has no Play/Preview discriminator.
   On older hosts without rest-pose support, connect a pose.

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
within 1°. Also replay one Player in Level Play with identical input at zero
and full weight. Check capsule travel, gaze, stance and release on the actual rig.
