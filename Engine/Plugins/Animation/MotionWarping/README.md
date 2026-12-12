# Motion Warping

**Motion Warping** adjusts a single authored interaction clip's ground movement
so a Character3D reaches an Outliner marker on the floor, facing the marker's
forward direction at the authored time. It does not pose fingers or choose clips.
Add MotionRig Prop Grip downstream to fit a hand to a separate scene prop once
alignment has been confirmed.

## First setup: one door

1. Enable **Motion Warping** in the project. Place a fixed **Marker3D** where the
   actor's origin should be at the interaction; point its forward direction at
   the door. Do not parent the marker to the moving character.
2. Give the character an upright capsule or sphere collider and a floor. Disable **Built-in
   movement** on its Character3D controller while this graph owns movement.
   Set the Animation Driver target to that character (or make the character
   the driver's direct parent); choose **Physics**, **Apply to Target** root
   motion, and the clip's ground root bone. For a possessed player, turn off
   player look for the interaction so it does not compete for yaw.
3. Wire a **non-looping, forward Clip → Motion Warping → Output**. Use a
   translation-root clip with no baked turns in the root. Pick **Arrival marker**
   and set **Start** and **Align by** in clip seconds. Offset, travel, yaw and
   arrival tolerances are editable; defaults are 3 cm and 5° at arrival.
4. Enter the level's **Play** mode. The graph's Edit-mode pose preview does
   not move the character. Runtime node diagnostics distinguish waiting,
   moving, aligned, blocked and out-of-range. To run the same interaction
   again, restart the clip or leave and re-enter its animation state.

Facing and movement are eased over the window. The engine sends horizontal
velocity for one physics step at a time to the normal swept controller. It
never writes the character's position to reach a marker. Each next step reads
the controller's achieved position; encountering a blocked route, moving the
marker, or exceeding correction limits prevents alignment. It does not try to
replan around an obstacle. Author gameplay events one physics tick *after* the
alignment time: the host withholds the warp branch's events and downstream
Prop Grip until a physics step verifies arrival. Nodes on ordinary animation
graphs are unchanged.

The v1 scope is a fixed, upright floor target, a grounded non-predicted
Character3D and an upright rig with positive uniform scale. No moving target
tracking, vertical warps, navigation, blending competing warp nodes, or foot
planting. Keep post-arrival root translation stationary during the interaction hold. This feature is independent of PoseDrive and MotionRig.

## Tests

From this directory:

```sh
cmake -S Tests -B /tmp/afterlight-motion-warp-tests
cmake --build /tmp/afterlight-motion-warp-tests
ctest --test-dir /tmp/afterlight-motion-warp-tests --output-on-failure
```

AETests also loads the native plugin through the real graph service and
checks that the modifier receives the same conformed root track as playback
and refuses a looping clip.
