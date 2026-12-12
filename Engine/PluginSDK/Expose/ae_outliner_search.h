// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_OUTLINER_SEARCH "ae.outlinersearch.v1"
#define AE_CAPABILITY_EDITOR_OUTLINER_SEARCH "ae.editor.outlinersearch"

/* The editor owns traversal, results, input and activation. The matcher runs synchronously on
 * the UI thread. Return nonzero for a match. All strings are borrowed, NUL-terminated UTF-8
 * for this call only. Components include reflected display and native names. Do not reenter
 * the editor, retain pointers or throw. */
typedef int32_t (*AeOutlinerMatch)(const char* query, const char* label, const char* objectType,
                                   const char* typeTag, const char* const* components, uint32_t count);

typedef struct AeOutlinerSearchService {
    AeServiceHeader header;
    /* One provider per Outliner. Register on the UI thread. Text is copied and the registration
     * expires on unload. A second provider receives AE_ERR_BUSY. */
    AeResult (*registerMatcher)(const AeHost* host, const char* title, const char* placeholder,
                                const char* help, AeOutlinerMatch matches);
} AeOutlinerSearchService;

#ifdef __cplusplus
}
#endif
