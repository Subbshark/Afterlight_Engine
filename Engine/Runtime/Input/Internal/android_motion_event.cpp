#include "android_motion_event.h"
#include "primary_touch_pointer.h"
#include <android/input.h>

namespace AE::Input {
bool RouteAndroidMotionEvent(AndroidTouchRouter& router, const AInputEvent* event,
                                IMobileGestureSystem* gestures, PrimaryTouchPointer* uiPointer) {
    if (event == nullptr || AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION ||
        (static_cast<std::uint32_t>(AInputEvent_getSource(event)) & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN) return false;
    const auto rawAction = AMotionEvent_getAction(event);
    const auto action = rawAction & AMOTION_EVENT_ACTION_MASK;
    if (action == AMOTION_EVENT_ACTION_CANCEL) {
        if (gestures != nullptr) CancelAndroidInput(router, *gestures);
        else router.Cancel();
        if (uiPointer != nullptr) uiPointer->Cancel();
        return true;
    }
    const auto count = AMotionEvent_getPointerCount(event);
    const auto index = static_cast<std::size_t>((rawAction & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)
                                               >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    if (action == AMOTION_EVENT_ACTION_MOVE) {
        for (std::size_t i = 0U; i < count; ++i) {
            const auto id = AMotionEvent_getPointerId(event, i);
            const Math::Vector2 position{AMotionEvent_getX(event, i), AMotionEvent_getY(event, i)};
            static_cast<void>(router.Move(id, position, AMotionEvent_getPressure(event, i)));
            if (uiPointer != nullptr) uiPointer->Move(id, position);
        }
        return true;
    }
    if (index >= count) return false;
    const auto id = AMotionEvent_getPointerId(event, index);
    if (action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        if (action == AMOTION_EVENT_ACTION_DOWN) router.Cancel();
        const Math::Vector2 position{AMotionEvent_getX(event, index), AMotionEvent_getY(event, index)};
        static_cast<void>(router.Down(id, position, AMotionEvent_getPressure(event, index)));
        if (action == AMOTION_EVENT_ACTION_DOWN && uiPointer != nullptr) uiPointer->Down(id, position);
        return true;
    }
    if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_POINTER_UP) {
        static_cast<void>(router.Up(id));
        if (uiPointer != nullptr) {
            uiPointer->Up(id, {AMotionEvent_getX(event, index), AMotionEvent_getY(event, index)});
        }
        return true;
    }
    return false;
}
}
