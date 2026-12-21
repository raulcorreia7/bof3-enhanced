#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 p = clamp(srcRect.xy + vUv * srcRect.zw, minTexel, maxTexel);
    vec3 base = texture(texSrc, p / texSize.xy).rgb;
    float luma = dot(base, vec3(0.2126, 0.7152, 0.0722));
    vec2 d = vUv * 2.0 - 1.0;
    float rim = smoothstep(0.35, 1.8, dot(d, d));
    // Cool the shadows, keeping light sources and white text at full strength.
    float shadows = (1.0 - smoothstep(0.25, 0.90, luma)) * (0.65 + 0.35 * rim);
    vec3 graded = base * mix(vec3(1.0), vec3(0.76, 0.82, 0.95), shadows);
    FragColor = vec4(graded, 1.0);
}
