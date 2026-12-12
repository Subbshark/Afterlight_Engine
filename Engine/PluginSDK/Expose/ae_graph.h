/* Copyright (c) 2026 Westward Studio. All Rights Reserved. */

#ifndef AE_GRAPH_H
#define AE_GRAPH_H

/*
 * ae.graph.v1 - animation graph node types.
 *
 * Capability: "ae.runtime.graph". Runtime (also in the editor, where graphs are previewed).
 *
 * A plugin supplies a node type; an author puts nodes of it in an animation graph and sets its settings. Each step the
 * type decides which clip the node plays and where in it; the engine does the rest as for a clip node (sampling,
 * conforming to the skeleton, root motion, events, fading). Optional pose modifiers receive a bounded parent-local
 * pose after their input is sampled.
 *
 * Instances belong to the graphs that made them and may be stepped on any thread, one step at a time per instance.
 * When the plugin unloads, the host destroys every instance that is still alive (through `destroy`) before the
 * library goes. Playback nodes then show no pose; modifiers pass their input through.
 */

#include "ae_plugin_abi.h"
#include "ae_animation.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_GRAPH "ae.graph.v1"
#define AE_CAPABILITY_RUNTIME_GRAPH "ae.runtime.graph"
#define AE_GRAPH_POSE_MODIFIER_VERSION 3u

/* What a node holds: its settings. Valid for the call it is passed to. */
typedef struct AeGraphNodeView AeGraphNodeView;
/* What a step knows besides AeGraphStep: the graph's parameters. Valid for the call it is passed to. */
typedef struct AeGraphStepContext AeGraphStepContext;

#define AE_GRAPH_SETTING_FLOAT 0
#define AE_GRAPH_SETTING_BOOL 1
#define AE_GRAPH_SETTING_TEXT 2

typedef struct AeGraphStep {
    uint32_t structSize;
    float deltaSeconds;
    /* What the node is playing now (0 before it has played anything), where in it, and whether it plays. */
    uint64_t playingClip;
    double playingTimeSeconds;
    int32_t playing;
    /* Optional suffix, covered by structSize. A node ID is local to its actual owner, not a display name.
     * Edit/preview evaluation has isLive=0 and no owner, even when it uses a copy of the same graph. */
    uint32_t graphNodeId;
    uint32_t ownerIndex;
    uint32_t ownerGeneration;
    int32_t isLive;
} AeGraphStep;

/* What a type asks the node to play. */
typedef struct AeGraphPlayback {
    uint32_t structSize;
    uint64_t clip; /* an asset guid */
    double timeSeconds;
    float speed;
    int32_t loop;
    float fadeSeconds; /* from what was playing (0 cuts) */
} AeGraphPlayback;

/* Borrowed for one modifyPose call. Parents precede children; units are meters.
 * A modifier must return AE_OK to commit its output. Failure preserves the input.
 * Only rotations may change; translation and scale remain owned by the input animation. */
typedef struct AeGraphPoseBone {
    const char* name;
    int32_t parent;
} AeGraphPoseBone;
/* A sphere collider sampled from a scene object. Coordinates and radius are in skeletal pose space. */
typedef struct AeGraphTargetSphere {
    float center[3];
    float radius;
} AeGraphTargetSphere;
/* Optional convex primitive target. Rotation is collider-local to skeletal pose space (xyzw).
 * Capsule height is end-to-end; cylinder height is flat end to flat end. */
typedef enum AeGraphTargetShape {
    AE_GRAPH_TARGET_BOX = 0,
    AE_GRAPH_TARGET_SPHERE = 1,
    AE_GRAPH_TARGET_CAPSULE = 2,
    AE_GRAPH_TARGET_CYLINDER = 3
} AeGraphTargetShape;
typedef struct AeGraphTargetPrimitive {
    float center[3];
    float rotation[4];
    float halfExtents[3];
    float radius;
    float height;
    uint32_t shape;
} AeGraphTargetPrimitive;
/* Borrowed two-sided triangle surface. Inputs/nearest point and signed clearance
 * are skeletal meters. Pass a=b for a point query; nearest may be NULL.
 * The callback is valid only during modifyPose. Do not store its context. */
typedef struct AeGraphTargetMesh {
    const void* context;
    float (*segmentDistance)(const void* context, const float a[3], const float b[3], float nearest[3]);
} AeGraphTargetMesh;
/* Copyable motion metadata for the selected target; no live handles. A sweep
 * may compare origins only while entity, geometry and the linear transform match.
 * signature stores three linear columns for meshes (rotation, scale and mirrors),
 * or a rotation and shape dimensions for primitives. */
typedef struct AeGraphTargetMotion {
    uint64_t entity;
    uint64_t geometry;
    float origin[3];
    float signature[9];
} AeGraphTargetMotion;
typedef struct AeGraphPose {
    uint32_t structSize;
    uint32_t boneCount;
    const AeGraphPoseBone* bones;
    AeBoneTransform* local;
    /* Optional borrowed bind-pose locals. Check structSize before reading.
     * This is the same bone order as local, not the current animation clip. */
    const AeBoneTransform* restLocal;
    /* Optional borrowed sphere. Check structSize; NULL means no supported bound collider this step. */
    const AeGraphTargetSphere* targetSphere;
    /* Optional borrowed collider. Check structSize; null for unsupported targets. */
    const AeGraphTargetPrimitive* targetPrimitive;
    /* Optional mesh path; check structSize before reading. */
    const AeGraphTargetMesh* targetMesh;
    /* Optional selected-target motion metadata; check structSize. */
    const AeGraphTargetMotion* targetMotion;
} AeGraphPose;

/* A saved node of this type still loads, edits and steps, but cannot be added from the new-node palette. */
#define AE_GRAPH_NODE_HIDE_FROM_PALETTE 1u

/* Optional single-input ground root-motion modifier. A host supplies a
 * non-looping Clip's sampled skeleton-space ground path and observed actor
 * transform before movement. All headings are radians about +Y.
 * The host sends output through its character controller; never teleport.
 * No state, pointers or scene handles may be retained from the input. */
typedef struct AeGraphWarpWindow {
    double startSeconds, endSeconds;
    float markerOffsetXZ[2]; /* marker-local X/Z, in meters after marker scale */
    float markerYawOffset;  /* radians */
} AeGraphWarpWindow;
typedef enum AeGraphWarpStatus {
    AE_GRAPH_WARP_WAITING = 0,
    AE_GRAPH_WARP_MOVING = 1,
    AE_GRAPH_WARP_ALIGNED = 2,
    AE_GRAPH_WARP_BLOCKED = 3,
    AE_GRAPH_WARP_OUT_OF_RANGE = 4,
    AE_GRAPH_WARP_UNAVAILABLE = 5
} AeGraphWarpStatus;
typedef struct AeGraphWarpStep {
    double before, now;
    float deltaSeconds;
    float rawBeforeXZ[2], rawNowXZ[2], rawEndXZ[2];
    float actorXZ[2], targetXZ[2];
    float actorYaw, targetYaw, skeletonYaw, skeletonScale;
    uint64_t clip;
    /* valid false means a missing/changed target, unsupported controller,
     * invalid trajectory or suspended evaluation. No correction may be made. */
    uint32_t valid;
} AeGraphWarpStep;
typedef struct AeGraphWarpOutput {
    uint32_t status; /* AeGraphWarpStatus */
    float moveXZ[2]; /* world displacement for this physics step */
    float yaw; /* desired world actor yaw, used only while MOVING */
} AeGraphWarpOutput;

typedef struct AeGraphNodeType {
    uint32_t structSize;
    /* What nodes call it ("vendor.name"). */
    const char* typeName;
    void* user;
    /* Why the node's settings cannot be used: copy the reason out (NUL-terminated, cut to `capacity`) and return the
     * size it needs, NUL included. 0: the settings are fine. */
    uint32_t (*validate)(void* user, const AeGraphNodeView* node, char* buffer, uint32_t capacity);
    /* A new instance for the node, or NULL when it cannot be made (the node then shows no pose). */
    void* (*create)(void* user, const AeGraphNodeView* node);
    /* An independent copy (copying a graph does not share one search's memory). NULL when it cannot be copied. */
    void* (*clone)(void* user, void* instance);
    void (*destroy)(void* user, void* instance);
    /* One step: 1 when `out` holds a change to play, 0 to carry on with the current one. */
    int32_t (*step)(void* user, void* instance, const AeGraphStepContext* context, const AeGraphStep* step,
                    AeGraphPlayback* out);
    /* Why the node does what it does, for tools (same copy-out as validate; 0: nothing to say). May be NULL. */
    uint32_t (*explain)(void* user, void* instance, char* buffer, uint32_t capacity);
    /* The settings an author can set on the node, for the editor's controls (same copy-out as validate; 0: the type
     * describes none). One line per setting, fields separated by a tab:
     *   kind  name  label  tooltip  minimum  maximum  step  defaultNumber  defaultText  [choice ...]
     * kind is "number", "bool", "text", "bone" or "choice". The numbers are plain decimals (empty: the default). A text holds
     * no tab and no line break. May be NULL; read only when `structSize` covers it. */
    uint32_t (*describe)(void* user, const AeGraphNodeView* node, char* buffer, uint32_t capacity);
    /* Optional: flags are read only when covered by structSize. Unassigned bits must be zero. */
    uint64_t flags;
    /* Optional extension, read only when structSize covers it. Non-NULL means a single-input
     * pose modifier, not a playback source. No pointer may be retained after the call. */
    AeResult (*modifyPose)(void* user, void* instance, const AeGraphStepContext* context,
                           float deltaSeconds, AeGraphPose* pose);
    /* Optional pair, read only when both fields are covered by structSize.
     * A root warp is a single-input modifier; it may not also modify bones. */
    int32_t (*rootWarpWindow)(void* user, void* instance, AeGraphWarpWindow* out);
    void (*stepRootWarp)(void* user, void* instance, const AeGraphWarpStep* step, AeGraphWarpOutput* out);
} AeGraphNodeType;

typedef struct AeGraphService {
    AeServiceHeader header;

    /* AE_ERR_BUSY when a type of that name is registered; AE_ERR_INVALID_ARGUMENT for an incomplete one. The type
     * goes when the plugin unloads. */
    AeResult (*registerNodeType)(const AeHost* host, const AeGraphNodeType* type);

    /* A node's settings. */
    uint32_t (*settingCount)(const AeGraphNodeView* node);
    /* The setting's name (copy-out as above; 0 for an index out of range) and its AE_GRAPH_SETTING_* kind. */
    uint32_t (*settingName)(const AeGraphNodeView* node, uint32_t index, char* buffer, uint32_t capacity, int32_t* kind);
    /* Float and Bool settings. AE_ERR_NOT_FOUND when the node has no such number. */
    AeResult (*settingNumber)(const AeGraphNodeView* node, const char* name, double* value);
    /* A Text setting: the size it needs, NUL included; 0 when the node has no such text. */
    uint32_t (*settingText)(const AeGraphNodeView* node, const char* name, char* buffer, uint32_t capacity);
    uint32_t (*nodeName)(const AeGraphNodeView* node, char* buffer, uint32_t capacity);

    /* The graph's parameters, read only. AE_ERR_NOT_FOUND when the graph has no such parameter. */
    AeResult (*parameterNumber)(const AeGraphStepContext* context, const char* name, double* value);
    AeResult (*parameterVector)(const AeGraphStepContext* context, const char* name, float* xyz);
    /* Largest node descriptor understood by this host. Check header.structSize before reading. */
    uint32_t nodeTypeStructSize;
} AeGraphService;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* AE_GRAPH_H */
