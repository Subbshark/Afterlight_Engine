// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#version 450 core

#ifdef VERTEX_SHADER
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec2 aTexCoord;
layout(location = 2) in vec4 aHeat; // strength in pixels, spatial frequency, phase, opacity
layout(location = 3) in vec2 aFade; // soft intersection distance, reserved
uniform mat4 uViewProjection;
out vec2 vCorner;
out vec3 vWorld;
out vec4 vHeat;
out float vSoftDistance;
void main() {
    vCorner = aTexCoord * 2.0 - 1.0;
    vWorld = aPosition;
    vHeat = aHeat;
    vSoftDistance = aFade.x;
    gl_Position = uViewProjection * vec4(aPosition,1.0);
}
#endif

#ifdef FRAGMENT_SHADER
in vec2 vCorner;
in vec3 vWorld;
in vec4 vHeat;
in float vSoftDistance;
uniform sampler2D uSceneColorTexture;
uniform highp sampler2D uSceneDepthTexture;
uniform mat4 uInverseProjection;
uniform vec2 uInvViewportSize;
uniform float uDepthNdcScale;
uniform float uDepthNdcBias;
out vec4 FragColor;

float LinearViewDepth(vec2 uv, float rawDepth) {
    vec4 v=uInverseProjection*vec4(uv*2.0-1.0,rawDepth*uDepthNdcScale+uDepthNdcBias,1.0);
    return -v.z/(abs(v.w)>1.0e-7?v.w:1.0);
}

void main() {
    float edge=1.0-smoothstep(0.10,1.0,length(vCorner));
    float coverage=edge*edge*clamp(vHeat.w,0.0,1.0);
    if (coverage<=0.001 || vHeat.x<=0.0) discard;
    vec2 halfTexel=uInvViewportSize*0.5;
    vec2 uv=clamp(gl_FragCoord.xy*uInvViewportSize,halfTexel,1.0-halfTexel);
    float sceneDepth=texture(uSceneDepthTexture,uv).r;
    float particleDepth=gl_FragCoord.z;
    if (sceneDepth<0.999999 && particleDepth>sceneDepth) discard;
    if (sceneDepth<0.999999 && vSoftDistance>0.0) {
        float gap=LinearViewDepth(uv,sceneDepth)-LinearViewDepth(uv,particleDepth);
        coverage*=smoothstep(0.0,vSoftDistance,gap);
    }
    if (coverage<=0.001) discard;
    // Continuous world-space ripple and independent slower eddies, rising with phase.
    vec3 q=vWorld*max(vHeat.y,0.01);
    float phase=vHeat.z;
    vec2 shimmer=vec2(
        sin(q.y*5.7+q.z*2.1-phase*2.3+sin(q.x*3.1+phase*0.7)),
        cos(q.x*4.9+q.z*2.7+phase*1.1+cos(q.y*2.7-phase*0.8)));
    vec2 offset=shimmer*vHeat.x*uInvViewportSize*coverage;
    vec2 displaced=clamp(uv+offset,halfTexel,1.0-halfTexel);
    float shiftedDepth=texture(uSceneDepthTexture,displaced).r;
    // Never pull an object in front of the heat volume into the refracted image.
    if (shiftedDepth<particleDepth) displaced=uv;
    vec3 color=texture(uSceneColorTexture,displaced).rgb;
    // Premultiplied alpha combines with the undistorted backdrop, not a colored disc.
    FragColor=vec4(color*coverage,coverage);
}
#endif
