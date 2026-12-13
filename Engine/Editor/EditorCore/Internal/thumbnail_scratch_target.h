// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include "gl_system_headers.h"

namespace AE::Editor::Detail {

/// Builds or resizes the scratch attachments shared by material and mesh previews.
/// The caller saves and restores the current GL state around the entire preview.
template <typename GlState>
[[nodiscard]] bool EnsureThumbnailScratchTarget(GlState& gl, const int width, const int height,
                                                const bool supersample) noexcept {
    if (gl.scratchFramebuffer == 0U) {
        GLuint framebuffer = 0U;
        GLuint depth = 0U;
        gl.table.glGenFramebuffers(1, &framebuffer);
        gl.table.glGenRenderbuffers(1, &depth);
        if (framebuffer != 0U && depth != 0U) {
            gl.table.glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            gl.table.glBindRenderbuffer(GL_RENDERBUFFER, depth);
            gl.table.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        }
        if (framebuffer == 0U || depth == 0U || glGetError() != GL_NO_ERROR) {
            // Do not publish half of the pair: a later preview must be able to retry.
            if (depth != 0U) gl.table.glDeleteRenderbuffers(1, &depth);
            if (framebuffer != 0U) gl.table.glDeleteFramebuffers(1, &framebuffer);
            return false;
        }
        gl.scratchFramebuffer = framebuffer;
        gl.scratchDepthRenderbuffer = depth;
    }

    if (supersample && gl.resolveFramebuffer == 0U) {
        GLuint framebuffer = 0U;
        GLuint color = 0U;
        gl.table.glGenFramebuffers(1, &framebuffer);
        glGenTextures(1, &color);
        if (framebuffer == 0U || color == 0U || glGetError() != GL_NO_ERROR) {
            if (color != 0U) glDeleteTextures(1, &color);
            if (framebuffer != 0U) gl.table.glDeleteFramebuffers(1, &framebuffer);
            return false;
        }
        gl.resolveFramebuffer = framebuffer;
        gl.scratchColorTexture = color;
    }

    if (gl.scratchWidth != width || gl.scratchHeight != height) {
        gl.table.glBindRenderbuffer(GL_RENDERBUFFER, gl.scratchDepthRenderbuffer);
        gl.table.glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        if (glGetError() != GL_NO_ERROR) {
            gl.scratchWidth = gl.scratchHeight = 0;
            return false;
        }
        gl.scratchWidth = width;
        gl.scratchHeight = height;
    }

    // A non-supersampled preview can use the same dimensions without allocating a color buffer.
    if (supersample && (gl.scratchColorWidth != width || gl.scratchColorHeight != height)) {
        glBindTexture(GL_TEXTURE_2D, gl.scratchColorTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        if (glGetError() != GL_NO_ERROR) {
            gl.scratchColorWidth = gl.scratchColorHeight = 0;
            return false;
        }
        gl.scratchColorWidth = width;
        gl.scratchColorHeight = height;
    }
    return true;
}

} // namespace AE::Editor::Detail
