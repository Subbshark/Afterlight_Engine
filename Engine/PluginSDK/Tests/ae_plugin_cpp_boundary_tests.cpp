// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"

#include <string_view>
#include <vector>
#include <gtest/gtest.h>

namespace AE::Plugins::Tests {
namespace {
std::vector<std::string_view> requests;

const void* RecordService(const AeHost*, const char* id) {
    requests.emplace_back(id);
    return nullptr;
}

TEST(PluginCppBoundaryTest, BindingRequestsOnlyDeclaredServices) {
    AeHost host{};
    host.getService = &RecordService;
    const char* const capabilities[] = {AE_CAPABILITY_EDITOR_UI, AE_CAPABILITY_PROJECT_READ};
    requests.clear();
    ae::Plugin::Bind(&host, capabilities, 2U);
    const std::vector<std::string_view> expected{AE_SERVICE_UI, AE_SERVICE_PROJECT};
    EXPECT_EQ(requests, expected);
    ae::Plugin::Release();
    requests.clear();
}
} // namespace
} // namespace AE::Plugins::Tests
