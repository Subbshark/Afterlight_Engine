// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_editor_io.h"

#include "ae_plugin.hpp"
#include "posedrive_ae_clip.h"

#include <string_view>

namespace AE::PoseDrive {
namespace {

// A virtual model take is not itself a file. The host reports either an unreadable model
// or an absent take as AE_ERR_FAILED; retain the existing "Missing" state for either here.
bool IsEmbeddedTake(const std::string& path) {
    const auto separator = path.rfind('#');
    return separator != std::string::npos && separator + 1U < path.size() &&
           std::string_view(path).substr(0U, separator).ends_with(".asset");
}

} // namespace

DocumentIo MakeEditorIo() {
    DocumentIo io;
    io.read = [](const std::string& path, const std::uint32_t kind) { return ae::ReadAssetFile(path, kind); };
    io.write = [](const std::string& path, const std::uint32_t kind, const std::string& payload) {
        return ae::WriteAssetFile(path, kind, payload);
    };
    io.createExclusive = [](const std::string& path, const std::uint32_t kind, const std::string& payload) {
        switch (ae::CreateProjectAssetExclusive(path, kind, payload)) {
        case AE_OK: return ExclusiveAssetCreateResult::Created;
        case AE_ERR_BUSY: return ExclusiveAssetCreateResult::AlreadyExists;
        case AE_ERR_UNSUPPORTED: return ExclusiveAssetCreateResult::Unavailable;
        case AE_ERR_ASSET_NOT_INDEXED: return ExclusiveAssetCreateResult::PublishedIndexFailed;
        default: return ExclusiveAssetCreateResult::Failed;
        }
    };
    io.resolve = [](const AssetId guid) { return ae::ResolveGuid(guid); };
    io.loadClip = [](const std::string& path) { return LoadPoseClip(path); };
    io.inspectClip = [](const std::string& path, ClipFileSummary& out) {
        out = {};
        AeClipFileSummary summary{};
        summary.structSize = sizeof(summary);
        const AeResult result = ae::InspectClipFile(path, summary);
        if (result == AE_OK) {
            out.conformed = summary.conformed != 0;
            out.hasRest = summary.hasRest != 0;
            out.hasBones = summary.hasBoneTracks != 0;
            out.durationSeconds = summary.durationSeconds;
            out.objectSampleCount = summary.objectSampleCount;
            out.eventCount = summary.eventCount;
            out.boneTrackCount = summary.boneTrackCount;
            out.objectTrackCount = summary.objectTrackCount;
            out.restBoneCount = summary.restBoneCount;
            out.morphTrackCount = summary.morphTrackCount;
            return ClipFileState::Ready;
        }
        if (result != AE_ERR_UNSUPPORTED) {
            return result == AE_ERR_NOT_FOUND || (result == AE_ERR_FAILED && IsEmbeddedTake(path))
                       ? ClipFileState::Missing : ClipFileState::Unreadable;
        }
        // Compatibility with hosts that do not yet expose the inspector.
        const std::shared_ptr<const PoseClip> clip = LoadPoseClip(path);
        if (!clip) {
            return IsEmbeddedTake(path) ? ClipFileState::Missing : ClipFileState::Unreadable;
        }
        out.conformed = clip->Conformed();
        out.hasRest = !clip->Bones().empty();
        out.hasBones = clip->Skeletal() && !clip->Bones().empty();
        out.durationSeconds = clip->Duration();
        out.eventCount = clip->Markers().size();
        out.restBoneCount = clip->Bones().size();
        // The public animation service exposes the skeleton and markers, not per-track or object/morph counts.
        return ClipFileState::Ready;
    };
    return io;
}

} // namespace AE::PoseDrive
