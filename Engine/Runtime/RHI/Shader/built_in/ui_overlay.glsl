#version 450 core

#ifdef VERTEX_SHADER
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aTexCoord;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec3 aRoundedShape;

out vec2 vTexCoord;
out vec4 vColor;
flat out vec3 vRoundedShape;

uniform mat4 uProjection;

void main() {
    vTexCoord = aTexCoord;
    vColor = aColor;
    vRoundedShape = aRoundedShape;
    gl_Position = uProjection * vec4(aPosition, 0.0, 1.0);
}
#endif

#ifdef FRAGMENT_SHADER
in vec2 vTexCoord;
in vec4 vColor;
flat in vec3 vRoundedShape;

out vec4 FragColor;

uniform sampler2D uSourceTexture;

void main() {
    if (vRoundedShape.x > 0.0) {
        float radius = vRoundedShape.z;
        vec2 q = abs(vTexCoord) - vRoundedShape.xy + radius;
        float distanceToEdge = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
        float pixelWidth = max(fwidth(distanceToEdge), 0.00001);
        float coverage = clamp(0.5 - distanceToEdge / pixelWidth, 0.0, 1.0);
        FragColor = vec4(vColor.rgb, vColor.a * coverage);
    } else {
        FragColor = texture(uSourceTexture, vTexCoord) * vColor;
    }
}
#endif
