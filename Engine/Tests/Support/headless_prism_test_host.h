// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <optional>
#include <utility>

#include <gtest/gtest.h>

#include "Support/test_scratch.h"
#include "prism/Application.h"
#include "prism/Theme.h"

namespace AE::Tests {

/// Use when constructing real editor widgets without a window. EngineCore's headless flag
/// does not initialize Prism; the hosted application still loads the actual editor fonts.
class HeadlessPrismTestHost final {
public:
    [[nodiscard]] testing::AssertionResult Init(const int width = 1280, const int height = 720) {
        if (prism::Application::exists()) {
            return testing::AssertionFailure() << "A Prism application already owns this test's UI context";
        }
        m_application.emplace();
        const auto assets = RepositoryRoot() / "Engine/Runtime/Prism/assets";
        const prism::HostDesc desc{width, height, assets.string()};
        if (!m_application->initHosted(desc)) {
            return testing::AssertionFailure() << "Could not initialize headless Prism from " << assets;
        }
        return testing::AssertionSuccess();
    }

    ~HeadlessPrismTestHost() {
        if (m_application) {
            m_application.reset();
            // Theme is process-wide; do not make a later test depend on this host's fonts.
            prism::themeMutable() = std::move(m_previousTheme);
        }
    }

private:
    prism::Theme m_previousTheme = prism::theme();
    std::optional<prism::Application> m_application;
};

} // namespace AE::Tests
