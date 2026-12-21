// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <filesystem>


#include <gtest/gtest.h>

#include "Support/test_scratch.h"
#include "asset_content_fingerprint.h"
#include "ae_prefab_overrides.h"
#include "editor_prefab_overrides.h"
#include "plugin_host_context.h"
#include "plugin_services_editor.h"
#include "editor.h"
#include "engine_core.h"
#include "i_asset_database.h"
#include "prefab_instance_component.h"
#include "../Internal/shell/editor_prefab_source.h"

namespace AE::Editor::Tests {
namespace {

TEST(PrefabOverridesInspector, PublicRegistrationIsExclusiveAndRemovedOnUnload) {
    Plugins::PluginServiceRegistry services;
    ASSERT_TRUE(PluginServices::RegisterEditorPluginServices(services));
    const auto entry = services.Find(AE_SERVICE_PREFAB_OVERRIDES);
    const auto* provider = static_cast<const AePrefabOverridesService*>(entry.table);
    ASSERT_NE(provider, nullptr);
    EXPECT_EQ(provider->header.version, AE_PREFAB_OVERRIDES_INTERFACE);
    EXPECT_EQ(entry.requiredCapability, AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES);
    Plugins::PluginHostContext first("ae.override-test", {AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES}, &services, nullptr);
    Plugins::PluginHostContext denied("ae.no-capability", {}, &services, nullptr);
    EXPECT_EQ(provider->registerInspector(denied.Host(), AE_PREFAB_OVERRIDE_LIGHT_COLOR), AE_ERR_DENIED);
    EXPECT_EQ(provider->registerInspector(first.Host(), 8U), AE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(provider->registerInspector(first.Host(), AE_PREFAB_OVERRIDE_LIGHT_COLOR), AE_OK);
    EXPECT_EQ(provider->registerInspector(first.Host(), AE_PREFAB_OVERRIDE_LIGHT_INTENSITY), AE_ERR_BUSY);
    EXPECT_EQ(PrefabOverridesInspector().fields, AE_PREFAB_OVERRIDE_LIGHT_COLOR);
    first.RunUnload();
    EXPECT_EQ(PrefabOverridesInspector().fields, 0U);
    EXPECT_EQ(provider->registerInspector(first.Host(), AE_PREFAB_OVERRIDE_LIGHT_COLOR), AE_ERR_SHUTTING_DOWN);
    PluginServices::UnregisterEditorPluginServices(services);
    EXPECT_EQ(services.Find(AE_SERVICE_PREFAB_OVERRIDES).table, nullptr);
}

TEST(PrefabOverridesInspector, FilterDistinguishesFieldMasksAndUnverifiableInstances) {
    constexpr auto intensity = AE_PREFAB_OVERRIDE_LIGHT_INTENSITY;
    constexpr auto color = AE_PREFAB_OVERRIDE_LIGHT_COLOR;
    Scene::PrefabInstanceComponent instance{};
    instance.sourceRevision = 42;
    instance.instanceRevision = 42;
    Scene::LightComponent original{};
    original.intensity = 2.0F;
    auto edited = original;
    edited.intensity = 8.0F;
    PrefabLightSourceSnapshot snapshot{};
    const auto evaluate = [&](const auto& light, const std::uint32_t fields) {
        return ComparePrefabLight(instance, &light, snapshot.source).FilterState(instance, snapshot, fields);
    };
    EXPECT_EQ(evaluate(edited, intensity), PrefabLightMatch::Pending);
    snapshot.checked = true;
    EXPECT_EQ(evaluate(edited, intensity), PrefabLightMatch::Unavailable);
    snapshot.source = {PrefabSourceStatus::Ready, 42, original};
    EXPECT_EQ(evaluate(edited, intensity), PrefabLightMatch::Changed);
    EXPECT_EQ(evaluate(edited, color), PrefabLightMatch::Matches);
    EXPECT_EQ(evaluate(original, intensity | color), PrefabLightMatch::Matches);
    edited.color = {0.5F, 0.25F, 0.8F};
    EXPECT_EQ(evaluate(edited, color), PrefabLightMatch::Changed);
    snapshot.source.fingerprint = 41;
    EXPECT_EQ(evaluate(original, intensity | color), PrefabLightMatch::Unavailable);
    snapshot.source = {PrefabSourceStatus::Unsupported, 41, {}};
    EXPECT_EQ(evaluate(edited, intensity), PrefabLightMatch::OutOfScope);
}

TEST(PrefabOverridesInspector, ResetIsLocalAndUndoRemainsValidAfterSourceDisappears) {
    const auto root = ::AE::Tests::MakeTestCaseDirectory("prefab_override");
    const auto content = root / "Content";
    ASSERT_TRUE(std::filesystem::create_directories(content));
    const auto sourcePath = content / "Lamp.aentity";
    const auto levelPath = root / "LightLab.aescene";
    Core::EngineConfig config{};
    config.headless = true;
    config.projectRootDirectory = root;
    config.projectContentRoot = content;
    config.logFilePath = root / "editor.log";
    config.settingsFilePath = root / "settings.json";
    config.assetDatabaseFilePath = root / ".aeassetdb";
    config.saveDirectoryPath = root / "saves";
    config.shaderCachePath = root / "shaders";
    config.shaderSourceRealDirectory = ::AE::Tests::RepositoryRoot() / "Engine/Runtime/RHI/Shader/built_in";
    config.shaderSourceMountPrefix = "shaders";
    Core::EngineCore engine(config);
    engine.Init();
    ASSERT_TRUE(engine.Load());
    {
        Editor editor(engine.GetServices(), levelPath, 100U, &engine);
        editor.Init();
        auto& services = engine.GetServices();
        auto& em = services.GetEntityManager();
        const auto source = editor.CreateDocumentEntity(EditorEntityKind::Empty);
        ASSERT_NE(source, Scene::kInvalidEntity);
        Scene::LightComponent original{};
        original.intensity = 2.0F;
        ASSERT_TRUE(editor.SetSelectedSceneComponent(EditorSceneComponentKind::Light, original));
        ASSERT_TRUE(editor.SaveSelectedPrefab(sourcePath));
        const auto originalBytes = Asset::ComputeAssetContentFingerprint(sourcePath);
        ASSERT_TRUE(originalBytes);
        const auto a = editor.PlaceEntityAsset(sourcePath);
        const auto b = editor.PlaceEntityAsset(sourcePath);
        ASSERT_NE(a, Scene::kInvalidEntity);
        ASSERT_NE(b, Scene::kInvalidEntity);
        ASSERT_NE(a, b);
        const auto tag = em.GetComponent<Scene::PrefabInstanceComponent>(a);
        const auto field = Editor::PrefabLightField::Intensity;
        editor.SelectEntity(a);
        Scene::LightComponent edited = original;
        edited.intensity = 8.0F;
        edited.color = {0.5F, 0.25F, 0.8F};
        ASSERT_TRUE(editor.SetSelectedSceneComponent(EditorSceneComponentKind::Light, edited));
        const auto intensity = [&](Scene::Entity item) { return em.GetComponent<Scene::LightComponent>(item).intensity; };

        EXPECT_FALSE(editor.ResetPrefabLight(b, tag.sourcePrefabGuid, tag.sourceRevision, field));
        editor.SetEntityLocked(a, true);
        EXPECT_FALSE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision, field));
        editor.SetEntityLocked(a, false);
        EXPECT_FALSE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision ^ 1U, field));
        ASSERT_TRUE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision, field));
        EXPECT_FLOAT_EQ(intensity(a), 2.0F);
        EXPECT_FLOAT_EQ(intensity(b), 2.0F);
        EXPECT_EQ(em.GetComponent<Scene::LightComponent>(a).color, edited.color);
        EXPECT_EQ(Asset::ComputeAssetContentFingerprint(sourcePath), originalBytes);
        EXPECT_FALSE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision, field));

        // File disappears after the accepted reset; neither replay nor unrelated history needs it.
        const auto moved = content / "Moved.aentity";
        std::filesystem::rename(sourcePath, moved);
        ASSERT_TRUE(editor.Undo());
        EXPECT_FLOAT_EQ(intensity(a), 8.0F);
        ASSERT_TRUE(editor.Redo());
        EXPECT_FLOAT_EQ(intensity(a), 2.0F);
        ASSERT_TRUE(editor.Undo());
        ASSERT_TRUE(editor.Undo()); // the unrelated initial component edit is still available
        EXPECT_EQ(em.GetComponent<Scene::LightComponent>(a).color, original.color);
        ASSERT_TRUE(editor.Redo());
        EXPECT_FLOAT_EQ(intensity(a), 8.0F);
        EXPECT_FALSE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision, field));

        // Reimport different bytes with a *lower* hash. The action remains stale.
        editor.SelectEntity(source);
        bool lower = false;
        for (int attempt = 0; attempt < 1024 && !lower; ++attempt) {
            Scene::LightComponent sourceEdit = original;
            sourceEdit.intensity = 3.0F + static_cast<float>(attempt);
            ASSERT_TRUE(editor.SetSelectedSceneComponent(EditorSceneComponentKind::Light, sourceEdit));
            ASSERT_TRUE(editor.SaveSelectedPrefab(sourcePath));
            const auto reimport = Asset::ComputeAssetContentFingerprint(sourcePath);
            ASSERT_TRUE(reimport);
            lower = reimport->hash < tag.sourceRevision;
        }
        ASSERT_TRUE(lower);
        editor.SelectEntity(a);
        EXPECT_FALSE(editor.ResetPrefabLight(a, tag.sourcePrefabGuid, tag.sourceRevision, field));
        EXPECT_FLOAT_EQ(intensity(a), 8.0F);
        EXPECT_FLOAT_EQ(intensity(b), 2.0F);
        ASSERT_TRUE(editor.SaveScene());
        ASSERT_TRUE(editor.LoadScene());
        editor.Shutdown();
    }
    engine.Shutdown();
}

} // namespace
} // namespace AE::Editor::Tests
