/* Copyright (c) 2026 Westward Studio. All Rights Reserved. */
#ifndef AE_VIRTUALINPUT_H
#define AE_VIRTUALINPUT_H

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_VIRTUAL_INPUT "ae.virtualinput.v1"
#define AE_CAPABILITY_VIRTUAL_INPUT "ae.runtime.virtualinput"

/*
 * Opt-in profile for the host's mobile controls. The host copies these UTF-8 labels and
 * defaults; it owns widget serialization, drawing, touch capture, and action routing.
 * One profile may be active at a time. The owning plugin's unload removes it automatically,
 * leaving saved controls intact but inert. Call from plugin initialization.
 */
typedef struct AeVirtualInputProfile {
    uint32_t structSize;
    char joystickLabel[48];
    char buttonLabel[48];
    char lookLabel[48];
    char fillLabel[48];
    char horizontalAction[128];
    char verticalAction[128];
    char buttonAction[128];
} AeVirtualInputProfile;

typedef struct AeVirtualInputService {
    AeServiceHeader header;
    AeResult (*registerProfile)(const AeHost* host, const AeVirtualInputProfile* profile);
} AeVirtualInputService;

#ifdef __cplusplus
}
#endif
#endif /* AE_VIRTUALINPUT_H */
