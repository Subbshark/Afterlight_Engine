// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "light_component.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

#include "asset_guid.h"

namespace AE::Core { class EngineServices; }

namespace AE::Scene { struct PrefabInstanceComponent; }

namespace AE::Editor {

enum class PrefabSourceStatus { Missing, TooLarge, Invalid, Unsupported, Ready };

struct PrefabLightSource final {
    PrefabSourceStatus status = PrefabSourceStatus::Missing;
    std::uint64_t fingerprint = 0U;
    std::optional<Scene::LightComponent> rootLight;
};

// Editor-thread cache; callers schedule polling and may explicitly recheck.
struct PrefabLightSourceSnapshot final {
    struct Stamp {
        std::filesystem::file_time_type modified;
        std::uintmax_t size;
        bool operator==(const Stamp&) const = default;
    };
    std::filesystem::path path;
    std::optional<Stamp> stamp;
    PrefabLightSource source;
    std::chrono::steady_clock::time_point nextCheck{};
    std::uint64_t recheckRevision = 0;
    bool checked = false;
    void Poll(Core::EngineServices& services, Asset::AssetGuid guid, bool force = false);
};

enum class PrefabLightMatch { OutOfScope, Pending, Unavailable, Matches, Changed };
struct PrefabLightComparison final {
    bool sameType = false;
    bool currentSource = false;
    bool intensityDiffers = false;
    bool colorDiffers = false;
    [[nodiscard]] PrefabLightMatch FilterState(const Scene::PrefabInstanceComponent& instance,
                                               const PrefabLightSourceSnapshot& snapshot,
                                               std::uint32_t fields) const;
};
[[nodiscard]] PrefabLightComparison ComparePrefabLight(const Scene::PrefabInstanceComponent& instance,
                                                     const Scene::LightComponent* live,
                                                     const PrefabLightSource& source);
void RequestPrefabLightRecheck();
[[nodiscard]] std::uint64_t PrefabLightRecheckRevision();

/// This first version is intentionally bounded; larger assets aren't decoded by the Inspector.
inline constexpr std::uintmax_t kPrefabInspectorByteLimit = 512U * 1024U;

/// Reads one bounded snapshot. Its source token is computed on the exact bytes decoded.
[[nodiscard]] std::filesystem::path ResolvePrefabInspectorSource(Core::EngineServices& services, Asset::AssetGuid guid);
[[nodiscard]] PrefabLightSource ReadPrefabLightSource(const std::filesystem::path& path);
[[nodiscard]] std::string_view PrefabSourceStatusText(PrefabSourceStatus status) noexcept;

} // namespace AE::Editor
