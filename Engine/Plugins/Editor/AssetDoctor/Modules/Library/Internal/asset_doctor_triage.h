// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_asset_doctor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace AssetDoctorTriage {

enum class Filter { All, Direct, MaterialTextures };
inline constexpr std::size_t kRowsPerPage = 4U;

inline std::string FoldAscii(std::string_view text) {
    std::string result(text);
    for (char& ch : result) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return result;
}

inline std::string SearchKey(const AeAssetDoctorIssue& issue) {
    std::string content(issue.objectName);
    for (const auto field : {issue.slot, issue.materialName, issue.textureSlot, issue.assetPath, issue.materialPath}) {
        content += ' ';
        content += field;
    }
    content += ' ';
    content += std::to_string(issue.assetGuid);
    return FoldAscii(content);
}

inline std::vector<std::string> QueryWords(std::string_view query) {
    std::vector<std::string> words;
    constexpr std::string_view whitespace = " \t\r\n";
    for (auto first = query.find_first_not_of(whitespace); first != std::string_view::npos;) {
        const auto end = query.find_first_of(whitespace, first);
        words.push_back(FoldAscii(query.substr(first, end == std::string_view::npos ? end : end - first)));
        if (end == std::string_view::npos) {
            break;
        }
        first = query.find_first_not_of(whitespace, end);
    }
    return words;
}

inline std::vector<std::uint32_t> MatchRows(std::span<const AeAssetDoctorIssue> issues,
                                           std::span<const std::string> keys,
                                           const Filter filter, const std::string_view query) {
    const auto words = QueryWords(query);
    std::vector<std::uint32_t> matches;
    const auto count = std::min(issues.size(), keys.size());
    for (std::size_t i = 0U; i < count; ++i) {
        const bool texture = issues[i].textureSlot[0] != '\0';
        if ((filter == Filter::Direct && texture) || (filter == Filter::MaterialTextures && !texture)) {
            continue;
        }
        if (std::ranges::all_of(words, [&](const auto& word) { return keys[i].find(word) != std::string::npos; })) {
            matches.push_back(static_cast<std::uint32_t>(i)); // preserve the host's scan-row index
        }
    }
    return matches;
}

struct Page final {
    std::size_t first = 0U;
    std::size_t end = 0U;
    std::size_t number = 0U;
};

inline Page FindPage(const std::size_t count, const std::size_t requestedPage) {
    if (count == 0U) {
        return {};
    }
    const auto page = std::min(requestedPage, (count - 1U) / kRowsPerPage);
    return {page * kRowsPerPage, std::min(count, page * kRowsPerPage + kRowsPerPage), page};
}

} // namespace AssetDoctorTriage
