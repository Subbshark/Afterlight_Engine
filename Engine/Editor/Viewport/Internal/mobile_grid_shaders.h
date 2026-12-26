// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

namespace ae::render::shaders {

// Two vertices per instance. Each tier covers 128 cells either side of the
// camera in both directions. Snap in world space so lines stay fixed on pan.
inline constexpr int kMobileGridInstances = 3 * 2 * 257 + 3;
inline constexpr const char* kMobileGridVertex = R"(#version 330 core
uniform mat4 uViewProj;
uniform vec3 uCameraPos;
uniform vec2 uGridLod;
uniform float uGridPlane;
uniform float uFadeEnd;
uniform vec3 uThinColor, uMidColor, uThickColor;
uniform vec3 uAxisColorX, uAxisColorY, uAxisColorZ;
uniform float uThinIntensity, uMidIntensity, uThickIntensity;

out vec3 vRelative;
flat out vec4 vLine;
flat out float vRange;

void main() {
    int id = gl_InstanceID;
    float side = gl_VertexID == 0 ? -1.0 : 1.0;
    vec3 pos;
    if (id >= 1542) {
        int axis = id - 1542;
        pos = vec3(0.0);
        pos[axis] = uCameraPos[axis] + side * uFadeEnd;
        vLine = vec4(axis == 0 ? uAxisColorX : axis == 1 ? uAxisColorY : uAxisColorZ, 1.0);
        vRange = uFadeEnd;
    } else {
        int tier = id / 514;
        bool alongU = (id / 257) % 2 == 0;
        int u = uGridPlane == 2.0 ? 2 : 0;
        int v = uGridPlane == 0.0 ? 2 : 1;
        int along = alongU ? u : v;
        int across = alongU ? v : u;
        float stepSize = uGridLod.x * (tier == 0 ? 1.0 : tier == 1 ? 10.0 : 100.0);
        float cell = floor(uCameraPos[across] / stepSize + 0.5) + float(id % 257 - 128);
        // A thicker tier owns every tenth line. Draw the three world axes once.
        if (cell == 0.0 || (tier < 2 && mod(abs(cell), 10.0) < 0.5)) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            return;
        }
        vRange = min(uFadeEnd, 126.0 * stepSize);
        pos = vec3(0.0);
        pos[across] = cell * stepSize;
        pos[along] = uCameraPos[along] + side * vRange;
        float f = uGridLod.y;
        vLine = tier == 0 ? vec4(uThinColor, uThinIntensity * (1.0 - f)) :
                tier == 1 ? mix(vec4(uMidColor, uMidIntensity), vec4(uThinColor, uThinIntensity), f) :
                            mix(vec4(uThickColor, uThickIntensity), vec4(uMidColor, uMidIntensity), f);
    }
    vRelative = pos - uCameraPos;
    gl_Position = uViewProj * vec4(pos, 1.0);
    // Keep coplanar ground behind authored surfaces without writing gl_FragDepth.
    gl_Position.z += 0.000001 * gl_Position.w;
}
)";

inline constexpr const char* kMobileGridFragment = R"(#version 330 core
in vec3 vRelative;
flat in vec4 vLine;
flat in float vRange;
uniform float uFadeStart;
uniform float uOpacity;
out vec4 FragColor;
void main() {
    float fade = 1.0 - smoothstep(min(uFadeStart, vRange * 0.6), vRange, length(vRelative));
    FragColor = vec4(vLine.rgb, vLine.a * uOpacity * fade);
}
)";
} // namespace ae::render::shaders
