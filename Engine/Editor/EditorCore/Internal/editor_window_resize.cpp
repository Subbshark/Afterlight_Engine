// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_window_resize.h"
#include <algorithm>
#include <cmath>

namespace AE::Editor {
bool CanResizeEditorWindow(bool decorated, bool resizable, bool maximized, bool fullscreen,
                           bool minimized, bool captured) noexcept {
    return !decorated && resizable && !maximized && !fullscreen && !minimized && !captured;
}

int EditorResizeHit(float x, float y, float width, float height) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
        width <= 0.F || height <= 0.F || x < 0.F || y < 0.F || x >= width || y >= height) return 0;
    const float border=std::min({kEditorResizeBorder,width*.25F,height*.25F});
    const float corner=std::min({kEditorResizeCorner,width*.25F,height*.25F});
    // Reserve a larger, visible bottom-right corner; the title bar keeps its controls.
    if (x >= width-corner && y >= height-corner) return ResizeRight|ResizeBottom;
    const int horizontal=x<border ? ResizeLeft : x>=width-border ? ResizeRight : 0;
    const int vertical=y<border ? ResizeTop : y>=height-border ? ResizeBottom : 0;
    return horizontal|vertical;
}

EditorWindowBounds FitEditorWindow(EditorWindowBounds requested, EditorWindowBounds workArea) noexcept {
    if (workArea.width<=0 || workArea.height<=0) return requested;
    requested.width=std::clamp(requested.width,std::min(kEditorMinWindowWidth,workArea.width),workArea.width);
    requested.height=std::clamp(requested.height,std::min(kEditorMinWindowHeight,workArea.height),workArea.height);
    requested.x=std::clamp(requested.x,workArea.x,workArea.x+workArea.width-requested.width);
    requested.y=std::clamp(requested.y,workArea.y,workArea.y+workArea.height-requested.height);
    return requested;
}

EditorWindowBounds ResizeEditorWindow(EditorWindowBounds start, int edges, int dx, int dy) noexcept {
    EditorWindowBounds result=start;
    if (edges&ResizeLeft) {
        result.width=std::max(kEditorMinWindowWidth,start.width-dx);
        result.x=start.x+start.width-result.width;
    } else if (edges&ResizeRight) result.width=std::max(kEditorMinWindowWidth,start.width+dx);
    if (edges&ResizeTop) {
        result.height=std::max(kEditorMinWindowHeight,start.height-dy);
        result.y=start.y+start.height-result.height;
    } else if (edges&ResizeBottom) result.height=std::max(kEditorMinWindowHeight,start.height+dy);
    return result;
}
}
