// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_COLLISION_INSPECTOR "ae.collisioninspector.v1"
#define AE_CAPABILITY_EDITOR_COLLISION_INSPECTOR "ae.editor.collisioninspector"
#define AE_COLLISION_INSPECTOR_INTERFACE 1U

/* The host owns selection, diagnostics, and UI; no scene objects or pointers cross the ABI.
 * Call on the editor UI thread. Registration is exclusive and expires on plugin unload. */
typedef struct AeCollisionInspectorService {
    AeServiceHeader header;
    AeResult (*registerInspector)(const AeHost* host);
} AeCollisionInspectorService;

#ifdef __cplusplus
}
#endif
