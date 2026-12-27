// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "asset_type_registry.h"

#include <array>
#include <cctype>

namespace AE::Asset {
namespace {

struct EnvelopeExtensionEntry final {
    std::string_view normalizedExtension;
    AssetKind assetKind;
    AssetImportSourceKind importSourceKind;
    bool cookableContent;
};

constexpr std::array<EnvelopeExtensionEntry, 23> kEnvelopeExtensionTable{{
    {"aentity", AssetKind::Prefab, AssetImportSourceKind::PrefabEnvelope, true},
    {"aeprefab", AssetKind::Prefab, AssetImportSourceKind::PrefabEnvelope, true},
    {"aent", AssetKind::Prefab, AssetImportSourceKind::PrefabEnvelope, true},
    {"apfb", AssetKind::Prefab, AssetImportSourceKind::PrefabEnvelope, true},
    {"arig", AssetKind::Skeleton, AssetImportSourceKind::SkeletonEnvelope, true},
    {"astd", AssetKind::Material, AssetImportSourceKind::MaterialEnvelope, true},
    {"aorm", AssetKind::Texture, AssetImportSourceKind::TextureEnvelope, true},
    {"ashd", AssetKind::Shader, AssetImportSourceKind::ShaderEnvelope, true},
    {"acpp", AssetKind::Blueprint, AssetImportSourceKind::BlueprintEnvelope, true},
    {"amodel", AssetKind::Mesh, AssetImportSourceKind::MeshEnvelope, true},
    {"atext", AssetKind::Texture, AssetImportSourceKind::TextureEnvelope, true},
    {"audio", AssetKind::Audio, AssetImportSourceKind::AudioEnvelope, true},
    {"alib", AssetKind::AnimationLibrary, AssetImportSourceKind::GenericAssetEnvelope, true},
    {"amcast", AssetKind::MotionMontage, AssetImportSourceKind::GenericAssetEnvelope, true},
    {"amlib", AssetKind::MontageLibrary, AssetImportSourceKind::GenericAssetEnvelope, true},
    {"afx", AssetKind::ParticleSystem, AssetImportSourceKind::GenericAssetEnvelope, true},
    {"awg", AssetKind::Prefab, AssetImportSourceKind::PrefabEnvelope, true},
    {"abp", AssetKind::Blueprint, AssetImportSourceKind::BlueprintEnvelope, true},
    {"albp", AssetKind::Blueprint, AssetImportSourceKind::BlueprintEnvelope, true},
    {"afont", AssetKind::Font, AssetImportSourceKind::GenericAssetEnvelope, true},
    {"alevel", AssetKind::Scene, AssetImportSourceKind::SceneEnvelope, true},
    {"aescene", AssetKind::Scene, AssetImportSourceKind::SceneEnvelope, true},
    {"aebp", AssetKind::Blueprint, AssetImportSourceKind::BlueprintEnvelope, true},
}};

constexpr std::array<std::string_view, 25> kBuiltInGenericEnvelopeExtensions{{
    "asset", "aentity", "aeprefab", "aent", "apfb", "arig", "acast", "astd", "aorm", "ashd", "acpp",
    "amodel", "atext", "audio", "alib", "amcast", "amlib", "afx", "awg", "abp", "albp", "alevel", "afont", "aescene", "aebp",
}};

constexpr std::array<std::string_view, 5> kCookableRuntimeTextExtensions{{
    "glsl",
    "vert",
    "frag",
    "comp",
    "glslinc",
}};

[[nodiscard]] const EnvelopeExtensionEntry* FindEnvelopeExtensionEntry(
    const std::string_view normalizedExtension) noexcept {
    for (const EnvelopeExtensionEntry& entry : kEnvelopeExtensionTable) {
        if (entry.normalizedExtension == normalizedExtension) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

std::optional<std::string_view> CanonicalAssetExtensionForKind(const AssetKind kind) noexcept {
    switch (kind) {
        case AssetKind::Mesh: return "amodel";
        case AssetKind::Skeleton: return "arig";
        case AssetKind::Animation: return "acast";
        case AssetKind::MotionMontage: return "amcast";
        case AssetKind::MontageLibrary: return "amlib";
        case AssetKind::AnimationLibrary: return "alib";
        case AssetKind::Material: return "astd";
        case AssetKind::Texture: return "atext";
        case AssetKind::Shader: return "ashd";
        case AssetKind::Blueprint: return "abp";
        case AssetKind::Bundle:
        case AssetKind::Save: return std::nullopt;
        case AssetKind::Prefab: return kEntityAssetExtension.substr(1U);
        case AssetKind::Scene: return "alevel";
        case AssetKind::Audio: return "audio";
        case AssetKind::Font: return "afont";
        case AssetKind::ParticleSystem: return "afx";
        case AssetKind::Blob:
        case AssetKind::DataTable:
        case AssetKind::PoseDatabase:
        case AssetKind::PoseRouter:
        case AssetKind::PoseTraversal:
        case AssetKind::PoseEnvironment:
        case AssetKind::PoseInteraction:
        case AssetKind::PoseTakedown:
        case AssetKind::PoseSchema: return "asset";
    }
    return std::nullopt;
}

std::optional<std::string_view> CanonicalAssetExtensionForExtension(const std::string_view extension) {
    const std::string normalized = NormalizeAssetExtension(extension);
    if (normalized == "asset") return "asset";
    if (normalized == "arig") return "arig";
    if (normalized == "acast") return "acast";
    if (normalized == "astd") return "astd";
    if (normalized == "aorm") return "asset";
    if (normalized == "ashd") return "ashd";
    if (normalized == "acpp") return "acpp";
    if (const auto* entry = FindEnvelopeExtensionEntry(normalized); entry != nullptr && entry->assetKind == AssetKind::Prefab) {
        return normalized == "awg" ? entry->normalizedExtension : kEntityAssetExtension.substr(1U);
    }
    if (const auto* entry = FindEnvelopeExtensionEntry(normalized)) return entry->normalizedExtension;
    return std::nullopt;
}

std::string NormalizeAssetExtension(const std::string_view extension) {
    std::string_view trimmed = extension;
    if (!trimmed.empty() && trimmed.front() == '.') {
        trimmed.remove_prefix(1U);
    }
    std::string normalized;
    normalized.reserve(trimmed.size());
    for (const char character : trimmed) {
        normalized.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }
    return normalized;
}

std::string NormalizeAssetPathExtension(const std::filesystem::path& path) {
    return NormalizeAssetExtension(path.extension().string());
}

bool HasCanonicalAssetExtension(const std::filesystem::path& path, const AssetKind kind) {
    const auto extension = CanonicalAssetExtensionForKind(kind);
    return extension && NormalizeAssetPathExtension(path) == *extension;
}

std::optional<AssetKind> ExpectedAssetKindForExtension(const std::string_view extension) {
    const std::string normalized = NormalizeAssetExtension(extension);
    if (const EnvelopeExtensionEntry* const entry = FindEnvelopeExtensionEntry(normalized); entry != nullptr) {
        return entry->assetKind;
    }
    return std::nullopt;
}

std::optional<AssetKind> ExpectedAssetKindForPath(const std::filesystem::path& path) {
    const std::string extension = NormalizeAssetPathExtension(path);
    const auto expectedKind = ExpectedAssetKindForExtension(extension);
    if (extension != "asset" && extension != "acast" && !expectedKind.has_value()) return std::nullopt;
    const auto header = ReadAeFileHeader(path);
    if (!header.has_value()) return std::nullopt;

    const AssetKind actualKind = header->assetType;
    if (extension == "asset" || extension == "acast") {
        // Keep existing project library paths usable without renaming them or changing their GUIDs.
        // Older clips, montages and libraries may have shared the same extension.
        if (extension == "acast" && (actualKind == AssetKind::AnimationLibrary ||
                                     actualKind == AssetKind::MotionMontage ||
                                     actualKind == AssetKind::MontageLibrary)) return actualKind;
        // .asset is the generic interchange envelope. Older external content packs use it
        // even for clips, rigs and materials; the header decides the kind, and the typed
        // loader still validates its payload. Save files/bundles are not project assets.
        if (extension == "asset") {
            return CanonicalAssetExtensionForKind(actualKind).has_value()
                ? std::optional<AssetKind>{actualKind} : std::nullopt;
        }
        const auto canonicalExtension = CanonicalAssetExtensionForKind(actualKind);
        if (!canonicalExtension.has_value() || *canonicalExtension != extension) return std::nullopt;
        return actualKind;
    }

    // Widget Blueprints share .acpp with Blueprint Classes, but store a Canvas prefab envelope.
    if (extension == "acpp" && actualKind == AssetKind::Prefab) return actualKind;

    // Specialized extensions (including legacy .aorm) must agree with the envelope header.
    if (!expectedKind.has_value() || *expectedKind != actualKind) return std::nullopt;
    return actualKind;
}

bool IsEntityAssetPath(const std::filesystem::path& path) {
    const std::string extension = NormalizeAssetPathExtension(path);
    if (extension == "awg" || (extension != "asset" && ExpectedAssetKindForExtension(extension) != AssetKind::Prefab)) return false;
    return ExpectedAssetKindForPath(path) == AssetKind::Prefab;
}

bool IsCookableNativeEnvelopeExtension(const std::string_view extension) {
    const std::string normalized = NormalizeAssetExtension(extension);
    if (normalized == "asset" || normalized == "acast") return true;
    return FindEnvelopeExtensionEntry(normalized) != nullptr;
}

bool IsCookableRuntimeTextExtension(const std::string_view extension) {
    const std::string normalized = NormalizeAssetExtension(extension);
    for (const std::string_view candidate : kCookableRuntimeTextExtensions) {
        if (candidate == normalized) {
            return true;
        }
    }
    return false;
}

bool IsCookableRuntimeExtension(const std::string_view extension) {
    return IsCookableNativeEnvelopeExtension(extension) || IsCookableRuntimeTextExtension(extension);
}

std::span<const std::string_view> GetBuiltInEnvelopeExtensions() noexcept {
    return kBuiltInGenericEnvelopeExtensions;
}

AssetImportSourceKind ClassifyImportSourceKindForExtension(const std::string_view extension) noexcept {
    const std::string normalized = NormalizeAssetExtension(extension);
    if (normalized == "txt") {
        return AssetImportSourceKind::PlainText;
    }
    if (normalized == "asset") return AssetImportSourceKind::GenericAssetEnvelope;
    if (normalized == "acast") return AssetImportSourceKind::AnimationEnvelope;
    if (const EnvelopeExtensionEntry* const entry = FindEnvelopeExtensionEntry(normalized);
        entry != nullptr && entry->importSourceKind != AssetImportSourceKind::Unknown) {
        return entry->importSourceKind;
    }
    if (normalized == "vert" || normalized == "frag" || normalized == "comp") {
        return AssetImportSourceKind::RawShader;
    }
    if (normalized == "fbx" || normalized == "obj" || normalized == "gltf" || normalized == "glb" ||
        normalized == "dae") {
        return AssetImportSourceKind::RawModel;
    }
    if (normalized == "png" || normalized == "jpg" || normalized == "jpeg" || normalized == "tga" ||
        normalized == "bmp" || normalized == "webp" || normalized == "hdr" || normalized == "exr") {
        return AssetImportSourceKind::RawTexture;
    }
    if (normalized == "material" || normalized == "mat" || normalized == "mtl") {
        return AssetImportSourceKind::RawMaterial;
    }
    if (normalized == "wav" || normalized == "ogg" || normalized == "mp3" || normalized == "flac" ||
        normalized == "aac" || normalized == "m4a" || normalized == "wma") {
        return AssetImportSourceKind::RawAudio;
    }
    if (normalized == "ttf" || normalized == "otf") {
        return AssetImportSourceKind::RawFont;
    }
    return AssetImportSourceKind::Unknown;
}

std::string_view AssetImportSourceKindLabel(const AssetImportSourceKind kind) noexcept {
    switch (kind) {
        case AssetImportSourceKind::GenericAssetEnvelope:
            return "assetEnvelope";
        case AssetImportSourceKind::PlainText:
            return "plainText";
        case AssetImportSourceKind::SceneEnvelope:
            return "sceneEnvelope";
        case AssetImportSourceKind::PrefabEnvelope:
            return "prefabEnvelope";
        case AssetImportSourceKind::MeshEnvelope:
            return "meshEnvelope";
        case AssetImportSourceKind::TextureEnvelope:
            return "textureEnvelope";
        case AssetImportSourceKind::ShaderEnvelope:
            return "shaderEnvelope";
        case AssetImportSourceKind::MaterialEnvelope:
            return "materialEnvelope";
        case AssetImportSourceKind::AnimationEnvelope:
            return "animationEnvelope";
        case AssetImportSourceKind::SkeletonEnvelope:
            return "skeletonEnvelope";
        case AssetImportSourceKind::AnimationLibraryEnvelope:
            return "animationLibraryEnvelope";
        case AssetImportSourceKind::FontEnvelope:
            return "fontEnvelope";
        case AssetImportSourceKind::MotionMontageEnvelope:
            return "motionMontageEnvelope";
        case AssetImportSourceKind::MontageLibraryEnvelope:
            return "montageLibraryEnvelope";
        case AssetImportSourceKind::BlueprintEnvelope:
            return "blueprintEnvelope";
        case AssetImportSourceKind::PoseDatabaseEnvelope:
            return "poseDatabaseEnvelope";
        case AssetImportSourceKind::PoseRouterEnvelope:
            return "poseRouterEnvelope";
        case AssetImportSourceKind::PoseTraversalEnvelope:
            return "poseTraversalEnvelope";
        case AssetImportSourceKind::PoseEnvironmentEnvelope:
            return "poseEnvironmentEnvelope";
        case AssetImportSourceKind::PoseInteractionEnvelope:
            return "poseInteractionEnvelope";
        case AssetImportSourceKind::PoseTakedownEnvelope:
            return "poseTakedownEnvelope";
        case AssetImportSourceKind::PoseSchemaEnvelope:
            return "poseSchemaEnvelope";
        case AssetImportSourceKind::ParticleSystemEnvelope:
            return "particleSystemEnvelope";
        case AssetImportSourceKind::DataTableEnvelope:
            return "dataTableEnvelope";
        case AssetImportSourceKind::AudioEnvelope:
            return "audioEnvelope";
        case AssetImportSourceKind::RawModel:
            return "rawModel";
        case AssetImportSourceKind::RawTexture:
            return "rawTexture";
        case AssetImportSourceKind::RawMaterial:
            return "rawMaterial";
        case AssetImportSourceKind::RawShader:
            return "rawShader";
        case AssetImportSourceKind::RawAudio:
            return "rawAudio";
        case AssetImportSourceKind::RawFont:
            return "rawFont";
        case AssetImportSourceKind::Unknown:
            return "unknown";
    }
    return "unknown";
}

} // namespace AE::Asset
