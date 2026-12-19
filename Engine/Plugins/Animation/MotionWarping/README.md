# Motion Warping

**Motion Warping** adjusts a single authored interaction clip's ground movement
so a Character3D reaches an Outliner marker on the floor, facing the marker's
forward direction at the authored time. It does not pose fingers or choose clips.
Add MotionRig Prop Grip downstream to fit a hand to a separate scene prop once
alignment has been confirmed.

## Source layout

The ground alignment node lives in `Library/Internal/motion_warp_node.cpp`.
Adaptive Traversal's route, contact, and overlay callbacks live in
`Library/Internal/adaptive_traversal_node.cpp`. `motion_warp_plugin.cpp`
registers both with the host. They share one plugin library; the existing
node names in saved graphs are unchanged.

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
alignment time: the host withholds the warp branch's events and any downstream
pose modifier that opts to wait for observed arrival. Prop Grip opts in; other
pose modifiers run normally. A graph without a root warp is unchanged.

The v1 scope is a fixed, upright floor target, a grounded non-predicted
Character3D and an upright rig with positive uniform scale. No moving target
tracking, vertical warps, navigation, blending competing warp nodes, or foot
planting. Keep post-arrival root translation stationary during the interaction hold. This feature is independent of PoseDrive and MotionRig.

## Host boundary

The shared library loading in the Editor and in a game is intentional. The
Editor Play session hosts the same runtime; that does not mean the plugin
links to EditorCore. Like PoseDrive, the library registers through the SDK.
The two graph types supply their editor labels, category, icons and optional
Outliner target picker through their descriptors. The graph host has no
MotionRig-specific arrival rule.

Adaptive Traversal supplies obstacle/landing selection, in-place timing, authored
root fitting, hand contact targets and timing, and debug presentation through the
graph SDK. The host validates landing and hand reach, sweeps the route and owns
controller movement; no teleport API is used. Fixed-step playback, clip and
skeleton sampling, two-joint pose application, and the generic viewport projection
remain host responsibilities. The level debug overlay is optional and does not
participate in runtime movement.

Before calling that migration complete, verify the host has no feature IDs or
private plugin includes, disabling/unloading the plugin leaves no registered
node or active movement, and a host with no Editor services still runs a
collision-checked vault and mantle. Compare blocked travel, planted hands and
the final contact against the prior recorded Editor behavior.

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

## Adaptive Traversal: vault and mantle

This separate graph node measures a barrier from its **solid collider**. It does
not pick objects in the Outliner or search the render mesh's triangles. The same
vault clip is re-timed along a route ending farther back for a deeper obstacle.
A higher/deeper obstacle can select a separate mantle clip and land on its top
instead. Distances are in meters and durations in seconds. The in-place
curve's Forward Start, Forward End, Rise End and Descent Start are normalized
phases (0–1). The host refuses invalid or obstructed curves. These limits
represent the authored character's reach, not a prop whitelist.

1. On a locally possessed Character3D with an upright capsule and built-in ground
   movement, attach a dedicated Animation Graph running on **Physics Step**.
   Disable separate root movement for this graph and use **in-place** clips.
2. Wire **Vault Clip → Adaptive Traversal → Output**. Vault Clip must be
   non-looping, start at zero, and use speed 1. For mantling, put a **Blend By
   Bool** between the clips and Adaptive Traversal: **True** = Mantle Clip,
   **False** = Vault Clip. Give it a distinct Bool graph parameter and set both
   blend times to zero. The graph drives this parameter at route selection.
3. In Play, face a reachable solid obstacle and press **Interact** (E on the
   default keyboard layout). The node only accepts while grounded. It
   checks travel with the same upright collision envelope as Character3D,
   verifies a stable landing with foot-area probes, and takes one route per
   press. In a moving scene it rechecks the path every physics step. A blocked
   attempt does not start the clip or move the body; if interrupted mid-air, normal
   gravity resumes at the last permitted position.

The node currently owns a **dedicated**, directly connected graph. It does not
layer traversal montages over a locomotion graph, anchor hands, steer moving
platforms, or support replicated/predicted pawns. Clearance is conservative
for irregular colliders; visually detailed props need a suitable solid
collision shape. The mantle's height limit is tunable, not unlimited. Static
flooring must support the whole landing footprint. Taller climbs, hand/foot
placement and locomotion transitions are distinct authoring work.

### Inspect a traversal attempt

Enable **Debug gizmo** on the **Adaptive Traversal** node, enter Play, and make
an Interact attempt. The level viewport keeps the latest result until the next
attempt or until you stop Play. The Game view supports normal perspective and
orthographic cameras. The themed legend identifies the detected collider and
forward probe, checked route and conservative body envelope, and destination
footprint. An error-colored envelope/X marks the last reported
blocked position when the physics query can locate one. The on-screen reason
distinguishes a refusal before takeoff from an interruption during movement.

The overlay is opt-in and records only Play-in-Editor observations. It uses the
same queries already required by Adaptive Traversal; it does not add gameplay
collision bodies, extra sweep queries, or runtime debug overlays to a shipped
game.

### Adapt an existing mantle grip

The mantle clip still owns the fingers, body pose, and timing. Build an in-place clip
with a real reach, plant, pull, and release. In the clip event track, add one
`Grip Start` at full hand contact and one `Grip End` when the hands start coming
off. Leave time before and after those events for the **Grip blend (clip s)**.

On **Adaptive Traversal**, enable **Adapt mantle grip** and select the two wrist bones.
For each wrist, the node uses its direct parent as the forearm and the next parent as
the upper arm. The clip's wrist positions determine the spacing of the contacts;
the node finds the obstacle's front face and flat top with collider rays. Adjust
**Grip inset** to move contact farther onto the top and **Wrist lift** to fit the
rig's wrist pivot. **Max wrist adjustment** limits the correction at the plant frame.

Approach and release blend wrist positions; the body does not lift until the plant
frame, and the two wrist frames stay fixed in world space through the hold. The solver
doesn't stretch either arm. If the clip, the wrist chains or the planned path cannot
sustain the grip, traversal is refused rather than snapping to the ledge. Use
**Debug gizmo** to see the refusal in Play-in-Editor. Old mantle graphs and low vaults
are unchanged when this option is off. This version supports static, near-square
ledges with a flat collider top and uniform arm scale. It does not move finger
joints, infer a grip from posed geometry, track moving ledges or switch to another
mantle clip automatically.

### Use an authored root-motion mantle

Enable **Mantle root motion** on Adaptive Traversal and select the clip's top-level
**Mantle root bone**. The non-looping clip must key real forward travel and vertical
rise on that bone. Put anticipation and crouching on the body bones, not a downward
or jumping arc on the movement root. The clip runs at its authored duration in this
mode; **Mantle duration** still applies to the legacy in-place mantle.

Traversal probes for the stationary ledge and landing first. It fits the authored
forward and vertical travel to the measured landing, within **Max root fit scale**,
and checks the capsule along every segment. There is no added height arc: the route
won't rise above the landing envelope. The controller applies the checked root
translation once, removes that channel from the visible skeleton, and tests the
capsule again during movement. A mismatched or blocked clip is refused; the legacy
arc is not a fallback while this option is enabled.

When **Adapt mantle grip** is also enabled, place **Grip Start** before the first
upward root key. Hands keep their fixed contacts while in reach for the authored
window. **Grip End** hands control back to the clip; it does not trigger an extra lift.
Author the pull and the step onto the top in the clip. Foot planting and separate
mesh collision are not implied by capsule clearance. Existing vaults and in-place
mantles are unchanged with **Mantle root motion** off.


### Vault probe versus takeoff

The detection sweep can see a barrier at the configured Probe reach, but a
Vault is accepted only when the current capsule sweep can reach the obstacle
within Vault takeoff gap (default 0.10 m). A farther attempt leaves the controller free to approach without advancing the Vault clip. Walk closer
and press Interact again. Mantle and airborne
Catch keep their own gates. This is a start gate, not an input buffer or a
promise of contact timing within a specific animation.

### Optional low-vault handoff to locomotion

For a controller-driven player, use a **Physics** Animation Driver with **In
Place** root motion, turn on **Locomotion handoff** on Adaptive Traversal, and wire the graph as:

```text
non-looping Vault Clip -> Adaptive Traversal -> True
existing locomotion graph (for example PoseDrive) -> False
True/False -> Blend by Bool -> Output
```

Give the outer **Blend by Bool** a dedicated **Script Bool** parameter, initially
false; the engine owns this parameter. Set the entry and return fades for the
character and clips. While the route owns the capsule, the vault clip follows
the checked route clock. The last authored sample is evaluated on touchdown.
On the next animation step the existing locomotion branch runs on normal time.
A refused or blocked vault leaves locomotion in charge and does not advance a
partial traversal clip. Keep the locomotion graph's existing desired movement/
gait inputs and, for frame matching within PoseDrive, its live pose and trajectory
query bindings. If **False** connects directly to a playback source such as
PoseDrive, **Query fresh locomotion pose** optionally reseeds that source once
after a successful vault so it sees the live return query instead of the
pre-vault clip cursor. Leave it off for a graph that should resume its previous
playback state. The handoff does not choose a sprint clip or author IK contacts;
it does not remove slides authored into clips or alter collision rules.

Direct `Adaptive Traversal -> Output` graphs retain their original behavior.
The optional outer handoff currently applies only to the single low-vault clip
input, not to the mantle clip-selector layout or Catch. Collision clearance is
not proof of hand/foot contact for an arbitrary action clip.
