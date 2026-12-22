#version 450

layout(location = 0) in vec2 pos;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 meta; // x = particle kind, y = emissive gain

layout(set = 1, binding = 0) uniform ParticleUbo
{
    vec2 viewSize;
    vec2 pad;
};

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) flat out float vKind;
layout(location = 3) flat out float vEmissive;

void main()
{
    vec2 ndc = (pos / max(viewSize, vec2(1.0))) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
    vUv = uv;
    vColor = color;
    vKind = meta.x;
    vEmissive = meta.y;
}
