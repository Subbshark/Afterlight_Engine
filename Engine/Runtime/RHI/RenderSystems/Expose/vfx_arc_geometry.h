// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <vector>
#include "vfx_draw_list.h"
#include "quaternion.h"
namespace AE::Render {
/// Fully evaluated, data-driven planar arc; emitted through the existing ribbon pass.
struct VfxArcGeometryDesc final {
    Math::Vector3 center{},axis{0,1,0},tint{1,1,1},coreTint{1,1,1};
    Math::Quaternion frameRotation{}; ///< Rotates the full authored basis, including arc phase.
    float radius{1},width{0.2F},arcDegrees{360},rotationDegrees{},noise{0.2F},noisePhase{},alpha{1};
    int segments{72};
};
/// Beam uses the common evaluated geometry parameters; radius is the positive length
/// from center/origin, axis is the travel direction, and arc degrees are unused.
void AppendVfxBeamGeometry(const VfxArcGeometryDesc& desc,std::vector<VfxSpriteFallbackVertex>& vertices);
void AppendVfxArcGeometry(const VfxArcGeometryDesc& desc,std::vector<VfxSpriteFallbackVertex>& vertices);
} // namespace AE::Render
