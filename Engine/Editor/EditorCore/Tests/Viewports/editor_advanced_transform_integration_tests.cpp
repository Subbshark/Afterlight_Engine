// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>
#include "editor.h"
#include "engine_core.h"
#include "world_transform_component.h"
#include "Support/test_scratch.h"
namespace AE::Editor::Tests {
namespace {
Core::EngineConfig MakeEditorTestConfig() {
    Core::EngineConfig config{};config.headless=true;
    config.logFilePath="ae_advanced_transform_tests.log";
    config.settingsFilePath="ae_advanced_transform_tests_settings.json";
    config.projectSettingsFilePath="ae_advanced_transform_tests_project_settings.json";
    config.inputMapFilePath="ae_advanced_transform_tests_input_map.json";
    config.assetDatabaseFilePath="ae_advanced_transform_tests_assets.json";
    config.saveDirectoryPath="ae_advanced_transform_tests_saves";
    config.shaderCachePath="ae_advanced_transform_tests_shader_cache";
    config.shaderSourceRealDirectory=::AE::Tests::RepositoryRoot()/"Engine/Runtime/RHI/Shader/built_in";
    config.shaderSourceMountPrefix="shaders";return config;
}
Scene::Entity SelectFreshRoot(Core::EngineCore& engine,Editor& editor,Math::Vector3 position) {
    auto& services=engine.GetServices();auto& em=services.GetEntityManager();auto entity=em.CreateEntity();
    Scene::TransformComponent t;t.localPosition=position;services.GetSceneGraph().AttachTransform(em,entity,t);
    services.GetSceneGraph().Update(em);editor.SelectEntity(entity);return entity;
}
TEST(EditorTest, AdvancedTransformMetadataUndoLocksAndCustomPivotUseRealEditorCommands) {
    Core::EngineCore engine(MakeEditorTestConfig());engine.Init();ASSERT_TRUE(engine.Load());
    {
        Editor editor(engine.GetServices(),"ae_editor_tests_advanced_transform.aescene");editor.Init();
        auto& em=engine.GetServices().GetEntityManager();
        const auto entity=SelectFreshRoot(engine,editor,Math::Vector3{});
        Scene::TransformComponent t=em.GetComponent<Scene::TransformComponent>(entity);
        t.editorPivotOffset={1.F,0.F,0.F};t.editorLocationLocks=2U;t.absoluteRotation=true;t.eulerOrder=Math::EulerOrder::ZYX;
        ASSERT_TRUE(editor.SetSelectedLocalTransform(t,false));
        EXPECT_EQ(em.GetComponent<Scene::TransformComponent>(entity),t);
        ASSERT_TRUE(editor.Undo());EXPECT_FALSE(em.GetComponent<Scene::TransformComponent>(entity).absoluteRotation);
        ASSERT_TRUE(editor.Redo());EXPECT_EQ(em.GetComponent<Scene::TransformComponent>(entity),t);
        ASSERT_TRUE(editor.BeginTransformGesture(EditorToolSessionMode::Translate));
        ASSERT_TRUE(editor.PreviewTransformGesture(EditorTransformAxis::Y,5.F));
        EXPECT_EQ(em.GetComponent<Scene::TransformComponent>(entity).localPosition,Math::Vector3{});
        // A fully masked move is a no-op rather than a second authored modification.
        static_cast<void>(editor.CommitTransformGesture());
        ASSERT_TRUE(editor.ScaleSelectedAlongAxis(EditorTransformAxis::X,1.F));
        auto& graph=engine.GetServices().GetSceneGraph();graph.Update(em);
        const auto world=em.GetComponent<Scene::WorldTransformComponent>(entity);
        const auto pivot=Scene::TransformWorldPoint(world,t.editorPivotOffset);
        EXPECT_NEAR(pivot.x,1.F,1e-4F);EXPECT_NEAR(pivot.y,0.F,1e-4F);EXPECT_NEAR(pivot.z,0.F,1e-4F);
        ASSERT_TRUE(editor.ResetSelectedTransform());
        const auto reset=em.GetComponent<Scene::TransformComponent>(entity);
        EXPECT_EQ(reset.localPosition,Math::Vector3{});EXPECT_EQ(reset.localScale,(Math::Vector3{1.F,1.F,1.F}));
        EXPECT_EQ(reset.editorLocationLocks,2U);EXPECT_EQ(reset.editorPivotOffset,t.editorPivotOffset);EXPECT_TRUE(reset.absoluteRotation);
        editor.Shutdown();
    }
    engine.Shutdown();
}

}
} // namespace AE::Editor::Tests
