// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_outliner_search.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace {
using View = std::string_view;

bool EqualFolded(char a, char b) {
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return fold(a) == fold(b);
}

bool Contains(View text, View term) {
    return std::search(text.begin(), text.end(), term.begin(), term.end(), EqualFolded) != text.end();
}

int32_t Matches(const char* query, const char* label, const char* objectType, const char* tag,
                const char* const* components, uint32_t count) noexcept {
    constexpr View whitespace = " \t\r\n";
    constexpr View prefix = "type:";
    View rest(query);
    bool any = false;
    for (auto start = rest.find_first_not_of(whitespace); start != View::npos;
         start = rest.find_first_not_of(whitespace)) {
        rest.remove_prefix(start);
        View term = rest.substr(0, rest.find_first_of(whitespace));
        rest.remove_prefix(term.size());
        any = true;
        if (term.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), term.begin(), EqualFolded)) {
            term.remove_prefix(prefix.size());
            if (term.empty()) {
                return 0;
            }
        } else if (Contains(label, term)) {
            continue;
        }
        // Common plural queries should still find singular engine types such as Light3D.
        if (term.size() == 6 && Contains(term, "lights")) {
            term.remove_suffix(1);
        }
        if (Contains(objectType, term) || Contains(tag, term)) {
            continue;
        }
        uint32_t i = 0;
        while (i < count && !Contains(components[i], term)) {
            ++i;
        }
        if (i == count) {
            return 0;
        }
    }
    return any;
}

int32_t Initialize(const AeHost* host) {
    constexpr auto serviceEnd = offsetof(AeHost, getService) + sizeof(AeHost::getService);
    if (host == nullptr || host->structSize < serviceEnd || host->abiVersion != AE_PLUGIN_ABI_VERSION ||
        host->getService == nullptr) {
        return AE_ERR_UNSUPPORTED;
    }
    const auto* service = static_cast<const AeOutlinerSearchService*>(host->getService(host, AE_SERVICE_OUTLINER_SEARCH));
    if (!service) {
        return AE_OK; // No Level Outliner in non-editor hosts.
    }
    if (service->header.structSize < sizeof(*service) || service->header.version < 1 || !service->registerMatcher) {
        return AE_ERR_UNSUPPORTED;
    }
    return service->registerMatcher(host, "Scene Finder", "Find name or type",
        "Search this Level by name, type or component. Try type:light or lamp mesh.\n"
        "Up / Down to browse, Enter to select and focus, Esc to clear.", Matches);
}

constexpr const char* capabilities[] = {AE_CAPABILITY_EDITOR_OUTLINER_SEARCH};
const AePluginDescriptor descriptor{
    AE_PLUGIN_ABI_VERSION, sizeof(AePluginDescriptor), "ae.scenefinder", "Scene Finder",
    1, 0, 0, 0, AE_ENGINE_PROTOCOL_VERSION, capabilities, 1, Initialize, [](const AeHost*) {}
};
} // namespace

extern "C" AE_PLUGIN_EXPORT const AePluginDescriptor* AeNativePluginEntry() {
    return &descriptor;
}
