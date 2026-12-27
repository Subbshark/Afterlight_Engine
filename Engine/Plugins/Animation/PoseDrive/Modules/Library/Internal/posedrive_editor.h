// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <string_view>

namespace AE::PoseDrive {

/// The asset type PoseDrive registers.
inline constexpr std::string_view kPoseDatabaseExtension = ".asset";
/// The Pose Router asset type.
inline constexpr std::string_view kPoseRouterExtension = ".asset";
/// The Traversal Rules asset type.
inline constexpr std::string_view kPoseTraversalExtension = ".asset";
/// File extension used by the legacy Interaction asset type.
inline constexpr std::string_view kLegacyInteractionExtension = ".asset";

/// The Interaction asset type.
inline constexpr std::string_view kPoseInteractionExtension = ".asset";
/// The Environment Profile asset type.
inline constexpr std::string_view kPoseEnvironmentExtension = ".asset";

/// Adds PoseDrive to the editor through the plugin SDK's services: standalone assets (the + Add menu entries under
/// Animation, Open), their windows, and the Pose Search launcher. False when no editor asset service is present.
[[nodiscard]] bool RegisterEditor();

/// Closes what is open and lets go of the editor's parts. Before the library unloads.
void ShutdownEditor();

} // namespace AE::PoseDrive
