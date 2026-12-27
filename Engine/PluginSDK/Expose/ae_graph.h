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
#define AE_GRAPH_FOOT_CONTACT_VERSION 4u
#define AE_GRAPH_TERRAIN_CONTACT_VERSION 5u
#define AE_GRAPH_JOINT_GUIDES_VERSION 6u
#define AE_GRAPH_PLAYBACK_RATE_VERSION 7u
#define AE_GRAPH_LOOK_TARGET_VERSION 8u
#define AE_GRAPH_CONTROLLER_MOTION_VERSION 9u
#define AE_GRAPH_POSE_SETTLE_VERSION 10u
#define AE_GRAPH_SETTLE_FACING_VERSION 11u
#define AE_GRAPH_TRAJECTORY_TRACE_VERSION 18u
#define AE_GRAPH_PLAYBACK_STATUS_VERSION 19u
#define AE_GRAPH_LABELED_CHOICES_VERSION 20u

/* v20 adds the optional labeled-choice field-description wire format. */

/* What a node holds: its settings. Valid for the call it is passed to. */
typedef struct AeGraphNodeView AeGraphNodeView;
/* What a step knows besides AeGraphStep: the graph's parameters. Valid for the call it is passed to. */
typedef struct AeGraphStepContext AeGraphStepContext;

#define AE_GRAPH_SETTING_FLOAT 0
#define AE_GRAPH_SETTING_BOOL 1
#define AE_GRAPH_SETTING_TEXT 2

/* Stock controller snapshot. World-space planar metres/seconds and metres.
 * right/forward form the controller's basis in that same world space.
 * Only supplied for live fixed-step graphs; pointer is borrowed during step. */
typedef struct AeGraphControllerMotion {
    uint32_t structSize;
    uint32_t grounded, braking, blocked;
    uint64_t source, sequence;
    float seconds, remainingStopMetres;
    float actual[3], desired[3], travel[3], position[3], right[3], forward[3];
} AeGraphControllerMotion;

/* Exact controller-root-relative query samples in the baked planar basis,
 * plus measured past positions in world metres. Borrowed for the callback only. */
typedef struct AeGraphTrajectoryTrace {
    float query[5][4]; /* seconds, lateral, forward, facing degrees */
    float past[3][3];
    uint32_t pastCount;
    int32_t stageRows[5]; /* slot #1..#5, -1 means no eligible row */
} AeGraphTrajectoryTrace;

/* Actual source playback status, independent of a search database's indexed time range.
 * pendingClip is an unanswered request; unavailableClip is the most recent incompatible or timed-out asset.
 * The pending request does not replace the playing clip or advance its fade. Borrowed for this step. */
typedef struct AeGraphPlaybackStatus {
    uint32_t structSize;
    uint32_t atEnd;
    uint64_t pendingClip;
    uint64_t unavailableClip;
    double durationSeconds;
} AeGraphPlaybackStatus;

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
    uint32_t reserved; /* separates capability bits from legacy tail padding */
    uint32_t playbackCapabilities; /* optional; covered by structSize */
    const AeGraphControllerMotion* controllerMotion; /* v9 suffix */
    /* Reserved, zero: do not reuse the experimental trajectory callback offsets. */
    void* reservedExperimentalTrajectory[2];
    void* trajectoryContext; /* v18, borrowed until Step returns */
    void (*publishTrajectory)(void*, const AeGraphTrajectoryTrace*); /* v18 */
    const AeGraphPlaybackStatus* playbackStatus; /* v19, optional */
} AeGraphStep;

/* Advertised in AeGraphStep::playbackCapabilities. Set the rate of the same active clip without a seek, restarting
 * its events, changing loop mode or interrupting its existing fade. A stale
 * clip id is ignored. A finite nonnegative speed is required; 0 holds. */
#define AE_GRAPH_PLAYBACK_RATE_ONLY 1u

/* Version 10: start a visual-only eased handoff from the currently sampled pose.
 * PLANTED_SETTLE additionally carries bounded pose follow-through and fades the
 * outgoing authored foot contacts. It requires POSE_SETTLE. Neither flag can be
 * combined with RATE_ONLY; fadeSeconds controls the settle, with zero a cut. */
#define AE_GRAPH_PLAYBACK_POSE_SETTLE 2u
#define AE_GRAPH_PLAYBACK_PLANTED_SETTLE 4u

/* Version 11: with POSE_SETTLE, hold the evaluated skeletal heading through
 * braking and idle for the live stock controller. Presentation only: do not
 * rotate the controller, collider, or root displacement. New input releases
 * the hold over fadeSeconds. Unsupported bindings fall back to pose settle. */
#define AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING 8u

/* What a type asks the node to play. */
typedef struct AeGraphPlayback {
    uint32_t structSize;
    uint64_t clip; /* an asset guid */
    double timeSeconds;
    float speed;
    int32_t loop;
    float fadeSeconds; /* from what was playing (0 cuts) */
    uint32_t reserved; /* kept zero; separates the flags from legacy tail padding */
    uint32_t flags; /* optional, covered by structSize and advertised capabilities */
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
/* Table v4. Immutable snapshot for this evaluation only. No world handles.
 * owner, skeleton and support are opaque continuity tokens. A null snapshot
 * means no safe live support (including authoring preview and direct root travel).
 * Positions are world metres. The support is the top of a static level box.
 * Each contact is the sampled, blended marker weight (left, right), or -1
 * for missing / inconsistent timing. Never retain this pointer. */
typedef struct AeGraphTerrainHit {
    uint64_t surface;
    float position[3], normal[3];
} AeGraphTerrainHit;

typedef struct AeGraphFootContact {
    uint32_t structSize, version;
    uint64_t owner, skeleton, support;
    float position[3], rotation[4], scale; /* skeleton to world, xyzw, uniform */
    float groundY, minXZ[2], maxXZ[2];
    float contact[2];
    float stepSeconds; /* physics clock, independent of clip speed */
    /* v5 suffix. Only available synchronously inside modifyPose on live physics.
     * Borrowed, read-only, bounded vertical casts against static exact colliders
     * using the controller's collision mask. Do not retain or call on another thread.
     * Returns 1 for a valid static hit, 0 for absent/unsupported/occluded support.
     * groundY/bounds are only usable when they describe a level box. */
    const void* terrainContext;
    int32_t (*terrainDown)(const void*, const float from[3], float distance, AeGraphTerrainHit* hit);
} AeGraphFootContact;

/* Optional sample from a directly connected built-in Look At node.
 * Coordinates are in skeleton space, exactly as sampled by Look At before solving.
 * The record is only valid during modifyPose; valid=0 means a connected but
 * inactive/unresolved input. Indices refer to AeGraphPose::bones; -1 for a non-bone target. */
typedef struct AeGraphLookTarget {
    uint32_t structSize;
    uint32_t valid;
    float position[3];
    int32_t aimedBone;
    int32_t targetBone;
    float alpha;
} AeGraphLookTarget;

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
    /* Optional v4 suffix. Check structSize on both records and the table version. */
    const AeGraphFootContact* footContact;
    /* v8 suffix. NULL means the pose input is not directly connected to Look At. */
    const AeGraphLookTarget* lookTarget;
} AeGraphPose;

/* A saved node of this type still loads, edits and steps, but cannot be added from the new-node palette. */
#define AE_GRAPH_NODE_HIDE_FROM_PALETTE 1u

/* Pose modifiers may opt to wait until an upstream root warp reached its target.
 * With no upstream warp, the modifier runs normally. */
#define AE_GRAPH_NODE_WAIT_FOR_ROOT_WARP 2u

/* Opt in only on table v4 or newer. Pose modifier only. */
#define AE_GRAPH_NODE_FOOT_CONTACT 4u
/* Requires FOOT_CONTACT too. Opt in only on table v5 or newer. */
#define AE_GRAPH_NODE_TERRAIN_CONTACT 8u

/* A pose modifier can use skeleton rest transforms when its input has no pose. */
#define AE_GRAPH_NODE_ACCEPTS_REST_POSE 16u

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

/* Editor presentation hints. They do not affect graph evaluation. */
typedef enum AeGraphNodeIcon {
    AE_GRAPH_ICON_DEFAULT = 0,
    AE_GRAPH_ICON_HAND_ANCHOR,
    AE_GRAPH_ICON_TWO_BONE_IK,
    AE_GRAPH_ICON_TURN,
    AE_GRAPH_ICON_EYE,
    AE_GRAPH_ICON_GRIP,
    AE_GRAPH_ICON_COLLIDER,
    AE_GRAPH_ICON_MARKER
} AeGraphNodeIcon;
typedef enum AeGraphSceneTargetKind {
    AE_GRAPH_SCENE_TARGET_NONE = 0,
    AE_GRAPH_SCENE_TARGET_TRANSFORM,
    AE_GRAPH_SCENE_TARGET_SURFACE
} AeGraphSceneTargetKind;

/* Borrowed pure-data root route fitting. The plugin may change only the output positions.
 * The host still checks timing, anchors and swept collision before moving. */
#define AE_GRAPH_MAX_ROOT_ROUTE_KEYS 1024u
typedef struct AeGraphRootRouteKey {
    float phase; /* normalized clip time, strictly increasing from 0 to 1 */
    float position[3]; /* authored world-oriented offsets in, world capsule centres out */
} AeGraphRootRouteKey;
typedef struct AeGraphRootRouteRequest {
    uint32_t structSize;
    uint32_t count;
    const AeGraphRootRouteKey* authored;
    float start[3], landing[3], forward[3];
} AeGraphRootRouteRequest;

/* Pure route proposal. A plugin can query but not move the world. Entity IDs are
 * opaque for this call; 0 is invalid. An accepted proposal still needs a host sweep. */
typedef struct AeGraphRouteHit {
    uint64_t entity;
    float position[3], normal[3], travel;
} AeGraphRouteHit;
typedef struct AeGraphRouteWorld {
    uint32_t structSize;
    const void* context;
    int32_t (*occupied)(const void*, const float center[3]);
    int32_t (*sweep)(const void*, const float center[3], const float displacement[3], float skin,
                     AeGraphRouteHit* out);
    int32_t (*staticBounds)(const void*, uint64_t entity, float min[3], float max[3]);
    int32_t (*supported)(const void*, uint64_t entity, const float center[3], const float half[3]);
} AeGraphRouteWorld;
typedef struct AeGraphCharacterRouteRequest {
    uint32_t structSize;
    const AeGraphRouteWorld* world;
    float start[3], half[3], forward[3];
    uint32_t canMantle; /* the graph has a suitable second clip */
} AeGraphCharacterRouteRequest;
typedef enum AeGraphRouteResult {
    AE_GRAPH_ROUTE_INVALID = 0, AE_GRAPH_ROUTE_NO_OBSTACLE, AE_GRAPH_ROUTE_UNSUPPORTED,
    AE_GRAPH_ROUTE_OUTSIDE_REACH, AE_GRAPH_ROUTE_NO_LANDING, AE_GRAPH_ROUTE_ACCEPTED
} AeGraphRouteResult;
#define AE_GRAPH_ROUTE_PROBED 1u
#define AE_GRAPH_ROUTE_OBSTACLE 2u
#define AE_GRAPH_ROUTE_LANDING 4u
#define AE_GRAPH_ROUTE_BLOCKED 8u
#define AE_GRAPH_ROUTE_MANTLE 16u
typedef struct AeGraphCharacterRoute {
    uint32_t flags, result; /* AeGraphRouteResult */
    uint64_t obstacle, support;
    float probeEnd[3], obstacleCenter[3], obstacleHalf[3], landing[3], blocked[3];
    float apexY, duration;
} AeGraphCharacterRoute;

/* Editor offers these standard, optional read-only setup actions. */
#define AE_GRAPH_SETUP_STANCE 1u
#define AE_GRAPH_SETUP_LEFT 2u
#define AE_GRAPH_SETUP_RIGHT 4u
#define AE_GRAPH_SETUP_MAX_FIELDS 24u
typedef struct AeGraphSetupBone {
    const char* name;
    int32_t parent;
    float worldPosition[3], worldRotation[4]; /* rest pose, quaternion x/y/z/w */
} AeGraphSetupBone;
typedef struct AeGraphSetupRig {
    uint32_t structSize, count;
    const AeGraphSetupBone* bones;
    const void* context;
    int32_t (*findHumanoidRole)(const void*, const char* role); /* standardized AE humanoid skeleton role */
} AeGraphSetupRig;
typedef struct AeGraphSetupField {
    char key[48];
    uint32_t isBone; /* bone index when set; otherwise numeric value */
    uint32_t bone;
    float value;
} AeGraphSetupField;
typedef struct AeGraphSetupOutput {
    uint32_t count;
    AeGraphSetupField fields[AE_GRAPH_SETUP_MAX_FIELDS];
    char message[256];
} AeGraphSetupOutput;

/* Editable point relative to a posed bone or the skeleton (empty frameBone).
 * The host owns projection, picking and undo. The plugin names the settings
 * changed by a drag and the optional bones/shape to visualize. */
typedef struct AeGraphTargetGuide {
    char label[64], frameBone[128], measureBones[3][128];
    char offsetKeys[3][48], distanceKey[48];
    float offset[3], aimAxis[3], aimDistance, sphereRadius;
} AeGraphTargetGuide;

/* Optional orientation of an editor gizmo. Values are a quaternion (x,y,z,w)
 * relative to frameBone, or the skeleton when that name is empty. If no point
 * guide is supplied, pivotBone places a rotation-only gizmo on that posed bone.
 * Host owns world-axis interaction, settings writes and undo. */
typedef struct AeGraphTargetRotation {
    char frameBone[128], pivotBone[128];
    char rotationKeys[4][48];
    float rotation[4];
} AeGraphTargetRotation;

/* Normalized in-place capsule route. The plugin supplies timing; the host validates
 * and sweeps the result. The lift begins at 0, and descent ends at 1. */
typedef struct AeGraphRouteCurve {
    float horizontalStart, horizontalEnd, riseEnd, descentStart;
} AeGraphRouteCurve;

/* Optional geometry for targetGuide. Indices 0..2 refer to measureBones,
 * index 3 is the draggable target. The host resolves world points and projects. */
#define AE_GRAPH_GUIDE_TARGET 3u
#define AE_GRAPH_GUIDE_MAX_LINES 8u
#define AE_GRAPH_GUIDE_DASHED 1u
#define AE_GRAPH_GUIDE_DOT_FROM 2u
#define AE_GRAPH_GUIDE_DOT_TO 4u
#define AE_GRAPH_GUIDE_DIM 4u /* an additional tone for guide lines only */
typedef struct AeGraphGuideLine {
    uint32_t from, to, measureFrom, measureTo, tone, flags;
    float minimumLength;
    char label[40]; /* optional readout; measureFrom and measureTo select the points */
} AeGraphGuideLine;
typedef struct AeGraphGuideLines {
    uint32_t count;
    AeGraphGuideLine lines[AE_GRAPH_GUIDE_MAX_LINES];
} AeGraphGuideLines;

/* Read-only overlay edges for procedural joint helpers. Indices reference the
 * borrowed skeleton passed to jointGuides. The host projects current posed joints.
 * No graph settings, bones or scene objects are created by this callback. */
#define AE_GRAPH_MAX_JOINT_GUIDES 32u
typedef struct AeGraphJointGuide {
    uint32_t fromBone, toBone, tone; /* AeGraphOverlayTone or AE_GRAPH_GUIDE_DIM */
} AeGraphJointGuide;
typedef struct AeGraphJointGuides {
    uint32_t count;
    AeGraphJointGuide edges[AE_GRAPH_MAX_JOINT_GUIDES];
} AeGraphJointGuides;

#define AE_GRAPH_ROUTE_DEBUG 1u
#define AE_GRAPH_ROUTE_AUTHORED_ROOT 2u
#define AE_GRAPH_ROUTE_PLANT_HANDS 4u
typedef struct AeGraphRoutePolicy {
    uint32_t flags;
    char rootBone[128], wrist[2][128];
    float reach, inset, lift, maxAdjustment;
} AeGraphRoutePolicy;
/* Read-only, world-space probe for an effect contact. The callback may not retain
 * the request or query after returning. The host owns scene masks and filtering. */
typedef struct AeGraphSurfaceHit {
    uint64_t entity;
    float position[3], normal[3];
} AeGraphSurfaceHit;
typedef struct AeGraphSurfaceContactRequest {
    uint32_t structSize;
    uint64_t surface;
    float characterStart[3], forward[3], authoredPoint[3], surfaceTop, probeReach;
    const void* context;
    int32_t (*raycast)(const void*, const float from[3], const float direction[3],
                       float distance, AeGraphSurfaceHit* out);
} AeGraphSurfaceContactRequest;

/* Optional editor diagnostics for a host-checked route. No scene mutations or
 * Editor dependencies. Vec3 arrays, strings and draw capabilities are borrowed. */
typedef enum AeGraphRouteTraceState {
    AE_GRAPH_TRACE_NONE, AE_GRAPH_TRACE_IN_PROGRESS, AE_GRAPH_TRACE_COMPLETE,
    AE_GRAPH_TRACE_REFUSED, AE_GRAPH_TRACE_INTERRUPTED
} AeGraphRouteTraceState;
typedef enum AeGraphOverlayTone {
    AE_GRAPH_OVERLAY_INFO, AE_GRAPH_OVERLAY_GOOD, AE_GRAPH_OVERLAY_WARN, AE_GRAPH_OVERLAY_ERROR
} AeGraphOverlayTone;
typedef struct AeGraphPoint3 { float xyz[3]; } AeGraphPoint3;
typedef struct AeGraphRouteTrace {
    uint32_t structSize, state, flags, pathCount;
    AeGraphPoint3 start, probeEnd, half, reached, obstacleCenter, obstacleHalf, landing, blocked;
    const AeGraphPoint3* path;
    const char* reason;
} AeGraphRouteTrace;
typedef struct AeGraphOverlaySink {
    uint32_t structSize;
    void* context;
    void (*line)(void*, const float from[3], const float to[3], uint32_t tone, float pixels);
    void (*box)(void*, const float center[3], const float half[3], uint32_t tone, float pixels);
    void (*cross)(void*, const float center[3], uint32_t tone, float sizePixels, float linePixels);
    void (*title)(void*, const char* text, uint32_t tone);
    void (*label)(void*, const char* text, uint32_t tone);
} AeGraphOverlaySink;
typedef struct AeGraphTimedMarker {
    const char* name;
    double seconds;
} AeGraphTimedMarker;
typedef struct AeGraphContactWindow {
    float plant, release, blend; /* normalized clip time */
} AeGraphContactWindow;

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
     * kind is "number", "bool", "text", "bone" or "choice"; v20 also accepts "labeled-choice",
     * with pairs of stored value and display label instead of individual choices. The numbers are plain decimals (empty: the default). A text holds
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
    /* Optional authoring label (UTF-8, at most 96 bytes before NUL).
     * Copied during registration. Does not change the serialized type name. */
    const char* displayName;
    const char* category; /* same copy and length rules as displayName */
    uint32_t editorIcon; /* AeGraphNodeIcon; unknown falls back to the default icon */
    uint32_t sceneTargetKind; /* AeGraphSceneTargetKind; a supported kind offers an Outliner picker */
    const char* sceneTargetLabel; /* optional; same copy and length rules as displayName */
    /* Optional: return 1 for a fitted route; the host owns both buffers for this call. */
    int32_t (*fitRootRoute)(void* user, const AeGraphNodeView* node, const AeGraphRootRouteRequest* request,
                            AeGraphRootRouteKey* out);
    /* Optional node capability. out is zero-initialized and valid only for this call. */
    void (*planCharacterRoute)(void* user, const AeGraphNodeView* node,
                               const AeGraphCharacterRouteRequest* request, AeGraphCharacterRoute* out);
    uint32_t quickSetupActions;
    /* Borrowed rest skeleton and output, valid only for the call. */
    void (*quickSetup)(void* user, const AeGraphSetupRig* rig, uint32_t action, AeGraphSetupOutput* out);
    /* Optional editor-only descriptor; return 0 for no guide at current settings. */
    int32_t (*targetGuide)(void* user, const AeGraphNodeView* node, AeGraphTargetGuide* out);
    /* Optional authoring policies. None of these callbacks moves a character. */
    void (*routePolicy)(void* user, const AeGraphNodeView* node, AeGraphRoutePolicy* out);
    int32_t (*contactWindow)(void* user, const AeGraphNodeView* node, double seconds,
                             const AeGraphTimedMarker* markers, uint32_t count, AeGraphContactWindow* out);
    /* Optional profile for a route without fitted root animation; return 1 to supply a curve. */
    int32_t (*routeCurve)(void* user, const AeGraphNodeView* node, AeGraphRouteCurve* out);
    /* Optional contact selection. Return 1 and a world point, or 0 to reject the contact. */
    int32_t (*surfaceContact)(void* user, const AeGraphNodeView* node,
                              const AeGraphSurfaceContactRequest* request, float out[3]);
    /* Optional debug draw expressed entirely in public theme roles and world primitives. */
    void (*routeOverlay)(void* user, const AeGraphRouteTrace* trace, const AeGraphOverlaySink* sink);
    /* Optional lines when targetGuide is present; out is zero-initialized. */
    void (*targetGuideLines)(void* user, const AeGraphNodeView* node, AeGraphGuideLines* out);
    /* Optional scene surface preference. Return 1 for mesh triangles, 0 for the collider. */
    int32_t (*preferMeshSurface)(void* user, const AeGraphNodeView* node);
    /* Optional editor-only rotation handle. Return 1 to offer it.
     * Appended to keep existing targetGuide buffers and older plugins compatible. */
    int32_t (*targetGuideRotation)(void* user, const AeGraphNodeView* node, AeGraphTargetRotation* out);

    /* Optional editor-only descriptor. The host zero-initializes out. */
    void (*jointGuides)(void* user, const AeGraphNodeView* node, const AeGraphPoseBone* bones,
                        uint32_t boneCount, AeGraphJointGuides* out);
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
