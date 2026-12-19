/* Copyright (c) 2026 Westward Studio. All Rights Reserved. */
#ifndef AE_LEVEL_PANEL_H
#define AE_LEVEL_PANEL_H

#include "ae_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_LEVEL_PANEL "ae.levelpanel.v1"
#define AE_CAPABILITY_EDITOR_LEVEL_PANEL "ae.editor.levelpanel"
#define AE_LEVEL_MARKER_LIMIT 16

/* UI thread only. One bottom dock tab per owner. The body must belong to the caller.
 * The plugin may fill in a bounded list of paint-only Level viewport markers during
 * a visible frame. Positions are normalized to the displayed image, top left (0,0).
 * Output is reset each frame and discarded when hidden or outside Play. */
typedef struct AeLevelMarker {
    float x, y;
} AeLevelMarker;

typedef struct AeLevelPanelFrame {
    uint32_t structSize;
    int32_t visible; /* zero once on hide, so the plugin can discard transient state */
    uint32_t markerCount;
    AeLevelMarker markers[AE_LEVEL_MARKER_LIMIT];
} AeLevelPanelFrame;

typedef struct AeLevelPanelDesc {
    uint32_t structSize;
    const char* title;
    AeWidget body;
    void (*onFrame)(void* user, AeLevelPanelFrame* frame);
    void* user;
} AeLevelPanelDesc;

typedef struct AeLevelPanelService {
    AeServiceHeader header;
    /* Showing the same body again reveals the existing tab. */
    AeResult (*show)(const AeHost* host, const AeLevelPanelDesc* desc);
    /* Removes the tab and stops callbacks. Also automatic on unload. */
    AeResult (*close)(const AeHost* host);
} AeLevelPanelService;

#ifdef __cplusplus
}
#endif
#endif
