// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <charconv>
#include <concepts>
#include <system_error>

#if defined(AE_DECIMAL_FROM_CHARS_USE_FAST_FLOAT)
#include <fast_float/fast_float.h>
#endif

namespace AE::Core {

// Apple libc++ does not expose floating-point from_chars before macOS 26.
// Keep the same locale-independent syntax and result contract on older targets.
template <typename T>
    requires (std::same_as<T, float> || std::same_as<T, double>)
[[nodiscard]] inline std::from_chars_result DecimalFromChars(
    const char* first, const char* last, T& output) noexcept {
#if defined(AE_DECIMAL_FROM_CHARS_USE_FAST_FLOAT)
    T parsed{};
    const auto result = fast_float::from_chars(first, last, parsed, fast_float::chars_format::general);
    if (result.ec == std::errc{}) {
        output = parsed;
    }
    return {result.ptr, result.ec};
#else
    return std::from_chars(first, last, output, std::chars_format::general);
#endif
}

} // namespace AE::Core
