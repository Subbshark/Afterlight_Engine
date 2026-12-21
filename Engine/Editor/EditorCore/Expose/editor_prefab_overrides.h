// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <cstdint>

namespace AE::Editor {

/// UI-thread only. No plugin code or pointers to data in its DLL are needed to render the section.
struct PrefabOverridesRegistration final {
    const void* owner = nullptr;
    std::uint32_t fields = 0U;
};

inline PrefabOverridesRegistration& PrefabOverridesInspector() {
    static PrefabOverridesRegistration registration;
    return registration;
}

} // namespace AE::Editor
