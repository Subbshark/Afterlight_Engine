# Engine/Runtime/Scene

The scene-hierarchy layer: scene graph, serializer, prefabs, particle runtime, and the scene
Node registry. Written down per the 2026-09-17 audit because this module is the
third corner of a triangle new contributors historically confuse:

## The entity/scene/node boundary — who owns what

| Concern | Module | Lives at / include prefix | Mental model |
|---|---|---|---|
| **Entity + component storage (ECS)** | `Engine/Runtime/Entity` | `ae/entity/*` | `Entity` is just an id; components are plain structs in archetype chunks; `IEntityManager` owns lifecycle + queries. Data-oriented. |
| **Component definitions** | `Engine/Runtime/Component` | `ae/component/*` | One `.h` + `.cpp` pair per component (Transform, Camera, Light, Mesh, ...): the struct + function declarations live in the header, its validators/behavior in the matching `.cpp`. The concept, the type-info template, and the `Entity` handle stay header-only (they cannot or should not leave the header). |
| **Hierarchy + transforms parenting** | **this module** | `ae/scene/*` (graph, serializer, prefab) | `SceneGraph` parents entities and propagates `TransformComponent` → `WorldTransformComponent`. Hierarchy is *components*, not node objects. |
| **Typed "Node" vocabulary** | this module (`ae/scene/objects/`) + `Engine/Runtime/Objects` (`ae/objects/...`) | registry + structs | `SceneObjectKind` + the registry map a node kind to its real backing struct/components. Node files are grouped by domain: general 3D (`Objects/3D`), physics 3D (`Objects/3D/Physics`), AI/navigation (`Objects/AI/3D`), animation (`Objects/Animation`), and Canvas/UI. Each definition is a creation recipe, never a second copy of component storage. A "Object3D" is a vocabulary over entities+components, **not** a parallel object tree. |

## The rules that keep this triangle from duplicating itself

1. **One truth per concept.** World position lives in `WorldTransformComponent` only; node
   structs never shadow their own transform state.
2. **New behavior attaches to entities as components** whenever practical; add a node *kind*
   only when the editor/serializers/tools need a named, user-attachable concept.
3. **No second hierarchy.** `SceneNodeRegistry` knows node kinds; `SceneGraph` knows
   parenting. If a feature wants a tree, extend the graph — don't build a shadow tree of
   node pointers.
4. There *was* a compatibility-alias facade (`using XNode = XComponent;` per node type);
   it was deliberately deleted when nothing used it (see `scene_object_ae.h`'s own header
   comment). Do not reintroduce alias shims.

### First-person Camera Gimbal

Author these objects together in the **Entity Editor** for a reusable player.
References inside the same Entity asset remap when it is placed in a Level;
each player instance has its own target. Level-only rigs may use the same setup.

- Add a BoneAttachment3D under Player3D, choose its Skeleton and eye bone, and
  add Camera3D directly as a child of the attachment. **Bone Motion Gimbal**
  is enabled by default on Camera3D; the Inspector's **Active** indicator
  shows when the attachment is bound. This is evaluated both while authoring
  (including animation preview) and in Play, without changing authored camera
  transforms or moving objects in the Outliner.
- No Camera Root or Camera Gimbal Anchor assignment is required for this
  layout. An existing Camera Root pointing to the attachment selects its
  eligible camera child. Body motion and input look remain immediate; the
  camera cancels the attachment rotation and filters local positional motion
  using **Camera3D / Gimbal / Position Half-Life**. Zero means no positional filtering.
  Disable Bone Motion Gimbal to use ordinary bone inheritance.
- The older independent CameraPivot and separate Camera Gimbal Anchor layout
  remains supported, with its own Player3D **Gimbal Half-Life**.
- Add a Marker3D named `LookTarget` and assign it as **Camera Look Target**.
  Play moves it along the current camera ray at **Look Target Distance**. Keep
  it out of the camera's parent chain. Leaving it unset changes no existing
  fixed Look At target.
- In the AnimGraph's Look At node, use **Object** as its target source and select
  `LookTarget` directly. For a bone-child camera, use a separate marker under
  Player3D, outside the BoneAttachment branch. The Animator reads its position
  in skeleton space before posing any bones. A reference to an object attached to the same moving skeleton
  is refused to prevent a feedback loop.
- Alternatively, to have the head follow via a parameter, add a Vector3 AnimGraph parameter named
  `CameraLookTarget` to the graph that drives the anchor's skeleton. Set the
  existing Look At node to **Parameter** and pick that name. The engine supplies
  a skeleton-space point before evaluating the graph. A Fixed or Bone target is
  not overridden, and the head's rotation never controls the camera pivot.
