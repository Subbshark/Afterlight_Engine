// Copyright (c) 2026 Westward Studio. All Rights Reserved.


#include "prefab_system.h"
#include "canvas_component.h"
#include "asset_type_registry.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "ae_file_envelope.h"
#include "asset_database.h"
#include "log_sink.h"
#include "logger.h"
#include "event_system.h"
#include "memory_manager.h"
#include "hierarchy_component.h"
#include "mesh_component.h"
#include "prefab_instance_component.h"
#include "name_component.h"
#include "animation_graph_component.h"
#include "player_3d.h"
#include "player_camera_gimbal.h"
#include "camera_component.h"
#include "bone_attachment_3d.h"
#include "bone_attachment_pass.h"
#include "skeleton_3d.h"
#include "scene_world_frame.h"
#include "rigid_3d_component.h"
#include "transform_component.h"
#include "world_transform_component.h"
#include "entity_manager.h"
#include "scene_graph.h"

namespace AE::Scene::Tests {
namespace {

class FakePrefabOverrideTarget final : public IPrefabOverrideTarget {
public:
    std::map<std::string, std::string> values;
    std::string failingReadPath;
    std::string failingWritePath;
    std::string throwingReadPath;
    std::string throwingWritePath;
    std::string throwingWriteValue;
    std::size_t readCount = 0U;
    std::size_t writeCount = 0U;

    [[nodiscard]] bool ReadProperty(const std::string_view propertyPath,
                                       std::string& serializedValue) const override {
        ++const_cast<FakePrefabOverrideTarget*>(this)->readCount;
        if (!throwingReadPath.empty() && propertyPath == throwingReadPath) {
            throw std::runtime_error("injected prefab read exception");
        }
        if (!failingReadPath.empty() && propertyPath == failingReadPath) {
            return false;
        }
        const auto iterator = values.find(std::string{propertyPath});
        if (iterator == values.end()) {
            return false;
        }
        serializedValue = iterator->second;
        return true;
    }

    [[nodiscard]] bool WriteProperty(const std::string_view propertyPath,
                                        const std::string_view serializedValue) override {
        ++writeCount;
        if (!throwingWritePath.empty() && propertyPath == throwingWritePath &&
            (throwingWriteValue.empty() || serializedValue == throwingWriteValue)) {
            throw std::runtime_error("injected prefab write exception");
        }
        if (!failingWritePath.empty() && propertyPath == failingWritePath) {
            return false;
        }
        const auto iterator = values.find(std::string{propertyPath});
        if (iterator == values.end()) {
            return false;
        }
        iterator->second = serializedValue;
        return true;
    }
};

class RejectingPrefabAssetDatabase final : public Asset::IAssetDatabase {
public:
    bool Load(const std::filesystem::path&) override { return false; }
    bool Save() override {
        ++saveCallCount;
        return false;
    }
    bool Save(const std::filesystem::path&) override { return false; }
    [[nodiscard]] Asset::AssetGuid Register(const std::filesystem::path&) override {
        return Asset::kInvalidAssetGuid;
    }
    [[nodiscard]] std::filesystem::path Resolve(Asset::AssetGuid) const override { return {}; }
    [[nodiscard]] bool HasGuid(Asset::AssetGuid) const override { return false; }
    [[nodiscard]] std::vector<Asset::AssetRecord> GetRegisteredAssets() const override { return {}; }

    std::size_t saveCallCount = 0U;
};

class ThrowingPrefabAssetDatabase final : public Asset::IAssetDatabase {
public:
    bool Load(const std::filesystem::path&) override { return false; }
    bool Save() override { return true; }
    bool Save(const std::filesystem::path&) override { return true; }
    [[nodiscard]] Asset::AssetGuid Register(const std::filesystem::path&) override {
        if (throwOnRegister) {
            if (throwUnknown) {
                throw 7;
            }
            throw std::runtime_error("injected prefab registration failure");
        }
        return Asset::AssetGuid{99U};
    }
    [[nodiscard]] std::filesystem::path Resolve(Asset::AssetGuid) const override {
        if (throwOnResolve) {
            if (throwUnknown) {
                throw 8;
            }
            throw std::runtime_error("injected prefab resolution failure");
        }
        return {};
    }
    [[nodiscard]] bool HasGuid(Asset::AssetGuid) const override { return false; }
    [[nodiscard]] std::vector<Asset::AssetRecord> GetRegisteredAssets() const override { return {}; }

    bool throwOnRegister = false;
    bool throwOnResolve = false;
    bool throwUnknown = false;
};

class PrefabSystemTest : public ::testing::Test {
protected:
    Memory::MemoryManager memoryManager;
    Events::EventSystem eventSystem;
    EntityManager entityManager{memoryManager.GetDefaultAllocator(), eventSystem};
    SceneGraph sceneGraph;
    Asset::AssetDatabase assetDatabase;
    PrefabSystem prefabSystem;
};

TEST(PrefabInstanceComponent, ApplyAndRevertPrefabOverrides_RestoresExplicitBaseline) {
    PrefabInstanceComponent instance{
        Asset::AssetGuid{7U},
        {{"Transform.position", "[1,2,3]"}, {"Transform.rotation", "[0,0,0,1]"}}};
    const std::vector<PrefabPropertyOverride> baseline{
        {"Transform.position", "[0,0,0]"}, {"Transform.rotation", "[0,0,0,1]"}};
    FakePrefabOverrideTarget target;
    target.values = {{"Transform.position", "[0,0,0]"}, {"Transform.rotation", "[0,0,0,1]"}};

    const PrefabOverrideOperationResult applied = ApplyPrefabOverrides(instance, target);
    ASSERT_TRUE(applied.IsApplied());
    EXPECT_EQ(applied.affectedCount, 2U);
    EXPECT_EQ(target.values.at("Transform.position"), "[1,2,3]");
    EXPECT_EQ(instance.overrides.size(), 2U);

    const PrefabOverrideOperationResult reverted = RevertPrefabOverrides(instance, baseline, target);
    ASSERT_TRUE(reverted.IsApplied());
    EXPECT_EQ(reverted.affectedCount, 2U);
    EXPECT_EQ(target.values.at("Transform.position"), "[0,0,0]");
    EXPECT_EQ(target.values.at("Transform.rotation"), "[0,0,0,1]");
    EXPECT_TRUE(instance.overrides.empty());
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_BakesAndClearsAfterCleanBaseline) {
    PrefabInstanceComponent instance{Asset::AssetGuid{13U}, {{"A.value", "new-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "old-a"}};

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source);

    ASSERT_TRUE(result.IsApplied());
    EXPECT_EQ(result.affectedCount, 1U);
    EXPECT_EQ(source.values.at("A.value"), "new-a");
    EXPECT_TRUE(instance.overrides.empty());
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_PublishesCommittedRevisionAfterSuccess) {
    PrefabInstanceComponent instance{Asset::AssetGuid{16U}, { {"A.value", "new-a"} }, 4U, 4U};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "old-a"}};

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source, 5U);

    ASSERT_TRUE(result.IsApplied());
    EXPECT_EQ(instance.sourceRevision, 5U);
    EXPECT_EQ(instance.instanceRevision, 5U);
    EXPECT_TRUE(instance.overrides.empty());
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_RejectsZeroCommittedRevisionAtomically) {
    PrefabInstanceComponent instance{Asset::AssetGuid{17U}, {{"A.value", "new-a"}}, 4U, 4U};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "old-a"}};

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source, 0U);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::InvalidInstance);
    EXPECT_EQ(instance.sourceRevision, 4U);
    EXPECT_EQ(instance.instanceRevision, 4U);
    ASSERT_EQ(instance.overrides.size(), 1U);
    EXPECT_EQ(source.writeCount, 0U);
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_RejectsRevisionRegressionAtomically) {
    PrefabInstanceComponent instance{Asset::AssetGuid{18U}, {{"A.value", "new-a"}}, 4U, 4U};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "old-a"}};

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source, 3U);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::InvalidInstance);
    EXPECT_EQ(instance.sourceRevision, 4U);
    EXPECT_EQ(instance.instanceRevision, 4U);
    ASSERT_EQ(instance.overrides.size(), 1U);
    EXPECT_EQ(source.writeCount, 0U);
    EXPECT_EQ(source.values.at("A.value"), "old-a");
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_RejectsStaleBaselineWithoutWrite) {
    PrefabInstanceComponent instance{Asset::AssetGuid{14U}, {{"A.value", "new-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "external-a"}};

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::ConflictDetected);
    EXPECT_EQ(source.writeCount, 0U);
    EXPECT_EQ(source.values.at("A.value"), "external-a");
    ASSERT_EQ(instance.overrides.size(), 1U);
}

TEST(PrefabInstanceComponent, CommitPrefabOverridesToSource_PreservesInstanceOnWriteFailure) {
    PrefabInstanceComponent instance{Asset::AssetGuid{15U}, {{"A.value", "new-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget source;
    source.values = {{"A.value", "old-a"}};
    source.failingWritePath = "A.value";

    const PrefabOverrideOperationResult result =
        CommitPrefabOverridesToSource(instance, baseline, source);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::WriteFailed);
    EXPECT_EQ(source.values.at("A.value"), "old-a");
    ASSERT_EQ(instance.overrides.size(), 1U);
    EXPECT_EQ(instance.overrides.front().serializedValue, "new-a");
}

TEST(PrefabInstanceComponent, ApplyPrefabOverrides_RollsBackEarlierWritesOnFailure) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{8U},
        {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}, {"B.value", "old-b"}};
    target.failingWritePath = "B.value";

    const PrefabOverrideOperationResult result = ApplyPrefabOverrides(instance, target);
    EXPECT_EQ(result.code, PrefabOverrideOperationCode::WriteFailed);
    EXPECT_EQ(target.values.at("A.value"), "old-a");
    EXPECT_EQ(target.values.at("B.value"), "old-b");
    EXPECT_EQ(instance.overrides.size(), 2U);
}

TEST(PrefabInstanceComponent, ApplyPrefabOverrides_StagesAllReadsBeforeWriting) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{18U},
        {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}, {"B.value", "old-b"}};
    target.failingReadPath = "B.value";

    const PrefabOverrideOperationResult result = ApplyPrefabOverrides(instance, target);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::ReadFailed);
    EXPECT_EQ(result.affectedCount, 1U);
    EXPECT_EQ(target.readCount, 2U);
    EXPECT_EQ(target.writeCount, 0U);
    EXPECT_EQ(target.values.at("A.value"), "old-a");
    EXPECT_EQ(target.values.at("B.value"), "old-b");
}

TEST(PrefabInstanceComponent, ApplyPrefabOverrides_ConvertsReadExceptionToFailureWithoutWriting) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{19U},
        {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}, {"B.value", "old-b"}};
    target.throwingReadPath = "B.value";

    const PrefabOverrideOperationResult result = ApplyPrefabOverrides(instance, target);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::ReadFailed);
    EXPECT_EQ(target.writeCount, 0U);
    EXPECT_EQ(target.values.at("A.value"), "old-a");
    EXPECT_EQ(target.values.at("B.value"), "old-b");
}

TEST(PrefabInstanceComponent, ApplyPrefabOverrides_RollsBackAfterWriteException) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{20U},
        {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}, {"B.value", "old-b"}};
    target.throwingWritePath = "B.value";
    target.throwingWriteValue = "new-b";

    const PrefabOverrideOperationResult result = ApplyPrefabOverrides(instance, target);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::WriteFailed);
    EXPECT_EQ(target.values.at("A.value"), "old-a");
    EXPECT_EQ(target.values.at("B.value"), "old-b");
}

TEST(PrefabInstanceComponent, DetectPrefabOverrideConflicts_ConvertsReadExceptionToReadFailed) {
    const PrefabInstanceComponent instance{Asset::AssetGuid{21U}, {{"A.value", "new-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}};
    target.throwingReadPath = "A.value";

    const PrefabOverrideConflictReport report =
        DetectPrefabOverrideConflicts(instance, baseline, target);

    EXPECT_EQ(report.code, PrefabOverrideOperationCode::ReadFailed);
    EXPECT_EQ(report.inspectedCount, 0U);
    EXPECT_TRUE(report.conflicts.empty());
}

TEST(PrefabInstanceComponent, DetectPrefabOverrideConflicts_CleanBaselineIsReadOnly) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{10U}, {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}, {"B.value", "old-b"}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "old-a"}, {"B.value", "old-b"}};

    const PrefabOverrideConflictReport report = DetectPrefabOverrideConflicts(instance, baseline, target);
    EXPECT_TRUE(report.IsConflictFree());
    EXPECT_EQ(report.inspectedCount, 2U);
    EXPECT_TRUE(report.conflicts.empty());
    EXPECT_FALSE(report.truncated);
    EXPECT_EQ(target.writeCount, 0U);
}

TEST(PrefabInstanceComponent, DetectPrefabOverrideConflicts_ReportsExternalMutationWithoutWriting) {
    const PrefabInstanceComponent instance{Asset::AssetGuid{11U}, {{"A.value", "new-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "external-a"}};

    const PrefabOverrideConflictReport report = DetectPrefabOverrideConflicts(instance, baseline, target);
    ASSERT_EQ(report.code, PrefabOverrideOperationCode::ConflictDetected);
    ASSERT_EQ(report.conflicts.size(), 1U);
    EXPECT_EQ(report.conflicts.front().propertyPath, "A.value");
    EXPECT_EQ(report.conflicts.front().expectedSerializedValue, "old-a");
    EXPECT_EQ(report.conflicts.front().actualSerializedValue, "external-a");
    EXPECT_EQ(target.writeCount, 0U);
    EXPECT_EQ(target.values.at("A.value"), "external-a");
}

TEST(PrefabInstanceComponent, DetectPrefabOverrideConflicts_HonorsConflictHardCap) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{12U}, {{"A.value", "new-a"}, {"B.value", "new-b"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "old-a"}, {"B.value", "old-b"}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "external-a"}, {"B.value", "external-b"}};

    const PrefabOverrideConflictReport report = DetectPrefabOverrideConflicts(instance, baseline, target, 1U);
    EXPECT_EQ(report.code, PrefabOverrideOperationCode::ConflictDetected);
    EXPECT_EQ(report.inspectedCount, 2U);
    EXPECT_EQ(report.conflicts.size(), 1U);
    EXPECT_TRUE(report.truncated);
    EXPECT_EQ(target.writeCount, 0U);
}

TEST(PrefabInstanceComponent, DetectPrefabOverrideConflicts_ClampsCallerLimitToSharedHardCap) {
    std::vector<PrefabPropertyOverride> overrides;
    std::vector<PrefabPropertyOverride> baseline;
    FakePrefabOverrideTarget target;
    overrides.reserve(kMaximumPrefabConflicts + 1U);
    baseline.reserve(kMaximumPrefabConflicts + 1U);
    for (std::size_t index = 0U; index <= kMaximumPrefabConflicts; ++index) {
        const std::string propertyPath = "A." + std::to_string(1000U + index);
        overrides.push_back({propertyPath, "new"});
        baseline.push_back({propertyPath, "old"});
        target.values.emplace(propertyPath, "external");
    }

    const PrefabInstanceComponent instance{Asset::AssetGuid{13U}, overrides};
    const PrefabOverrideConflictReport report = DetectPrefabOverrideConflicts(
        instance, baseline, target, kMaximumPrefabConflicts + 100U);
    EXPECT_EQ(report.code, PrefabOverrideOperationCode::ConflictDetected);
    EXPECT_EQ(report.inspectedCount, kMaximumPrefabConflicts + 1U);
    EXPECT_EQ(report.conflicts.size(), kMaximumPrefabConflicts);
    EXPECT_TRUE(report.truncated);
    EXPECT_EQ(target.writeCount, 0U);
}

TEST(PrefabInstanceComponent, MergePrefabOverrides_CombinesNonConflictingLocalAndRemoteChanges) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{14U}, {{"A.value", "base-a"}, {"B.value", "local-b"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "base-a"}, {"B.value", "base-b"}};
    const std::vector<PrefabPropertyOverride> remote{{"A.value", "remote-a"}, {"B.value", "base-b"}};
    std::vector<PrefabPropertyOverride> merged;

    const PrefabOverrideOperationResult result =
        MergePrefabOverrides(instance, baseline, remote, merged);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::Applied);
    EXPECT_EQ(result.affectedCount, 2U);
    ASSERT_EQ(merged.size(), 2U);
    EXPECT_EQ(merged[0].propertyPath, "A.value");
    EXPECT_EQ(merged[0].serializedValue, "remote-a");
    EXPECT_EQ(merged[1].propertyPath, "B.value");
    EXPECT_EQ(merged[1].serializedValue, "local-b");
}

TEST(PrefabInstanceComponent, MergePrefabOverrides_RejectsConflictsWithoutPartialOutput) {
    const PrefabInstanceComponent instance{
        Asset::AssetGuid{15U}, {{"A.value", "local-a"}}};
    const std::vector<PrefabPropertyOverride> baseline{{"A.value", "base-a"}};
    const std::vector<PrefabPropertyOverride> remote{{"A.value", "remote-a"}};
    std::vector<PrefabPropertyOverride> merged{{"sentinel", "unchanged"}};

    const PrefabOverrideOperationResult result =
        MergePrefabOverrides(instance, baseline, remote, merged);

    EXPECT_EQ(result.code, PrefabOverrideOperationCode::ConflictDetected);
    EXPECT_EQ(result.affectedCount, 1U);
    ASSERT_EQ(merged.size(), 1U);
    EXPECT_EQ(merged.front().propertyPath, "sentinel");
}

TEST(PrefabInstanceComponent, RevertPrefabOverrides_RejectsInvalidBaselineWithoutMutation) {
    PrefabInstanceComponent instance{Asset::AssetGuid{9U}, {{"A.value", "new-a"}}};
    FakePrefabOverrideTarget target;
    target.values = {{"A.value", "current-a"}};
    const std::vector<PrefabPropertyOverride> invalidBaseline{{"B.value", "one"}, {"A.value", "two"}};

    const PrefabOverrideOperationResult result = RevertPrefabOverrides(instance, invalidBaseline, target);
    EXPECT_EQ(result.code, PrefabOverrideOperationCode::InvalidBaseline);
    EXPECT_EQ(target.values.at("A.value"), "current-a");
    ASSERT_EQ(instance.overrides.size(), 1U);
    EXPECT_EQ(instance.overrides.front().serializedValue, "new-a");
}

TEST(PrefabInstanceComponent, IsPrefabInstanceComponentValid_RequiresSourceGuidAndSortedOverrides) {
    EXPECT_FALSE(IsPrefabInstanceComponentValid(
        PrefabInstanceComponent{Asset::kInvalidAssetGuid, {}}));
    EXPECT_TRUE(IsPrefabInstanceComponentValid(PrefabInstanceComponent{Asset::AssetGuid{7U}, {}}));
    EXPECT_TRUE(IsPrefabInstanceComponentValid(PrefabInstanceComponent{
        Asset::AssetGuid{7U}, {{"Transform.position", "[1,2,3]"}, {"Transform.rotation", "[0,0,0,1]"}}}));
    EXPECT_FALSE(IsPrefabInstanceComponentValid(PrefabInstanceComponent{
        Asset::AssetGuid{7U}, {{"Transform.rotation", "[0,0,0,1]"}, {"Transform.position", "[1,2,3]"}}}));
    EXPECT_FALSE(IsPrefabInstanceComponentValid(
        PrefabInstanceComponent{Asset::AssetGuid{7U}, {{"Transform.position", ""}}}));
    EXPECT_FALSE(IsPrefabInstanceComponentValid(PrefabInstanceComponent{
        Asset::AssetGuid{7U}, std::vector<PrefabPropertyOverride>(kMaximumPrefabOverrides + 1U)}));
}

TEST_F(PrefabSystemTest, SaveThenInstantiate_ProducesEntityWithSameComponentValues) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{11}, Asset::AssetGuid{12}});

    const std::filesystem::path prefabPath = "ae_prefab_tests_oak.aentity";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);

    const Entity instance =
        prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity);
    ASSERT_NE(instance, kInvalidEntity);
    ASSERT_NE(instance, source);

    EXPECT_EQ(entityManager.GetComponent<MeshComponent>(instance).meshGuid, Asset::AssetGuid{11});
    ASSERT_TRUE(entityManager.HasComponent<PrefabInstanceComponent>(instance));
    EXPECT_EQ(entityManager.GetComponent<PrefabInstanceComponent>(instance).sourcePrefabGuid, guid);
    const std::optional<std::uint64_t> expectedRevision = ComputePrefabSourceRevision(prefabPath);
    ASSERT_TRUE(expectedRevision.has_value());
    EXPECT_EQ(entityManager.GetComponent<PrefabInstanceComponent>(instance).sourceRevision, *expectedRevision);
    EXPECT_EQ(entityManager.GetComponent<PrefabInstanceComponent>(instance).instanceRevision, *expectedRevision);

    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, PlayerLookTargetIsScopedToEachInstantiatedEntity) {
    const auto object = [&](const Entity parent, const char* name) {
        const auto entity = entityManager.CreateEntity();
        sceneGraph.AttachTransform(entityManager, entity, {});
        entityManager.AddComponent<NameComponent>(entity, NameComponent{name});
        if (parent != kInvalidEntity) sceneGraph.SetParent(entityManager, entity, parent);
        return entity;
    };
    const Entity player = object(kInvalidEntity, "Player");
    const Entity pivot = object(player, "CameraPivot");
    const Entity target = object(player, "LookTarget");
    const Entity anchor = object(player, "GimbalAnchor");
    PlayerComponent authored;
    authored.cameraRoot = pivot;
    authored.cameraLookTarget = target;
    authored.cameraGimbalAnchor = anchor;
    authored.cameraGimbalHalfLife = 0.23F;
    entityManager.AddComponent<PlayerComponent>(player, authored);
    AnimationGraphComponent graph;
    graph.nodes[1].kind = AnimationGraphNodeKind::LookAt;
    graph.nodes[1].inputs = {0U};
    graph.nodes[1].bones = {"head"};
    graph.nodes[1].targetSource = AnimationGraphTargetSource::Object;
    graph.nodes[1].externalSceneTarget = target;
    entityManager.AddComponent<AnimationGraphComponent>(player, graph);

    const std::filesystem::path path = "ae_prefab_player_look_target.aentity";
    std::filesystem::remove(path);
    const auto guid = prefabSystem.SavePrefab(entityManager, assetDatabase, player, path);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);
    const Entity level = object(kInvalidEntity, "LevelRoot");
    const Entity a = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, level);
    const Entity b = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, level);
    ASSERT_NE(a, kInvalidEntity);
    ASSERT_NE(b, kInvalidEntity);
    ASSERT_NE(a, b);
    const auto& settingsA = entityManager.GetComponent<PlayerComponent>(a);
    const auto& settingsB = entityManager.GetComponent<PlayerComponent>(b);
    for (const auto [owner, camera, marker, socket] : {
            std::array{a, settingsA.cameraRoot, settingsA.cameraLookTarget, settingsA.cameraGimbalAnchor},
            std::array{b, settingsB.cameraRoot, settingsB.cameraLookTarget, settingsB.cameraGimbalAnchor}}) {
        for (const Entity child : {camera, marker, socket}) {
            ASSERT_TRUE(entityManager.IsAlive(child));
            EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(child).parent, owner);
        }
        EXPECT_EQ(entityManager.GetComponent<NameComponent>(marker).name, "LookTarget");
    }
    EXPECT_NE(settingsA.cameraLookTarget, settingsB.cameraLookTarget);
    EXPECT_NE(settingsA.cameraGimbalAnchor, settingsB.cameraGimbalAnchor);
    EXPECT_FLOAT_EQ(settingsA.cameraGimbalHalfLife, 0.23F);
    EXPECT_FLOAT_EQ(settingsB.cameraGimbalHalfLife, 0.23F);
    EXPECT_EQ(entityManager.GetComponent<AnimationGraphComponent>(a).nodes[1].externalSceneTarget,
              settingsA.cameraLookTarget);
    EXPECT_EQ(entityManager.GetComponent<AnimationGraphComponent>(b).nodes[1].externalSceneTarget,
              settingsB.cameraLookTarget);
    TransformComponent pose{};
    pose.localPosition.x = 9.F;
    sceneGraph.SetLocalTransform(entityManager, a, pose);
    UpdatePlayerCameraGimbal(entityManager, sceneGraph, a, 0.016F);
    EXPECT_FLOAT_EQ(ComposeSceneObjectWorldFrame(entityManager, settingsA.cameraLookTarget).position.x, 9.F);
    EXPECT_FLOAT_EQ(ComposeSceneObjectWorldFrame(entityManager, settingsA.cameraLookTarget).position.z, -12.F);
    EXPECT_FLOAT_EQ(ComposeSceneObjectWorldFrame(entityManager, settingsB.cameraLookTarget).position.z, 0.F);
    std::filesystem::remove(path);
}

TEST_F(PrefabSystemTest, DirectBoneCameraGimbalRoundTripsAndRemapsEachInstance) {
    const auto object = [&](Entity parent, const char* name) {
        const Entity e = entityManager.CreateEntity();
        sceneGraph.AttachTransform(entityManager, e, {});
        entityManager.AddComponent<NameComponent>(e, NameComponent{name});
        if (parent != kInvalidEntity) sceneGraph.SetParent(entityManager, e, parent);
        return e;
    };
    const Entity source = object(kInvalidEntity, "Player");
    const Entity skeleton = object(source, "Skeleton");
    Skeleton3DComponent rig;
    rig.bones = {SkeletonBone{"eye", -1, {0.F, 1.6F, 0.F}, {}, {1.F, 1.F, 1.F}}};
    entityManager.AddComponent<Skeleton3DComponent>(skeleton, rig);
    const Entity attachment = object(source, "Attachment");
    BoneAttachment3DComponent socket;
    socket.skeleton = skeleton;
    socket.boneName = "eye";
    entityManager.AddComponent<BoneAttachment3DComponent>(attachment, socket);
    const Entity camera = object(attachment, "Camera");
    CameraComponent settings;
    settings.boneGimbalHalfLife = 0.23F;
    entityManager.AddComponent<CameraComponent>(camera, settings);
    const Entity marker = object(source, "LookTarget");
    PlayerComponent player;
    player.cameraLookTarget = marker;
    entityManager.AddComponent<PlayerComponent>(source, player);
    const std::filesystem::path path = "ae_prefab_direct_bone_camera.aentity";
    std::filesystem::remove(path);
    const auto guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, path);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);
    const Entity level = object(kInvalidEntity, "Level");
    const Entity a = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, level);
    const Entity b = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, level);
    ASSERT_NE(a, kInvalidEntity);
    ASSERT_NE(b, kInvalidEntity);
    const Entity cameraA = FindPlayerCamera(entityManager, a);
    const Entity cameraB = FindPlayerCamera(entityManager, b);
    ASSERT_NE(cameraA, kInvalidEntity);
    ASSERT_NE(cameraB, kInvalidEntity);
    EXPECT_NE(cameraA, cameraB);
    EXPECT_NE(cameraA, camera);
    for (const auto [owner, view] : {std::array{a, cameraA}, std::array{b, cameraB}}) {
        const auto& playerSettings = entityManager.GetComponent<PlayerComponent>(owner);
        EXPECT_EQ(playerSettings.cameraRoot, kInvalidEntity);
        EXPECT_EQ(FindPlayerLookTarget(entityManager, owner), view);
        const Entity localAttachment = entityManager.GetComponent<HierarchyComponent>(view).parent;
        ASSERT_TRUE(entityManager.HasComponent<BoneAttachment3DComponent>(localAttachment));
        const Entity localSkeleton = entityManager.GetComponent<BoneAttachment3DComponent>(localAttachment).skeleton;
        ASSERT_TRUE(entityManager.HasComponent<Skeleton3DComponent>(localSkeleton));
        EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(localSkeleton).parent, owner);
        EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(localAttachment).parent, owner);
        EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(playerSettings.cameraLookTarget).parent, owner);
        EXPECT_NE(localSkeleton, skeleton);
        EXPECT_NE(localAttachment, attachment);
        const auto& cameraSettings = entityManager.GetComponent<CameraComponent>(view);
        EXPECT_TRUE(cameraSettings.boneMotionGimbal);
        EXPECT_FLOAT_EQ(cameraSettings.boneGimbalHalfLife, 0.23F);
        EXPECT_FALSE(cameraSettings.boneGimbalActive);
    }
    ASSERT_GE(SyncBoneAttachment3DObjects(entityManager, sceneGraph).bound, 2U);
    UpdateBoneChildCameraGimbals(entityManager, 0.1F);
    sceneGraph.Update(entityManager);
    EXPECT_EQ(entityManager.GetComponent<CameraComponent>(cameraA).boneGimbalOwner, a);
    EXPECT_EQ(entityManager.GetComponent<CameraComponent>(cameraB).boneGimbalOwner, b);
    EXPECT_NE(entityManager.GetComponent<CameraComponent>(cameraA).boneGimbalAnchor,
              entityManager.GetComponent<CameraComponent>(cameraB).boneGimbalAnchor);
    std::filesystem::remove(path);
}

TEST_F(PrefabSystemTest, TypedAssetCanBeSavedAndReopenedWithoutClobberingOtherKinds) {
    const auto root = std::filesystem::path("ae_prefab_tests_typed_asset");
    std::filesystem::remove_all(root);
    ASSERT_TRUE(std::filesystem::create_directory(root));
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{21}, Asset::AssetGuid{22}});

    const auto prefabPath = root / "Character.asset";
    const auto guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);
    ASSERT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath), guid);
    const auto header = Asset::ReadAeFileHeader(prefabPath);
    ASSERT_TRUE(header.has_value());
    EXPECT_EQ(header->assetType, Asset::AssetKind::Prefab);
    const auto instance = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity);
    ASSERT_NE(instance, kInvalidEntity);
    EXPECT_EQ(entityManager.GetComponent<MeshComponent>(instance).meshGuid, Asset::AssetGuid{21});

    const auto other = root / "Other.asset";
    const std::vector<std::byte> original{std::byte{'{'}, std::byte{'}'}};
    ASSERT_TRUE(Asset::WriteAeFile(other, Asset::AssetKind::PoseSchema, original));
    EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, source, other), Asset::kInvalidAssetGuid);
    const auto unchanged = Asset::ReadAeFile(other);
    ASSERT_TRUE(unchanged.has_value());
    EXPECT_EQ(unchanged->first.assetType, Asset::AssetKind::PoseSchema);
    EXPECT_EQ(unchanged->second, original);

    std::error_code error;
    const auto alias = root / "Alias.asset";
    std::filesystem::create_symlink(prefabPath.filename(), alias, error);
    if (!error) {
        EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, source, alias), Asset::kInvalidAssetGuid);
        EXPECT_TRUE(std::filesystem::is_symlink(alias));
    }
    const auto disguised = root / "NotAnEntity.aentity";
    const std::vector<std::byte> foreign{std::byte{0x41}};
    ASSERT_TRUE(Asset::WriteAeFile(disguised, Asset::AssetKind::Mesh, foreign));
    EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, source, disguised), Asset::kInvalidAssetGuid);
    const auto untouched = Asset::ReadAeFile(disguised);
    ASSERT_TRUE(untouched.has_value());
    EXPECT_EQ(untouched->first.assetType, Asset::AssetKind::Mesh);
    EXPECT_EQ(untouched->second, foreign);
    std::filesystem::remove_all(root);
}

TEST_F(PrefabSystemTest, AcppWidgetAcceptsOnlyCanvasAndDoesNotReplaceBlueprintClass) {
    const auto dir = std::filesystem::path("ae_prefab_tests_widget_acpp");
    std::filesystem::remove_all(dir);
    ASSERT_TRUE(std::filesystem::create_directory(dir));
    const auto canvas = entityManager.CreateEntity();
    entityManager.AddComponent<CanvasComponent>(canvas);
    const auto nonCanvas = entityManager.CreateEntity();

    const auto widget = dir / "Widget.acpp";
    EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, nonCanvas, widget), Asset::kInvalidAssetGuid);
    EXPECT_FALSE(std::filesystem::exists(widget));
    const auto guid = prefabSystem.SavePrefab(entityManager, assetDatabase, canvas, widget);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);
    EXPECT_EQ(Asset::ExpectedAssetKindForPath(widget), Asset::AssetKind::Prefab);
    EXPECT_FALSE(Asset::IsEntityAssetPath(widget));
    EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, canvas, widget), guid);

    const auto entity = dir / "CanvasEntity.aentity";
    ASSERT_NE(prefabSystem.SavePrefab(entityManager, assetDatabase, canvas, entity), Asset::kInvalidAssetGuid);
    EXPECT_TRUE(Asset::IsEntityAssetPath(entity));

    const auto classFile = dir / "Class.acpp";
    const std::vector<std::byte> original{std::byte{'{'}, std::byte{'}'}};
    ASSERT_TRUE(Asset::WriteAeFile(classFile, Asset::AssetKind::Blueprint, original));
    EXPECT_EQ(prefabSystem.SavePrefab(entityManager, assetDatabase, canvas, classFile), Asset::kInvalidAssetGuid);
    const auto unchanged = Asset::ReadAeFile(classFile);
    ASSERT_TRUE(unchanged.has_value());
    EXPECT_EQ(unchanged->second, original);
    EXPECT_EQ(Asset::ExpectedAssetKindForPath(classFile), Asset::AssetKind::Blueprint);
    EXPECT_FALSE(Asset::IsEntityAssetPath(classFile));
    std::filesystem::remove_all(dir);
}

TEST_F(PrefabSystemTest, InstantiateWithRevision_StampsRevisionAndRejectsZero) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{13}, Asset::AssetGuid{14}});
    const std::filesystem::path prefabPath = "ae_prefab_tests_revision.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);

    const Entity instance = prefabSystem.InstantiateWithRevision(
        entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity, 42U);
    ASSERT_NE(instance, kInvalidEntity);
    const PrefabInstanceComponent& component =
        entityManager.GetComponent<PrefabInstanceComponent>(instance);
    EXPECT_EQ(component.sourceRevision, 42U);
    EXPECT_EQ(component.instanceRevision, 42U);
    const std::size_t entityCountAfterValid = entityManager.GetEntityCount();

    EXPECT_EQ(prefabSystem.InstantiateWithRevision(entityManager, sceneGraph, assetDatabase, guid,
                                                       kInvalidEntity, 0U),
              kInvalidEntity);
    EXPECT_EQ(entityManager.GetEntityCount(), entityCountAfterValid);
    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, InstantiatePrepared_PreservesRevisionAndPrefabInstanceMetadata) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{31}, Asset::AssetGuid{32}});
    const std::filesystem::path prefabPath = "ae_prefab_tests_prepared.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);

    SceneSerializer serializer;
    const auto prepared = serializer.Prepare(prefabPath);
    ASSERT_TRUE(prepared.has_value());
    const std::optional<std::uint64_t> revision = ComputePrefabSourceRevision(prefabPath);
    ASSERT_TRUE(revision.has_value());

    const Entity instance = prefabSystem.InstantiatePrepared(
        entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity, *revision, *prepared);
    ASSERT_NE(instance, kInvalidEntity);
    EXPECT_EQ(entityManager.GetComponent<MeshComponent>(instance).meshGuid, Asset::AssetGuid{31});
    ASSERT_TRUE(entityManager.HasComponent<PrefabInstanceComponent>(instance));
    const PrefabInstanceComponent& metadata = entityManager.GetComponent<PrefabInstanceComponent>(instance);
    EXPECT_EQ(metadata.sourcePrefabGuid, guid);
    EXPECT_EQ(metadata.sourceRevision, *revision);
    EXPECT_EQ(metadata.instanceRevision, *revision);

    // A prepared payload must not be restored after its source file has changed.
    {
        std::ofstream changedFile(prefabPath, std::ios::binary | std::ios::app);
        ASSERT_TRUE(changedFile.is_open());
        changedFile.put('x');
        ASSERT_TRUE(changedFile.good());
    }
    const std::size_t beforeStale = entityManager.GetEntityCount();
    EXPECT_EQ(prefabSystem.InstantiatePrepared(
                  entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity, *revision, *prepared),
              kInvalidEntity);
    EXPECT_EQ(entityManager.GetEntityCount(), beforeStale);

    EXPECT_EQ(prefabSystem.InstantiatePrepared(
                  entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity, 0U, *prepared),
              kInvalidEntity);
    EXPECT_EQ(entityManager.GetEntityCount(), beforeStale);
    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, InstantiateTwice_ProducesIndependentEntities) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<Rigid3DComponent>(source, Rigid3DComponent{1.0F, false});

    const std::filesystem::path prefabPath = "ae_prefab_tests_independent.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);

    const Entity instanceA =
        prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity);
    const Entity instanceB =
        prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, kInvalidEntity);
    ASSERT_NE(instanceA, instanceB);

    entityManager.GetComponent<Rigid3DComponent>(instanceA).mass = 99.0F;
    EXPECT_FLOAT_EQ(entityManager.GetComponent<Rigid3DComponent>(instanceB).mass, 1.0F);

    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, Instantiate_InvalidParentFailsBeforeEntityMutation) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{21}, Asset::AssetGuid{22}});
    sceneGraph.AttachTransform(entityManager, source, TransformComponent{});

    const std::filesystem::path prefabPath = "ae_prefab_tests_invalid_parent.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    const std::size_t entityCountBefore = entityManager.GetEntityCount();
    const Entity invalidParent{0xFFFFFFFFU, 1U};

    const Entity instance = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, invalidParent);

    EXPECT_EQ(instance, kInvalidEntity);
    EXPECT_EQ(entityManager.GetEntityCount(), entityCountBefore);
    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, Instantiate_WithParent_ReparentsNewRoot) {
    const Entity parent = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, parent, TransformComponent{});

    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{21}, Asset::AssetGuid{22}});
    sceneGraph.AttachTransform(entityManager, source, TransformComponent{});

    const std::filesystem::path prefabPath = "ae_prefab_tests_reparent.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);

    const Entity instance = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, parent);
    ASSERT_NE(instance, kInvalidEntity);
    EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(instance).parent, parent);

    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, Instantiate_WithParent_AttachesTransformToTransformlessRoot) {
    const Entity parent = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, parent, TransformComponent{});

    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{23}, Asset::AssetGuid{24}});

    const std::filesystem::path prefabPath = "ae_prefab_tests_transformless_parent.aeprefab";
    std::filesystem::remove(prefabPath);
    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, prefabPath);
    ASSERT_NE(guid, Asset::kInvalidAssetGuid);

    const Entity instance = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, guid, parent);
    ASSERT_NE(instance, kInvalidEntity);
    ASSERT_TRUE(entityManager.HasComponent<TransformComponent>(instance));
    ASSERT_TRUE(entityManager.HasComponent<WorldTransformComponent>(instance));
    ASSERT_TRUE(entityManager.HasComponent<HierarchyComponent>(instance));
    EXPECT_EQ(entityManager.GetComponent<HierarchyComponent>(instance).parent, parent);

    std::filesystem::remove(prefabPath);
}

TEST_F(PrefabSystemTest, Instantiate_UnknownGuid_ReturnsInvalidAndLogsError) {
    Debug::Logger logger;
    logger.Init(Debug::LogLevel::Trace);
    auto memorySink = std::make_unique<Debug::MemorySink>();
    Debug::MemorySink* const memorySinkPtr = memorySink.get();
    logger.AddSink(std::move(memorySink));

    const Entity instance = prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase,
                                                            Asset::AssetGuid{424242}, kInvalidEntity);
    EXPECT_EQ(instance, kInvalidEntity);

    const std::vector<Debug::LogMessage> messages = memorySinkPtr->GetMessages();
    const bool foundError =
        std::any_of(messages.begin(), messages.end(), [](const Debug::LogMessage& message) {
            return message.level == Debug::LogLevel::Error &&
                   message.message.contains("unknown prefab GUID");
        });
    EXPECT_TRUE(foundError);

    logger.Shutdown();
}

TEST_F(PrefabSystemTest, NestedPrefab_PreservesSourceGuidWithoutRecursiveReinstantiation) {
    const Entity innerSource = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(innerSource, MeshComponent{Asset::AssetGuid{31}, Asset::AssetGuid{32}});
    sceneGraph.AttachTransform(entityManager, innerSource, TransformComponent{});
    const std::filesystem::path innerPath = "ae_prefab_tests_inner.aeprefab";
    std::filesystem::remove(innerPath);
    const Asset::AssetGuid innerGuid =
        prefabSystem.SavePrefab(entityManager, assetDatabase, innerSource, innerPath);

    const Entity outerRoot = entityManager.CreateEntity();
    sceneGraph.AttachTransform(entityManager, outerRoot, TransformComponent{});
    const Entity innerInstance =
        prefabSystem.Instantiate(entityManager, sceneGraph, assetDatabase, innerGuid, outerRoot);
    ASSERT_NE(innerInstance, kInvalidEntity);

    const std::filesystem::path outerPath = "ae_prefab_tests_outer.aeprefab";
    std::filesystem::remove(outerPath);
    const Asset::AssetGuid outerGuid =
        prefabSystem.SavePrefab(entityManager, assetDatabase, outerRoot, outerPath);

    EntityManager freshManager(memoryManager.GetDefaultAllocator(), eventSystem);
    SceneGraph freshSceneGraph;
    const Entity outerInstance =
        prefabSystem.Instantiate(freshManager, freshSceneGraph, assetDatabase, outerGuid, kInvalidEntity);
    ASSERT_NE(outerInstance, kInvalidEntity);

    Entity nestedChild = kInvalidEntity;
    freshManager.ForEach<HierarchyComponent>(
        [&nestedChild, outerInstance](Entity entity, HierarchyComponent& hierarchy) {
            if (hierarchy.parent == outerInstance) {
                nestedChild = entity;
            }
        });
    ASSERT_NE(nestedChild, kInvalidEntity);
    ASSERT_TRUE(freshManager.HasComponent<MeshComponent>(nestedChild));
    EXPECT_EQ(freshManager.GetComponent<MeshComponent>(nestedChild).meshGuid, Asset::AssetGuid{31});
    ASSERT_TRUE(freshManager.HasComponent<PrefabInstanceComponent>(nestedChild));
    EXPECT_EQ(freshManager.GetComponent<PrefabInstanceComponent>(nestedChild).sourcePrefabGuid, innerGuid);

    std::filesystem::remove(innerPath);
    std::filesystem::remove(outerPath);
}

TEST_F(PrefabSystemTest, SavePrefab_RegistrationExceptionFailsClosed) {
    const Entity source = entityManager.CreateEntity();
    const std::filesystem::path path = "ae_prefab_tests_registration_exception.aeprefab";
    std::filesystem::remove(path);
    ThrowingPrefabAssetDatabase throwingDatabase;
    throwingDatabase.throwOnRegister = true;

    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, throwingDatabase, source, path);

    EXPECT_EQ(guid, Asset::kInvalidAssetGuid);
    EXPECT_TRUE(std::filesystem::exists(path));
    std::filesystem::remove(path);
}

TEST_F(PrefabSystemTest, Instantiate_ResolutionUnknownExceptionFailsBeforeEntityPublication) {
    ThrowingPrefabAssetDatabase throwingDatabase;
    throwingDatabase.throwOnResolve = true;
    throwingDatabase.throwUnknown = true;

    const Entity instance = prefabSystem.Instantiate(entityManager, sceneGraph, throwingDatabase,
                                                            Asset::AssetGuid{424242}, kInvalidEntity);

    EXPECT_EQ(instance, kInvalidEntity);
}

TEST_F(PrefabSystemTest, SavePrefab_InvalidRegistrationFailsBeforeRegistrySave) {
    const Entity source = entityManager.CreateEntity();
    const std::filesystem::path path = "ae_prefab_tests_invalid_registration.aeprefab";
    std::filesystem::remove(path);
    RejectingPrefabAssetDatabase rejectingDatabase;

    const Asset::AssetGuid guid = prefabSystem.SavePrefab(entityManager, rejectingDatabase, source, path);

    EXPECT_EQ(guid, Asset::kInvalidAssetGuid);
    EXPECT_EQ(rejectingDatabase.saveCallCount, 0U);
    std::filesystem::remove(path);
}

TEST_F(PrefabSystemTest, SavePrefab_SamePathTwice_KeepsGuidStable) {
    const Entity source = entityManager.CreateEntity();
    entityManager.AddComponent<MeshComponent>(source, MeshComponent{Asset::AssetGuid{41}, Asset::AssetGuid{42}});

    const std::filesystem::path path = "ae_prefab_tests_stable_guid.aeprefab";
    std::filesystem::remove(path);

    const Asset::AssetGuid firstGuid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, path);
    const Asset::AssetGuid secondGuid = prefabSystem.SavePrefab(entityManager, assetDatabase, source, path);
    EXPECT_EQ(firstGuid, secondGuid);

    std::filesystem::remove(path);
}

} // namespace
} // namespace AE::Scene::Tests
