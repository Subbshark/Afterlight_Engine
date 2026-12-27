// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_volume_lighting.h"
#include "vfx_material_graph.h"
#include "material_graph_asset.h"
#include "built_in_shaders.h"
#include <gtest/gtest.h>
#include <limits>
namespace AE::Render::Tests {
TEST(VfxVolumeLightingTest, ChordDepthIsBoundedAndMonotonic) {
    EXPECT_FLOAT_EQ(VfxVolumeChordOpticalDepth(0.F,2.F),2.F);
    EXPECT_LT(VfxVolumeChordOpticalDepth(0.5F,2.F),2.F);
    EXPECT_FLOAT_EQ(VfxVolumeChordOpticalDepth(1.F,2.F),0.F);
    EXPECT_FLOAT_EQ(VfxVolumeChordOpticalDepth(0.F,-1.F),0.F);
    EXPECT_FLOAT_EQ(VfxVolumeChordOpticalDepth(0.F,100.F),8.F);
    EXPECT_FLOAT_EQ(VfxVolumeTransmittance(0.F),1.F);
    EXPECT_GT(VfxVolumeTransmittance(1.F),VfxVolumeTransmittance(2.F));
    EXPECT_FLOAT_EQ(VfxVolumeChordOpticalDepth(std::numeric_limits<float>::infinity(),2.F),0.F);
}
TEST(VfxVolumeLightingTest, KeyFractionNeverAttenuatesIndependentFill) {
    EXPECT_FLOAT_EQ(VfxVolumeKeyFraction(.7F,0.F),0.F);
    EXPECT_FLOAT_EQ(VfxVolumeKeyFraction(.5F,.5F),.5F);
    EXPECT_FLOAT_EQ(VfxVolumeKeyFraction(4.F,3.F),0.F);
    EXPECT_NEAR(VfxVolumeKeyFraction(1.F,9.F),.75F,1e-6F);
    EXPECT_FLOAT_EQ(VfxVolumeKeyFraction(0.F,0.F),0.F);
    EXPECT_FLOAT_EQ(VfxVolumeKeyFraction(1.F,std::numeric_limits<float>::infinity()),0.F);
}
TEST(VfxVolumeLightingTest, BuildsPlainAndGraphVariantsAndRetainsDepth) {
    const auto graph=CompileVfxMaterialGraph(Asset::CreateDefaultVfxMaterialGraph());
    ASSERT_TRUE(graph.IsValid())<<graph.error;
    for(auto base:{Shader::BuiltIn::kVfxSpriteSource,std::string_view(graph.fragmentSource)}) {
        const auto result=BuildVfxVolumeFragment(base);
        ASSERT_FALSE(result.empty());
        EXPECT_NE(result.find("EvaluateLocalVolume(alpha)"),std::string::npos);
        EXPECT_NE(result.find("VolumeSceneVisibility(world)"),std::string::npos);
        EXPECT_NE(result.find("uSceneDepthTexture"),std::string::npos);
        EXPECT_NE(result.find("uVolumeShadow2"),std::string::npos);
        EXPECT_NE(result.find("vVolumeKeyFraction"),std::string::npos);
        EXPECT_NE(result.find("volumeData[instanceIndex"),std::string::npos);
        EXPECT_TRUE(BuildVfxVolumeFragment(result).empty());
    }
    EXPECT_TRUE(BuildVfxVolumeFragment("invalid shader").empty());
}
}
