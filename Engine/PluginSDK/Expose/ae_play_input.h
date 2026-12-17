/* Copyright (c) 2026 Westward Studio. All Rights Reserved. */
#ifndef AE_PLAY_INPUT_H
#define AE_PLAY_INPUT_H

#include "ae_plugin_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AE_SERVICE_PLAY_INPUT "ae.playinput.v1"
#define AE_CAPABILITY_EDITOR_PLAY_INPUT "ae.editor.playinput"
#define AE_PLAY_CONTACT_LIMIT 16
#define AE_PLAY_TOUCH_EVENT_LIMIT 32
#define AE_PLAY_CONTROL_LIMIT 96
#define AE_PLAY_ACTION_LIMIT 32

#define AE_PLAY_WAITING 0
#define AE_PLAY_BLOCKED 1
#define AE_PLAY_LIVE 2

#define AE_TOUCH_DOWN 1
#define AE_TOUCH_MOVE 2
#define AE_TOUCH_UP 3
#define AE_TOUCH_CANCEL 4

/* Physical pixels relative to the displayed Level viewport. Claimed means that
 * the editor touch controller owns this contact. No synthesized mouse data. */
typedef struct AePlayContact {
    int32_t id, claimed;
    float x, y;
} AePlayContact;
typedef struct AePlayTouchEvent {
    int32_t phase;
    AePlayContact contact;
} AePlayTouchEvent;

/* Active engine control codes only. pad is 0 for keys, 1..4 for controllers.
 * Axis raw is the backend value (triggers already converted to 0..1), before
 * the device deadzone. value is the committed value seen by InputSystem. */
typedef struct AePlayControl {
    char code[32];
    uint32_t pad;
    int32_t axis, rawAvailable;
    float raw, value;
} AePlayControl;

/* Registered actions, after contexts and consumption. Not gameplay fallbacks. */
typedef struct AePlayAction {
    char name[129];
    int32_t axis;
    float value;
} AePlayAction;

typedef struct AePlayInputSnapshot {
    uint32_t structSize;
    int32_t state;
    int32_t keyboardAvailable, gamepadAvailable, touchAvailable, actionsAvailable;
    uint32_t connectedPads; /* bit mask */
    int32_t deadzoneAvailable;
    float deadzone;
    float viewportWidth, viewportHeight;
    uint32_t contactCount, touchEventCount, controlCount, actionCount;
    uint32_t mappedCount, dropped;
    AePlayContact contacts[AE_PLAY_CONTACT_LIMIT];
    AePlayTouchEvent touchEvents[AE_PLAY_TOUCH_EVENT_LIMIT];
    AePlayControl controls[AE_PLAY_CONTROL_LIMIT];
    AePlayAction actions[AE_PLAY_ACTION_LIMIT];
} AePlayInputSnapshot;

typedef struct AePlayInputService {
    AeServiceHeader header;
    /* One read during the caller's visible Level panel frame. Only focused,
     * unobstructed Play can return live controls. No text, file or device IDs. */
    AeResult (*read)(const AeHost* host, AePlayInputSnapshot* out);
} AePlayInputService;

#ifdef __cplusplus
}
#endif
#endif
