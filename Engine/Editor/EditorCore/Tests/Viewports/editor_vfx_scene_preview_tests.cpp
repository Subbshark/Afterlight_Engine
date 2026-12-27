// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include <vector>
#include "Support/test_scratch.h"
#include "editor_vfx_scene_preview.h"
#include "entity_manager.h"
#include "event_system.h"
#include "memory_manager.h"
#include "scene_graph.h"
#include "particle_emitter_3d.h"
#include "particle_system_asset.h"
#include "scene_component_metadata.h"
#include "transform_component.h"
#include "particle_render_bridge.h"
#include "vfx_templates.h"

namespace AE::Editor::Tests {

TEST(EditorVfxScenePreview, EmptyPlacementUsesAssetSlotAndHidesLegacyControls) {
    Scene::ParticleEmitter3DObjectDefinition definition;
    EXPECT_EQ(definition.emitter.emissionRate, 0.0F);
    EXPECT_TRUE(Scene::IsParticleEmitter3DObjectDefinitionValid(definition));
    const auto* metadata = Scene::FindSceneComponentMetadata(typeid(Scene::ParticleEmitterComponent));
    ASSERT_NE(metadata, nullptr);
    bool picker = false;
    int legacy = 0;
    for (const auto& property : metadata->properties) {
        if (property.name == "systemAssetPath") {
            picker = true;
            EXPECT_EQ(property.customDrawerId, "file:particle-system");
        }
        if (property.name == "maxParticles" || property.name == "emissionRate" || property.name == "lifetimeSeconds") {
            ++legacy;
            ASSERT_NE(property.isVisible, nullptr);
            EXPECT_FALSE(property.isVisible(&definition.emitter));
            Scene::ParticleEmitterComponent old{};
            EXPECT_TRUE(property.isVisible(&old));
            old.systemAssetPath = "Fire.asset";
            EXPECT_FALSE(property.isVisible(&old));
        }
    }
    EXPECT_TRUE(picker);
    EXPECT_EQ(legacy, 3);
}

TEST(EditorVfxScenePreview, PlacementValuesReachPreviewAndResetInPlace) {
    const auto root=::AE::Tests::MakeTestCaseDirectory("preview-instance-params");
    auto system=VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Empty);
    system.warmUpSeconds=.25F;
    using Type=Asset::ParticleUserParameterType;
    system.parameters.push_back({"BirthRate",Type::Float,{20,0,0},1});
    auto& rate=system.emitters[0].emitterUpdate[0].floats["Rate"];
    rate.kind=Asset::ParticleValueKind::UserParameter;rate.parameter="BirthRate";rate.scale=1;
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(system,root/"Shared.asset"));
    Memory::MemoryManager memory;Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(),events);Scene::SceneGraph graph;
    const auto a=em.CreateEntity(),b=em.CreateEntity();
    Scene::ApplyParticleEmitter3DObjectDefinition(em,a,{});
    Scene::ApplyParticleEmitter3DObjectDefinition(em,b,{});
    em.GetComponent<Scene::ParticleEmitterComponent>(a).systemAssetPath="Shared.asset";
    auto& emitter=em.GetComponent<Scene::ParticleEmitterComponent>(b);
    emitter.systemAssetPath="Shared.asset";emitter.parameterOverrides={{"BirthRate",Type::Float,{80,0,0},1}};
    graph.Update(em);
    EditorVfxScenePreview preview;
    preview.Update(em,root,0.F);
    std::vector<VFX::VfxActiveInstanceRef> refs;
    preview.World().CollectActiveInstances(refs);
    ASSERT_EQ(refs.size(),2U);
    const auto key=(static_cast<std::uint64_t>(b.generation)<<32U)|b.index;
    const auto changed=std::find_if(refs.begin(),refs.end(),[&](const auto& ref){return ref.attachEntityKey==key;});
    ASSERT_NE(changed,refs.end());
    const auto handle=changed->handle;
    EXPECT_FLOAT_EQ(changed->instance->GetParameters()[0].vector.x,80.F);
    const auto count=changed->instance->GetLiveCount();
    EXPECT_GT(count,0U);
    emitter.parameterOverrides.clear();
    preview.Update(em,root,0.F);
    ASSERT_TRUE(preview.World().IsAlive(handle));
    EXPECT_FLOAT_EQ(preview.World().TryGetInstance(handle)->GetParameters()[0].vector.x,20.F);
    EXPECT_EQ(preview.World().TryGetInstance(handle)->GetLiveCount(),count);
}

TEST(EditorVfxScenePreview, AssetSelectionSwitchMoveClearDisableAndDelete) {
    const auto root = ::AE::Tests::MakeTestCaseDirectory("placement");
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Fountain), root / "First.asset"));
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::Smoke), root / "Second.asset"));
    Memory::MemoryManager memory;
    Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(), events);
    Scene::SceneGraph graph;
    const auto entity = em.CreateEntity();
    Scene::ApplyParticleEmitter3DObjectDefinition(em, entity, {});
    graph.Update(em);
    EditorVfxScenePreview preview;
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
    auto& emitter = em.GetComponent<Scene::ParticleEmitterComponent>(entity);
    emitter.systemAssetPath = "First.asset";
    for (int i = 0; i < 8; ++i) preview.Update(em, root, 0.05F);
    ASSERT_EQ(preview.World().GetStats().activeInstanceCount, 1U);
    EXPECT_GT(preview.World().GetStats().totalLiveParticles, 0U);
    Render::VfxDrawList draw;
    Render::ParticleRenderBridge::ExtractVfx(preview.World(), draw);
    EXPECT_GT(draw.stats.instancesExtracted, 0U);
    std::vector<VFX::VfxActiveInstanceRef> instances;
    preview.World().CollectActiveInstances(instances);
    ASSERT_EQ(instances.size(), 1U);
    const auto first = instances.front().handle;
    Scene::TransformComponent transform{};
    transform.localPosition = {2.0F, 3.0F, 4.0F};
    graph.SetLocalTransform(em, entity, transform);
    graph.Update(em);
    preview.Update(em, root, 0.05F, 0U);
    EXPECT_EQ(preview.World().GetQualityLevel(), 0U);
    ASSERT_NE(preview.World().TryGetOwner(first), nullptr);
    EXPECT_FLOAT_EQ(preview.World().TryGetOwner(first)->position.x, 2.0F);
    emitter.systemAssetPath = "Second.asset";
    preview.Update(em, root, 0.1F);
    EXPECT_FALSE(preview.World().IsAlive(first));
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 1U);
    emitter.autoPlay = false;
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
    emitter.autoPlay = true;
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 1U);
    emitter.systemAssetPath.clear();
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
    emitter.systemAssetPath = "First.asset";
    preview.Update(em, root, 0.1F);
    em.DestroyEntity(entity);
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
}
TEST(EditorVfxScenePreview, OneShotStaysFinishedUntilExplicitReactivation) {
    const auto root = ::AE::Tests::MakeTestCaseDirectory("one-shot-placement");
    const auto oneShot = VFX::CreateParticleTemplate(VFX::ParticleTemplateKind::CinderRings);
    ASSERT_TRUE(Asset::SaveParticleSystemAsset(oneShot, root / "OneShot.asset"));
    Memory::MemoryManager memory;
    Events::EventSystem events;
    Scene::EntityManager em(memory.GetDefaultAllocator(), events);
    Scene::SceneGraph graph;
    const auto entity = em.CreateEntity();
    Scene::ApplyParticleEmitter3DObjectDefinition(em, entity, {});
    auto& emitter = em.GetComponent<Scene::ParticleEmitterComponent>(entity);
    emitter.systemAssetPath = "OneShot.asset";
    graph.Update(em);
    EditorVfxScenePreview preview;
    preview.Update(em, root, 0.1F);
    ASSERT_EQ(preview.World().GetStats().activeInstanceCount, 1U);
    for (int i = 0; i < 75; ++i) preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
    for (int i = 0; i < 10; ++i) {
        preview.Update(em, root, 0.1F);
        EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 0U);
    }
    emitter.autoPlay = false;
    preview.Update(em, root, 0.1F);
    emitter.autoPlay = true;
    preview.Update(em, root, 0.1F);
    EXPECT_EQ(preview.World().GetStats().activeInstanceCount, 1U);
}
} // namespace AE::Editor::Tests
