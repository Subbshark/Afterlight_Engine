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
