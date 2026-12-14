// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"
#include "orientation_warp_solver.h"
#include "stride_warp_node.h"
#include "procedural_lean_node.h"
#include "foot_plant_node.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <string>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

using namespace AE::PoseWarping;
constexpr const char* kPelvis = "AE_Hips_CE";
constexpr const char* kChest = "AE_Spine5_CE";
constexpr float kDegreesPerRadian = 180.F / std::numbers::pi_v<float>;

std::uint32_t Copy(const char* text, char* out, const std::uint32_t capacity) noexcept {
    const auto size = static_cast<std::uint32_t>(std::strlen(text));
    if (out && capacity > 0) {
        const auto copied = std::min(size, capacity - 1U);
        std::memcpy(out, text, copied);
        out[copied] = '\0';
    }
    return size + 1U;
}
float Number(const AeGraphNodeView* node, const char* key, const float fallback) noexcept {
    double value = 0;
    return ae::Plugin::Graph()->settingNumber(node, key, &value) == AE_OK ? static_cast<float>(value) : fallback;
}
std::string Text(const AeGraphNodeView* node, const char* key, const char* fallback = "") {
    char value[192]{};
    const auto size = ae::Plugin::Graph()->settingText(node, key, value, sizeof(value));
    if (size > sizeof(value)) throw std::length_error("Orientation Warp setting is too long");
    return size > 0 ? value : fallback;
}

struct Settings {
    std::string pelvis, chest, directionParameter, characterDirection, characterSpeed, weightParameter;
    float sourceHeading = 0.F, maxYaw = 60.F, reverseFadeStart = 120.F, speed = 360.F, chestFollow = 0.F;
    float manualHeading = 0.F, facingHeading = 0.F, idleSpeed = 0.05F, weight = 1.F;

    [[nodiscard]] OrientationSettings Solver() const noexcept {
        return {pelvis, chest, sourceHeading, maxYaw, reverseFadeStart, speed, chestFollow};
    }
    [[nodiscard]] bool Valid() const noexcept {
        return ValidOrientationSettings(Solver()) && manualHeading >= -180.F && manualHeading <= 180.F &&
               facingHeading >= -180.F && facingHeading <= 180.F && idleSpeed >= 0.F && idleSpeed <= 10.F &&
               weight >= 0.F && weight <= 1.F && (directionParameter.empty() || characterDirection.empty()) &&
               (characterSpeed.empty() || !characterDirection.empty());
    }
};
Settings Read(const AeGraphNodeView* node) {
    Settings s;
    s.pelvis = Text(node, "pelvis", kPelvis);
    s.chest = Text(node, "chest", kChest);
    s.directionParameter = Text(node, "direction_parameter");
    s.characterDirection = Text(node, "character_direction");
    s.characterSpeed = Text(node, "character_speed");
    s.facingHeading = Number(node, "facing_heading", s.facingHeading);
    s.weightParameter = Text(node, "weight_parameter");
    s.sourceHeading = Number(node, "source_heading", s.sourceHeading);
    s.manualHeading = Number(node, "target_heading", s.manualHeading);
    s.maxYaw = Number(node, "max_yaw", s.maxYaw);
    s.reverseFadeStart = Number(node, "reverse_fade_start", s.reverseFadeStart);
    s.speed = Number(node, "yaw_rate", s.speed);
    s.chestFollow = Number(node, "chest_follow", s.chestFollow);
    s.idleSpeed = Number(node, "idle_speed", s.idleSpeed);
    s.weight = Number(node, "weight", s.weight);
    return s;
}
std::uint32_t Validate(void*, const AeGraphNodeView* node, char* out, std::uint32_t capacity) {
    try {
        if (Read(node).Valid()) return 0;
        return Copy("Choose distinct pelvis/chest bones, and either Movement or Character direction, not both. Check setting ranges.", out, capacity);
    } catch (...) { return Copy("Orientation Warp settings could not be read.", out, capacity); }
}

struct Instance {
    Settings settings;
    OrientationState state;
    std::atomic<OrientationStatus> status{OrientationStatus::Disabled};

    explicit Instance(Settings s) : settings(std::move(s)) {}
    Instance(const Instance& from) : settings(from.settings), state(from.state), status(from.status.load()) {}
};
void* Create(void*, const AeGraphNodeView* node) {
    try {
        auto settings = Read(node);
        return settings.Valid() ? new Instance(std::move(settings)) : nullptr;
    } catch (...) { return nullptr; }
}
void* Clone(void*, void* raw) {
    try { return new Instance(*static_cast<Instance*>(raw)); }
    catch (...) { return nullptr; }
}
void Destroy(void*, void* raw) { delete static_cast<Instance*>(raw); }
std::int32_t Step(void*, void*, const AeGraphStepContext*, const AeGraphStep*, AeGraphPlayback*) { return 0; }

AeResult Modify(void*, void* raw, const AeGraphStepContext* context, const float dt, AeGraphPose* pose) {
    auto& instance = *static_cast<Instance*>(raw);
    const auto& s = instance.settings;
    const auto* graph = ae::Plugin::Graph();
    OrientationInput input{s.manualHeading, s.weight};
    bool valid = pose != nullptr;
    if (!s.directionParameter.empty()) {
        float velocity[3]{};
        valid = valid && graph->parameterVector(context, s.directionParameter.c_str(), velocity) == AE_OK &&
                std::isfinite(velocity[0]) && std::isfinite(velocity[1]) && std::isfinite(velocity[2]);
        if (valid) {
            const float speed = std::hypot(velocity[0], velocity[2]);
            valid = std::isfinite(speed);
            input.moving = speed > s.idleSpeed;
            input.targetHeading = std::atan2(velocity[0], velocity[2]) * kDegreesPerRadian;
        }
    }
    if (!s.characterDirection.empty()) {
        double direction = 0;
        valid = valid && graph->parameterNumber(context, s.characterDirection.c_str(), &direction) == AE_OK &&
                direction >= -180.0 && direction <= 180.0;
        // Character Direction is positive to the player's right. Our geometric yaw
        // turns toward the model's left for a forward-facing +Z humanoid.
        input.targetHeading = s.facingHeading - static_cast<float>(direction);
        if (!s.characterSpeed.empty()) {
            double speed = 0;
            valid = valid && graph->parameterNumber(context, s.characterSpeed.c_str(), &speed) == AE_OK &&
                    std::isfinite(speed) && speed >= 0;
            input.moving = speed > s.idleSpeed;
        }
    }
    if (!s.weightParameter.empty()) {
        double value = 0;
        valid = valid && graph->parameterNumber(context, s.weightParameter.c_str(), &value) == AE_OK;
        input.weight = static_cast<float>(value);
    }
    const auto status = valid ? ApplyOrientationWarp(*pose, s.Solver(), input, instance.state, dt)
                              : OrientationStatus::InvalidInput;
    instance.status.store(status);
    if (status == OrientationStatus::InvalidInput || status == OrientationStatus::InvalidRig) {
        instance.state = {};
        return AE_ERR_INVALID_ARGUMENT;
    }
    return AE_OK;
}
std::uint32_t Explain(void*, void* raw, char* out, std::uint32_t capacity) {
    switch (static_cast<Instance*>(raw)->status.load()) {
    case OrientationStatus::Applied: return Copy("Warping pose direction; root motion unchanged.", out, capacity);
    case OrientationStatus::Limited: return Copy("Pose yaw limited or faded near reverse travel.", out, capacity);
    case OrientationStatus::InvalidRig:
        return Copy("Choose one unambiguous non-root pelvis and its descendant chest. Use uniform positive bone scales.",
                    out, capacity);
    case OrientationStatus::InvalidInput:
        return Copy("Check movement/direction/speed and weight bindings or settings. Input pose preserved.",
                    out, capacity);
    default: return Copy("No yaw correction at the current pose and direction.", out, capacity);
    }
}
std::uint32_t Describe(void*, const AeGraphNodeView*, char* out, std::uint32_t capacity) {
    return Copy(
        "bone\tpelvis\tPelvis\tChoose the hips below the motion root\t\t\t\t\tAE_Hips_CE\n"
        "bone\tchest\tChest\tChoose the torso bone that should keep its facing\t\t\t\t\tAE_Spine5_CE\n"
        "number\tsource_heading\tClip heading\tDegrees in skeleton space: +Z is zero, +X is +90\t-180\t180\t1\t0\t\n"
        "number\ttarget_heading\tTravel heading\tManual skeleton-space heading when no Movement parameter is set\t-180\t180\t1\t0\t\n"
        "text\tdirection_parameter\tMovement parameter\tOptional Vector3: actual velocity in skeleton space (m/s); Y is ignored\t\t\t\t\t\n"
        "text\tcharacter_direction\tCharacter direction\tOptional float from Character Direction (right-positive); alternative to Movement\t\t\t\t\t\n"
        "text\tcharacter_speed\tCharacter speed\tOptional Character Speed float (m/s) to suppress idle warp in Character direction mode\t\t\t\t\t\n"
        "number\tfacing_heading\tFacing heading\tCharacter forward in skeleton space; only used with Character direction\t-180\t180\t1\t0\t\n"
        "number\tidle_speed\tIdle speed\tFade back to the original pose below this horizontal speed in parameter mode\t0\t10\t0.01\t0.05\t\n"
        "number\tmax_yaw\tMaximum yaw\tCap the pelvis correction in degrees\t0\t180\t1\t60\t\n"
        "number\treverse_fade_start\tReverse fade start\tFade out as travel approaches +/-180 degrees to avoid flipping\t0\t179\t1\t120\t\n"
        "number\tyaw_rate\tYaw rate\tMax degrees per second; zero is immediate\t0\t1440\t1\t360\t\n"
        "number\tchest_follow\tChest follow\t0 preserves chest facing; 1 turns the chest with the pelvis\t0\t1\t0.01\t0\t\n"
        "number\tweight\tWeight\tBlend with the original animation pose\t0\t1\t0.01\t1\t\n"
        "text\tweight_parameter\tWeight parameter\tOptional float in [0,1] overriding Weight\t\t\t\t\t\n",
        out, capacity);
}

int Match(const AeGraphSetupRig& rig, const char* name) {
    const int mapped = rig.findHumanoidRole ? rig.findHumanoidRole(rig.context, name) : -1;
    if (mapped >= 0 && static_cast<std::uint32_t>(mapped) < rig.count) return mapped;
    int match = -1;
    for (std::uint32_t i = 0; i < rig.count; ++i) {
        if (!rig.bones[i].name || std::string_view{rig.bones[i].name} != name) continue;
        if (match >= 0) return -1;
        match = static_cast<int>(i);
    }
    return match;
}
void Setup(void*, const AeGraphSetupRig* rig, const std::uint32_t action, AeGraphSetupOutput* out) {
    if (!out) return;
    *out = {};
    if (!rig || !rig->bones || action != AE_GRAPH_SETUP_STANCE) return;
    const int pelvis = Match(*rig, kPelvis);
    const int chest = Match(*rig, kChest);
    bool valid = false;
    if (pelvis >= 0 && rig->bones[pelvis].parent >= 0) {
        for (int bone = chest; bone >= 0;) {
            if (bone == pelvis) { valid = chest > pelvis; break; }
            const int parent = rig->bones[bone].parent;
            if (parent >= bone) break;
            bone = parent;
        }
    }
    if (!valid) {
        Copy("Could not map a humanoid pelvis/chest pair. Select both bones manually.", out->message, sizeof(out->message));
        return;
    }
    out->count = 2;
    Copy("pelvis", out->fields[0].key, sizeof(out->fields[0].key));
    Copy("chest", out->fields[1].key, sizeof(out->fields[1].key));
    out->fields[0].isBone = out->fields[1].isBone = 1;
    out->fields[0].bone = static_cast<std::uint32_t>(pelvis);
    out->fields[1].bone = static_cast<std::uint32_t>(chest);
    Copy("Mapped pelvis and chest. Confirm clip heading, then set travel direction.", out->message, sizeof(out->message));
}

int Initialize() {
    const auto* graph = ae::Plugin::Graph();
    if (!graph || graph->header.version < AE_GRAPH_POSE_MODIFIER_VERSION ||
        graph->header.structSize < offsetof(AeGraphService, nodeTypeStructSize) + sizeof(graph->nodeTypeStructSize) ||
        graph->nodeTypeStructSize < offsetof(AeGraphNodeType, editorIcon) + sizeof(AeGraphNodeType::editorIcon))
        return 1;
    AeGraphNodeType type{};
    type.structSize = sizeof(type);
    type.typeName = "posewarping.orientation";
    type.displayName = "Orientation Warp";
    type.category = "Pose Warping";
    type.editorIcon = AE_GRAPH_ICON_TURN;
    type.validate = Validate;
    type.create = Create;
    type.clone = Clone;
    type.destroy = Destroy;
    type.step = Step;
    type.explain = Explain;
    type.describe = Describe;
    type.modifyPose = Modify;
    type.quickSetupActions = AE_GRAPH_SETUP_STANCE;
    type.quickSetup = Setup;
    if (graph->registerNodeType(ae::Plugin::Host(), &type) != AE_OK) return 1;
    const auto stride = MakeStrideWarpNode();
    if (graph->registerNodeType(ae::Plugin::Host(), &stride) != AE_OK) return 1;
    const auto lean = MakeProceduralLeanNode();
    if (graph->registerNodeType(ae::Plugin::Host(), &lean) != AE_OK) return 1;
    const auto plant = MakeFootPlantNode();
    return graph->registerNodeType(ae::Plugin::Host(), &plant) == AE_OK ? 0 : 1;
}
void Shutdown() {}
const char* const capabilities[]{AE_CAPABILITY_RUNTIME_GRAPH};
} // namespace
AE_DEFINE_PLUGIN("ae.posewarping", "Pose Warping", 0U, 1U, 0U, capabilities, Initialize, Shutdown)
