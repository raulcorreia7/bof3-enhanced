#version 450
#extension GL_GOOGLE_include_directive : require

#include "post_common.glsl"
#include "color_space.glsl"

// Interleaved Gradient Noise (Jorge Jimenez, 2014) mapped to a triangular PDF [-1, 1].
float ignHash(vec2 p)
{
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float ignDitherTriangular(vec2 fragCoord)
{
    float u0 = ignHash(fragCoord);
    float u1 = ignHash(fragCoord + vec2(17.0, 59.0));
    return (u0 + u1) - 1.0;
}

void main()
{
    PostBounds b = ComputePostBounds();

    vec2 stepPx = vec2(max(params.x, 1.0));
    vec3 center = SampleClamped(b, vec2(0.0));

    const float threshold = 11.0 / 255.0;
    // 4-tap cardinal cross smooths 5-bit banding with nearly half the texture bandwidth of 3x3.
    const vec2 offsets[4] = vec2[4](
        vec2(-1.0,  0.0), vec2( 1.0,  0.0), vec2( 0.0, -1.0), vec2( 0.0,  1.0));

    vec3 acc = center * 2.0;
    float wSum = 2.0;

    for (int i = 0; i < 4; ++i)
    {
        vec3 s = SampleClamped(b, offsets[i] * stepPx);
        if (max3(abs(s - center)) <= threshold)
        {
            acc += s;
            wSum += 1.0;
        }
    }

    vec3 outColor = acc / wSum;
    // Opt-in triangular-PDF IGN dithering guarded by params.y to avoid affecting classic output.
    if (params.y > 0.5)
    {
        outColor += vec3(ignDitherTriangular(gl_FragCoord.xy) / 255.0);
    }

    FragColor = vec4(clamp(outColor, 0.0, 1.0), 1.0);
}
