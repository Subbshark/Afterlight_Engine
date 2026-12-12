// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace LevelDiffReview {
inline std::string Fold(std::string text) {
    for (auto& ch : text) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return text;
}

inline std::vector<std::string> Terms(std::string_view raw) {
    std::vector<std::string> terms;
    constexpr auto spaces = " \t\n\r";
    auto start = raw.find_first_not_of(spaces);
    while (start != std::string_view::npos) {
        const auto end = raw.find_first_of(spaces, start);
        terms.push_back(Fold(std::string(raw.substr(start, end == std::string_view::npos ? end : end - start))));
        start = end == std::string_view::npos ? end : raw.find_first_not_of(spaces, end);
    }
    return terms;
}

inline bool Matches(std::string_view key, const std::vector<std::string>& terms) {
    return std::all_of(terms.begin(), terms.end(), [&](const auto& token) { return key.find(token) != std::string_view::npos; });
}

// The host supplies bounded UTF-8 previews. Keep each code point intact in the reader.
inline std::vector<std::string> PreviewLines(std::string_view value, std::size_t columns) {
    columns = std::max<std::size_t>(1, columns);
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < value.size()) {
        std::size_t end = start;
        std::size_t breakAt = std::string_view::npos;
        for (std::size_t used = 0; used < columns && end < value.size(); ++used) {
            if (value[end] == ' ' && end != start) breakAt = end + 1;
            ++end;
            while (end < value.size() && (static_cast<unsigned char>(value[end]) & 0xc0U) == 0x80U) ++end;
        }
        if (end < value.size() && breakAt != std::string_view::npos) end = breakAt;
        lines.emplace_back(value.substr(start, end - start));
        start = end;
    }
    if (lines.empty()) lines.emplace_back();
    return lines;
}
} // namespace LevelDiffReview
