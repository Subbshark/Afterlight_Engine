// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <cstdint>

#include "entity.h"
#include "quaternion.h"
#include "vector3.h"

namespace AE::Scene {

inline constexpr float kMinimumCameraFieldOfViewDegrees = 0.1F;
inline constexpr float kMinimumCameraOrthographicSize = 0.001F;
inline constexpr float kHumanEyeHorizontalFieldOfViewDegrees = 120.0F;
inline constexpr float kHumanEyeCenterVerticalFieldOfViewDegrees = 60.0F;

enum class CameraProjectionMode : std::uint8_t {
    Perspective = 0,
    Orthographic,
    HumanEye,
};

struct CameraComponent final {
    float fieldOfViewDegrees = 60.0F;
    float nearPlane = 0.1F;
    float farPlane = 1000.0F;
    CameraProjectionMode projection = CameraProjectionMode::Perspective;
    float orthographicSize = 5.0F;
    bool current = false;
    bool physicalExposureEnabled = false;
    float apertureFStop = 8.0F;
    float shutterSpeedSeconds = 1.0F / 125.0F;
    float iso = 100.0F;
    /// Automatic only for a Camera3D directly below a BoneAttachment3D in a Player3D.
    bool boneMotionGimbal = true;
    float boneGimbalHalfLife = 0.10F;
    // Evaluated pose, never serialized or exposed as authored transform properties.
    bool boneGimbalActive = false;
    Entity boneGimbalOwner = kInvalidEntity;
    Entity boneGimbalAnchor = kInvalidEntity;
    Math::Vector3 boneGimbalBodyPosition{};
    Math::Vector3 boneGimbalLocalPosition{};
    Math::Quaternion boneGimbalLocalRotation{};
};

[[nodiscard]] bool IsCameraComponentValid(const CameraComponent& camera) noexcept;

[[nodiscard]] float ComputePhysicalCameraExposure(const CameraComponent& camera) noexcept;

[[nodiscard]] float HumanEyeVerticalFieldOfViewDegrees(float aspectRatio) noexcept;

[[nodiscard]] float VerticalFieldOfViewDegrees(const CameraComponent& camera, float aspectRatio) noexcept;

[[nodiscard]] float HumanEyeCenterScale(float aspectRatio) noexcept;

} // namespace AE::Scene
