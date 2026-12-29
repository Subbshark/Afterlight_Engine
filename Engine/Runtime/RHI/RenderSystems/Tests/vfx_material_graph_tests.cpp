// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_material_graph.h"
#include "built_in_shaders.h"
#include "material_graph_editing.h"
#include <gtest/gtest.h>
#include <limits>

namespace AE::Render::Tests {
TEST(VfxMaterialGraphTest, FlowPresetCompilesAndResolvesNamedOverrides) {
    const auto graph=Asset::CreateDefaultVfxMaterialGraph();
    ASSERT_TRUE(Asset::IsMaterialGraphValid(graph));
    const auto data=CompileVfxMaterialGraph(graph);
    ASSERT_TRUE(data.IsValid())<<data.error;
    EXPECT_NE(data.fragmentSource.find("EvaluateMaterialGraph(vCornerUv"),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("uGraphTime"),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("aeNoise2D"),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("base.a *= graphOpacity"),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("ReconstructLinearViewDepth"),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("graphGlow) * alpha"),std::string::npos);
    const auto values=ResolveVfxGraphParameters(data,{{"FlowSpeed",{1.5F,0,0,0}},
        {"Dissolve",{std::numeric_limits<float>::infinity(),0,0,0}}});
    ASSERT_EQ(values.size(),data.parameters.size());
    for(std::size_t i=0;i<values.size();++i){
        if(data.parameters[i].name=="FlowSpeed")EXPECT_FLOAT_EQ(values[i].value[0],1.5F);
        if(data.parameters[i].name=="Dissolve")EXPECT_EQ(values[i].value,data.parameters[i].defaultValue);
    }
    EXPECT_EQ(Shader::BuiltIn::kVfxSpriteSource.find("graphGlow"),std::string_view::npos);
}
TEST(VfxMaterialGraphTest, UnsupportedPbrOrObjectSpaceFailsInsteadOfSilentlyIgnoring) {
    auto graph=Asset::CreateDefaultVfxMaterialGraph();
    ASSERT_TRUE(CompileVfxMaterialGraph(graph).IsValid());
    auto invalid=graph;
    invalid.links.push_back({1,0,graph.nodes.back().id,5});
    EXPECT_FALSE(CompileVfxMaterialGraph(invalid).IsValid());
    Asset::MaterialGraphNode node;node.id=900;node.kind=Asset::MaterialGraphNodeKind::ObjectPosition;
    graph.nodes.push_back(node);
    EXPECT_FALSE(CompileVfxMaterialGraph(graph).IsValid());
}
TEST(VfxMaterialGraphTest, TextureSamplersDoNotAliasSpriteOrDepth) {
    auto graph=Asset::CreateDefaultVfxMaterialGraph();
    Asset::MaterialGraphNode tex;tex.id=900;tex.kind=Asset::MaterialGraphNodeKind::TextureSample;tex.textureSlotName="FlowMask";
    graph.nodes.push_back(tex);
    const auto output=graph.nodes[graph.nodes.size()-2].id;
    std::erase_if(graph.links,[output](const auto& link){return link.toNodeId==output&&link.toInputIndex==4;});
    graph.links.push_back({900,4,output,4});
    const auto data=CompileVfxMaterialGraph(graph);
    ASSERT_TRUE(data.IsValid())<<data.error;
    ASSERT_EQ(data.textureSlots.size(),1U);
    EXPECT_NE(data.fragmentSource.find("uniform sampler2D "+data.textureSlots[0].sampler+";"),std::string::npos);
    EXPECT_EQ(data.fragmentSource.find("#define "+data.textureSlots[0].sampler+" "),std::string::npos);
    EXPECT_NE(data.fragmentSource.find("uniform sampler2D uAlbedoTexture;"),std::string::npos);
}
} // namespace AE::Render::Tests
