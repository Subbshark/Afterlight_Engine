// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>

namespace AE::Pack {
// A per-user, engine-version-specific install; never writes into the engine or project.
std::filesystem::path ExportTemplateStore(std::string_view version);
std::filesystem::path InstalledExportTemplates(std::string_view version);
// Empty error on success. Cancellation never replaces the currently active bundle.
std::string InstallExportTemplates(const std::filesystem::path& zip, const std::filesystem::path& store,
                                   std::string_view version, std::stop_token stop = {});
}
