# Engine/Runtime/Objects/Animation

This folder owns animation-facing scene-node definitions and implementations:

- `AnimationSequencer` and `AnimationGraph` (pure-Node authoring and playback behavior)
- `Skeleton3D` and `BoneAttachment3D` (3D skeletal authoring data)
- `BoneModifier3D` and `AnimationDriver` abstract bases

The underlying animation runtime, clip types, and state machine remain in
`Engine/Runtime/Animation`; component data remains in `Engine/Runtime/Component`.
These sources currently compile into the existing `ae_objects_3d` target together with the other
scene-node categories, so this is an ownership/layout boundary rather than a new linked library.
The full 3D node aggregate includes `all_animation_objects_3d_ae.h`.

## Bone attachments

To carry a prop or camera, parent it under a `BoneAttachment3D`, pick the character's
`Skeleton` and then choose a `Bone`. Use the attachment's bone-local Position/Rotation/Scale
to tune the fit. Entity Editor clip and graph previews update the attachment, even when
simulation is stopped. If a retarget/import changed bone names, reselect the bone on the
new skeleton. The Bone picker binds by name; the separate Bone Index field is an explicit
override when intentionally entered.

### Socket Binding

For a rigged held prop, put one **Socket Binding** (Bones palette) immediately before
the prop Animation Graph's Output. Its normal pose output remains unchanged. Attach
the prop or an ancestor of its skeleton using the existing BoneAttachment3D reference
to the holder's skeleton and an actual attachment bone. Changing that reference
changes the holder; disabling it releases the previous overlay. The node does not scan
the scene for characters, and it never drives a bone solely because it exists.

The current contract transfers exact, unique, named authored skeletal clip tracks,
including tracks not present on the prop rig. Use compatible local bone frames
(retarget incompatible character rigs first). Blends/state changes transfer weighted
authored tracks; a missing track fades to the holder's own pose. A masked layer cannot
claim an unkeyed bone. Procedural modifiers still operate on the prop but do not
create transfer tracks. Driver position/rotation/scale switches are respected; the
native clip format stores complete TRS samples. Duplicate names or competing props
claiming the same holder bone are intentionally rejected. Consumed root travel is
not forwarded. Montage slots transfer only keyed tracks sampled at their actual segment time.
Inertial transitions, slots without authored-track provenance, external playback and
additive layers without sparse bind-reference provenance intentionally suppress
transfer rather than guessing. These are not equivalent to full retargeting.

The scene restores previous overlay channels before the next animation evaluation
and applies the current sample once before bone attachments. The saved graph does
not contain live holder handles or transfer samples. No optional plugin is required.
