// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_prefab_source.h"

#include "editor.h"
#include "ae_prefab_overrides.h"
#include "i_asset_database.h"
#include "i_project_file_index.h"
#include "scene_component_metadata.h"

#include "entity_manager.h"
#include "event_system.h"
#include "hash.h"
#include "memory_manager.h"
#include "prefab_instance_component.h"
#include "scene_serializer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>

namespace AE::Editor {

std::filesystem::path ResolvePrefabInspectorSource(Core::EngineServices& services, const Asset::AssetGuid guid) {
    // Do not open a path outside this project's content, even if a stale catalog points there.
    const auto resolved = services.GetAssetDatabase().Resolve(guid);
    if (resolved.empty()) return {};
    std::error_code ec;
    const auto root = std::filesystem::canonical(services.GetProjectFileIndex().GetContentRoot(), ec);
    if (ec) return {};
    const auto source = std::filesystem::canonical(resolved, ec);
    if (ec) return {};
    const auto inside = source.lexically_relative(root);
    return inside.empty() || inside.is_absolute() || *inside.begin() == ".." ? std::filesystem::path{} : source;
}

PrefabLightSource ReadPrefabLightSource(const std::filesystem::path& path) {
    std::error_code error;
    if (path.empty() || !std::filesystem::is_regular_file(path, error) || error) return {};
    const auto size = std::filesystem::file_size(path, error);
    if (error) return {};
    if (size > kPrefabInspectorByteLimit) return {PrefabSourceStatus::TooLarge, 0U, {}};
    if (size == 0U) return {PrefabSourceStatus::Invalid, 0U, {}};

    Scene::SceneSnapshot snapshot{{}, Asset::AssetKind::Prefab};
    snapshot.bytes.resize(static_cast<std::size_t>(size));
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(snapshot.bytes.data()), static_cast<std::streamsize>(size)) ||
        file.peek() != std::char_traits<char>::eof() || file.bad()) {
        return {PrefabSourceStatus::Invalid, 0U, {}};
    }
    Utilities::Fnv1a64 hash;
    hash.AppendBytes(snapshot.bytes.data(), snapshot.bytes.size());
    const std::uint64_t token = hash.Digest() != 0U ? hash.Digest() : size;

    // Same decoder as the editor, but with a separate allocator, events and entity registry:
    // loading a comparison baseline cannot publish entities or callbacks into the Level.
    Memory::MemoryManager memory;
    Events::EventSystem events;
    Scene::EntityManager scratch(memory.GetDefaultAllocator(), events);
    const auto roots = Scene::SceneSerializer{}.Restore(scratch, snapshot);
    if (roots.size() != 1U) return {PrefabSourceStatus::Invalid, token, {}};
    if (scratch.HasComponent<Scene::PrefabInstanceComponent>(roots.front()) ||
        !scratch.HasComponent<Scene::LightComponent>(roots.front())) {
        return {PrefabSourceStatus::Unsupported, token, {}};
    }
    const auto& light = scratch.GetComponent<Scene::LightComponent>(roots.front());
    if (!Scene::IsLightComponentValid(light)) return {PrefabSourceStatus::Invalid, token, {}};
    return {PrefabSourceStatus::Ready, token, light};
}

namespace {

std::uint64_t recheckRevision = 0;

std::optional<PrefabLightSourceSnapshot::Stamp> ReadStamp(const std::filesystem::path& path) {
    std::error_code ec;
    const auto modified = std::filesystem::last_write_time(path, ec);
    if (ec) return std::nullopt;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return std::nullopt;
    return PrefabLightSourceSnapshot::Stamp{modified, size};
}

} // namespace

void RequestPrefabLightRecheck() { ++recheckRevision; }
std::uint64_t PrefabLightRecheckRevision() { return recheckRevision; }

void PrefabLightSourceSnapshot::Poll(Core::EngineServices& services, const Asset::AssetGuid guid, const bool force) {
    const auto revision = PrefabLightRecheckRevision();
    const auto now = std::chrono::steady_clock::now();
    if (checked && !force && revision == recheckRevision && now < nextCheck) return;
    const auto resolved = ResolvePrefabInspectorSource(services, guid);
    const auto observed = ReadStamp(resolved);
    if (!checked || force || revision != recheckRevision || resolved != path || observed != stamp) {
        source = ReadPrefabLightSource(resolved);
        path = resolved;
        stamp = observed;
    }
    recheckRevision = revision;
    checked = true;
    nextCheck = now + std::chrono::milliseconds(500);
}

PrefabLightComparison ComparePrefabLight(const Scene::PrefabInstanceComponent& instance,
                                         const Scene::LightComponent* live, const PrefabLightSource& source) {
    const auto* base = source.rootLight ? &*source.rootLight : nullptr;
    const bool sameType = live && base && live->type == base->type;
    // Revisions are content hashes, not counters.
    const bool current = source.status == PrefabSourceStatus::Ready && base && source.fingerprint != 0U &&
        instance.sourceRevision == source.fingerprint && instance.instanceRevision == source.fingerprint;
    return {sameType, current, sameType && live->intensity != base->intensity, sameType && live->color != base->color};
}

PrefabLightMatch PrefabLightComparison::FilterState(const Scene::PrefabInstanceComponent& instance,
                                                    const PrefabLightSourceSnapshot& snapshot,
                                                    const std::uint32_t fields) const {
    if (!snapshot.checked) return PrefabLightMatch::Pending;
    if (snapshot.source.status == PrefabSourceStatus::Unsupported) return PrefabLightMatch::OutOfScope;
    if (!currentSource || !sameType || !instance.overrides.empty()) return PrefabLightMatch::Unavailable;
    if ((intensityDiffers && (fields & AE_PREFAB_OVERRIDE_LIGHT_INTENSITY)) ||
        (colorDiffers && (fields & AE_PREFAB_OVERRIDE_LIGHT_COLOR))) return PrefabLightMatch::Changed;
    return PrefabLightMatch::Matches;
}

std::string_view PrefabSourceStatusText(const PrefabSourceStatus status) noexcept {
    switch (status) {
    case PrefabSourceStatus::Missing: return "Source unavailable";
    case PrefabSourceStatus::TooLarge: return "Source too large";
    case PrefabSourceStatus::Invalid: return "Source unreadable";
    case PrefabSourceStatus::Unsupported: return "No supported root light";
    case PrefabSourceStatus::Ready: return "Source current";
    }
    return "Source unavailable";
}

bool Editor::CanResetPrefabLight(const Scene::Entity expectedEntity) const {
    return !m_entityDocumentActive && GetSelectedEntity() == expectedEntity && HasSingleDocumentSelection() &&
           m_playModeState == EditorPlayModeState::Edit && IsAuthoringCommandAllowed() &&
           IsSealedHierarchyRow(expectedEntity) && !IsEntityLocked(expectedEntity) &&
           !m_componentPropertyPreview.has_value();
}

bool Editor::ResetPrefabLight(const Scene::Entity expectedEntity, const Asset::AssetGuid expectedSource,
                              const std::uint64_t expectedFingerprint, const PrefabLightField field) {
    if (!CanResetPrefabLight(expectedEntity) || expectedFingerprint == 0U ||
        (field != PrefabLightField::Color && field != PrefabLightField::Intensity)) {
        return false;
    }
    const auto& em = m_services->GetEntityManager();
    const auto& detail = em.GetComponent<Scene::PrefabInstanceComponent>(expectedEntity);
    // V1 does not interpret legacy persisted path overrides. Never partially mutate those records.
    if (detail.sourcePrefabGuid != expectedSource || detail.sourceRevision != expectedFingerprint ||
        detail.instanceRevision != expectedFingerprint || !detail.overrides.empty() ||
        !em.HasComponent<Scene::LightComponent>(expectedEntity)) {
        return false;
    }
    const auto path = ResolvePrefabInspectorSource(*m_services, expectedSource);
    const auto baseline = ReadPrefabLightSource(path);
    if (baseline.status != PrefabSourceStatus::Ready || !baseline.rootLight ||
        baseline.fingerprint != expectedFingerprint) {
        return false;
    }
    const auto& current = em.GetComponent<Scene::LightComponent>(expectedEntity);
    const auto& prefab = *baseline.rootLight;
    if (current.type != prefab.type) return false;
    const auto* entry = Scene::FindSceneComponentMetadata(std::type_index(typeid(Scene::LightComponent)));
    if (!entry) return false;
    const bool color = field == PrefabLightField::Color;
    const auto property = std::ranges::find(entry->properties, color ? "color" : "intensity",
                                           &Core::TypeMetadataProperty::name);
    if (property == entry->properties.end() ||
        property->typeId != (color ? Scene::kPropertyTypeLinearColor : Scene::kPropertyTypeFloat)) {
        return false;
    }
    // The existing history entry records before/after snapshots. Undo/Redo does not reopen the
    // source, so a reimport cannot make an accepted transaction affect a different property.
    const void* value = color ? static_cast<const void*>(&prefab.color)
                              : static_cast<const void*>(&prefab.intensity);
    return SetSelectedComponentProperty(*entry, *property, value);
}

} // namespace AE::Editor
