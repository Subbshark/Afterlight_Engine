// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

// Shared GL declarations. On macOS, the Khronos core header vendored for PRISM provides the
// optional function-pointer types missing from Apple's 4.1 headers; it does not load or link
// those APIs. Direct calls must remain within the platform baseline.
#if defined(__ANDROID__)
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#elif defined(__APPLE__)
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#undef GL_GLEXT_PROTOTYPES
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif
