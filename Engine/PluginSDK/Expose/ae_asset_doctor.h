// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#ifndef AE_ASSET_DOCTOR_H
#define AE_ASSET_DOCTOR_H

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_ASSET_DOCTOR "ae.assetdoctor.v1"
#define AE_CAPABILITY_EDITOR_ASSET_DOCTOR "ae.editor.assetdoctor"
#define AE_ASSET_DOCTOR_MAX_ROWS 96u

#define AE_ASSET_DOCTOR_SCANNED 0u
#define AE_ASSET_DOCTOR_NO_SAVED_LEVEL 1u
#define AE_ASSET_DOCTOR_UNREADABLE_LEVEL 2u
#define AE_ASSET_DOCTOR_LEVEL_TOO_LARGE 3u
#define AE_ASSET_DOCTOR_UNSUPPORTED_LEVEL 4u

#define AE_ASSET_DOCTOR_UNREGISTERED 1u
#define AE_ASSET_DOCTOR_MISSING_FILE 2u
#define AE_ASSET_DOCTOR_UNREADABLE_FILE 3u

/* Copied UTF-8 text, NUL-terminated. This row layout is fixed for v1. */
typedef struct AeAssetDoctorIssue {
    uint64_t assetGuid;
    uint32_t localId;
    uint32_t reason;
    char objectName[128];
    char slot[48];
    char assetPath[256];
} AeAssetDoctorIssue;

typedef struct AeAssetDoctorSummary {
    uint32_t structSize;
    uint32_t state;
    uint64_t scanId;
    uint32_t referenceCount;
    uint32_t issueCount;
    uint32_t writtenRows;
    uint32_t unsavedEdits;
    char levelName[128];
} AeAssetDoctorSummary;

typedef struct AeAssetDoctorService {
    AeServiceHeader header;
    /* UI thread. Read only the saved active Level while in edit mode. No load, save,
     * import or live scene mutation. report->structSize is set by the caller. */
    AeResult (*scanSavedLevel)(const AeHost*, AeAssetDoctorSummary*, AeAssetDoctorIssue*, uint32_t capacity);
    /* Select the unique matching live object from a current scan. Does not change
     * scene content. BUSY for edits/context changes, NOT_FOUND for an ambiguous or missing object. */
    AeResult (*selectIssueObject)(const AeHost*, uint64_t scanId, uint32_t row);
} AeAssetDoctorService;

#ifdef __cplusplus
}
#endif

#endif
