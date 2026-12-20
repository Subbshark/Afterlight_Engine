// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "Support/test_scratch.h"

namespace {

/// What an outside plugin vendors is the `ae_*.h` headers in Expose/. They must stand alone: C standard headers only,
/// no engine header and no C++ standard header, or a plugin repository could not build against them.
TEST(PluginSdkPurity, TheVendoredHeadersIncludeOnlyCStandardHeaders) {
    const std::filesystem::path expose = AE::Tests::RepositoryRoot() / "Engine/PluginSDK/Expose";
    ASSERT_TRUE(std::filesystem::exists(expose)) << expose;
    const char* const allowed[] = {"<stddef.h>", "<stdint.h>", "<stdbool.h>", "<stdarg.h>", "<limits.h>", "<string.h>"};
    std::size_t checked = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(expose)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("ae_", 0) != 0U || entry.path().extension() != ".h") {
            continue;
        }
        ++checked;
        std::ifstream in(entry.path());
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("#include", 0) != 0U) {
                continue;
            }
            bool ok = false;
            for (const char* header : allowed) {
                ok = ok || line.find(header) != std::string::npos;
            }
            ok = ok || (line.find("\"ae_") != std::string::npos);
            EXPECT_TRUE(ok) << name << ": " << line;
        }
    }
    EXPECT_GT(checked, 0U);
}

} // namespace
