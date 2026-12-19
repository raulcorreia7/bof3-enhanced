#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

float Luma(vec3 rgb)
{
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

vec3 SampleClamped(vec2 texelPos, vec2 minTexel, vec2 maxTexel, vec2 invTexSize)
{
    return texture(texSrc, clamp(texelPos, minTexel, maxTexel) * invTexSize).rgb;
}

void main()
{
    vec2 invTexSize = 1.0 / texSize.xy;
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec3 rgbM = SampleClamped(pos, minTexel, maxTexel, invTexSize);
    float lumaM = Luma(rgbM);
    float lumaN = Luma(SampleClamped(pos + vec2(0.0, -1.0), minTexel, maxTexel, invTexSize));
    float lumaS = Luma(SampleClamped(pos + vec2(0.0, 1.0), minTexel, maxTexel, invTexSize));
    float lumaW = Luma(SampleClamped(pos + vec2(-1.0, 0.0), minTexel, maxTexel, invTexSize));
    float lumaE = Luma(SampleClamped(pos + vec2(1.0, 0.0), minTexel, maxTexel, invTexSize));

    float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaW, lumaE)));
    float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaW, lumaE)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange < max(0.0312, lumaMax * 0.125))
    {
        FragColor = vec4(rgbM, 1.0);
        return;
    }

    float lumaNW = Luma(SampleClamped(pos + vec2(-1.0, -1.0), minTexel, maxTexel, invTexSize));
    float lumaNE = Luma(SampleClamped(pos + vec2(1.0, -1.0), minTexel, maxTexel, invTexSize));
    float lumaSW = Luma(SampleClamped(pos + vec2(-1.0, 1.0), minTexel, maxTexel, invTexSize));
    float lumaSE = Luma(SampleClamped(pos + vec2(1.0, 1.0), minTexel, maxTexel, invTexSize));

    float edgeH = abs((lumaNW + lumaSW) - 2.0 * lumaW)
                + abs((lumaN + lumaS) - 2.0 * lumaM) * 2.0
                + abs((lumaNE + lumaSE) - 2.0 * lumaE);
    float edgeV = abs((lumaNW + lumaNE) - 2.0 * lumaN)
                + abs((lumaW + lumaE) - 2.0 * lumaM) * 2.0
                + abs((lumaSW + lumaSE) - 2.0 * lumaS);
    bool isHorizontal = edgeH >= edgeV;

    float luma1 = isHorizontal ? lumaN : lumaW;
    float luma2 = isHorizontal ? lumaS : lumaE;
    float grad1 = abs(luma1 - lumaM);
    float grad2 = abs(luma2 - lumaM);
    bool is1Steeper = grad1 >= grad2;
    float gradScaled = 0.25 * max(grad1, grad2);

    float stepLen = is1Steeper ? -1.0 : 1.0;
    float lumaLocalAvg = is1Steeper ? 0.5 * (luma1 + lumaM) : 0.5 * (luma2 + lumaM);

    vec2 curPos = pos;
    if (isHorizontal)
        curPos.y += stepLen * 0.5;
    else
        curPos.x += stepLen * 0.5;

    vec2 offset = isHorizontal ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    vec2 pos1 = curPos - offset;
    vec2 pos2 = curPos + offset;

    float end1 = Luma(SampleClamped(pos1, minTexel, maxTexel, invTexSize)) - lumaLocalAvg;
    float end2 = Luma(SampleClamped(pos2, minTexel, maxTexel, invTexSize)) - lumaLocalAvg;
    bool reached1 = abs(end1) >= gradScaled;
    bool reached2 = abs(end2) >= gradScaled;

    // Progressive FXAA 3.11 step schedule: 16.5px edge reach in 5 iterations instead of 8.
    const float kSteps[5] = float[5](1.0, 1.5, 2.0, 4.0, 8.0);
    for (int i = 0; i < 5 && !(reached1 && reached2); ++i)
    {
        vec2 delta = offset * kSteps[i];
        if (!reached1)
        {
            pos1 -= delta;
            end1 = Luma(SampleClamped(pos1, minTexel, maxTexel, invTexSize)) - lumaLocalAvg;
            reached1 = abs(end1) >= gradScaled;
        }
        if (!reached2)
        {
            pos2 += delta;
            end2 = Luma(SampleClamped(pos2, minTexel, maxTexel, invTexSize)) - lumaLocalAvg;
            reached2 = abs(end2) >= gradScaled;
        }
    }

    float dist1 = isHorizontal ? (pos.x - pos1.x) : (pos.y - pos1.y);
    float dist2 = isHorizontal ? (pos2.x - pos.x) : (pos2.y - pos.y);
    bool isDir1 = dist1 < dist2;
    float distFinal = min(dist1, dist2);
    float edgeThickness = max(dist1 + dist2, 1.0);
    float pixelOffset = -distFinal / edgeThickness + 0.5;

    bool isLumaCenterSmaller = lumaM < lumaLocalAvg;
    bool correctVariation = ((isDir1 ? end1 : end2) < 0.0) != isLumaCenterSmaller;
    float finalOffset = correctVariation ? pixelOffset : 0.0;

    float lumaAvg = (2.0 * (lumaN + lumaS + lumaW + lumaE) + (lumaNW + lumaNE + lumaSW + lumaSE)) * (1.0 / 12.0);
    float subpixel1 = clamp(abs(lumaAvg - lumaM) / lumaRange, 0.0, 1.0);
    float subpixel2 = (-2.0 * subpixel1 + 3.0) * subpixel1 * subpixel1;
    finalOffset = max(finalOffset, subpixel2 * subpixel2 * 0.75);

    vec2 finalPos = pos;
    if (isHorizontal)
        finalPos.y += finalOffset * stepLen;
    else
        finalPos.x += finalOffset * stepLen;
    FragColor = vec4(SampleClamped(finalPos, minTexel, maxTexel, invTexSize), 1.0);
}
