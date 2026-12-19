// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_pose.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string_view>

namespace AE::MotionRig {
using namespace detail;

namespace {
// Intersect the forward head ray with the shoulder-centered reach shell. Clamp the
// preferred distance along the ray, not radially from the shoulder (which would leave the ray).
std::optional<float> ReachableAimDistance(V fromShoulder, V unitRay, float preferred, float minimum, float maximum) {
    const float center = -Dot(fromShoulder, unitRay);
    const V perpendicular = fromShoulder + unitRay * center;
    const float missSquared = Dot(perpendicular, perpendicular);
    const float outerSquared = maximum * maximum - missSquared;
    if (outerSquared < 0.0F)
        return std::nullopt;
    const float outer = std::sqrt(outerSquared);
    const float low = std::max(0.0F, center - outer), high = center + outer;
    if (high < low)
        return std::nullopt;
    const float distance = std::clamp(preferred, low, high);
    const float innerSquared = minimum * minimum - missSquared;
    if (innerSquared <= 0.0F)
        return distance;
    const float inner = std::sqrt(innerSquared);
    const float before = center - inner, after = center + inner;
    if (distance <= before || distance >= after)
        return distance;
    if (before >= low && (after > high || distance - before <= after - distance))
        return before;
    return after <= high ? std::optional<float>{after} : std::nullopt;
}

constexpr float radiansPerDegree = std::numbers::pi_v<float> / 180.0F;

// Match identifiable roles only. In particular, don't treat a twist/helper as
// a forearm or rotate an arbitrary ancestor just because it is above the arm.
bool NamedRole(std::string_view source, std::string_view role) {
    if (const auto separator = source.find_last_of(":|"); separator != std::string_view::npos)
        source.remove_prefix(separator + 1U);
    std::array<char, 64> normalized{};
    std::size_t len{};
    for (const char ch : source) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) {
            if (len == normalized.size()) return false;
            normalized[len++] = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
        }
    }
    const std::string_view name(normalized.data(), len);
    if (name == role) return true;
    const auto withoutSuffix = [&](std::string_view prefix, std::string_view suffix) {
        return name.starts_with(prefix) && name.ends_with(suffix) && name.size() == prefix.size() + role.size() + suffix.size() &&
               name.substr(prefix.size(), role.size()) == role;
    };
    return withoutSuffix("ae", "le") || withoutSuffix("ae", "re") || withoutSuffix("ae", "ce") ||
           withoutSuffix("left", "") || withoutSuffix("right", "") ||
           withoutSuffix("", "l") || withoutSuffix("", "r") ||
           withoutSuffix("", "left") || withoutSuffix("", "right");
}
bool UpperArm(std::string_view n) { return NamedRole(n, "upperarm") || NamedRole(n, "arm"); }
bool Forearm(std::string_view n) { return NamedRole(n, "forearm") || NamedRole(n, "lowerarm"); }
bool Clavicle(std::string_view n) { return NamedRole(n, "clavicle") || NamedRole(n, "collar") || NamedRole(n, "shoulder"); }
bool Chest(std::string_view n) {
    return NamedRole(n, "upperchest") || NamedRole(n, "chest") || NamedRole(n, "spine2") ||
           NamedRole(n, "spine3") || NamedRole(n, "spine4") || NamedRole(n, "spine5");
}
bool CarriesLowerBody(const AeGraphPose &pose, int joint) {
    for (std::uint32_t i = static_cast<std::uint32_t>(joint + 1); i < pose.boneCount; ++i) {
        const std::string_view name = pose.bones[i].name;
        if (IsInChain(pose, static_cast<int>(i), joint) &&
            (NamedRole(name, "hips") || NamedRole(name, "pelvis") || NamedRole(name, "thigh") ||
             NamedRole(name, "upleg") || NamedRole(name, "shin") || NamedRole(name, "foot")))
            return true;
    }
    return false;
}
struct AssistCorrections {
    int clavicle{-1}, chest{-1}, anchor{-1};
    Q clavicleLocal, chestLocal, anchorLocal;
};

float AssistActivation(float distance, float reach, float start) {
    if (!(distance > reach * start)) return 0.0F;
    const float t = std::clamp((distance / reach - start) / (1.0F - start), 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
}

// A rigid, bounded swing of the shoulder about a real skeletal pivot. If
// chest assistance turns an ancestor of the aim anchor, counter-rotate the
// anchor to retain upstream gaze. A final ray is then evaluated once from that
// anchor's new position, with no frame-to-frame feedback into Look At.
bool AssistSwing(const AeGraphPose &pose, Frames &global, int joint, int upper, int anchor,
                 V desired, float cap, bool stabilizeAnchor, Q &jointLocal, Q &anchorLocal) {
    const V pivot = global[joint].position;
    // For a shared chest ancestor, both the shoulder and the head origin move
    // together. The head-relative lever gives the actual reduction in reach.
    const V from = global[upper].position - (stabilizeAnchor ? global[anchor].position : pivot);
    const V toward = desired - (stabilizeAnchor ? global[anchor].position : pivot);
    const float lever = Length(from), distance = Length(toward);
    if (!(lever > epsilon) || !(distance > epsilon) || !std::isfinite(lever) || !std::isfinite(distance))
        return false;
    const V a = from * (1.0F / lever), b = toward * (1.0F / distance);
    const V axis = Cross(a, b);
    const float sine = Length(axis);
    const float cosine = std::clamp(Dot(a, b), -1.0F, 1.0F);
    // Near exact opposition the swing axis has no stable solution. Turning
    // the whole character for this case belongs to the upstream animation.
    if (!(sine > epsilon) || cosine < -0.999F) return false;
    const float angle = std::min(cap, std::atan2(sine, cosine));
    if (!(angle > epsilon)) return false;
    const Q swing = AxisTurn(axis * (1.0F / sine), angle);
    const Q originalAnchor = global[anchor].rotation;
    const auto parentRotation = [&](int bone) {
        const int parent = pose.bones[bone].parent;
        return parent >= 0 ? global[parent].rotation : Q{};
    };
    jointLocal = Normalize(Mul(Inverse(parentRotation(joint)), Mul(swing, global[joint].rotation)));
    // Parent-first hierarchy; membership propagates in O(number of bones).
    std::array<bool, Frames{}.size()> moved{};
    moved[joint] = true;
    for (std::uint32_t i = static_cast<std::uint32_t>(joint); i < pose.boneCount; ++i) {
        const int parent = pose.bones[i].parent;
        if (parent >= 0 && moved[parent]) moved[i] = true;
        if (!moved[i]) continue;
        auto &bone = global[i];
        bone.position = pivot + Rotate(swing, bone.position - pivot);
        bone.rotation = Normalize(Mul(swing, bone.rotation));
    }
    if (stabilizeAnchor) {
        anchorLocal = Normalize(Mul(Inverse(parentRotation(anchor)), originalAnchor));
        const V newAnchorPosition = global[anchor].position;
        const Q undo = Inverse(swing);
        moved.fill(false);
        moved[anchor] = true;
        for (std::uint32_t i = static_cast<std::uint32_t>(anchor); i < pose.boneCount; ++i) {
            const int parent = pose.bones[i].parent;
            if (parent >= 0 && moved[parent]) moved[i] = true;
            if (!moved[i]) continue;
            auto &bone = global[i];
            bone.position = newAnchorPosition + Rotate(undo, bone.position - newAnchorPosition);
            bone.rotation = Normalize(Mul(undo, bone.rotation));
        }
        global[anchor].rotation = originalAnchor;
    }
    return true;
}

struct Sphere {
    V center;
    float radius = 0.0F;
    float upperStart = 1.0F; // 1 means forearm only. Skip the shoulder socket for torso proxies.
};
struct BendCircle {
    V shoulder, center, bend, side, tip;
    float radius;
    V At(float angle) const { return center + (bend * std::cos(angle) + side * std::sin(angle)) * radius; }
};
struct ClearanceResult {
    float angle;
    bool limited;
};
// Preserve the wrist and elbow flex: only move the elbow around its analytic bend circle.
ClearanceResult ClearElbow(const BendCircle &circle, const std::array<Sphere, 2> &spheres,
                            const ElbowClearanceState *state, float seconds) {
    constexpr float pi = std::numbers::pi_v<float>;
    constexpr float step = pi / 72.0F;
    const auto wrap = [](float a) { return std::remainder(a, 2.0F * pi); };
    const auto clearance = [&](float angle) {
        const V elbow = circle.At(angle);
        float score = std::numeric_limits<float>::infinity();
        for (const auto &sphere : spheres) {
            if (sphere.radius > 0.0F) {
                float distance2 = SquaredDistanceToSegment(sphere.center, elbow, circle.tip);
                if (sphere.upperStart < 1.0F) {
                    const V start = circle.shoulder + (elbow - circle.shoulder) * sphere.upperStart;
                    distance2 = std::min(distance2, SquaredDistanceToSegment(sphere.center, start, elbow));
                }
                score = std::min(score, std::sqrt(distance2) - sphere.radius);
            }
        }
        return score;
    };
    const bool hasPrevious = state && state->initialized && std::isfinite(state->bendAngle);
    const float previous = hasPrevious ? wrap(state->bendAngle) : 0.0F;
    const float preferredMargin = clearance(0);
    const float previousMargin = hasPrevious ? clearance(previous) : preferredMargin;
    if (preferredMargin >= 0.0F && std::abs(previous) < epsilon) {
        return {0.0F, false};
    }

    float best = 0.0F, bestMargin = preferredMargin;
    const auto cost = [&](float angle) {
        return std::abs(wrap(angle)) + (hasPrevious ? 0.4F * std::abs(wrap(angle - previous)) : 0.0F);
    };
    const auto consider = [&](float angle) {
        const float margin = clearance(angle);
        if ((margin >= 0.0F && (bestMargin < 0.0F || cost(angle) + 1.0e-5F < cost(best))) ||
            (margin < 0.0F && bestMargin < 0.0F && margin > bestMargin + 1.0e-6F)) {
            best = wrap(angle);
            bestMargin = margin;
        }
    };
    if (preferredMargin < 0.0F) {
        consider(previous);
        for (int n = 1; n <= 72; ++n) {
            consider(static_cast<float>(n) * step);
            if (n < 72) { consider(-static_cast<float>(n) * step); }
        }
        for (float increment = step * 0.5F; increment > step / 256.0F; increment *= 0.5F) {
            const float near = best;
            consider(near + increment);
            consider(near - increment);
        }
    }

    // Ease back toward the guide on the same clear arc, never through a blocker.
    // If a moving proxy already overlaps the previous pose, choose the nearest safe solution now.
    if (hasPrevious && previousMargin >= 0.0F && bestMargin >= 0.0F) {
        const float allowance = std::isfinite(seconds) ? std::clamp(seconds, 0.0F, 0.1F) * pi : 0.0F;
        const float travel = std::clamp(wrap(best - previous), -allowance, allowance);
        const int samples = std::max(1, static_cast<int>(std::ceil(std::abs(travel) / step)));
        float safe = previous;
        for (int k = 1; k <= samples; ++k) {
            const float next = previous + travel * static_cast<float>(k) / static_cast<float>(samples);
            if (clearance(next) < 0.0F) {
                // Stop at the boundary rather than sticking one sample away from it.
                float blocked = next;
                for (int i = 0; i < 8; ++i) {
                    const float midpoint = (safe + blocked) * 0.5F;
                    if (clearance(midpoint) >= 0.0F) { safe = midpoint; }
                    else { blocked = midpoint; }
                }
                break;
            }
            safe = next;
        }
        return {wrap(safe), false};
    }
    return {best, bestMargin < 0.0F};
}
int CommonAncestor(const AeGraphPose& pose, int a, int b) {
    for (int i = a; i >= 0; i = pose.bones[i].parent) {
        if (IsInChain(pose, b, i)) return i;
    }
    return -1;
}
int InferHead(const AeGraphPose& pose, const ArmSettings& settings, int upper) {
    const auto nameMatches = [](std::string_view name) {
        if (const auto colon = name.find_last_of(":|"); colon != std::string_view::npos)
            name.remove_prefix(colon + 1);
        return name == "head" || name == "Head" || name == "AE_Head_CE" ||
               name == "Skeleton_neck_joint_2";
    };
    if (!settings.headHint.empty()) {
        const int hint = FindUnique(pose, settings.headHint);
        if (hint >= 0 && !IsInChain(pose, hint, upper)) return hint;
    }
    int head = -1;
    for (int i = 0; i < static_cast<int>(pose.boneCount); ++i) {
        if (!IsInChain(pose, i, upper) && nameMatches(pose.bones[i].name)) {
            if (head >= 0) return -1; // ambiguous names; don't guess
            head = i;
        }
    }
    return head;
}

} // namespace

SolveStatus ApplyArm(AeGraphPose &pose, const ArmSettings &s,
                     ElbowClearanceState *clearanceState, float deltaSeconds, ShoulderAssistReport *assistReport) noexcept {
    if (assistReport) *assistReport = {};
    if (s.shoulderAssist && (!s.anchored || !std::isfinite(s.assistStart) || s.assistStart < 0.0F ||
                            s.assistStart > 0.99F || !std::isfinite(s.clavicleDegrees) ||
                            s.clavicleDegrees < 0.0F || s.clavicleDegrees > 45.0F ||
                            !std::isfinite(s.chestDegrees) || s.chestDegrees < 0.0F || s.chestDegrees > 20.0F))
        return SolveStatus::InvalidSettings;
    if (!std::isfinite(s.weight) || !Finite(s.target, 3) || !Finite(s.orientation, 4) || !Finite(s.pole, 3) ||
        !std::isfinite(s.minimumBendDegrees) || !std::isfinite(s.maximumBendDegrees) || s.minimumBendDegrees < 0 ||
        s.maximumBendDegrees > 179.9F || s.minimumBendDegrees > s.maximumBendDegrees ||
        Dot(ReadQ(s.orientation), ReadQ(s.orientation)) < epsilon)
        return SolveStatus::InvalidSettings;
    if (s.usePolePoint && !Finite(s.polePoint, 3))
        return SolveStatus::InvalidSettings;
    if (s.headAim && (!s.anchored || !Finite(s.aimAxis, 3) || !std::isfinite(s.aimDistance) ||
                      s.aimDistance < 0.0F || !std::isfinite(Length(ReadV(s.aimAxis))) ||
                      Length(ReadV(s.aimAxis)) <= epsilon))
        return SolveStatus::InvalidSettings;
    const auto validProxy = [&s](const ClearanceProxy &proxy) {
        return std::isfinite(proxy.radius) && proxy.radius >= 0.0F && Finite(proxy.offset, 3) &&
               (proxy.radius == 0.0F || s.autoBody || !proxy.bone.empty());
    };
    if (s.avoidBody && (!validProxy(s.face) || !validProxy(s.chest) ||
                        !std::isfinite(s.forearmRadius) || s.forearmRadius < 0.0F ||
                        (s.autoBody && (!std::isfinite(s.autoBodyScale) || s.autoBodyScale <= 0.0F))))
        return SolveStatus::InvalidSettings;
    if (s.weight <= 0) {
        if (clearanceState) { *clearanceState = {}; }
        return SolveStatus::Disabled;
    }
    Frames global{};
    const auto frames = ReadFrames(pose, global);
    if (frames != SolveStatus::Applied)
        return frames;
    int upper = -1, lower = -1, hand = -1, anchor = -1, poleFrame = -1, face = -1, chest = -1;
    for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
        const auto &bone = pose.bones[i];
        const auto match = [&](const std::string &name, int &index) {
            if (name == bone.name) {
                if (index != -1)
                    return false;
                index = static_cast<int>(i);
            }
            return true;
        };
        if (!match(s.upper, upper) || !match(s.lower, lower) || !match(s.hand, hand) || !match(s.anchor, anchor) ||
            (!s.poleFrame.empty() && !match(s.poleFrame, poleFrame)) ||
            (s.avoidBody && ((!s.face.bone.empty() && s.face.radius > 0 && !match(s.face.bone, face)) ||
                             (!s.chest.bone.empty() && s.chest.radius > 0 && !match(s.chest.bone, chest)))))
            return SolveStatus::InvalidSkeleton;
    }
    if (s.shoulderAssist && hand >= 0) {
        const bool explicitChain = upper >= 0 && lower >= 0 && pose.bones[lower].parent == upper &&
                                   pose.bones[hand].parent == lower;
        if (!explicitChain) {
            int wrist = hand;
            int parent = pose.bones[wrist].parent;
            if (parent >= 0 && NamedRole(pose.bones[parent].name, "wrist") &&
                NamedRole(pose.bones[wrist].name, "hand")) {
                wrist = parent;
                parent = pose.bones[wrist].parent;
            }
            const int grandparent = parent >= 0 ? pose.bones[parent].parent : -1;
            if (parent >= 0 && grandparent >= 0 && Forearm(pose.bones[parent].name) &&
                UpperArm(pose.bones[grandparent].name)) {
                if (assistReport) assistReport->inferredArm = true;
                upper = grandparent;
                lower = parent;
                hand = wrist;
            }
        }
        // New graphs may pick only Hand; preserve a valid explicitly authored
        // anchor and infer a uniquely recognizable head only for the old default.
        if (anchor < 0 && s.anchor == "head") {
            for (std::uint32_t i = 0; i < pose.boneCount; ++i) {
                if (!NamedRole(pose.bones[i].name, "head")) continue;
                if (anchor >= 0) { anchor = -1; break; }
                anchor = static_cast<int>(i);
            }
        }
    }
    if (upper < 0 || lower < 0 || hand < 0 || (s.anchored && anchor < 0) ||
        (!s.poleFrame.empty() && poleFrame < 0) ||
        (s.avoidBody && !s.autoBody && ((s.face.radius > 0 && face < 0) || (s.chest.radius > 0 && chest < 0))))
        return SolveStatus::MissingBone;
    if (upper == lower || lower == hand || upper == hand || pose.bones[lower].parent != upper ||
        pose.bones[hand].parent != lower)
        return SolveStatus::InvalidSkeleton;
    // References inside the solved chain would move with the solve and feed back into its own target.
    for (const int ref : {s.anchored ? anchor : -1, poleFrame, face, chest})
        for (int i = ref; i >= 0; i = pose.bones[i].parent)
            if (i == upper)
                return SolveStatus::InvalidSkeleton;
    const auto desired = [&]() {
        if (!s.anchored) return ReadV(s.target);
        const auto &frame = global[anchor];
        const V offset = s.headAim ? Unit(ReadV(s.aimAxis)) * s.aimDistance : ReadV(s.target);
        return frame.position + Rotate(frame.rotation, offset * frame.scale);
    };
    V target = desired();
    const auto &a = global[upper];
    const auto &b = global[lower];
    const auto &c = global[hand];
    const float l1 = Length(b.position - a.position), l2 = Length(c.position - b.position);
    if (!(l1 > epsilon) || !(l2 > epsilon) || !std::isfinite(l1 + l2))
        return SolveStatus::InvalidSkeleton;
    const auto reach = [&](float degrees) {
        return std::sqrt(
            std::max(0.0F, l1 * l1 + l2 * l2 + 2 * l1 * l2 * std::cos(degrees * radiansPerDegree)));
    };
    const float minimum = std::max(epsilon, reach(s.maximumBendDegrees));
    const float maximum = std::max(minimum, reach(s.minimumBendDegrees));
    const float weight = std::clamp(s.weight, 0.0F, 1.0F);
    AssistCorrections corrections;
    if (s.shoulderAssist) {
        const int shoulder = pose.bones[upper].parent;
        const bool validShoulder = shoulder >= 0 && pose.bones[shoulder].parent >= 0 &&
            Clavicle(pose.bones[shoulder].name) && !IsInChain(pose, anchor, shoulder) &&
            !CarriesLowerBody(pose, shoulder);
        int chestAssist = -1;
        // A real upper chest must be shared by head and arm, never root/pelvis.
        // Requiring the mapped clavicle also prevents an ambiguous arm chain
        // from pushing the whole upper body.
        if (validShoulder) {
            for (int j = pose.bones[shoulder].parent; j >= 0; j = pose.bones[j].parent) {
                if (pose.bones[j].parent >= 0 && Chest(pose.bones[j].name) &&
                    anchor != j && IsInChain(pose, anchor, j) && !CarriesLowerBody(pose, j)) {
                    chestAssist = j;
                    break;
                }
            }
        }
        if (assistReport) assistReport->unavailable = !validShoulder || (s.chestDegrees > 0.0F && chestAssist < 0);
        const auto cap = [&](float limit) {
            return weight * limit * radiansPerDegree *
                   AssistActivation(Length(target - a.position), maximum, s.assistStart);
        };
        if (validShoulder && AssistSwing(pose, global, shoulder, upper, anchor, target, cap(s.clavicleDegrees),
                                         false, corrections.clavicleLocal, corrections.anchorLocal))
            corrections.clavicle = shoulder;
        if (chestAssist >= 0 && AssistSwing(pose, global, chestAssist, upper, anchor, target, cap(s.chestDegrees),
                                          true, corrections.chestLocal, corrections.anchorLocal)) {
            corrections.chest = chestAssist;
            corrections.anchor = anchor;
            target = desired();
        }
    }
    Q orientation = Normalize(ReadQ(s.orientation));
    if (s.anchored) orientation = Normalize(Mul(global[anchor].rotation, orientation));
    bool aimAdjusted = false;
    if (s.headAim) {
        const auto &head = global[anchor];
        const V forward = Rotate(head.rotation, Unit(ReadV(s.aimAxis)));
        const float preferred = s.aimDistance * head.scale;
        if (!std::isfinite(preferred))
            return SolveStatus::InvalidSettings;
        const auto aimed = ReachableAimDistance(head.position - a.position, forward, preferred, minimum, maximum);
        if (!aimed)
            return SolveStatus::AimUnreachable;
        target = head.position + forward * *aimed;
        aimAdjusted = std::abs(*aimed - preferred) > epsilon;
    }
    const V delta = target - a.position;
    const float requested = Length(delta);
    if (!std::isfinite(requested))
        return SolveStatus::InvalidSettings;
    V direction = requested > epsilon ? delta * (1 / requested) : Unit(c.position - a.position);
    if (Length(direction) < epsilon)
        direction = Unit(b.position - a.position);
    const int poleReference = poleFrame >= 0 ? poleFrame : (s.anchored && s.poleAnchored ? anchor : -1);
    const auto inFrame = [&](V offset, bool point) {
        if (poleReference < 0) return offset;
        const auto& ref = global[poleReference];
        return point ? ref.position + Rotate(ref.rotation, offset * ref.scale) : Rotate(ref.rotation, offset);
    };
    const V pole = s.usePolePoint ? inFrame(ReadV(s.polePoint), true) - a.position : inFrame(ReadV(s.pole), false);
    if (!std::isfinite(Dot(pole, pole))) return SolveStatus::InvalidSettings;
    // A pole close to the shoulder/hand line has no well-defined bend plane.
    // Reproject the last good guide before falling back to the incoming elbow.
    const auto projected = [&](V v) { return v - direction * Dot(v, direction); };
    V bend = projected(pole);
    if (s.usePolePoint && Length(bend) < std::max(epsilon, Length(pole) * 0.01F)) {
        // The fallback vectors are directions, so test against a direction tolerance,
        // not the positional pole's distance-scaled dead zone.
        bend = clearanceState && clearanceState->poleReady
            ? projected(inFrame(ReadV(clearanceState->poleBend), false)) : V{};
        if (Length(bend) < epsilon) bend = projected(inFrame(ReadV(s.pole), false));
    }
    if (Length(bend) < epsilon) {
        const V old = b.position - a.position;
        bend = old - direction * Dot(old, direction);
    }
    bend = Length(bend) > epsilon ? Unit(bend) : Perpendicular(direction);
    const float distance = std::clamp(requested, minimum, maximum);
    const float along = (l1 * l1 - l2 * l2 + distance * distance) / (2 * distance);
    const float height = std::sqrt(std::max(0.0F, l1 * l1 - along * along));
    const V tip = a.position + direction * distance;
    const BendCircle circle{a.position, a.position + direction * along, bend, Unit(Cross(direction, bend)), tip, height};
    ClearanceResult adjustment{0.0F, false};
    bool usingClearance = false;
    if (s.avoidBody) {
        const auto sphere = [&](const int index, const ClearanceProxy &proxy) -> Sphere {
            if (index < 0) { return {}; }
            const auto &frame = global[index];
            return {frame.position + Rotate(frame.rotation, ReadV(proxy.offset) * frame.scale),
                    proxy.radius * frame.scale + s.forearmRadius * b.scale};
        };
        std::array<Sphere, 2> spheres{sphere(face, s.face), sphere(chest, s.chest)};
        const bool autoFace = face < 0 && s.face.radius > 0.0F;
        const bool autoChest = chest < 0 && s.chest.radius > 0.0F;
        if (s.autoBody && (autoFace || autoChest)) {
            const int head = face >= 0 ? face : InferHead(pose, s, upper);
            const int torso = chest >= 0 ? chest :
                head >= 0 ? CommonAncestor(pose, pose.bones[upper].parent, head) : -1;
            // Rig-relative dimensions are approximate. Prefer the bind pose for stable
            // proportions even when the shoulder is already animated; use posed centers.
            Frames rest{};
            const Frames* estimate = &global;
            if (pose.structSize >= offsetof(AeGraphPose, restLocal) + sizeof(pose.restLocal) && pose.restLocal) {
                AeGraphPose source{};
                source.structSize = sizeof(source);
                source.boneCount = pose.boneCount;
                source.bones = pose.bones;
                // ReadFrames consumes but never writes these authored local transforms.
                source.local = const_cast<AeBoneTransform*>(pose.restLocal);
                if (ReadFrames(source, rest) == SolveStatus::Applied) estimate = &rest;
            }
            const auto &ref = *estimate;
            const float ratio = s.autoBodyScale;
            const float padding = s.forearmRadius * b.scale;
            const float upperSpan = Length(ref[lower].position - ref[upper].position);
            if (autoFace && head >= 0) {
                const auto& frame = global[head];
                const float fitted = upperSpan * 0.33F * ratio;
                if (Length(ref[head].position - ref[upper].position) > fitted) {
                    // Coincident head/shoulder rest joints aren't a reliable basis for a proxy.
                    const V center = frame.position + Rotate(frame.rotation, ReadV(s.face.offset) * frame.scale);
                    const float radius = fitted * (frame.scale / ref[head].scale);
                    spheres[0] = {center, radius + padding, 0.0F};
                }
            }
            if (autoChest && torso >= 0) {
                const float halfWidth = Length(ref[upper].position - ref[torso].position);
                const float radius = std::min(halfWidth * 0.73F, upperSpan * 0.68F) * ratio *
                    (global[torso].scale / ref[torso].scale);
                if (radius > epsilon && halfWidth <= upperSpan * 1.8F) {
                    // A distant common ancestor is probably a scene/root joint, not the chest.
                    // Leave clearance slack around the actual shoulder socket.
                    const auto& frame = global[torso];
                    const V center = frame.position + Rotate(frame.rotation, ReadV(s.chest.offset) * frame.scale);
                    spheres[1] = {center, radius + padding, 0.45F};
                }
            }
        }
        for (const auto &proxy : spheres)
            if (!std::isfinite(proxy.radius) || !std::isfinite(Dot(proxy.center, proxy.center)))
                return SolveStatus::InvalidSettings;
        usingClearance = std::ranges::any_of(spheres, [](const Sphere& p) { return p.radius > 0.0F; });
        if (usingClearance) adjustment = ClearElbow(circle, spheres, clearanceState, deltaSeconds);
    }
    const V elbow = circle.At(adjustment.angle);
    const Q rootGlobal = Normalize(Mul(Between(b.position - a.position, elbow - a.position), a.rotation));
    const Q midGlobal = Normalize(Mul(Between(c.position - b.position, tip - elbow), b.rotation));
    const int parent = pose.bones[upper].parent;
    const Q parentRotation = parent >= 0 ? global[parent].rotation : Q{};
    const Q rootLocal = Normalize(Mul(Inverse(parentRotation), rootGlobal));
    const Q midLocal = Normalize(Mul(Inverse(rootGlobal), midGlobal));
    const Q tipLocal = Normalize(Mul(Inverse(midGlobal), orientation));
    const Q outputs[]{Blend(Normalize(ReadQ(pose.local[upper].rotation)), rootLocal, weight),
                      Blend(Normalize(ReadQ(pose.local[lower].rotation)), midLocal, weight),
                      Blend(Normalize(ReadQ(pose.local[hand].rotation)), tipLocal, weight)};
    for (const Q q : outputs)
        if (!std::isfinite(Dot(q, q)))
            return SolveStatus::InvalidSettings;
    if (corrections.clavicle >= 0) Write(pose.local[corrections.clavicle].rotation, corrections.clavicleLocal);
    if (corrections.chest >= 0) Write(pose.local[corrections.chest].rotation, corrections.chestLocal);
    if (corrections.anchor >= 0) Write(pose.local[corrections.anchor].rotation, corrections.anchorLocal);
    if (assistReport) {
        assistReport->clavicle = corrections.clavicle >= 0;
        assistReport->chest = corrections.chest >= 0;
    }
    Write(pose.local[upper].rotation, outputs[0]);
    Write(pose.local[lower].rotation, outputs[1]);
    if (s.orientHand)
        Write(pose.local[hand].rotation, outputs[2]);
    if (clearanceState) {
        clearanceState->bendAngle = adjustment.angle;
        clearanceState->initialized = usingClearance;
        const V guide = poleReference >= 0 ? Rotate(Inverse(global[poleReference].rotation), bend) : bend;
        clearanceState->poleBend[0] = guide.x;
        clearanceState->poleBend[1] = guide.y;
        clearanceState->poleBend[2] = guide.z;
        clearanceState->poleReady = s.usePolePoint;
    }
    if (adjustment.limited)
        return SolveStatus::ClearanceLimited;
    return aimAdjusted || std::abs(distance - requested) > epsilon ? SolveStatus::Clamped : SolveStatus::Applied;
}
} // namespace AE::MotionRig
