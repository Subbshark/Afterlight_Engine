// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_plugin_abi.h"

#define AE_SERVICE_LEVEL_DIFF "ae.leveldiff.v1"
#define AE_CAPABILITY_EDITOR_LEVEL_DIFF "ae.editor.leveldiff"
#define AE_LEVEL_DIFF_INTERFACE 1u
#define AE_LEVEL_DIFF_MENU "Tools/Level Diff"

enum {
    AE_LEVEL_DIFF_IDLE, AE_LEVEL_DIFF_LOADING, AE_LEVEL_DIFF_READY, AE_LEVEL_DIFF_DONE, AE_LEVEL_DIFF_ERROR
};
enum {
    AE_LEVEL_DIFF_ADDED = 1, AE_LEVEL_DIFF_REMOVED, AE_LEVEL_DIFF_CHANGED, AE_LEVEL_DIFF_UNMATCHED
};

typedef struct AeLevelDiffState {
    uint32_t structSize, phase, dirty, canRead, stale;
    uint32_t added, removed, changed, unmatched, rows;
    uint64_t revision;
    char current[256], baseline[256], message[256];
} AeLevelDiffState;

typedef struct AeLevelDiffRow {
    uint32_t structSize, kind, fields, omitted, canSelect;
    char name[256], components[512];
} AeLevelDiffRow;

typedef struct AeLevelDiffField {
    uint32_t structSize;
    char property[256], before[384], after[384];
} AeLevelDiffField;

typedef struct AeLevelDiffService {
    AeServiceHeader header;
    AeResult (*capture)(const AeHost*);
    AeResult (*choose)(const AeHost*);
    AeResult (*compare)(const AeHost*);
    AeResult (*cancel)(const AeHost*);
    AeResult (*state)(const AeHost*, AeLevelDiffState*);
    AeResult (*row)(const AeHost*, uint64_t, uint32_t, AeLevelDiffRow*);
    AeResult (*field)(const AeHost*, uint64_t, uint32_t, uint32_t, AeLevelDiffField*);
    AeResult (*select)(const AeHost*, uint64_t, uint32_t);
} AeLevelDiffService;
