// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_mirror_table.h"

#include "posedrive_json.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace AE::PoseDrive {

bool ValidateMirrorTable(const MirrorTable& table, std::string& problem) {
    std::set<std::string> seen;
    for (const MirrorPair& pair : table.pairs) {
        if (pair.left.empty() || pair.right.empty()) {
            problem = "A mirror pair has an empty joint name.";
            return false;
        }
        if (pair.left == pair.right) {
            problem = "The joint \"" + pair.left + "\" is paired with itself.";
            return false;
        }
        for (const std::string* name : {&pair.left, &pair.right}) {
            if (!seen.insert(*name).second) {
                problem = "The joint \"" + *name + "\" is in more than one mirror pair.";
                return false;
            }
        }
    }
    problem.clear();
    return true;
}

const std::string& MirrorPartner(const MirrorTable& table, const std::string& joint) noexcept {
    for (const MirrorPair& pair : table.pairs) {
        if (pair.left == joint) {
            return pair.right;
        }
        if (pair.right == joint) {
            return pair.left;
        }
    }
    return joint;
}

bool MirrorCompiled(const CompiledSchema& compiled, const PoseSchema& schema, const MirrorTable& table, CompiledSchema& out,
                    std::string& problem) {
    if (!ValidateMirrorTable(table, problem)) {
        return false;
    }
    if (MirrorPartner(table, schema.rootJoint) != schema.rootJoint) {
        problem = "The root joint \"" + schema.rootJoint + "\" is in a mirror pair.";
        return false;
    }
    out = compiled;
    for (std::string& joint : out.joints) {
        joint = MirrorPartner(table, joint);
    }
    return true;
}

void MirrorSampled(SampledClip& sampled, const MirrorAxis axis) noexcept {
    const std::size_t at = axis == MirrorAxis::X ? 0U : 2U;
    sampled.cycleTranslation[at] = -sampled.cycleTranslation[at];
    for (std::size_t i = at; i < sampled.rootPosition.size(); i += 3U) {
        sampled.rootPosition[i] = -sampled.rootPosition[i];
    }
    for (std::size_t i = at == 0U ? 0U : 1U; i < sampled.rootForward.size(); i += 2U) {
        sampled.rootForward[i] = -sampled.rootForward[i];
    }
    for (std::size_t i = at; i < sampled.jointPosition.size(); i += 3U) {
        sampled.jointPosition[i] = -sampled.jointPosition[i];
    }
    // A reflection keeps a rotation's component along the plane normal and flips the other two vector parts.
    for (std::size_t i = 0U; i + 4U <= sampled.jointRotation.size(); i += 4U) {
        for (std::size_t part = 0U; part < 3U; ++part) {
            if (part != at) {
                sampled.jointRotation[i + part] = -sampled.jointRotation[i + part];
            }
        }
    }
}

std::string SerializeMirrorTable(const MirrorTable& table) {
    Json::Value root = Json::Value::object();
    root["axis"] = table.axis == MirrorAxis::X ? "x" : "z";
    Json::Value pairs = Json::Value::array();
    for (const MirrorPair& pair : table.pairs) {
        Json::Value entry = Json::Value::object();
        entry["left"] = pair.left;
        entry["right"] = pair.right;
        pairs.push_back(std::move(entry));
    }
    root["pairs"] = std::move(pairs);
    return root.dump();
}

bool ParseMirrorTable(const std::string_view jsonText, MirrorTable& out, std::string& problem) {
    const Json::Value root = Json::Value::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object() || root.size() != 2U || !root.contains("axis") || !root["axis"].is_string() ||
        !root.contains("pairs") || !root["pairs"].is_array()) {
        problem = "The mirror table is not an object with an \"axis\" and a list of \"pairs\".";
        return false;
    }
    MirrorTable table;
    const std::string axis = root["axis"].get<std::string>();
    if (axis == "x") {
        table.axis = MirrorAxis::X;
    } else if (axis == "z") {
        table.axis = MirrorAxis::Z;
    } else {
        problem = "The mirror axis must be \"x\" or \"z\".";
        return false;
    }
    for (const Json::Value& entry : root["pairs"]) {
        if (!entry.is_object() || entry.size() != 2U || !entry.contains("left") || !entry["left"].is_string() ||
            !entry.contains("right") || !entry["right"].is_string()) {
            problem = "A mirror pair must be an object with a \"left\" and a \"right\" joint name.";
            return false;
        }
        table.pairs.push_back(MirrorPair{entry["left"].get<std::string>(), entry["right"].get<std::string>()});
    }
    if (!ValidateMirrorTable(table, problem)) {
        return false;
    }
    out = std::move(table);
    problem.clear();
    return true;
}

std::vector<ClipVariant> VariantsOf(const BuildClip& clip, std::string& problem) {
    problem.clear();
    std::vector<float> warps;
    for (const float warp : clip.timeWarps) {
        if (!std::isfinite(warp) || warp < kMinimumTimeWarp || warp > kMaximumTimeWarp || warp == 1.0F ||
            std::find(warps.begin(), warps.end(), warp) != warps.end()) {
            problem = "A time warp must be between 0.25 and 4, not 1, and not repeated.";
            return {};
        }
        warps.push_back(warp);
    }
    std::vector<ClipVariant> variants;
    variants.push_back(ClipVariant{false, 1.0F});
    for (const float warp : warps) {
        variants.push_back(ClipVariant{false, warp});
    }
    if (clip.addMirrored) {
        variants.push_back(ClipVariant{true, 1.0F});
        for (const float warp : warps) {
            variants.push_back(ClipVariant{true, warp});
        }
    }
    return variants;
}

std::uint32_t VariantSampleCount(const PoseClip& clip, const PoseSchema& schema, const bool looping,
                                 const ClipVariant& variant) noexcept {
    return SampleCountFor(clip.Duration() / static_cast<double>(variant.speed), schema.sampleRate, looping);
}

VariantOutcome SampleVariant(const PoseClip& clip, const PoseSchema& schema, const CompiledSchema& compiled,
                             const MirrorTable* mirror, const ClipVariant& variant, const bool looping,
                             const std::uint32_t count, std::vector<WorldBone>& world, SampledClip& out) {
    CompiledSchema mirroredCompiled;
    const CompiledSchema* source = &compiled;
    if (variant.mirrored) {
        std::string problem;
        if (mirror == nullptr) {
            return {false, false, "A mirrored copy needs a mirror table."};
        }
        if (!MirrorCompiled(compiled, schema, *mirror, mirroredCompiled, problem)) {
            return {false, false, problem};
        }
        source = &mirroredCompiled;
    }
    ClipRig rig;
    std::string problem;
    if (!ResolveRig(clip, schema, *source, rig, problem)) {
        return {false, true, problem};
    }
    const SampleOutcome sampled = SampleClip(clip, schema, compiled, rig, looping, count, world, out, static_cast<double>(variant.speed));
    if (!sampled.ok) {
        return {false, false, sampled.problem};
    }
    if (variant.mirrored) {
        MirrorSampled(out, mirror->axis);
    }
    return {};
}

} // namespace AE::PoseDrive
