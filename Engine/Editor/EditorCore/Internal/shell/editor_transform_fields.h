// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "transform_component.h"
#include "trs.h"
#include "world_transform_component.h"
#include <cmath>

namespace AE::Editor::TransformFields {
enum class Channel { Location, Rotation, Scale };

inline bool Finite(const Math::Vector3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Keep authored turns/order in the relative view, even if the current pose came from a gizmo.
inline bool LocalEuler(const Scene::TransformComponent& t, Math::Vector3& value) noexcept {
    Math::Quaternion authored{};
    if (t.rotationEditMode == Scene::RotationEditMode::Euler &&
        Math::TryMakeEulerOrdered(t.localEulerRadians, t.eulerOrder, authored)) {
        const auto& q = t.localRotation;
        if (std::abs(authored.x*q.x + authored.y*q.y + authored.z*q.z + authored.w*q.w) > .99999F) {
            value = t.localEulerRadians;
            return Finite(value);
        }
    }
    return Math::TryToEulerOrdered(t.localRotation, t.eulerOrder, value);
}

// A mode selects editing coordinates, not a persistent change to hierarchy inheritance.
// Pass nullptr for Relative (also World on a root/top-level object).
inline bool Read(const Scene::TransformComponent& t, Channel channel, const Math::Trs* parent,
                 Math::Vector3& value) noexcept {
    if (!parent) {
        if (channel == Channel::Rotation) return LocalEuler(t, value);
        value = channel == Channel::Location ? t.localPosition : t.localScale;
    } else {
        const auto world = Math::Compose(*parent, {t.localPosition,t.localRotation,t.localScale});
        if (channel == Channel::Rotation) return Math::TryToEulerOrdered(world.rotation,t.eulerOrder,value);
        value = channel == Channel::Location ? world.translation : world.scale;
    }
    return Finite(value);
}

// Write just the requested channel; the other two local channels (and all metadata) stay intact.
inline bool Write(Scene::TransformComponent& t, Channel channel, const Math::Trs* parent,
                  const Math::Vector3& value) noexcept {
    if (!Finite(value)) return false;
    auto edited=t;
    if (channel == Channel::Location) {
        if (parent) {
            if (!Math::TryInverseTransformPoint(*parent,value,edited.localPosition)) return false;
        } else edited.localPosition=value;
    } else if (channel == Channel::Scale) {
        if (parent) {
            const auto s=parent->scale;
            if (!Finite(s) || std::abs(s.x)<=1e-6F || std::abs(s.y)<=1e-6F || std::abs(s.z)<=1e-6F) return false;
            edited.localScale={value.x/s.x,value.y/s.y,value.z/s.z};
        } else edited.localScale=value;
    } else {
        Math::Quaternion q{};
        if (!Math::TryMakeEulerOrdered(value,t.eulerOrder,q)) return false;
        if (parent) {
            Math::Quaternion inverse{};
            if (!Math::TryInverse(parent->rotation,inverse) ||
                !Math::TryNormalize(Math::Multiply(inverse,q),edited.localRotation) ||
                !Math::TryToEulerOrdered(edited.localRotation,t.eulerOrder,edited.localEulerRadians)) return false;
        } else {
            edited.localRotation=q;
            edited.localEulerRadians=value;
        }
        // Euler edits are a readable view even when Quaternion is the selected authored mode.
        edited.rotationEditMode=t.rotationEditMode;
    }
    if (!Scene::IsTransformComponentValid(edited)) return false;
    t=edited;
    return true;
}
inline std::uint8_t Locks(const Scene::TransformComponent& t, Channel channel) noexcept {
    return channel==Channel::Location?t.editorLocationLocks:channel==Channel::Rotation?t.editorRotationLocks:t.editorScaleLocks;
}
inline void FreezeAxes(Math::Vector3 before, std::uint8_t mask, Math::Vector3& edited) noexcept {
    if(mask&1U)edited.x=before.x;if(mask&2U)edited.y=before.y;if(mask&4U)edited.z=before.z;
}
inline bool ApplyAxisLocks(const Scene::TransformComponent& before, Scene::TransformComponent& candidate) noexcept {
    FreezeAxes(before.localPosition,before.editorLocationLocks,candidate.localPosition);
    FreezeAxes(before.localScale,before.editorScaleLocks,candidate.localScale);
    if (before.editorRotationLocks && (before.localRotation!=candidate.localRotation || before.localEulerRadians!=candidate.localEulerRadians)) {
        if(before.editorRotationLocks==7U) {
            candidate.localRotation=before.localRotation;
            candidate.localEulerRadians=before.localEulerRadians;
        } else {
            Math::Vector3 old{},now{};
            if(!LocalEuler(before,old)||!LocalEuler(candidate,now))return false;
            // Use the nearest equivalent turn for the unmodified channels, avoiding wrap at +/-180.
            constexpr float turn=6.283185307179586F;
            if(candidate.rotationEditMode==Scene::RotationEditMode::Quaternion)
                now={old.x+std::remainder(now.x-old.x,turn),old.y+std::remainder(now.y-old.y,turn),old.z+std::remainder(now.z-old.z,turn)};
            FreezeAxes(old,before.editorRotationLocks,now);
            if(!Math::TryMakeEulerOrdered(now,candidate.eulerOrder,candidate.localRotation))return false;
            candidate.localEulerRadians=now;
        }
    }
    return Scene::IsTransformComponentValid(candidate);
}
// Keep an authored local pivot stationary in world space during a rotate/scale edit.
inline bool PreservePivot(const Scene::WorldTransformComponent& parent, const Scene::TransformComponent& before,
                          Scene::TransformComponent& candidate) noexcept {
    if(before.editorPivotOffset==Math::Vector3{})return true;
    auto oldWorld=Scene::ComposeWorldTransform(parent,before,false);
    auto newWorld=Scene::ComposeWorldTransform(parent,candidate,false);
    const auto pivot=Scene::TransformWorldPoint(oldWorld,before.editorPivotOffset);
    const auto delta=pivot-Scene::TransformWorldPoint(newWorld,before.editorPivotOffset);
    auto location=newWorld.worldPosition+delta;
    if(candidate.InheritsLocation() && !Scene::TryInverseTransformWorldPoint(parent,location,location))return false;
    candidate.localPosition=location;
    FreezeAxes(before.localPosition,before.editorLocationLocks,candidate.localPosition);
    return Scene::IsTransformComponentValid(candidate);
}
inline bool SetRotationOrder(Scene::TransformComponent& t, Math::EulerOrder order) noexcept {
    if(t.eulerOrder==order)return true;
    Math::Vector3 angles{};
    if(!Math::TryToEulerOrdered(t.localRotation,order,angles))return false;
    t.eulerOrder=order;t.localEulerRadians=angles;return true;
}
inline bool SetRotationMode(Scene::TransformComponent& t,Scene::RotationEditMode mode) noexcept {
    if(t.rotationEditMode==mode)return true;
    Math::Vector3 angles{};
    if(!Math::TryToEulerOrdered(t.localRotation,t.eulerOrder,angles))return false;
    t.rotationEditMode=mode;t.localEulerRadians=angles;return true;
}
} // namespace AE::Editor::TransformFields
