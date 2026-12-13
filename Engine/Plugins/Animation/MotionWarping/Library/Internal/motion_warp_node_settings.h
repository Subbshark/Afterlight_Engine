// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_plugin.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace AE::MotionWarping::Nodes {
inline uint32_t Copy(const char* text, char* out, uint32_t capacity) {
    const auto size = static_cast<uint32_t>(std::strlen(text));
    if (out && capacity) {
        const auto n = std::min(size, capacity-1);
        std::memcpy(out, text, n);
        out[n] = '\0';
    }
    return size+1;
}
inline double Number(const AeGraphNodeView* node, const char* key, double fallback) {
    double value = fallback;
    return ae::Plugin::Graph()->settingNumber(node,key,&value)==AE_OK ? value : fallback;
}
} // namespace AE::MotionWarping::Nodes
