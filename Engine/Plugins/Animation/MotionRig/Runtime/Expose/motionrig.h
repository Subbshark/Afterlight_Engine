// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"
#include <array>
#include <string>

namespace AE::MotionRig {
struct ClearanceProxy final {
    std::string bone;
    float offset[3]{}; // center in that bone's local space
    float radius = 0.0F;
};
struct ElbowClearanceState final {
    float bendAngle = 0.0F;
    bool initialized = false;
    float poleBend[3]{};       // preceding projected pole, for near-collinear continuity
    bool poleReady = false;
};
// Positions in meters. Bone names match exactly; parent-local rotations use x,y,z,w.
struct ArmSettings final {
    std::string upper = "upperarm_l";
    std::string lower = "lowerarm_l";
    std::string hand = "hand_l";
    std::string anchor = "head";
    bool anchored = true;
    float target[3]{0.25F, -0.25F, 0.35F}; // anchor-local offset, or skeleton-space target
    float orientation[4]{0, 0, 0, 1};      // anchor-relative, or skeleton-space
    float pole[3]{0, -1, 0};               // skeleton-space elbow direction (not a point)
    bool poleAnchored = false;           // rotate elbow direction with the anchor when enabled
    std::string poleFrame;              // optional explicit torso-space frame, takes precedence
    bool usePolePoint = false;
    float polePoint[3]{0.25F, 1.0F, -0.3F}; // frame-local meters, or skeleton space without a frame
    bool avoidBody = false;
    bool autoBody = false;              // Estimate missing proxies from available body bones.
    float autoBodyScale = 1.0F;         // Artist adjustment for estimated proxy radii.
    std::string headHint;               // Optional mapped head when the anchor is not the head.
    ClearanceProxy face{"head", {}, 0.12F};
    ClearanceProxy chest{"chest", {}, 0.16F};
    float forearmRadius = 0.035F;
    float weight = 1.0F;
    float minimumBendDegrees = 1.0F; // 0 = straight
    float maximumBendDegrees = 155.0F;
    bool orientHand = true;
    bool headAim = false;                  // Hand Anchor: use a ray from the anchor instead of target XYZ.
    float aimAxis[3]{0, 0, 1};             // Configurable forward direction in anchor-local space.
    float aimDistance = 0.4F;              // Preferred distance in anchor-local meters.
    // Opt-in Hand Anchor auto binding and bounded upper-body reach correction.
    bool shoulderAssist = false;
    float assistStart = 0.82F;             // Fraction of real reach, not a head angle.
    float clavicleDegrees = 18.0F;         // Maximum additive reach rotation.
    float chestDegrees = 8.0F;             // Smaller correction after the same-side clavicle.
};
struct ShoulderAssistReport final {
    bool clavicle = false;
    bool chest = false;
    bool unavailable = false;
    bool inferredArm = false;
};
enum class SolveStatus { Applied, Clamped, Disabled, InvalidSettings, InvalidSkeleton, MissingBone, UnsupportedScale, AimUnreachable, ClearanceLimited, MissingTarget };
// Reentrant, allocation-free, bounded to 256 bones. Failure never mutates the input.
// Positive uniform scale is supported; shear, negative and nonuniform scale pass through unchanged.
[[nodiscard]] SolveStatus ApplyArm(AeGraphPose &pose, const ArmSettings &settings,
                                   ElbowClearanceState *clearanceState = nullptr, float deltaSeconds = 0.0F,
                                   ShoulderAssistReport *assistReport = nullptr) noexcept;
// Opt-in stationary pose correction. The ankle positions and orientations in
// the incoming pose are the anchors. No terrain queries or automatic steps.
struct PlantedTurnSettings final {
    std::string pelvis = "hips";
    std::string target = "LookAt_Target";  // existing target bone, outside the pelvis subtree
    std::string stabilize;     // optional head to retain the orientation from upstream Look At
    std::string thigh[2]{"upperleg_l", "upperleg_r"};
    std::string shin[2]{"lowerleg_l", "lowerleg_r"};
    std::string foot[2]{"foot_l", "foot_r"};
    float up[3]{0, 1, 0};       // skeleton-space up
    float forward[3]{0, 0, 1};  // pelvis-local forward
    float startDegrees = 70.0F;
    float maxDegrees = 30.0F;
    float speedDegrees = 90.0F;
    float weight = 1.0F;
    bool step = false;          // stationary, level-ground turn in place; off for old graphs
    float stepTrigger = 18.0F;  // angular difference between stance and requested yaw
    float stepHeight = 0.055F;  // metres above the incoming ankle plane
    float stepDuration = 0.30F; // seconds
};
struct PlantedTurnState final {
    float yaw = 0.0F; // radians applied on the preceding frame
    bool stanceReady = false;
    float pelvisOrigin[3]{};
    float pelvisRotation[4]{0, 0, 0, 1};
    float ankleOrigin[2][3]{};
    float ankleRotation[2][4]{{0, 0, 0, 1}, {0, 0, 0, 1}};
    float stanceYaw[2]{};
    int swing = -1;
    float swingGoal = 0.0F;
    float swingTime = 0.0F;
    float swingPelvisYaw = 0.0F;
    float settleTime = 0.0F;
};
[[nodiscard]] SolveStatus ApplyPlantedTurn(AeGraphPose &pose, const PlantedTurnSettings &settings,
                                           PlantedTurnState &state, float deltaSeconds) noexcept;
// Evaluated after the final head pose. Only the two eye local rotations may change.
struct EyeFocusSettings final {
    std::string head = "head";
    std::string target = "LookAt_Target";
    std::string eye[2]{"eye_l", "eye_r"};
    float forward[3]{0, 0, 1};           // Head-local, not a world direction.
    float up[3]{0, 1, 0};                // Head-local.
    float optical[2][3]{{0, 0, 1}, {0, 0, 1}}; // Each eye's own local optical axis.
    float yawDegrees = 30.0F;
    float pitchDegrees = 20.0F;
    float convergenceDegrees = 6.0F;      // Maximum angle from the shared direction per eye.
    float response = 18.0F;               // Response rate per second; zero snaps on positive time.
    float weight = 1.0F;
};
struct EyeFocusState final {
    float yaw{};
    float pitch{};
    float inverseDistance{};
    float influence{};
    bool ready{};
};
[[nodiscard]] SolveStatus ApplyEyeFocus(AeGraphPose &pose, const EyeFocusSettings &settings,
                                        EyeFocusState &state, float deltaSeconds) noexcept;
// Thumb, index, middle, ring and pinky, rooted strictly below the selected hand.
constexpr int GripDigits = 5;
constexpr int GripJoints = 3;
struct GripSettings final {
    std::string hand = "hand_l";
    std::array<std::string, GripDigits> roots; // optional overrides for unusual names
    bool manualPalmDirection = false;
    float palmDirection[3]{0, 1, 0};          // toward the palm from the wrist, in hand-local space
    float curlLimit = 1.0F;                   // fraction of the normal joint flexion limits
    float center[3]{};                         // skeleton-space sphere center
    float radius = 0.055F;                     // skeleton-space meters
    float approach = 0.18F;                    // range outside the hand's reach
    float padRatio = 0.20F;                    // finger capsule radius / segment length
    float response = 12.0F;                   // per-second easing
    float weight = 1.0F;
    bool avoidPalm = false;                   // opt in for Prop Grip, after upstream arm/clip
    float palmTravel = 0.12F;                  // maximum wrist correction in skeleton meters
    float palmPadRatio = 0.20F;                // capsule radius relative to wrist-to-knuckle span
    float palmClearance = 0.002F;             // skin margin, in skeleton meters
};
/// Virtual joints only: nothing is added to the scene or serialized.
struct GripJointMap final {
    SolveStatus status = SolveStatus::MissingBone;
    int hand = -1;
    std::array<std::array<int, GripJoints>, GripDigits> joints{}; // -1 for absent joints
};
[[nodiscard]] GripJointMap MapGripJoints(const AeGraphPoseBone *bones, uint32_t count,
                                       const GripSettings &settings) noexcept;
struct PalmClearanceState final {
    AeGraphTargetMotion target{};
    float wrist[3]{};
    std::array<std::array<float, 3>, GripDigits> tip{};
    std::array<float, GripDigits> radius{};
    bool ready{}, corrected{};
};
struct GripState final {
    float influence{};
    std::array<float, GripDigits> curl{};
    std::array<std::array<float, GripJoints>, GripDigits> jointCurl{};
    std::array<std::array<float, GripJoints>, GripDigits> jointSteering{};
    std::array<std::array<int, GripJoints>, GripDigits> joints{};
    unsigned mapped{};
    unsigned contacts{};
    PalmClearanceState palm;
    bool palmCorrected{}, palmLimited{};
    bool ready{};
};
[[nodiscard]] bool ValidGrip(const GripSettings &settings) noexcept;
[[nodiscard]] SolveStatus ApplyGrip(AeGraphPose &pose, const GripSettings &settings,
                                    GripState &state, float deltaSeconds,
                                    const AeGraphTargetPrimitive *primitive = nullptr,
                                    const AeGraphTargetMesh *mesh = nullptr) noexcept;
[[nodiscard]] const char *DescribeStatus(SolveStatus status) noexcept;
} // namespace AE::MotionRig
