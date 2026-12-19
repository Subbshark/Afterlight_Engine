// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "macos_game_packager_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace AE::Pack::MacGameInternal {
namespace {

// Use the file format's on-disk constants rather than Apple headers so malformed and iOS fixtures
// can also be exercised on Linux and Windows. Only supported little-endian 64-bit slices are read.
constexpr std::uint32_t kMach64 = 0xfeedfacf;
constexpr std::uint32_t kArm64 = 0x0100000c;
constexpr std::uint32_t kX86_64 = 0x01000007;
constexpr std::uint32_t kExecute = 2;
constexpr std::uint32_t kDylib = 6;
constexpr std::uint32_t kBuildVersion = 0x32;
constexpr std::uint32_t kVersionMinMac = 0x24;
constexpr std::uint32_t kMacOs = 1;
constexpr std::uint32_t kMain = 0x80000028;
constexpr std::uint32_t kRpath = 0x8000001c;
constexpr std::uint32_t kLoadDylinker = 0xe;
constexpr std::uint32_t kIdDylib = 0xd;

[[nodiscard]] std::uint32_t U32(const std::span<const unsigned char> data, const std::size_t offset) {
    return static_cast<std::uint32_t>(data[offset]) | (static_cast<std::uint32_t>(data[offset + 1]) << 8U) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16U) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24U);
}

[[nodiscard]] std::string CommandString(const std::span<const unsigned char> command, const std::size_t first) {
    const auto offset = U32(command, 8);
    if (offset < first || offset >= command.size()) throw std::runtime_error("Invalid Mach-O path offset.");
    const auto begin = command.begin() + offset;
    const auto end = std::find(begin, command.end(), 0);
    if (begin == end || end == command.end() || end - begin > 1024) {
        throw std::runtime_error("Invalid Mach-O path.");
    }
    return {begin, end};
}

} // namespace

NativeImage ReadNativeImage(const std::filesystem::path& path, const ImageType expected) {
    try {
        std::ifstream input(path, std::ios::binary);
        std::array<unsigned char, 32> header{};
        if (!input.read(reinterpret_cast<char*>(header.data()), header.size()) || U32(header, 0) != kMach64) {
            throw std::runtime_error("Expected a thin, 64-bit Mach-O image.");
        }
        const auto machine = U32(header, 4);
        const auto subtype = U32(header, 8) & 0x00ffffff;
        if (!((machine == kArm64 && subtype == 0) || (machine == kX86_64 && subtype == 3))) {
            throw std::runtime_error("Expected standard arm64 or x86_64 Mach-O code.");
        }
        if (U32(header, 12) != (expected == ImageType::Executable ? kExecute : kDylib)) {
            throw std::runtime_error("Wrong Mach-O image type.");
        }
        const auto commandCount = U32(header, 16);
        const auto commandBytes = U32(header, 20);
        if (commandCount == 0 || commandCount > 4096 || commandBytes < commandCount * 8 || commandBytes > 1024 * 1024) {
            throw std::runtime_error("Invalid Mach-O command table.");
        }
        std::vector<unsigned char> commands(commandBytes);
        if (!input.read(reinterpret_cast<char*>(commands.data()), commands.size())) {
            throw std::runtime_error("Truncated Mach-O command table.");
        }
        NativeImage result{machine == kArm64 ? Cpu::Arm64 : Cpu::X86_64, 0, false, {}, {}};
        bool hasEntry = false;
        bool hasLoader = false;
        std::size_t offset = 0;
        for (std::uint32_t i = 0; i < commandCount; ++i) {
            if (commandBytes - offset < 8) throw std::runtime_error("Truncated Mach-O command.");
            const auto remaining = std::span<const unsigned char>(commands).subspan(offset);
            const auto kind = U32(remaining, 0);
            const auto size = U32(remaining, 4);
            if (size < 8 || size % 8 != 0 || size > remaining.size()) {
                throw std::runtime_error("Invalid Mach-O command length.");
            }
            const auto command = remaining.first(size);
            switch (kind) {
            case kBuildVersion:
                if (size < 24 || (size - 24) / 8 != U32(command, 20) ||
                    U32(command, 8) != kMacOs || result.minimumSystemVersion != 0) {
                    throw std::runtime_error("Expected macOS deployment metadata, not iOS, Catalyst, or a Simulator.");
                }
                result.minimumSystemVersion = U32(command, 12);
                if (result.minimumSystemVersion == 0) throw std::runtime_error("Missing macOS minimum version.");
                break;
            case kVersionMinMac:
                if (size != 16 || machine != kX86_64 || result.minimumSystemVersion != 0) {
                    throw std::runtime_error("Invalid legacy macOS deployment metadata.");
                }
                result.minimumSystemVersion = U32(command, 8);
                if (result.minimumSystemVersion == 0) throw std::runtime_error("Missing macOS minimum version.");
                break;
            case 0x25: // LC_VERSION_MIN_IPHONEOS
            case 0x2f: // LC_VERSION_MIN_TVOS
            case 0x30: // LC_VERSION_MIN_WATCHOS
                throw std::runtime_error("The binary is not built for macOS.");
            case kMain:
                if (size != 24 || hasEntry || expected != ImageType::Executable ||
                    U32(command, 12) != 0 || U32(command, 8) < header.size() + commandBytes ||
                    U32(command, 8) >= std::filesystem::file_size(path)) {
                    throw std::runtime_error("Invalid macOS entry point.");
                }
                hasEntry = true;
                break;
            case kLoadDylinker:
                if (size < 16 || hasLoader || expected != ImageType::Executable ||
                    CommandString(command, 12) != "/usr/lib/dyld") {
                    throw std::runtime_error("Expected the system macOS dynamic loader.");
                }
                hasLoader = true;
                break;
            case kRpath:
                if (size < 16 || CommandString(command, 12) != "@executable_path/../Frameworks") {
                    throw std::runtime_error("An external Mach-O search path is not portable.");
                }
                result.usesBundledFrameworks = true;
                break;
            case kIdDylib:
                if (size < 24 || !result.installName.empty() || expected != ImageType::DynamicLibrary) {
                    throw std::runtime_error("Invalid private dylib install name.");
                }
                result.installName = CommandString(command, 24);
                break;
            case 0xc:        // LC_LOAD_DYLIB
            case 0x20:       // LC_LAZY_LOAD_DYLIB
            case 0x80000018: // LC_LOAD_WEAK_DYLIB
            case 0x8000001f: // LC_REEXPORT_DYLIB
            case 0x80000023: // LC_LOAD_UPWARD_DYLIB
                if (size < 24) throw std::runtime_error("Invalid Mach-O dependency.");
                result.dependencies.push_back(CommandString(command, 24));
                break;
            default:
                break;
            }
            offset += size;
        }
        if (offset != commandBytes || result.minimumSystemVersion == 0 ||
            (expected == ImageType::Executable && (!hasEntry || !hasLoader)) ||
            (expected == ImageType::DynamicLibrary && result.installName.empty())) {
            throw std::runtime_error("Incomplete native macOS runtime image.");
        }
        if (machine == kArm64 && result.minimumSystemVersion < (11U << 16U)) {
            throw std::runtime_error("An arm64 binary must target macOS 11 or newer.");
        }
        return result;
    } catch (const std::exception& error) {
        throw std::runtime_error(path.filename().string() + ": " + error.what());
    }
}

} // namespace AE::Pack::MacGameInternal
