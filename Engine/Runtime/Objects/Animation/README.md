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
