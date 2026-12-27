// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "material_graph_asset.h"
#include <string>
#include <vector>
#include <array>
#include <map>
#include <cstdint>

namespace AE::Render {
inline constexpr std::size_t kMaximumVfxGraphTextures=4;
inline constexpr std::size_t kMaximumVfxGraphVariants=96;

struct VfxMaterialGraphData final {
    std::string fragmentSource;
    std::vector<Asset::MaterialGraphParameter> parameters;
    std::vector<Asset::MaterialGraphTextureSlot> textureSlots;
    std::string error;
    [[nodiscard]] bool IsValid() const noexcept { return !fragmentSource.empty() && error.empty(); }
};
struct VfxGraphParameterValue final {
    std::string uniform;
    Asset::MaterialPinType type=Asset::MaterialPinType::Float;
    std::array<float,4> value{};
};
/// Builds a fragment-only VFX surface from an ordinary material graph.
/// Unsupported authored outputs and inputs fail with a descriptive reason.
[[nodiscard]] VfxMaterialGraphData CompileVfxMaterialGraph(const Asset::MaterialGraphAsset& graph);
[[nodiscard]] std::vector<VfxGraphParameterValue> ResolveVfxGraphParameters(
    const VfxMaterialGraphData& graph,const std::map<std::string,std::array<float,4>>& overrides);
} // namespace AE::Render
