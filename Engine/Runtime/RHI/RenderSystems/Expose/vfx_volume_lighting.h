// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <string>
#include <string_view>
namespace AE::Render {
// Builds an opt-in local particle-volume vertex/fragment variant from either the base
// sprite fragment source or a material-graph variant. Empty on missing hooks.
[[nodiscard]] std::string BuildVfxVolumeFragment(std::string_view fragmentSource);
// Normalized analytic view-chord optical depth of a unit radial density field.
[[nodiscard]] float VfxVolumeChordOpticalDepth(float radialSquared,float density) noexcept;
[[nodiscard]] float VfxVolumeTransmittance(float opticalDepth) noexcept;
[[nodiscard]] float VfxVolumeKeyFraction(float fill,float key) noexcept;
}
