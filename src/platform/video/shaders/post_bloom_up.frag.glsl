#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

layout(set = 2, binding = 1) uniform sampler2D texBloom;

// Dual Kawase 9-tap tent upsample composited over base scene (params.x = bloom intensity).
void main()
{
    PostBounds b = ComputePostBounds();
    vec3 base = SampleClamped(b, vec2(0.0));
    vec2 bloomSize = max(vec2(textureSize(texBloom, 0)), vec2(1.0));
    vec2 invBloom = 1.0 / bloomSize;
    vec2 uvMin = 0.5 * invBloom;
    vec2 uvMax = 1.0 - uvMin;
    vec2 uv = vUv;
    float r = params.y > 0.0 ? params.y : 1.0;

    vec3 sum = textureLod(texBloom, clamp(uv + vec2(-r, -r) * invBloom, uvMin, uvMax), 0.0).rgb * 1.0;
    sum += textureLod(texBloom, clamp(uv + vec2(0.0, -r) * invBloom, uvMin, uvMax), 0.0).rgb * 2.0;
    sum += textureLod(texBloom, clamp(uv + vec2(r, -r) * invBloom, uvMin, uvMax), 0.0).rgb * 1.0;
    sum += textureLod(texBloom, clamp(uv + vec2(-r, 0.0) * invBloom, uvMin, uvMax), 0.0).rgb * 2.0;
    sum += textureLod(texBloom, clamp(uv, uvMin, uvMax), 0.0).rgb * 4.0;
    sum += textureLod(texBloom, clamp(uv + vec2(r, 0.0) * invBloom, uvMin, uvMax), 0.0).rgb * 2.0;
    sum += textureLod(texBloom, clamp(uv + vec2(-r, r) * invBloom, uvMin, uvMax), 0.0).rgb * 1.0;
    sum += textureLod(texBloom, clamp(uv + vec2(0.0, r) * invBloom, uvMin, uvMax), 0.0).rgb * 2.0;
    sum += textureLod(texBloom, clamp(uv + vec2(r, r) * invBloom, uvMin, uvMax), 0.0).rgb * 1.0;

    float strength = params.x > 0.0 ? params.x : 0.09;
    FragColor = vec4(max(base + (sum / 16.0) * strength, vec3(0.0)), 1.0);
}
