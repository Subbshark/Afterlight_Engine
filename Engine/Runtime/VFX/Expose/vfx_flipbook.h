// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace AE::VFX {
enum class BuiltinFlipbook : std::uint8_t { None, Fire, Smoke };
inline constexpr std::string_view kFireFlipbookPath = "builtin://vfx/fire";
inline constexpr std::string_view kSmokeFlipbookPath = "builtin://vfx/smoke";
inline constexpr int kBuiltinFlipbookGrid = 4;
inline constexpr int kBuiltinFlipbookCell = 80;
inline constexpr int kBuiltinFlipbookSize = kBuiltinFlipbookGrid * kBuiltinFlipbookCell;
[[nodiscard]] constexpr BuiltinFlipbook ParseBuiltinFlipbook(std::string_view path) noexcept {
    if (path == kFireFlipbookPath) return BuiltinFlipbook::Fire;
    if (path == kSmokeFlipbookPath) return BuiltinFlipbook::Smoke;
    return BuiltinFlipbook::None;
}
/// Single bounded deterministic gas bake: straight RGBA, transparent cell borders.
[[nodiscard]] std::vector<std::byte> BakeBuiltinFlipbook(BuiltinFlipbook kind);
[[nodiscard]] float BuiltinFlipbookFrame(float normalizedAge) noexcept;
} // namespace AE::VFX
