// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cstdint>
#include <string>

namespace AE::Editor {

// UI-thread only. Views consult the current provider on each refresh and never keep plugin callbacks.
struct OutlinerSearchProvider {
    const void* owner = nullptr;
    std::string title, placeholder, help;
    std::int32_t (*matches)(const char*, const char*, const char*, const char*,
                            const char* const*, std::uint32_t) = nullptr;
};

inline OutlinerSearchProvider& OutlinerSearch() {
    static OutlinerSearchProvider provider;
    return provider;
}

} // namespace AE::Editor
