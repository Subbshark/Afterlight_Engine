#!/usr/bin/env python3
# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Offscreen GLES regressions for actual Android viewport and shadow shaders."""

import ctypes as c
import math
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

    def embedded_lit_source(self, embedded):
        match = re.search(r'kLitShadowed3DBytes = JoinShaderParts\(R"GLSLSRC\((.*?)\)GLSLSRC", '
                          r'R"GLSLSRC\((.*?)\)GLSLSRC"\);', embedded, re.S)
        self.assertIsNotNone(match)
        for part in match.groups():
            self.assertLess(len(part.encode("utf-8")), 65536)
        return "".join(match.groups())

    def mesh_shader_source(self):
        gl = self.gl
        version = function(gl, "glGetString", STRING, UINT)(0x1F02)
        if not version or not version.startswith(b"OpenGL ES 3.0 "):
            self.skipTest(f"Strict GLES 3.0 required; got {version!r}")
        source = (BUILTINS / "lit_shadowed_3d.glsl").read_text(encoding="utf-8")
        embedded = (BUILTINS.parent / "Internal/built_in_shaders.cpp").read_text(encoding="utf-8")
        self.assertEqual(source, self.embedded_lit_source(embedded),
                         "Android's embedded shader must match the checked-in source")
        return source

    def bind_mesh_triangle(self):
        gl = self.gl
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
        return texture

    def use_mesh_program(self, source, defs, texture):
        gl = self.gl
        identity = (FLOAT * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)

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
        return uniform, unit

    def test_unshaded_material_graph_reaches_mesh_on_gles30(self):
        gl = self.gl
        source = self.mesh_shader_source()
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
        texture = self.bind_mesh_triangle()
        for profile in ("AE_COMPATIBILITY", "AE_MOBILE_PROFILE"):
            with self.subTest(profile=profile):
                defs = {"AE_MOBILE": 1, profile: 1, "AE_MATERIAL_GRAPH": 1}
                uniform, _ = self.use_mesh_program(source, defs, texture)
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

    def test_default_directional_matches_regular_lit_on_gles30(self):
        gl = self.gl
        source = self.mesh_shader_source()
        texture = self.bind_mesh_triangle()

        def render(profile, variant=None, instanced=False, paired=False):
            defs = {"AE_MOBILE": 1, profile: 1, "AE_EARLY_Z": 1}
            if variant:
                defs[variant] = 1
                if paired:
                    defs["AE_SECOND_DIRECTIONAL"] = 1
            if instanced:
                defs["AE_INSTANCED_UBO"] = 1
            uniform, samplers = self.use_mesh_program(source, defs, texture)
            for name in ("Albedo", "Normal", "MetallicRoughness", "Occlusion", "Emissive"):
                gl.glUniform4f(uniform("u" + name + "MapControl"), FLOAT(0), FLOAT(0), FLOAT(1), FLOAT(0))
            if instanced:
                matrix = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
                # Only the final model intersects the viewport. An incorrect stride,
                # instance ID or truncated draw must not pass by rendering slot zero.
                offscreen = matrix.copy()
                offscreen[12] = 10
                block = (FLOAT * 1024)(*(offscreen * 31 + matrix * 33))
                buffer = UINT()
                gl.glGenBuffers(1, c.byref(buffer))
                self.addCleanup(gl.glDeleteBuffers, 1, c.byref(buffer))
                gl.glBindBuffer(0x8A11, buffer)
                gl.glBufferData(0x8A11, c.c_ssize_t(c.sizeof(block)), block, 0x88E4)
                gl.glBindBufferBase(0x8A11, 0, buffer)
            gl.glUniform3f(uniform("uViewPosition"), FLOAT(0), FLOAT(0), FLOAT(2))
            gl.glUniform3f(uniform("uCameraForward"), FLOAT(0), FLOAT(0), FLOAT(-1))
            gl.glUniform3f(uniform("uAlbedoColor"), FLOAT(.64), FLOAT(.67), FLOAT(.7))
            gl.glUniform3f(uniform("uAmbientColor"), FLOAT(.25), FLOAT(.25), FLOAT(.25))
            gl.glUniform1i(uniform("uAmbientSource"), 1)
            gl.glUniform1f(uniform("uRoughness"), FLOAT(.5))
            gl.glUniform1f(uniform("uDielectricSpecular"), FLOAT(.5))
            gl.glUniform1i(uniform("uMeshRenderLayers"), 1)
            gl.glUniform3f(uniform("uLights[0].direction"), FLOAT(-.45), FLOAT(-.7), FLOAT(-.6))
            gl.glUniform3f(uniform("uLights[0].color"), FLOAT(1), FLOAT(.98), FLOAT(.94))
            gl.glUniform1f(uniform("uLights[0].intensity"), FLOAT(2.5))
            gl.glUniform1f(uniform("uLights[0].specular"), FLOAT(1))
            gl.glUniform3f(uniform("uLights[1].direction"), FLOAT(0), FLOAT(0), FLOAT(-1))
            gl.glUniform3f(uniform("uLights[1].color"), FLOAT(0), FLOAT(.5), FLOAT(.1))
            gl.glUniform1i(uniform("uLights[1].cullMask"), 1)
            gl.glUniform1f(uniform("uLights[1].intensity"), FLOAT(1.5))
            pixels = []
            # Retain slot zero when switching the light off. The CPU sends -1 for an empty list.
            cases = ((1, 1, 0, 0), (-1, 1, 0, 0), (1, 2, 0, 0),
                     (1, 1, 3, 0), (1, 1, 4, 0), (1, 1, 0, 1), (2, 1, 0, 0))
            if paired:
                gl.glUniform3f(uniform("uLights[1].direction"), FLOAT(.6), FLOAT(.4), FLOAT(-.8))
                gl.glUniform3f(uniform("uLights[1].color"), FLOAT(.1), FLOAT(.7), FLOAT(.24))
                gl.glUniform1f(uniform("uLights[1].intensity"), FLOAT(1.5))
                gl.glUniform1i(uniform("uLights[1].cullMask"), 1)
                cases = ((2, 1, 0, 0), (2, 2, 0, 0), (2, 1, 0, 1))
            for lights, mask, mode, ortho in cases:
                gl.glUniform1i(uniform("uActiveLightCount"), lights)
                gl.glUniform1i(uniform("uLights[0].cullMask"), mask)
                gl.glUniform1i(uniform("uShadingMode"), mode)
                gl.glUniform1i(uniform("uOrthographic"), ortho)
                gl.glClear(0x4000)
                if instanced:
                    gl.glDrawArraysInstanced(4, 0, 3, 31)
                    empty = (c.c_ubyte * 4)()
                    gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, empty)
                    self.assertEqual(tuple(empty), (0, 0, 0, 0))
                    gl.glDrawArraysInstanced(4, 0, 3, 32)
                else:
                    gl.glDrawArrays(4, 0, 3)
                rgba = (c.c_ubyte * 4)()
                gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, rgba)
                self.assertEqual(gl.glGetError(), 0)
                pixels.append(tuple(rgba))
            return pixels, samplers

        for profile in ("AE_COMPATIBILITY", "AE_MOBILE_PROFILE"):
            with self.subTest(profile=profile):
                regular, full_units = render(profile)
                optimized, reduced_units = render(profile, "AE_DEFAULT_DIRECTIONAL")
                ambient, ambient_units = render(profile, "AE_PREVIEW_AMBIENT")
                multi, multi_units = render(profile, "AE_PREVIEW_UNTEXTURED")
                instances, _ = render(profile, instanced=True)
                self.assertLess(ambient_units, full_units)
                self.assertLess(multi_units, full_units)
                self.assertNotEqual(regular[0], regular[-1])
                pair, pair_units = render(profile, paired=True)
                fast_pair, fast_units = render(profile, "AE_DEFAULT_DIRECTIONAL", paired=True)
                instanced_pair, _ = render(profile, "AE_DEFAULT_DIRECTIONAL", instanced=True, paired=True)
                self.assertLess(fast_units, pair_units)
                self.assertNotEqual(pair[0], regular[0])
                self.assertNotEqual(pair[0], pair[1])
                self.assertEqual(pair, fast_pair)
                self.assertEqual(pair, instanced_pair)
                self.assertLess(reduced_units, full_units)
                self.assertNotEqual(regular[0], regular[1])
                self.assertEqual(regular[1], regular[2])
                comparisons = [(ambient[1], regular[1]), *zip(optimized[:-1], regular[:-1]),
                               *zip(multi, regular), *zip(instances, regular)]
                for observed, expected in comparisons:
                    for channel, reference in zip(observed, expected):
                        self.assertAlmostEqual(channel, reference, delta=1)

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

        lean_pixels = []
        for profile in ("AE_COMPATIBILITY", "AE_MOBILE_PROFILE", ""):
            variants = ("full", "lean", "simple") if profile == "AE_MOBILE_PROFILE" else ("full", "lean")
            for variant in variants:
                with self.subTest(profile=profile or "Forward+", variant=variant):
                    defs = {"AE_MOBILE": 1, **({profile: 1} if profile else {}),
                            **({"AE_TM_LEAN": 1} if variant != "full" else {}),
                            **({"AE_TM_SIMPLE": 1} if variant == "simple" else {})}
                    program = self.compile_program(rewrite_for_dialect(source, "vert", "gles3", defs),
                                                   rewrite_for_dialect(source, "frag", "gles3", defs))
                    gl.glUseProgram(program)
                    uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
                    gl.glUniform1i(uniform("uSourceTexture"), 0)
                    gl.glUniform1i(uniform("uSceneDepthTexture"), 1)
                    gl.glUniform1i(uniform("uWriteCoverageAlpha"), 1)
                    if variant == "simple":
                        for name in ("uSsrTexture", "uBloomTexture", "uSsaoTexture", "uContactShadowTexture"):
                            self.assertEqual(uniform(name), -1, name)
                    results = []

                    def alpha(vfx, coverage, depth):
                        upload(0, (245, 12, 190, coverage))
                        upload(1, (depth, 0, 0, 255))
                        gl.glUniform1i(uniform("uUseVfxCoverageAlpha"), vfx)
                        gl.glDrawArrays(4, 0, 3)
                        pixels = (c.c_ubyte * 4)()
                        gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, pixels)
                        self.assertEqual(gl.glGetError(), 0)
                        results.append(bytes(pixels))
                        return pixels[3]

                    self.assertEqual(alpha(0, 128, 255), 0)  # No accidental background coverage.
                    self.assertEqual(alpha(1, 0, 255), 0)    # Empty viewport still transparent.
                    self.assertAlmostEqual(alpha(1, 128, 255), 128, delta=1)
                    self.assertEqual(alpha(1, 0, 128), 255)  # Opaque mesh still fully covered.
                    if profile == "AE_MOBILE_PROFILE":
                        gl.glUniform1i(uniform("uToneMappingMethod"), 2)
                        gl.glUniform1i(uniform("uEncodeSrgbOutput"), 1)
                        gl.glUniform1i(uniform("uDitheringEnabled"), 1)
                        gl.glUniform1f(uniform("uExposure"), FLOAT(1.4))
                        self.assertEqual(alpha(0, 255, 128), 255)
                        gl.glUniform1i(uniform("uFastApproximateAA"), 1)
                        gl.glUniform1i(uniform("uScreenSpaceAAQuality"), 1)
                        gl.glUniform1f(uniform("uFxaaTexelX"), FLOAT(1.0))
                        gl.glUniform1f(uniform("uFxaaTexelY"), FLOAT(1.0))
                        gl.glUniform1f(uniform("uSharpeningAmount"), FLOAT(0.25))
                        self.assertEqual(alpha(1, 128, 128), 255)
                        if variant == "lean":
                            lean_pixels = results
                        if variant == "simple":
                            self.assertEqual(results, lean_pixels)
                    gl.glDeleteProgram(program)

    def test_mobile_tone_mapper_parity_on_covered_edges(self):
        gl = self.gl
        version = function(gl, "glGetString", STRING, UINT)(0x1F02)
        if not version or not version.startswith(b"OpenGL ES 3.0 "):
            self.skipTest(f"Strict GLES 3.0 required; got {version!r}")
        source = (BUILTINS / "fullscreen_quad.glsl").read_text(encoding="utf-8")
        embedded = (BUILTINS.parent / "Internal/built_in_shaders.cpp").read_text(encoding="utf-8")
        match = re.search(r'kFullscreenQuadSource[^\n]*R"GLSLSRC\((.*?)\)GLSLSRC"', embedded, re.S)
        self.assertIsNotNone(match)
        self.assertEqual(source, match[1], "GLES must test the shader actually shipped in the editor")

        size = 8
        textures, vao, fbo = (UINT * 3)(), UINT(), UINT()
        gl.glGenTextures(3, textures)
        self.addCleanup(gl.glDeleteTextures, 3, textures)
        gl.glGenVertexArrays(1, c.byref(vao))
        self.addCleanup(gl.glDeleteVertexArrays, 1, c.byref(vao))
        gl.glGenFramebuffers(1, c.byref(fbo))
        self.addCleanup(gl.glDeleteFramebuffers, 1, c.byref(fbo))
        gl.glBindVertexArray(vao)
        gl.glBindFramebuffer(0x8D40, fbo)
        gl.glViewport(0, 0, size, size)
        gl.glDisable(0x0BD0)  # Deterministic RGBA8 quantization.

        def upload(unit, rgba):
            gl.glActiveTexture(0x84C0 + unit)
            gl.glBindTexture(0x0DE1, textures[unit])
            for parameter in (0x2800, 0x2801):
                gl.glTexParameteri(0x0DE1, parameter, 0x2601)  # GL_LINEAR
            for parameter in (0x2802, 0x2803):
                gl.glTexParameteri(0x0DE1, parameter, 0x812F)  # GL_CLAMP_TO_EDGE
            data = None if rgba is None else (c.c_ubyte * len(rgba))(*rgba)
            gl.glTexImage2D(0x0DE1, 0, 0x8058, size, size, 0, 0x1908, 0x1401, data)

        colors = [v for y in range(size) for x in range(size)
                  for v in ((224, 152, 76, 255) if 2 * x >= y + 3 else (13, 26, 47, 255))]
        upload(0, colors)
        upload(1, (96, 0, 0, 255) * (size * size))
        upload(2, None)
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, textures[2], 0)
        self.assertEqual(gl.glCheckFramebufferStatus(0x8D40), 0x8CD5)  # GL_FRAMEBUFFER_COMPLETE

        parity = {}
        for variant in ("lean", "simple"):
            defs = {"AE_MOBILE": 1, "AE_MOBILE_PROFILE": 1, "AE_TM_LEAN": 1,
                    **({"AE_TM_SIMPLE": 1} if variant == "simple" else {})}
            program = self.compile_program(rewrite_for_dialect(source, "vert", "gles3", defs),
                                           rewrite_for_dialect(source, "frag", "gles3", defs))
            self.addCleanup(gl.glDeleteProgram, program)
            gl.glUseProgram(program)
            uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
            for name, value in (("uSourceTexture", 0), ("uSceneDepthTexture", 1),
                                ("uWriteCoverageAlpha", 1), ("uEncodeSrgbOutput", 1),
                                ("uScreenSpaceAAQuality", 1)):
                gl.glUniform1i(uniform(name), value)
            for name, value in (("uFxaaTexelX", 1 / size), ("uFxaaTexelY", 1 / size),
                                ("uExposure", 1.6)):
                gl.glUniform1f(uniform(name), FLOAT(value))
            for mode in (0, 1, 2):  # Linear clamp, ACES, Soft Filmic.
                gl.glUniform1i(uniform("uToneMappingMethod"), mode)
                for aa in (0, 1):
                    with self.subTest(variant=variant, mode=mode, fxaa=aa):
                        gl.glUniform1i(uniform("uFastApproximateAA"), aa)
                        gl.glDrawArrays(4, 0, 3)
                        pixels = (c.c_ubyte * (size * size * 4))()
                        gl.glReadPixels(0, 0, size, size, 0x1908, 0x1401, pixels)
                        self.assertEqual(gl.glGetError(), 0)
                        self.assertEqual(bytes(pixels[3::4]), b"\xff" * (size * size))
                        if variant == "lean":
                            parity[mode, aa] = bytes(pixels)
                        else:
                            self.assertLessEqual(max(abs(a - b) for a, b in zip(pixels, parity[mode, aa])), 1)
        self.assertNotEqual(parity[0, 0], parity[1, 0], "ACES selector must change covered pixels")
        self.assertNotEqual(parity[1, 0], parity[2, 0], "ACES must not silently become Soft Filmic")
        self.assertNotEqual(parity[1, 0], parity[1, 1], "The diagonal edge must actually exercise FXAA")

    def test_half_resolution_ssao_keeps_flat_floor_clean(self):
        gl = self.gl
        version = function(gl, "glGetString", STRING, UINT)(0x1F02)
        if not version or not version.startswith(b"OpenGL ES 3.0 "):
            self.skipTest(f"Strict GLES 3.0 required; got {version!r}")
        source = (BUILTINS / "ssao.glsl").read_text(encoding="utf-8")
        embedded = (BUILTINS.parent / "Internal/built_in_shaders.cpp").read_text(encoding="utf-8")
        match = re.search(r'kSsaoSource[^\n]*R"GLSLSRC\((.*?)\)GLSLSRC"', embedded, re.S)
        self.assertIsNotNone(match)
        self.assertEqual(source, match[1], "The Android fallback must match the checked-in shader")
        program = self.compile_program(rewrite_for_dialect(source, "vert", "gles3", {"AE_MOBILE": 1}),
                                       rewrite_for_dialect(source, "frag", "gles3", {"AE_MOBILE": 1}))
        self.addCleanup(gl.glDeleteProgram, program)

        out_w, out_h = 81, 49
        w, h = 2 * out_w - 1, 2 * out_h - 1  # Non-aligned depth and AO texel centers.
        near, far = 0.05, 100.0
        sy = 1.5
        sx = sy * h / w
        p22 = -(far + near) / (far - near)
        p23 = -2 * far * near / (far - near)
        projection = (FLOAT * 16)(sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, p22, -1, 0, 0, p23, 0)

        textures, vao, fbo = (UINT * 2)(), UINT(), UINT()
        gl.glGenTextures(2, textures)
        self.addCleanup(gl.glDeleteTextures, 2, textures)
        gl.glGenVertexArrays(1, c.byref(vao))
        self.addCleanup(gl.glDeleteVertexArrays, 1, c.byref(vao))
        gl.glGenFramebuffers(1, c.byref(fbo))
        self.addCleanup(gl.glDeleteFramebuffers, 1, c.byref(fbo))
        gl.glBindVertexArray(vao)
        gl.glBindFramebuffer(0x8D40, fbo)
        gl.glViewport(0, 0, out_w, out_h)
        gl.glDisable(0x0BD0)
        gl.glActiveTexture(0x84C1)
        gl.glBindTexture(0x0DE1, textures[1])
        gl.glTexImage2D(0x0DE1, 0, 0x8058, out_w, out_h, 0, 0x1908, 0x1401, None)
        gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, textures[1], 0)
        self.assertEqual(gl.glCheckFramebufferStatus(0x8D40), 0x8CD5)

        gl.glUseProgram(program)
        uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
        for name, value in (("uDepthTexture", 0), ("uFastReconstruct", 1), ("uSampleCount", 12)):
            gl.glUniform1i(uniform(name), value)
        for name, value in (("uProjA", -p22), ("uProjB", p23), ("uInvProjX", 1 / sx), ("uInvProjY", 1 / sy),
                            ("uDepthNdcScale", 2), ("uDepthNdcBias", -1), ("uIntensity", 1),
                            ("uPower", 1), ("uBias", 0.025), ("uRadius", 0.5)):
            gl.glUniform1f(uniform(name), FLOAT(value))
        gl.glUniformMatrix4fv(uniform("uProjection"), 1, 0, projection)

        # Ray/plane intersection for a receding, perfectly flat floor. A sphere touching that
        # same plane tests that the fix still shades the floor around a real depth occluder.
        ny, nz = 0.82, math.sqrt(1 - 0.82**2)
        distance, radius = 4.1, 0.46
        cy, cz = 0.2 + ny * radius, (-distance - 0.2 * ny) / nz + nz * radius
        sphere_c = cy * cy + cz * cz - radius * radius
        for with_sphere in (False, True):
            depth, hit = [], []
            for row in range(h):
                y = (2 * (row + 0.5) / h - 1) / sy
                for col in range(w):
                    x = (2 * (col + 0.5) / w - 1) / sx
                    floor_t = distance / max(nz - ny * y, 0.001)
                    t = floor_t
                    if with_sphere:
                        a, b = x * x + y * y + 1, y * cy - cz
                        discriminant = b * b - a * sphere_c
                        if discriminant > 0:
                            front = (b - math.sqrt(discriminant)) / a
                            if front > 0:
                                t = min(t, front)
                    hit.append(t < floor_t)
                    depth.append(min((-p22 + p23 / t) * 0.5 + 0.5, 1.0))

            gl.glActiveTexture(0x84C0)
            gl.glBindTexture(0x0DE1, textures[0])
            for param, value in ((0x2800, 0x2600), (0x2801, 0x2600),
                                 (0x2802, 0x812F), (0x2803, 0x812F)):
                gl.glTexParameteri(0x0DE1, param, value)
            pixels = (FLOAT * len(depth))(*depth)
            gl.glTexImage2D(0x0DE1, 0, 0x8CAC, w, h, 0, 0x1902, 0x1406, pixels)
            gl.glDrawArrays(4, 0, 3)
            result = (c.c_ubyte * (4 * out_w * out_h))()
            gl.glReadPixels(0, 0, out_w, out_h, 0x1908, 0x1401, result)
            self.assertEqual(gl.glGetError(), 0)
            receiver = [
                result[(row * out_w + col) * 4]
                for row in range(8, out_h - 6)
                for col in range(5, out_w - 5)
                if not hit[int((row + 0.5) * h / out_h) * w + int((col + 0.5) * w / out_w)]
            ]
            if with_sphere:
                self.assertLess(min(receiver), 240, "Nearby geometry must still occlude the floor")
            else:
                self.assertGreaterEqual(min(receiver), 253, "The empty plane must not occlude itself")

    def editor_shader(self, path, name):
        match = re.search(rf'{name} = R"\(#version 330 core\n(.*?)\n\)"',
                          (VIEWPORT / path).read_text(encoding="utf-8"), re.S)
        self.assertIsNotNone(match, name)
        return "#version 300 es\nprecision highp float;\nprecision highp int;\n" + match[1]

    def test_mobile_line_grid_projects_all_planes_on_gles30(self):
        gl = self.gl
        header = VIEWPORT.parents[3] / "Editor/Viewport/Internal/mobile_grid_shaders.h"
        program = self.compile_program(self.editor_shader(header, "kMobileGridVertex"),
                                       self.editor_shader(header, "kMobileGridFragment"))
        gl.glUseProgram(program)
        size = 65
        fbo, color = UINT(), UINT()
        gl.glGenFramebuffers(1, c.byref(fbo))
        gl.glBindFramebuffer(0x8D40, fbo)
        gl.glGenRenderbuffers(1, c.byref(color))
        gl.glBindRenderbuffer(0x8D41, color)
        gl.glRenderbufferStorage(0x8D41, 0x8058, size, size)
        gl.glFramebufferRenderbuffer(0x8D40, 0x8CE0, 0x8D41, color)
        depth = UINT()
        gl.glGenRenderbuffers(1, c.byref(depth))
        gl.glBindRenderbuffer(0x8D41, depth)
        gl.glRenderbufferStorage(0x8D41, 0x81A6, size, size)
        gl.glFramebufferRenderbuffer(0x8D40, 0x8D00, 0x8D41, depth)
        gl.glEnable(0x0B71)  # GL_DEPTH_TEST
        self.assertEqual(gl.glCheckFramebufferStatus(0x8D40), 0x8CD5)
        gl.glViewport(0, 0, size, size)
        gl.glDisable(0x0BD0)

        def location(name):
            return gl.glGetUniformLocation(program, name.encode())

        def pixel(x, y):
            data = (c.c_ubyte * 4)()
            gl.glReadPixels(x, y, 1, 1, 0x1908, 0x1401, data)
            self.assertEqual(gl.glGetError(), 0)
            return data[:]

        colors = ((1, 0, 0), (0, 1, 0), (0, 0, 1))
        for axis, rgb in zip("XYZ", colors):
            gl.glUniform3f(location("uAxisColor" + axis), *map(FLOAT, rgb))
        gl.glUniform3f(location("uThinColor"), FLOAT(0.5), FLOAT(0.5), FLOAT(0.5))
        gl.glUniform1f(location("uThinIntensity"), FLOAT(0.5))
        gl.glUniform1f(location("uOpacity"), FLOAT(1))
        gl.glUniform1f(location("uFadeStart"), FLOAT(10))
        gl.glUniform1f(location("uFadeEnd"), FLOAT(20))
        gl.glUniform2f(location("uGridLod"), FLOAT(1), FLOAT(0))
        for plane, (u, v) in enumerate(((0, 2), (0, 1), (2, 1))):
            with self.subTest(plane=plane):
                matrix = [0.0] * 16
                matrix[u * 4] = matrix[v * 4 + 1] = 0.25
                matrix[15] = 1.0
                gl.glUniformMatrix4fv(location("uViewProj"), 1, 0, (FLOAT * 16)(*matrix))
                gl.glUniform1f(location("uGridPlane"), FLOAT(plane))
                # The chosen matrix places the grid at window depth 0.5.
                # A nearer object must hide the grid and both world axes.
                for clear_depth in (0.25, 1.0):
                    gl.glDepthMask(1)
                    gl.glClearDepthf(FLOAT(clear_depth))
                    gl.glClear(0x4100)
                    gl.glDepthMask(0)
                    gl.glDrawArraysInstanced(0x0001, 0, 2, 3 * 2 * 257 + 3)
                    if clear_depth < 0.5:
                        for point in ((36, 32), (32, 36), (40, 36)):
                            self.assertEqual(pixel(*point), [0] * 4)
                self.assertEqual(pixel(36, 32), [255 * x for x in colors[u]] + [255])
                self.assertEqual(pixel(32, 36), [255 * x for x in colors[v]] + [255])
                self.assertEqual(pixel(40, 36), [128] * 4)
                self.assertEqual(pixel(36, 36), [0] * 4)

    def test_empty_scene_blit_keeps_grid_depth_clear(self):
        gl = self.gl
        vertex = self.editor_shader("viewport_surface.h", "kFullscreenTriangleVertexShader")
        fragment = self.editor_shader("viewport_surface.cpp", "kMeshBlitFragmentShader")
        # Expose the computed fragment depth in alpha on the color-only pbuffer.
        fragment = fragment.replace("void main()", "void blit()")
        program = self.compile_program(vertex, fragment + "\nvoid main(){ blit(); FragColor.a = gl_FragDepth; }")
        gl.glUseProgram(program)
        uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
        gl.glUniform2f(uniform("uOutSize"), FLOAT(1), FLOAT(1))
        gl.glUniform1i(uniform("uDirectSceneDepth"), 1)
        texture = UINT()
        gl.glGenTextures(1, c.byref(texture))
        gl.glBindTexture(0x0DE1, texture)
        gl.glTexParameteri(0x0DE1, 0x2801, 0x2600)
        pixel = (c.c_ubyte * 4)(64, 128, 192, 255)
        gl.glTexImage2D(0x0DE1, 0, 0x8058, 1, 1, 0, 0x1908, 0x1401, pixel)
        gl.glDisable(0x0BD0)
        gl.glViewport(0, 0, 1, 1)
        for mode, depth in ((1, 64), (-1, 255), (0, 0)):
            with self.subTest(mode=mode):
                gl.glUniform1i(uniform("uHasDepth"), mode)
                gl.glDrawArrays(4, 0, 3)
                gl.glReadPixels(0, 0, 1, 1, 0x1908, 0x1401, pixel)
                self.assertEqual(list(pixel), [64, 128, 192, depth])
                self.assertEqual(gl.glGetError(), 0)

    def test_level_post_filter_matches_linear_reference(self):
        gl = self.gl
        program = self.compile_program(self.editor_shader("viewport_surface.h", "kFullscreenTriangleVertexShader"),
                                       self.editor_shader("viewport_surface.cpp", "kPostAaCasFragmentShader"))
        self.addCleanup(gl.glDeleteProgram, program)
        gl.glUseProgram(program)
        uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
        gl.glUniform1i(uniform("uFxaaQuality"), 1)
        gl.glUniform1f(uniform("uCasSharpen"), FLOAT(0.22))
        self.assertGreaterEqual(uniform("uMobileLevel"), 0)
        textures, fbo = (UINT * 2)(), UINT()
        gl.glGenTextures(2, textures)
        gl.glGenFramebuffers(1, c.byref(fbo))
        gl.glBindFramebuffer(0x8D40, fbo)
        gl.glDisable(0x0BD0)
        for w, h in ((1, 1), (37, 19), (96, 54)):
            # Include flat regions, sloping edges and a translucent border.
            pixels = bytes(channel for y in range(h) for x in range(w)
                           for channel in ((47, 98, 123, 127) if x == 0 else
                                           (246, 11, 56, 255) if x < y else (65, 137, 198, 255)))
            for i in (1, 0):
                gl.glBindTexture(0x0DE1, textures[i])
                gl.glTexImage2D(0x0DE1, 0, 0x8058, w, h, 0, 0x1908, 0x1401, pixels if i == 0 else None)
                for param in (0x2800, 0x2801):
                    gl.glTexParameteri(0x0DE1, param, 0x2601)
                for param in (0x2802, 0x2803):
                    gl.glTexParameteri(0x0DE1, param, 0x812F)
            gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, textures[1], 0)
            self.assertEqual(gl.glCheckFramebufferStatus(0x8D40), 0x8CD5)
            gl.glUniform2f(uniform("uInvSize"), FLOAT(1/w), FLOAT(1/h))
            gl.glViewport(0, 0, w, h)
            outputs = []
            for mode in (0, 1):
                gl.glUniform1i(uniform("uMobileLevel"), mode)
                gl.glClear(0x4000)
                gl.glDrawArrays(4, 0, 3)
                buf = (c.c_ubyte * len(pixels))()
                gl.glReadPixels(0, 0, w, h, 0x1908, 0x1401, buf)
                self.assertEqual(gl.glGetError(), 0)
                outputs.append(bytes(buf))
            self.assertEqual(*outputs)

    def test_mobile_perspective_blit_preserves_coverage_and_window_depth(self):
        gl = self.gl
        vertex = self.editor_shader("viewport_surface.h", "kFullscreenTriangleVertexShader")
        program = self.compile_program(vertex, self.editor_shader("viewport_surface.cpp", "kMeshBlitFragmentShader"))
        self.addCleanup(gl.glDeleteProgram, program)
        # GLES 3.0 cannot read depth pixels directly. Sample the attachment in a second pass.
        probe = self.compile_program(vertex, """#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D depth;
out vec4 code;
void main() {
    uint z = uint(texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r * 16777215.0);
    code = vec4(vec3((uvec3(z) >> uvec3(16, 8, 0)) & 255u) / 255.0, 1.0);
}
""")
        self.addCleanup(gl.glDeleteProgram, probe)
        width, height = 7, 3
        textures, fbos = (UINT * 5)(), (UINT * 2)()
        gl.glGenTextures(len(textures), textures)
        gl.glGenFramebuffers(len(fbos), fbos)
        self.addCleanup(gl.glDeleteTextures, len(textures), textures)
        self.addCleanup(gl.glDeleteFramebuffers, len(fbos), fbos)
        gl.glViewport(0, 0, width, height)
        gl.glDisable(0x0BD0)  # GL_DITHER

        def texture(unit, internal=0x8058, fmt=0x1908, kind=0x1401, data=None):
            gl.glActiveTexture(0x84C0 + unit)
            gl.glBindTexture(0x0DE1, textures[unit])
            for parameter in (0x2800, 0x2801):
                gl.glTexParameteri(0x0DE1, parameter, 0x2600)  # GL_NEAREST
            gl.glTexImage2D(0x0DE1, 0, internal, width, height, 0, fmt, kind, data)

        def pixels():
            result = (c.c_ubyte * (width * height * 4))()
            gl.glReadPixels(0, 0, width, height, 0x1908, 0x1401, result)
            self.assertEqual(gl.glGetError(), 0)
            return [result[i:i + 4] for i in range(0, len(result), 4)]

        # Renderer3D projects to [0,1] NDC before the GLES viewport transform.
        # Exercise the near plane, distant floor, far clear, sky, VFX and a hole.
        near, far = 0.02, 20000.0
        a, b = far / (far - near), -far * near / (far - near)
        distances = (near, 0.08, 1, 5, 100, 190, far)
        samples = (FLOAT * (width * height))(*(
            0.5 * (1 + a + b / distances[(x + y) % width]) for y in range(height) for x in range(width)))
        alpha = [255] * width + [191, 128, 0, 255, 0, 128, 255] + [255] * width
        texture(0, data=(c.c_ubyte * (4 * len(alpha)))(*(v for value in alpha for v in (230, 82, 51, value))))
        texture(1, 0x8CAC, 0x1902, 0x1406, samples)  # DEPTH_COMPONENT32F
        texture(2)
        texture(3, 0x88F0, 0x84F9, 0x84FA)  # DEPTH24_STENCIL8
        texture(4)
        for i, color in enumerate((2, 4)):
            gl.glBindFramebuffer(0x8D40, fbos[i])
            gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, textures[color], 0)
            if i == 0:
                gl.glFramebufferTexture2D(0x8D40, 0x821A, 0x0DE1, textures[3], 0)
            self.assertEqual(gl.glCheckFramebufferStatus(0x8D40), 0x8CD5)
        gl.glUseProgram(probe)
        gl.glUniform1i(gl.glGetUniformLocation(probe, b"depth"), 3)
        gl.glUseProgram(program)
        uniform = lambda name: gl.glGetUniformLocation(program, name.encode())
        self.assertGreaterEqual(uniform("uPerspectiveOrbitDepth"), 0)
        gl.glUniform1i(uniform("uMeshColor"), 0)
        gl.glUniform1i(uniform("uSceneDepth"), 1)
        # The first fast draw must work before any size or matrix upload.
        for fast, direct, valid in ((1, 0, 1), (0, 0, 1), (0, 1, 1), (0, 0, 0)):
            with self.subTest(orbit=fast, look_through=direct, valid=valid):
                gl.glBindFramebuffer(0x8D40, fbos[0])
                gl.glEnable(0x0B71)  # GL_DEPTH_TEST
                gl.glDepthFunc(0x0207)  # GL_ALWAYS
                gl.glClear(0x4100)
                gl.glUseProgram(program)
                gl.glUniform1i(uniform("uHasDepth"), valid)
                gl.glUniform1i(uniform("uDirectSceneDepth"), direct)
                gl.glUniform1i(uniform("uPerspectiveOrbitDepth"), fast)
                if not fast:
                    gl.glUniform2f(uniform("uOutSize"), FLOAT(width), FLOAT(height))
                    inv = (FLOAT * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1 / b, 0, 0, -1, -a / b)
                    orbit = (FLOAT * 16)(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 - 2 * a, -1, 0, 0, 2 * b, 0)
                    gl.glUniformMatrix4fv(uniform("uSceneInvViewProj"), 1, 0, inv)
                    gl.glUniformMatrix4fv(uniform("uViewProj"), 1, 0, orbit)
                gl.glDrawArrays(4, 0, 3)
                rgba = pixels()
                gl.glBindFramebuffer(0x8D40, fbos[1])
                gl.glDisable(0x0B71)
                gl.glUseProgram(probe)
                gl.glDrawArrays(4, 0, 3)
                for i, packed in enumerate(pixels()):
                    t = min(1.0, max(0.0, (alpha[i] / 255 - 0.01) / 0.73))
                    self.assertAlmostEqual(rgba[i][3], 255 * t * t * (3 - 2 * t), delta=1)
                    self.assertEqual(rgba[i][:3], [230, 82, 51] if alpha[i] else [0, 0, 0])
                    z = samples[i]
                    expected = z if direct else max(0.0, 2 * z - 1)
                    if not valid:
                        expected = 0.0
                    if not alpha[i] or (valid and z >= 0.999999):
                        expected = 1.0
                    code = int.from_bytes(bytes(packed[:3]), "big")
                    self.assertAlmostEqual(code, expected * 16777215, delta=4, msg=f"Pixel {i}")

    def test_distant_geometry_remains_distinct_from_neighbors_and_clear(self):
        gl = self.gl

        # The ES implementation is the first kHostDepthFragmentShader definition.
        program = self.compile_program(self.editor_shader("viewport_surface.h", "kFullscreenTriangleVertexShader"),
                                       self.editor_shader("viewport_scene_interaction.cpp", "kHostDepthFragmentShader"))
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
            if is_lit:
                embedded_source = self.embedded_lit_source(embedded)
            else:
                mirror = re.search(rf'{symbol} = R"GLSLSRC\((.*?)\n\)GLSLSRC"', embedded, re.S)
                self.assertIsNotNone(mirror)
                embedded_source = mirror[1]
            for label, source in (
                (filename, (shaders / "built_in" / filename).read_text(encoding="utf-8")),
                (symbol, embedded_source),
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
