// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#ifndef AE_RENDERDIAGNOSTICS_H
#define AE_RENDERDIAGNOSTICS_H

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_RENDER_DIAGNOSTICS "ae.renderdiagnostics.v1"
#define AE_CAPABILITY_EDITOR_RENDER_DIAGNOSTICS "ae.editor.renderdiagnostics"

/* Copied data only. Strings are UTF-8, NUL-terminated, and empty when unknown. */
typedef struct AeLevelRenderSnapshot {
    uint32_t structSize; /* Set to buffer size before calling. On success, bytes written. */
    uint32_t hasFrame; /* The Level Viewport produced a recent output texture. */
    uint32_t width;    /* Composited viewport target pixels, zero when no frame. */
    uint32_t height;
    char requestedBackend[32];
    char activeBackend[32];
    char requestedProfile[32];
    char effectiveProfile[32];
    char profileFallbackReason[128];
    uint64_t cpuRenderNs; /* Wall time inside the CPU-side viewport render call, not GPU time; zero if unavailable. */
} AeLevelRenderSnapshot;

typedef struct AeRenderDiagnosticsService {
    AeServiceHeader header;
    /* Editor UI thread only. NOT_FOUND if no Level Viewport host is bound.
     * On failure, leaves the caller's snapshot unchanged. */
    AeResult (*readLevelViewport)(const AeHost* host, AeLevelRenderSnapshot* out);
} AeRenderDiagnosticsService;

#ifdef __cplusplus
}
#endif

#endif
