// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_plugin_abi.h"

#define AE_SERVICE_PREFAB_OVERRIDES "ae.prefaboverrides.v1"
#define AE_CAPABILITY_EDITOR_PREFAB_OVERRIDES "ae.editor.prefaboverrides"
#define AE_PREFAB_OVERRIDES_INTERFACE 1u

enum {
    AE_PREFAB_OVERRIDE_LIGHT_INTENSITY = 1u << 0,
    AE_PREFAB_OVERRIDE_LIGHT_COLOR = 1u << 1,
};

/// Opt-in to the host's Level Inspector section. The host owns selection, comparison, authoring
/// validation, and Undo; no engine pointers or callbacks cross the boundary. Registration lasts
/// until plugin unload. Call from plugin initialization on the editor thread.
typedef struct AePrefabOverridesService {
    AeServiceHeader header;
    AeResult (*registerInspector)(const AeHost*, uint32_t fields);
} AePrefabOverridesService;
