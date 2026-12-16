#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Offscreen GLES regressions for actual Android viewport and shadow shaders."""

import ctypes as c
import os
from pathlib import Path
import re
import unittest
from unittest.mock import patch

from compile_shaders import rewrite_for_dialect

VIEWPORT = Path(__file__).resolve().parents[1] / "App/Internal/editor/viewports"
BUILTINS = Path(__file__).resolve().parents[1] / "Runtime/RHI/Shader/built_in"
PTR, INT, UINT, FLOAT, STRING = c.c_void_p, c.c_int, c.c_uint, c.c_float, c.c_char_p


def function(lib, name, result, *args):
    fn = getattr(lib, name)
    fn.restype, fn.argtypes = result, args
    return fn


def ints(*values):
    return (INT * len(values))(*values)


class ViewportDepthGlesTest(unittest.TestCase):
    def setUp(self):
        try:
            egl, self.gl = c.CDLL("libEGL.so.1"), c.CDLL("libGLESv2.so.2")
        except OSError as exc:
            self.skipTest(f"EGL and GLES are required: {exc}")
        # Use a surfaceless EGL display on a headless host; the framebuffer itself is a pbuffer.
        with patch.dict(os.environ, EGL_PLATFORM=os.environ.get("EGL_PLATFORM", "surfaceless")):
            display = function(egl, "eglGetDisplay", PTR, PTR)(None)
            if not display or not function(egl, "eglInitialize", UINT, PTR, PTR, PTR)(display, None, None):
                self.skipTest("No usable EGL display")
        self.addCleanup(function(egl, "eglTerminate", UINT, PTR), display)
        self.assertTrue(function(egl, "eglBindAPI", UINT, UINT)(0x30A0))  # EGL_OPENGL_ES_API
        config, count = PTR(), INT()
        # PBUFFER_BIT, OPENGL_ES3_BIT, and exactly or at least 8 bits/channel including alpha.
        attrs = ints(0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038)
        self.assertTrue(function(egl, "eglChooseConfig", UINT, PTR, PTR, PTR, INT, PTR)(
            display, attrs, c.byref(config), 1, c.byref(count)))
        if not count.value:
            self.skipTest("No RGBA8 GLES3 pbuffer configuration")
        surface = function(egl, "eglCreatePbufferSurface", PTR, PTR, PTR, PTR)(
            display, config, ints(0x3057, 1, 0x3056, 1, 0x3038))
        self.assertTrue(surface)
        self.addCleanup(function(egl, "eglDestroySurface", UINT, PTR, PTR), display, surface)
        context = function(egl, "eglCreateContext", PTR, PTR, PTR, PTR, PTR)(
            display, config, None, ints(0x3098, 3, 0x3038))
        self.assertTrue(context)
        self.addCleanup(function(egl, "eglDestroyContext", UINT, PTR, PTR), display, context)
        make_current = function(egl, "eglMakeCurrent", UINT, PTR, PTR, PTR, PTR)
        self.assertTrue(make_current(display, surface, surface, context))
        self.addCleanup(make_current, display, None, None, None)

    def compile_program(self, vertex, fragment):
        gl = self.gl
        program = gl.glCreateProgram()
        for kind, source in ((0x8B31, vertex), (0x8B30, fragment)):
            shader = gl.glCreateShader(kind)
            data = STRING(source.encode())
            gl.glShaderSource(shader, 1, c.byref(data), None)
            gl.glCompileShader(shader)
            ok, log = INT(), c.create_string_buffer(4096)
            gl.glGetShaderiv(shader, 0x8B81, c.byref(ok))
            gl.glGetShaderInfoLog(shader, len(log), None, log)
            self.assertTrue(ok.value, log.value)
            gl.glAttachShader(program, shader)
            gl.glDeleteShader(shader)
        gl.glLinkProgram(program)
        gl.glGetProgramiv(program, 0x8B82, c.byref(ok))
        gl.glGetProgramInfoLog(program, len(log), None, log)
        self.assertTrue(ok.value, log.value)
        return program

    def test_unshaded_material_graph_reaches_mesh_on_gles30(self):
        gl = self.gl
        version = function(gl, "glGetString", STRING, UINT)(0x1F02)
        if not version or not version.startswith(b"OpenGL ES 3.0 "):
            self.skipTest(f"Strict GLES 3.0 required; got {version!r}")
        source = (BUILTINS / "lit_shadowed_3d.glsl").read_text(encoding="utf-8")
        embedded = (BUILTINS.parent / "Internal/built_in_shaders.cpp").read_text(encoding="utf-8")
        match = re.search(r'kLitShadowed3DSource[^\n]*R"GLSLSRC\((.*?)\)GLSLSRC"', embedded, re.S)
        self.assertIsNotNone(match)
        self.assertEqual(source, match[1], "Android's embedded shader must match the checked-in source")
        graph = """
#define AE_GRAPH_BLEND_MODE 0
#define AE_GRAPH_UNLIT 0
uniform float uGraphTime;
vec3 aeCameraPosition, aeObjectPosition, aeObjectVertex, aeTangentView;
struct AeMaterialSurface {vec3 baseColor; vec3 emissive; float metallic; float roughness; float ambientOcclusion; float opacity;};
AeMaterialSurface EvaluateMaterialGraph(vec2 uv, vec3 n, vec3 v, vec3 w, float t) {
    return AeMaterialSurface(vec3(.25,.75,.5), vec3(0), 0., .5, 1., .5);
}
"""
        self.assertIn("// AE_MATERIAL_GRAPH_DECLARATIONS", source)
        source = source.replace("// AE_MATERIAL_GRAPH_DECLARATIONS", graph)
        positions = (FLOAT * 9)(-1, -1, 0, 3, -1, 0, -1, 3, 0)
        buffer, texture = UINT(), UINT()
        gl.glGenBuffers(1, c.byref(buffer))
        self.addCleanup(gl.glDeleteBuffers, 1, c.byref(buffer))
        gl.glBindBuffer(0x8892, buffer)
        gl.glBufferData(0x8892, c.c_ssize_t(c.sizeof(positions)), positions, 0x88E4)
        gl.glVertexAttribPointer(0, 3, 0x1406, 0, 0, None)
        gl.glEnableVertexAttribArray(0)
        gl.glVertexAttrib3f(1, FLOAT(0), FLOAT(0), FLOAT(1))
        gl.glVertexAttrib4f(3, FLOAT(1), FLOAT(0), FLOAT(0), FLOAT(1))
        gl.glGenTextures(1, c.byref(texture))
        self.addCleanup(gl.glDeleteTextures, 1, c.byref(texture))
        gl.glBindTexture(0x0DE1, texture)
        for param in (0x2800, 0x2801):
            gl.glTexParameteri(0x0DE1, param, 0x2600)
        white = (c.c_ubyte * 4)(255, 255, 255, 255)
        gl.glTexImage2D(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, white)
        gl.glViewport(0, 0, 1, 1)
        gl.glDisable(0x0BD0)  # GL_DITHER
        identity = (FLOAT * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)

        for profile in ("AE_COMPATIBILITY", "AE_MOBILE_PROFILE"):
            with self.subTest(profile=profile):
                defs = {"AE_MOBILE": 1, profile: 1, "AE_MATERIAL_GRAPH": 1}
                program = self.compile_program(rewrite_for_dialect(source, "vert", "gles3", defs),
                                               rewrite_for_dialect(source, "frag", "gles3", defs))
                self.addCleanup(gl.glDeleteProgram, program)
                gl.glUseProgram(program)
                uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
                count = INT()
                gl.glGetProgramiv(program, 0x8B86, c.byref(count))  # GL_ACTIVE_UNIFORMS
                unit = 0
                for index in range(count.value):
                    name, size, kind = c.create_string_buffer(128), INT(), UINT()
                    gl.glGetActiveUniform(program, index, len(name), None, c.byref(size), c.byref(kind), name)
                    if kind.value not in (0x8B5E, 0x8B60, 0x8B62, 0x8DC1, 0x8DC4, 0x8DC5, 0x8DCA, 0x8DD2):
                        continue
                    # Reserve distinct texture units so inactive branches with mixed sampler types
                    # cannot make a legal draw fail program validation.
                    for slot in range(unit, unit + size.value):
                        gl.glActiveTexture(0x84C0 + slot)
                        gl.glBindTexture(0x0DE1, texture)
                    gl.glUniform1iv(gl.glGetUniformLocation(program, name.value), size.value,
                                    ints(*range(unit, unit + size.value)))
                    unit += size.value
                for matrix in ("uModel", "uNormalMatrix", "uViewProjection"):
                    gl.glUniformMatrix4fv(uniform(matrix), 1, 0, identity)
                gl.glUniform3f(uniform("uAlbedoColor"), FLOAT(1), FLOAT(1), FLOAT(1))
                for scalar in ("uSurfaceOpacity", "uAlbedoAlpha"):
                    gl.glUniform1f(uniform(scalar), FLOAT(1))
                gl.glUniform1i(uniform("uUnshaded"), 1)
                for mode, expected in ((0, (64, 191, 128, 128)), (1, (255, 255, 255, 255))):
                    gl.glUniform1i(uniform("uShadingMode"), mode)
                    gl.glClear(0x4000)
                    gl.glDrawArrays(4, 0, 3)
                    rgba = (c.c_ubyte * 4)()
                    gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, rgba)
                    self.assertEqual(gl.glGetError(), 0)
                    for observed, target in zip(rgba, expected):
                        self.assertAlmostEqual(observed, target, delta=1)

    def test_tone_mapping_keeps_vfx_coverage_without_opaque_depth(self):
        gl = self.gl
        source = (BUILTINS / "fullscreen_quad.glsl").read_text(encoding="utf-8")
        vao = UINT()
        gl.glGenVertexArrays(1, c.byref(vao))
        self.addCleanup(gl.glDeleteVertexArrays, 1, c.byref(vao))
        gl.glBindVertexArray(vao)
        textures = (UINT * 2)()
        gl.glGenTextures(2, textures)
        self.addCleanup(gl.glDeleteTextures, 2, textures)
        gl.glViewport(0, 0, 1, 1)
        gl.glDisable(0x0BD0)  # GL_DITHER

        def upload(unit, rgba):
            gl.glActiveTexture(0x84C0 + unit)
            gl.glBindTexture(0x0DE1, textures[unit])
            for parameter in (0x2800, 0x2801):
                gl.glTexParameteri(0x0DE1, parameter, 0x2600)  # GL_NEAREST
            data = (c.c_ubyte * 4)(*rgba)
            gl.glTexImage2D(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, data)

        for profile in ("AE_COMPATIBILITY", "AE_MOBILE_PROFILE", ""):
            for lean in (False, True):
                with self.subTest(profile=profile or "Forward+", lean=lean):
                    defs = {"AE_MOBILE": 1, **({profile: 1} if profile else {}),
                            **({"AE_TM_LEAN": 1} if lean else {})}
                    program = self.compile_program(rewrite_for_dialect(source, "vert", "gles3", defs),
                                                   rewrite_for_dialect(source, "frag", "gles3", defs))
                    gl.glUseProgram(program)
                    uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
                    gl.glUniform1i(uniform("uSourceTexture"), 0)
                    gl.glUniform1i(uniform("uSceneDepthTexture"), 1)
                    gl.glUniform1i(uniform("uWriteCoverageAlpha"), 1)

                    def alpha(vfx, coverage, depth):
                        upload(0, (245, 12, 190, coverage))
                        upload(1, (depth, 0, 0, 255))
                        gl.glUniform1i(uniform("uUseVfxCoverageAlpha"), vfx)
                        gl.glDrawArrays(4, 0, 3)
                        pixels = (c.c_ubyte * 4)()
                        gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, pixels)
                        self.assertEqual(gl.glGetError(), 0)
                        return pixels[3]

                    self.assertEqual(alpha(0, 128, 255), 0)  # No accidental background coverage.
                    self.assertEqual(alpha(1, 0, 255), 0)    # Empty viewport still transparent.
                    self.assertAlmostEqual(alpha(1, 128, 255), 128, delta=1)
                    self.assertEqual(alpha(1, 0, 128), 255)  # Opaque mesh still fully covered.
                    gl.glDeleteProgram(program)

    def test_distant_geometry_remains_distinct_from_neighbors_and_clear(self):
        gl = self.gl
        header = "#version 300 es\nprecision highp float;\nprecision highp int;\n"

        def editor_shader(path, name):
            match = re.search(rf'{name} = R"\(#version 330 core\n(.*?)\n\)"',
                              (VIEWPORT / path).read_text(encoding="utf-8"), re.S)
            self.assertIsNotNone(match, name)
            return header + match[1]

        # The ES implementation is the first kHostDepthFragmentShader definition.
        program = self.compile_program(editor_shader("viewport_surface.h", "kFullscreenTriangleVertexShader"),
                                       editor_shader("viewport_scene_interaction.cpp", "kHostDepthFragmentShader"))
        gl.glUseProgram(program)
        uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
        gl.glUniform1i(uniform("uDepth"), 0)
        gl.glUniform2f(uniform("uOutSize"), FLOAT(1), FLOAT(1))
        gl.glUniform3f(uniform("uEye"), FLOAT(0), FLOAT(0), FLOAT(0))
        gl.glUniform3f(uniform("uForward"), FLOAT(0), FLOAT(0), FLOAT(1))
        # Orthographic inverse projection scaling NDC z into world units.
        inv = (FLOAT * 16)(*(1600 if i == 10 else int(i % 5 == 0) for i in range(16)))
        gl.glUniformMatrix4fv(uniform("uInvViewProj"), 1, 0, inv)
        texture = UINT()
        gl.glGenTextures(1, c.byref(texture))
        gl.glBindTexture(0x0DE1, texture)
        for parameter in (0x2800, 0x2801):
            gl.glTexParameteri(0x0DE1, parameter, 0x2600)  # GL_NEAREST
        gl.glDisable(0x0BD0)  # GL_DITHER: compare the packed data bytes, not display colors.
        gl.glViewport(0, 0, 1, 1)
        for z in (0.5, 0.99, 0.999, 0.9998, 0.99995, 0.99999, 1.0):
            with self.subTest(depth=z):
                sample = FLOAT(z)
                # GL_DEPTH_COMPONENT32F / GL_DEPTH_COMPONENT / GL_FLOAT
                gl.glTexImage2D(0x0DE1, 0, 0x8CAC, 1, 1, 0, 0x1902, 0x1406, c.byref(sample))
                gl.glDrawArrays(4, 0, 3)
                rgba = (c.c_ubyte * 4)()
                gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, rgba)
                self.assertEqual(gl.glGetError(), 0)
                distance = max(0, (2 * sample.value - 1) * 1600)
                expected = round(distance * 16777215 / 10000) if z != 1 else 0
                self.assertEqual(rgba[3], 255 if z != 1 else 0)
                self.assertLessEqual(abs(int.from_bytes(bytes(rgba[:3]), "big") - expected), 1)


    def test_shadow_samplers_preserve_close_depth_differences(self):
        gl = self.gl
        shaders = VIEWPORT.parents[3] / "Runtime/RHI/Shader"
        embedded = (shaders / "Internal/built_in_shaders.cpp").read_text(encoding="utf-8")
        header = "#version 300 es\nprecision highp float;\nprecision highp int;\n"
        vertex = header + (
            "void main(){vec2 q=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
            "gl_Position=vec4(q*2.0-1.0,0.0,1.0);}"
        )
        texture = UINT()
        gl.glGenTextures(1, c.byref(texture))
        gl.glBindTexture(0x0DE1, texture)
        for parameter in (0x2800, 0x2801):
            gl.glTexParameteri(0x0DE1, parameter, 0x2600)
        gl.glViewport(0, 0, 1, 1)
        gl.glDisable(0x0BD0)  # Disable dithering for exact binary channel results.
        for filename, symbol, is_lit in (
            ("lit_shadowed_3d.glsl", "kLitShadowed3DSource", True),
            ("fullscreen_quad.glsl", "kFullscreenQuadSource", False),
        ):
            mirror = re.search(rf'{symbol} = R"GLSLSRC\((.*?)\n\)GLSLSRC"', embedded, re.S)
            self.assertIsNotNone(mirror)
            for label, source in (
                (filename, (shaders / "built_in" / filename).read_text(encoding="utf-8")),
                (symbol, mirror[1]),
            ):
                with self.subTest(shader=label):
                    rewritten = rewrite_for_dialect(source, "frag", "gles3", {"AE_MOBILE": 1})
                    decl = re.findall(r"(?m)^uniform highp sampler2D uShadow(?:MapTexture(?:s\[3\])?|AtlasTexture);",
                                      rewritten)
                    self.assertEqual(len(decl), 3 if is_lit else 1)
                    name = "SampleCascadeDepth" if is_lit else "SampleVolumetricShadowDepth"
                    sample = re.search(rf"(?s)float {name}\([^)]*\) \{{.*?\n\}}", rewritten)
                    self.assertIsNotNone(sample)
                    cascade = f"{name}(2,vec2(.5))"
                    legacy = "texture(uShadowMapTexture,vec2(.5)).r" if is_lit else cascade
                    atlas = "texture(uShadowAtlasTexture,vec2(.5)).r" if is_lit else cascade
                    fragment = (header + "\n".join(decl) + "\n" + sample[0] +
                                "uniform float probe; out vec4 f; void main(){" +
                                f"f=vec4(float({cascade}>probe),float({legacy}>probe),"
                                f"float({atlas}>probe),1.0);}}")
                    program = self.compile_program(vertex, fragment)
                    self.addCleanup(gl.glDeleteProgram, program)
                    gl.glUseProgram(program)
                    probe = gl.glGetUniformLocation(program, b"probe")
                    for z in (.2001, .2002, .2003, .5001, .5002, .5003, .9981, .9982, .9983):
                        depth = FLOAT(z)
                        gl.glTexImage2D(0x0DE1, 0, 0x8CAC, 1, 1, 0, 0x1902, 0x1406, c.byref(depth))
                        for offset in (-.00003, .00003):
                            gl.glUniform1f(probe, FLOAT(z + offset))
                            gl.glDrawArrays(4, 0, 3)
                            result = (c.c_ubyte * 4)()
                            gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, result)
                            self.assertEqual(gl.glGetError(), 0)
                            self.assertEqual(tuple(result[:3]), (255 if offset < 0 else 0,) * 3)


if __name__ == "__main__":
    unittest.main()
