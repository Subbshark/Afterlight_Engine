// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#define GL_SILENCE_DEPRECATION
#import <AppKit/AppKit.h>
#include <stdio.h>

int main(void) {
    @autoreleasepool {
        // Ask AppKit directly, without loading GLFW, Afterlight or game assets.
        // 77 means this host cannot supply the accelerated pixel format, not
        // that an Afterlight window, framebuffer or shader passed.
        const NSOpenGLPixelFormatAttribute attributes[] = {
            NSOpenGLPFAAccelerated, NSOpenGLPFAClosestPolicy,
            NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion4_1Core,
            NSOpenGLPFADoubleBuffer, NSOpenGLPFAColorSize, 24,
            NSOpenGLPFAAlphaSize, 8, NSOpenGLPFADepthSize, 24,
            NSOpenGLPFAStencilSize, 8, 0
        };
        NSOpenGLPixelFormat *format =
            [[NSOpenGLPixelFormat alloc] initWithAttributes:attributes];
        if (format == nil) {
            puts("AE_MAC_HOST_GL41_PIXEL_FORMAT_UNAVAILABLE");
            return 77;
        }
        puts("AE_MAC_HOST_GL41_PIXEL_FORMAT_AVAILABLE");
        return 0;
    }
}
