// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#ifndef AE_LEVEL_ASSETS_H
#define AE_LEVEL_ASSETS_H

#include "ae_asset_doctor.h"
#include "ae_project.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_LEVEL_ASSETS "ae.levelassets.v1"
#define AE_CAPABILITY_EDITOR_LEVEL_ASSETS "ae.editor.levelassets"

// Read-only inspection of unique, directly referenced meshes and authored textures
// in a saved Level. No mesh/pixel upload, asset import, render pass, or scene mutation.
#define AE_LEVEL_ASSETS_HAS_METRICS 1u
#define AE_LEVEL_ASSETS_CAN_SELECT 2u
#define AE_LEVEL_ASSETS_MAX_ROWS 16384u

typedef struct AeLevelAssetRow {
    uint64_t guid, storedBytes, triangles;
    uint32_t kind, flags, references, width, height;
    char name[128], path[256];
} AeLevelAssetRow;

typedef struct AeLevelAssetReport {
    uint32_t structSize;               // Must be initialized by the caller.
    uint32_t state;                    // AE_ASSET_DOCTOR_* saved Level scan states.
    uint64_t scanId;
    uint32_t writtenRows, uniqueAssets, unsavedEdits;
    uint32_t uninspectedMaterials;      // Indirect coverage is incomplete if this is non-zero.
    char levelName[128];
} AeLevelAssetReport;

typedef struct AeLevelAssetsService {
    AeServiceHeader header;
    // UI thread. Starts a bounded background scan in Level Edit mode.
    AeResult (*begin)(const AeHost*, uint64_t* scanId);
    // BUSY while running. Rows and scan identity belong to the initiating plugin.
    AeResult (*poll)(const AeHost*, uint64_t scanId, AeLevelAssetReport*, AeLevelAssetRow*, uint32_t capacity);
    AeResult (*cancel)(const AeHost*, uint64_t scanId);
    // Selects only one verified, named referring live object; otherwise refuses.
    AeResult (*selectOwner)(const AeHost*, uint64_t scanId, uint32_t row);
} AeLevelAssetsService;

#ifdef __cplusplus
}
#endif
#endif
