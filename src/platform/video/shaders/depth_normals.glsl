// Shared view-depth sampling and multi-scale surface normal reconstruction.
// Requires sampler2D texDepth, vec4 maskRect, color_space.glsl, and light_surface.glsl.

float sampleViewDepth(vec2 p)
{
    ivec2 sz = textureSize(texDepth, 0);
    ivec2 c = clamp(ivec2(maskRect.xy + p), ivec2(0), max(sz - ivec2(1), ivec2(0)));
    return texelFetch(texDepth, c, 0).r;
}

vec3 reconstructDepthNormal(vec2 p, float dC)
{
    float dR = sampleViewDepth(p + vec2(1.0, 0.0));
    float dL = sampleViewDepth(p + vec2(-1.0, 0.0));
    float dD = sampleViewDepth(p + vec2(0.0, 1.0));
    float dU = sampleViewDepth(p + vec2(0.0, -1.0));
    // XeGTAO closest-neighbor selection stays on the same surface plane across depth silhouettes.
    float dx = 0.0;
    if (dR > 0.0 && dL > 0.0)
        dx = (abs(dR - dC) < abs(dL - dC)) ? (dR - dC) : (dC - dL);
    else if (dR > 0.0)
        dx = dR - dC;
    else if (dL > 0.0)
        dx = dC - dL;
    float dy = 0.0;
    if (dD > 0.0 && dU > 0.0)
        dy = (abs(dD - dC) < abs(dU - dC)) ? (dD - dC) : (dC - dU);
    else if (dD > 0.0)
        dy = dD - dC;
    else if (dU > 0.0)
        dy = dC - dU;
    float maxJump = max(dC * 0.25, 1e-3);
    dx = clamp(dx, -maxJump, maxJump);
    dy = clamp(dy, -maxJump, maxJump);
    return safeNormalize(vec3(-dx * 64.0, -dy * 64.0, 1.0), vec3(0.0, 0.0, 1.0));
}

// Edge-preserving 3x3 Scharr luminance normal synthesis (eliminates duplicate kernels).
vec3 synthesizeScharrNormal(sampler2D sceneTex, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax,
                            float attenMul, out float outNormVar)
{
    float tl = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(-1, -1), srcMin, srcMax), 0).rgb);
    float tc = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, -1), srcMin, srcMax), 0).rgb);
    float tr = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(1, -1), srcMin, srcMax), 0).rgb);
    float ml = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(-1, 0), srcMin, srcMax), 0).rgb);
    float mr = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(1, 0), srcMin, srcMax), 0).rgb);
    float bl = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(-1, 1), srcMin, srcMax), 0).rgb);
    float bc = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, 1), srcMin, srcMax), 0).rgb);
    float br = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(1, 1), srcMin, srcMax), 0).rgb);
    float gx = (3.0 * tl + 10.0 * ml + 3.0 * bl) - (3.0 * tr + 10.0 * mr + 3.0 * br);
    float gy = (3.0 * tl + 10.0 * tc + 3.0 * tr) - (3.0 * bl + 10.0 * bc + 3.0 * br);
    float edgeMag = length(vec2(gx, gy));
    outNormVar = clamp(edgeMag * edgeMag * 0.18, 0.0, 0.42);
    float edgeAtten = 1.0 / (1.0 + edgeMag * attenMul);
    return safeNormalize(vec3(vec2(gx, gy) * (0.28 * edgeAtten), 1.0), vec3(0.0, 0.0, 1.0));
}

vec3 synthesizeWideMacroNormal(sampler2D sceneTex, ivec2 fragPx, ivec2 srcMin, ivec2 srcMax)
{
    float wl = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(-3, 0), srcMin, srcMax), 0).rgb);
    float wr = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(3, 0), srcMin, srcMax), 0).rgb);
    float wu = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, -3), srcMin, srcMax), 0).rgb);
    float wd = luma709(texelFetch(sceneTex, clamp(fragPx + ivec2(0, 3), srcMin, srcMax), 0).rgb);
    return safeNormalize(vec3(vec2(wl - wr, wu - wd) * 1.4, 1.0), vec3(0.0, 0.0, 1.0));
}

vec3 sampleSpriteSilhouetteNormal(vec2 p, float sx, float sy)
{
    float sL = surface(p + vec2(-2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
    float sR = surface(p + vec2(2.0, 0.0)).a < 0.9 ? 1.0 : 0.0;
    float sU = surface(p + vec2(0.0, -2.5)).a < 0.9 ? 1.0 : 0.0;
    float sD = surface(p + vec2(0.0, 2.5)).a < 0.9 ? 1.0 : 0.0;
    return safeNormalize(vec3((sL - sR) * sx, (sU - sD) * sy, 1.0), vec3(0.0, 0.0, 1.0));
}
