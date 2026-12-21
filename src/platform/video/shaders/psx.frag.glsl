#version 450

layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 rawUV;
layout(location = 2) flat in uint tpage;
layout(location = 3) flat in uint clut;
layout(location = 4) flat in uint textureMode;
layout(location = 5) flat in uint subPixelMask;
layout(location = 6) flat in uint texelShift;
layout(location = 7) flat in uint indexShift;
layout(location = 8) flat in uint indexMask;
layout(location = 9) flat in uint dither;
layout(location = 10) flat in ivec2 pageBase;
layout(location = 11) flat in uvec4 texWindow;
layout(location = 12) flat in ivec4 uvBounds;

layout(set = 2, binding = 0) uniform sampler2D texVram;
#ifdef PSX_LIGHT_MASK
layout(set = 2, binding = 1) uniform sampler2D texEmission;
#elif defined(PSX_MSAA_DST)
layout(set = 2, binding = 1) uniform sampler2DMS texDst;
#else
layout(set = 2, binding = 1) uniform sampler2D texDst;
#endif
layout(set = 2, binding = 2) uniform sampler2D texUpscaled;

layout(set = 3, binding = 0) uniform FragUbo
{
    uvec4 fragCtrl;
    ivec4 texScaleRect;
    ivec4 brightmapKeys;
};

layout(location = 0) out vec4 FragColor;

const mat4 ditherMatrix = mat4(
    -4.0, +0.0, -3.0, +1.0,
    +2.0, -2.0, +3.0, -1.0,
    -3.0, +1.0, -4.0, +0.0,
    +3.0, -1.0, +2.0, -2.0);

uint rgb5551ToU16(vec4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

ivec2 wrapVram(ivec2 pos)
{
    return pos & ivec2(1023, 511);
}

uvec2 resolveTexelAt(ivec2 coord)
{
    ivec2 snapped = clamp(coord, uvBounds.xy, uvBounds.zw);
    uvec2 wrapped = uvec2(snapped) & 255u;
    return (wrapped & texWindow.xy) | texWindow.zw;
}

ivec2 clampTapToPage(ivec2 tap, ivec2 refCoord)
{
    ivec2 clamped = clamp(tap, uvBounds.xy, uvBounds.zw);
    ivec2 pageOrigin = refCoord & ~255;
    return clamp(clamped, pageOrigin, pageOrigin + ivec2(255));
}

vec4 fetchResolvedTexel(ivec2 texel)
{
    if (textureMode == 1u)
    {
        return texelFetch(texVram, wrapVram(pageBase + texel), 0);
    }
    uint subPixel = uint(texel.x) & subPixelMask;
    ivec2 texelPos = ivec2(texel.x >> texelShift, texel.y);
    uint word16 = rgb5551ToU16(texelFetch(texVram, wrapVram(pageBase + texelPos), 0));
    uint colorIdx = (word16 >> (subPixel * indexShift)) & indexMask;
    ivec2 clutBase = ivec2(int(clut & 63u) * 16, int((clut >> 6u) & 511u));
    return texelFetch(texVram, wrapVram(clutBase + ivec2(int(colorIdx), 0)), 0);
}

vec4 fetchTexelAt(ivec2 coord)
{
    return fetchResolvedTexel(ivec2(resolveTexelAt(coord)));
}

// Replacement alpha reserves bit 7 for PS1 STP. The low seven bits are native mask intensity.
float maskIntensity(float alpha)
{
    return float(uint(alpha * 255.0 + 0.5) & 127u) / 127.0;
}

#ifdef PSX_LIGHT_MASK
// Profiles use the modulated texel so palette cycling, Gouraud fades and moving effects
// drive the light. Return a negative gain for the ordinary additive threshold.
float effectGain(uint page, int tag, inout vec3 color)
{
    bool battle = texScaleRect.y != 0;
    float peak = max(color.r, max(color.g, color.b));
    if (textureMode == 0u)
    {
        if (tag == 130 && !battle)
            return 1.0; // Glow fans and beam ribbons can have dim, neutral centres.
        // Battle magic draws sparks, glow fans and bolts on the two effect draw pages.
        // Flat tiles (including damage flashes) carry neither polygon nor line flags.
        if (battle && (page == 0x35u || page == 0xb5u))
        {
            bool polygon = (tpage & 0x2000u) != 0u;
            bool line = !polygon && (dither & 2u) != 0u;
            if (line)
                return smoothstep(0.10, 0.62, peak);
            if (polygon)
                return 0.72 * smoothstep(0.20, 0.78, peak);
        }
        return -1.0;
    }

    if (tag == 129 && (fragCtrl.z & 2u) != 0u)
    {
        // Dauna's layered chrysm and the three smaller pieces left after it breaks.
        bool mesh = page == 0x3bu && clut >= 0x78c3u && clut <= 0x78c5u;
        bool shard = page == 0xbbu && clut == 0x7b00u &&
                     (all(equal(uvBounds, ivec4(168, 0, 207, 39))) ||
                      all(equal(uvBounds, ivec4(208, 0, 239, 23))) ||
                      all(equal(uvBounds, ivec4(208, 24, 231, 47))));
        if (mesh || shard)
        {
            // Light transmitted through chrysm stays violet even at white specular highlights.
            color *= vec3(0.82, 0.65, 1.0);
            return (shard ? 0.78 : 0.55) * smoothstep(0.30, 0.80, peak);
        }
    }
    if (!battle)
    {
        // Plant sparks share a palette with the crystal but use a single radial cell.
        if (page == 0x3bu && clut == 0x78c5u && all(equal(uvBounds, ivec4(224, 48, 255, 79))))
            return 0.72 * smoothstep(0.12, 0.48, peak);
        return -1.0;
    }

    // Whelp and Flame Breath scroll two eight-row strips. The impact puffs dissipate faster.
    if (page == 0x3eu && clut == 0x7e80u && (uvBounds.x == 0 || uvBounds.x == 64) &&
        uvBounds.z - uvBounds.x == 64 && uvBounds.w - uvBounds.y == 8)
        return smoothstep(0.25, 0.75, peak);
    if (page == 0x3du && clut == 0x7e82u && all(equal(uvBounds, ivec4(8, 64, 40, 96))))
        return 0.58 * smoothstep(0.32, 0.85, peak);
    // Firebreath motes, Simoon and the long Inferno flame strip.
    if (page == 0x3du && (clut == 0x7e80u || clut == 0x7e81u) &&
        all(equal(uvBounds, ivec4(1, 1, 31, 31))))
        return 0.80 * smoothstep(0.18, 0.65, peak);
    if (page == 0xbdu && clut == 0x7e80u &&
        (all(equal(uvBounds, ivec4(64, 64, 192, 255))) ||
         all(equal(uvBounds, ivec4(64, 48, 192, 64)))))
        return 0.75 * smoothstep(0.36, 0.85, peak);
    // Lavaburst, Meteor, Ragnarok, Geo Breath and Combustion share a spark cell.
    if (page == 0x3du && clut == 0x7880u && all(equal(uvBounds, ivec4(0, 128, 32, 160))))
        return 0.88 * smoothstep(0.16, 0.68, peak);
    // Narrow strips build Burn, rings and domes. Wider textured spells (waves,
    // auras and columns) cover many more probes, so keep their spill restrained.
    if ((page == 0x3du || page == 0xbdu) && (clut == 0x7e80u || clut == 0x7880u))
    {
        int width = uvBounds.z - uvBounds.x;
        if (width == 4 || width == 8)
            return 0.70 * smoothstep(0.22, 0.78, peak);
        if (width >= 64)
            return 0.56 * smoothstep(0.48, 0.92, peak);
    }
    return -1.0;
}

void main()
{
    bool overlay = fragCtrl.z == 0u;
    uint pageKey = tpage & 0x1ffu;
    uint pageIdx = pageKey & 0x1fu;
    // Exclude UI font page (960, 0) and battle selection/speech panel page (896, 256, clut 0x7E81)
    // from LightMask emission even when drawn on effect layers (reticles, popups, speech bubbles).
    bool isUISprite = textureMode != 0u &&
                      (pageIdx == 0x0fu ||
                       (texScaleRect.y != 0 && pageIdx == 0x1eu && clut == 0x7e81u));
    if (overlay)
    {
        if (texScaleRect.z == 0)
        {
            FragColor = vec4(0.0);
            return;
        }
        if (pageKey == 0x3bu && clut == 0x78cbu && all(equal(uvBounds, ivec4(0, 160, 79, 239))))
            discard;
    }
    vec3 color = vertexColor.rgb;
    bool semi = vertexColor.a > 0.25 && vertexColor.a < 0.75;
    uint blend = (tpage >> 5u) & 3u;
    bool additive = (blend == 1u || blend == 3u) && semi;
    vec3 keyedLight = vec3(0.0);
    if (textureMode != 0u)
    {
        float bias = (tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
        ivec2 resolved = ivec2(resolveTexelAt(ivec2(floor(rawUV + bias))));
        vec4 texel = fetchResolvedTexel(resolved);
        uint word = rgb5551ToU16(texel);
        if (word == 0u)
            discard;
        int scale = texScaleRect.w;
        if (scale > 0)
        {
            // Each native texel owns a constant mask across its replacement tile.
            ivec2 local = resolved - ivec2(fragCtrl.xy);
            ivec2 extent = textureSize(texEmission, 0) / scale;
            ivec2 pos = clamp(local, ivec2(0), extent - 1) * scale + scale / 2;
            vec4 source = texelFetch(texEmission, pos, 0);
            // The radiance passes decode sRGB, but the mask is linear intensity.
            keyedLight = source.rgb * pow(maskIntensity(source.a), 1.0 / 2.2);
        }
        else if (brightmapKeys.x >= 0 && any(equal(ivec4(int(word & 0x7fffu)), brightmapKeys)))
            keyedLight = texel.rgb;
        additive = additive && texel.a >= 0.5;
        color = min(texel.rgb * color * (255.0 / 128.0), vec3(1.0));
    }
    if (overlay || isUISprite)
    {
        FragColor = vec4(0.0);
        return;
    }
    float tag = vertexColor.a * 255.0;
    float coverage = tag > 191.5 && tag < 252.5 ? (tag - 160.0) / 128.0 : 1.0;
    if (tag > 252.5 && tag < 254.5)
        coverage = 0.94;
    // Authored masks replace automatic lamps and thresholds, including explicitly dark texels.
    if (textureMode != 0u && texScaleRect.w > 0)
    {
        if (semi && !any(greaterThan(keyedLight, vec3(0.0))))
            discard;
        // Reserve unused UNORM8 codes within each coverage class for authored emission.
        // Automatic actors occupy 64..183. Actor heights 0..60 fit in 26..63 and 184..206.
        float code = coverage > 0.98 ? 254.0 : 241.0;
        if (coverage < 0.9)
        {
            float height = round(tag) - 192.0;
            code = height < 38.0 ? 26.0 + height : 184.0 + (height - 38.0);
        }
        FragColor = vec4(keyedLight, code / 255.0);
        return;
    }
    if (additive && !any(greaterThan(keyedLight, vec3(0.0))))
    {
        float gain;
        if (blend == 3u)
        {
            // PSX quarter-add contributes one quarter of the foreground, in linear light here.
            float peak = max(color.r, max(color.g, color.b));
            gain = 0.25 * smoothstep(0.62, 0.92, peak);
        }
        else
            gain = effectGain(pageKey, int(round(tag)), color);
        if (gain >= 0.0)
        {
            if (gain * max(color.r, max(color.g, color.b)) < 0.035)
                discard;
            // Code 253 carries weighted light through translucent effects.
            FragColor = vec4(color * pow(gain, 1.0 / 2.2), 253.0 / 255.0);
            return;
        }
    }
    bool steam = pageKey == 0x3bu && clut == 0x78cau && all(equal(uvBounds, ivec4(224, 48, 255, 79)));
    if (additive && (texScaleRect.y == 0 || steam))
    {
        float peak = max(color.r, max(color.g, color.b));
        float chroma = peak - min(color.r, min(color.g, color.b));
        color *= smoothstep(0.06, 0.18, chroma);
    }
    // The camp lantern uses an averaged sprite, with the flame on a dedicated atlas cell.
    if (texScaleRect.x != 0 && pageKey == 0x9bu && clut == 0x7a40u &&
        all(equal(uvBounds, ivec4(128, 216, 143, 255))))
    {
        additive = true;
        float wick = smoothstep(0.77, 0.96, color.r) * smoothstep(0.44, 0.64, color.g);
        float time = float(fragCtrl.w);
        color = vec3(1.0, 0.52, 0.12) * wick *
                (0.91 + 0.05 * sin(time * 0.33) + 0.04 * sin(time * 0.79));
    }
    if (tag > 252.5 && tag < 253.5)
    {
        additive = true;
        float wick = smoothstep(0.60, 0.84, color.r) * smoothstep(0.27, 0.45, color.g) *
                     smoothstep(0.12, 0.30, color.r - color.b);
        float flicker = 0.92 + 0.08 * sin(float(fragCtrl.w) * 0.38);
        color = vec3(1.0, 0.49, 0.105) * wick * (clut == 0x78c7u ? flicker : 0.86);
    }
    if (any(greaterThan(keyedLight, vec3(0.0))))
    {
        additive = true;
        color = keyedLight;
    }
    // Semi-transparent non-emitting or sub-threshold overlays (such as battle hit/selection flash
    // clones drawn on top of every battler) must not overwrite actor height tags in LightMask.
    float emitThreshold = texScaleRect.y != 0 ? 0.72 : 0.62;
    if (semi && (!additive || max(color.r, max(color.g, color.b)) < emitThreshold))
        discard;
    FragColor = vec4(additive ? color : vec3(0.0), coverage);
}
#else
ivec2 clampUpTapToPage(ivec2 tap, ivec2 refUp, int scale)
{
    ivec2 minUp = uvBounds.xy * scale;
    ivec2 maxUp = (uvBounds.zw + ivec2(1)) * scale - ivec2(1);
    ivec2 clamped = clamp(tap, minUp, maxUp);
    int pageSpan = 256 * scale;
    ivec2 pageOrigin = refUp & ~(pageSpan - 1);
    return clamp(clamped, pageOrigin, pageOrigin + ivec2(pageSpan - 1));
}

vec4 fetchUpscaledTexelAt(ivec2 upCoord, int scale, int shift, bool brightmap, out vec3 emissive)
{
    ivec2 minUp = uvBounds.xy * scale;
    ivec2 maxUp = (uvBounds.zw + ivec2(1)) * scale - ivec2(1);
    ivec2 clamped = clamp(upCoord, minUp, maxUp);
    ivec2 coarse = clamped >> shift;
    ivec2 sub = clamped & (scale - 1);
    ivec2 resolved = ivec2(((uvec2(coarse) & 255u) & texWindow.xy) | texWindow.zw);
    ivec2 maxTex = texScaleRect.zw * scale - ivec2(1);
    ivec2 pos = clamp((resolved - texScaleRect.xy) * scale + sub, ivec2(0), maxTex);
    vec4 color = texelFetch(texUpscaled, pos, 0);
    emissive = vec3(0.0);
    if ((fragCtrl.z & 65536u) != 0u)
    {
        if (brightmap)
            emissive = color.rgb * maskIntensity(color.a);
        color.a = color.a >= 0.5 ? 1.0 : 0.0;
    }
    else if (brightmap)
    {
        // Use the source texel behind this cached sample, after sprite and page clamping.
        // Matching the filtered color itself would change the material as the camera moves.
        ivec2 original = texScaleRect.xy + (pos >> shift);
        uint word = rgb5551ToU16(fetchResolvedTexel(original));
        if (word != 0u && any(equal(ivec4(int(word & 0x7fffu)), brightmapKeys)))
        {
            emissive = color.rgb;
        }
    }
    return color;
}

bool blendFilteredTaps(vec4 c00, vec4 c10, vec4 c01, vec4 c11, vec2 f, inout vec4 texColor,
                      out vec4 weights)
{
    float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
    float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
    float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
    float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
    float totalW = w00 + w10 + w01 + w11;
    if (totalW < 0.5)
    {
        return false;
    }
    vec3 blended = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / totalW;
    float outAlpha = texColor.a;
    if (rgb5551ToU16(texColor) == 0u)
    {
        float bestW = w00;
        outAlpha = c00.a;
        if (w10 > bestW) { bestW = w10; outAlpha = c10.a; }
        if (w01 > bestW) { bestW = w01; outAlpha = c01.a; }
        if (w11 > bestW) { outAlpha = c11.a; }
    }
    texColor = vec4(blended, outAlpha);
    weights = vec4(w00, w10, w01, w11) / totalW;
    return true;
}

vec2 ComputeFilterFrac(vec2 p, vec2 base, uint texFilter)
{
    vec2 f = clamp(p - base, vec2(0.0), vec2(1.0));
    if (texFilter == 2u)
    {
        vec2 footprint = max(fwidth(p), vec2(1.0 / 64.0));
        vec2 sharpness = clamp(vec2(0.5) / footprint, vec2(1.0), vec2(16.0));
        return clamp((f - 0.5) * sharpness + 0.5, 0.0, 1.0);
    }
    if (texFilter == 3u)
    {
        vec2 dudv = max(fwidth(p), vec2(1.0 / 64.0));
        vec2 seam = base + vec2(0.5);
        return clamp((p - seam) / dudv + vec2(0.5), 0.0, 1.0);
    }
    return f;
}

vec3 applySmartCas(vec3 e, vec4 b, vec4 d, vec4 f, vec4 h)
{
    vec3 nb = rgb5551ToU16(b) != 0u ? b.rgb : e;
    vec3 nd = rgb5551ToU16(d) != 0u ? d.rgb : e;
    vec3 nf = rgb5551ToU16(f) != 0u ? f.rgb : e;
    vec3 nh = rgb5551ToU16(h) != 0u ? h.rgb : e;
    vec3 mn = min(min(min(nd, e), min(nf, nb)), nh);
    vec3 mx = max(max(max(nd, e), max(nf, nb)), nh);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
    const float peak = -1.0 / 6.5;
    vec3 w = amp * peak;
    return clamp(((nb + nd + nf + nh) * w + e) / (1.0 + 4.0 * w), vec3(0.0), vec3(1.0));
}

bool sampleVramBilinear(vec2 uv, ivec2 refCoord, out vec4 outColor, out float outCov)
{
    ivec2 baseUV = ivec2(floor(uv));
    vec2 f = clamp(uv - vec2(baseUV), vec2(0.0), vec2(1.0));
    vec4 c00 = fetchTexelAt(clampTapToPage(baseUV, refCoord));
    vec4 c10 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 0), refCoord));
    vec4 c01 = fetchTexelAt(clampTapToPage(baseUV + ivec2(0, 1), refCoord));
    vec4 c11 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 1), refCoord));
    float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
    float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
    float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
    float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
    outCov = w00 + w10 + w01 + w11;
    if (outCov <= 1e-4)
    {
        outColor = vec4(0.0);
        return false;
    }
    vec3 rgb = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / outCov;
    float stp = (c00.a * w00 + c10.a * w10 + c01.a * w01 + c11.a * w11) / outCov;
    outColor = vec4(rgb, stp);
    return true;
}

bool sampleUpscaledBilinear(vec2 upUv, ivec2 refUp, int upScale, int upShift, bool brightmap,
                            out vec4 outColor, out vec3 outEmissive, out float outCov)
{
    ivec2 baseUp = ivec2(floor(upUv));
    vec2 f = clamp(upUv - vec2(baseUp), vec2(0.0), vec2(1.0));
    vec3 e00, e10, e01, e11;
    vec4 c00 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp, refUp, upScale), upScale, upShift, brightmap, e00);
    vec4 c10 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 0), refUp, upScale), upScale, upShift, brightmap, e10);
    vec4 c01 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(0, 1), refUp, upScale), upScale, upShift, brightmap, e01);
    vec4 c11 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 1), refUp, upScale), upScale, upShift, brightmap, e11);
    float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
    float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
    float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
    float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
    outCov = w00 + w10 + w01 + w11;
    if (outCov <= 1e-4)
    {
        outColor = vec4(0.0);
        outEmissive = vec3(0.0);
        return false;
    }
    vec3 rgb = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / outCov;
    float stp = (c00.a * w00 + c10.a * w10 + c01.a * w01 + c11.a * w11) / outCov;
    outColor = vec4(rgb, stp);
    outEmissive = brightmap ? ((e00 * w00 + e10 * w10 + e01 * w01 + e11 * w11) / outCov) : vec3(0.0);
    return true;
}

void computeAnisoAxis(vec2 dx, vec2 dy, float maxFootprint, out vec2 major, out int taps)
{
    float lenX = length(dx);
    float lenY = length(dy);
    major = lenX >= lenY ? dx : dy;
    float majorLen = max(lenX, lenY);
    float minorLen = min(lenX, lenY);
    if (majorLen > maxFootprint)
    {
        major *= maxFootprint / majorLen;
        majorLen = maxFootprint;
    }
    float ratio = majorLen > 0.25 ? clamp(majorLen / max(minorLen, 0.25), 1.0, 16.0) : 1.0;
    taps = clamp(int(ceil(ratio)), 1, 16);
}

void main()
{
    bool color24 = (fragCtrl.z & 1u) != 0u;
    uint texFilter = (fragCtrl.z >> 1u) & 3u;
    uint texScaleShift = (fragCtrl.z >> 3u) & 7u;
    uint ditherOverride = (fragCtrl.z >> 6u) & 3u;
    bool useMsaa = (fragCtrl.z & 256u) != 0u;
    int ditherOffX = int((fragCtrl.z >> 9u) & 3u);
    uint texPolicy = (fragCtrl.z >> 11u) & 3u;
    bool hwBlend = (fragCtrl.z & 8192u) != 0u;
    bool isOverlay = (fragCtrl.z & 32768u) != 0u;
    if ((fragCtrl.z & 16384u) != 0u)
    {
#ifdef PSX_MSAA_DST
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), gl_SampleID);
#else
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), 0);
#endif
        vec3 snapped = floor(dst.rgb * 31.0 + 0.5) / 31.0;
        FragColor = vec4(snapped, dst.a);
        return;
    }

    vec4 texColor = vec4(1.0, 1.0, 1.0, 0.0);
    vec3 emissive = vec3(0.0);
    if (textureMode != 0u)
    {
        bool isPoly = (tpage & 0x2000u) != 0u;
        bool isSpriteQuad = (tpage & 0x0400u) != 0u;
        bool isFontPage = (tpage & 0x1fu) == 0x0fu;
        bool isSmart = texPolicy == 3u;
        bool isSmartTerrain = isSmart && isPoly && !isSpriteQuad && !isFontPage && !isOverlay;
        bool isSmartSprite = isSmart && !isSmartTerrain;
        uint effectiveFilter = isSmartSprite ? 3u : texFilter;
        bool policyMatch = (texPolicy == 0u) || (texPolicy == 1u && isPoly) ||
                           (texPolicy == 2u && !isPoly) || isSmart;
        bool useTexFilter = policyMatch && (effectiveFilter != 0u);
        float rscale = float(max(fragCtrl.w, 1u));
        vec2 stableUV = rawUV + vec2(1.0 / 512.0);
        if (isPoly)
        {
            float extra = (tpage & 0x10000u) != 0u ? 0.0 : (useMsaa ? rscale : (rscale - 1.0));
            stableUV = rawUV + vec2(0.5 + 1.0 / 4096.0) - 0.5 * extra * (dFdx(rawUV) + dFdy(rawUV));
        }
        if (texScaleShift > 0u)
        {
            int upShift = int(texScaleShift);
            int upScale = 1 << upShift;
            vec2 upCenterUV = isPoly ? stableUV : (rawUV + vec2(0.5 / rscale + 1.0 / 512.0));
            ivec2 nearestUp = ivec2(floor(upCenterUV * float(upScale)));
            bool panel = (tpage & 0x1fu) == 0x1eu && clut == 0x7e81u;
            bool brightmap = (fragCtrl.z & 65536u) != 0u
                ? ((fragCtrl.z & 131072u) != 0u && !isFontPage && !panel)
                : brightmapKeys.x >= 0;
            texColor = fetchUpscaledTexelAt(nearestUp, upScale, upShift,
                                            brightmap && !useTexFilter && !isSmartTerrain, emissive);
            ivec2 minUp = uvBounds.xy * upScale;
            ivec2 maxUp = (uvBounds.zw + ivec2(1)) * upScale - ivec2(1);
            ivec2 refUp = clamp(nearestUp, minUp, maxUp);
            if (isSmartTerrain)
            {
                // Smart Hybrid 3D terrain: up to 16x analytical anisotropic filter + subtle CAS.
                vec2 upUv = upCenterUV * float(upScale) - vec2(0.5);
                vec2 major;
                int taps;
                computeAnisoAxis(dFdx(rawUV) * float(upScale), dFdy(rawUV) * float(upScale),
                                 16.0 * float(upScale), major, taps);
                vec3 accum = vec3(0.0);
                vec3 emAccum = vec3(0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                for (int i = 0; i < taps; ++i)
                {
                    float frac = (float(i) + 0.5) / float(taps) - 0.5;
                    vec4 tapCol;
                    vec3 tapEm;
                    float tapCov;
                    if (sampleUpscaledBilinear(upUv + major * frac, refUp, upScale, upShift,
                                               brightmap, tapCol, tapEm, tapCov))
                    {
                        accum += tapCol.rgb * tapCov;
                        emAccum += tapEm * tapCov;
                        stpAccum += tapCol.a * tapCov;
                        covSum += tapCov;
                    }
                }
                if (covSum < 0.5 * float(taps))
                {
                    discard;
                }
                vec3 filtered = accum / covSum;
                float outAlpha = rgb5551ToU16(texColor) == 0u
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                vec3 dummy;
                vec4 b = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(0, -1), refUp, upScale), upScale, upShift, false, dummy);
                vec4 d = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(-1, 0), refUp, upScale), upScale, upShift, false, dummy);
                vec4 f = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(1, 0), refUp, upScale), upScale, upShift, false, dummy);
                vec4 h = fetchUpscaledTexelAt(clampUpTapToPage(refUp + ivec2(0, 1), refUp, upScale), upScale, upShift, false, dummy);
                texColor = vec4(applySmartCas(filtered, b, d, f, h), outAlpha);
                if (brightmap)
                {
                    emissive = emAccum / covSum;
                }
            }
            else if (useTexFilter)
            {
                vec2 upFilterUV = upCenterUV * float(upScale) - vec2(0.5);
                ivec2 baseUp = ivec2(floor(upFilterUV));
                vec2 f = ComputeFilterFrac(upFilterUV, vec2(baseUp), effectiveFilter);
                vec3 e00, e10, e01, e11;
                vec4 c00 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp, refUp, upScale), upScale, upShift, brightmap, e00);
                vec4 c10 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 0), refUp, upScale), upScale, upShift, brightmap, e10);
                vec4 c01 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(0, 1), refUp, upScale), upScale, upShift, brightmap, e01);
                vec4 c11 = fetchUpscaledTexelAt(clampUpTapToPage(baseUp + ivec2(1, 1), refUp, upScale), upScale, upShift, brightmap, e11);
                vec4 weights;
                if (!blendFilteredTaps(c00, c10, c01, c11, f, texColor, weights))
                {
                    discard;
                }
                if (brightmap)
                {
                    emissive = e00 * weights.x + e10 * weights.y + e01 * weights.z + e11 * weights.w;
                }
            }
            else if (rgb5551ToU16(texColor) == 0u)
            {
                discard;
            }
        }
        else
        {
            ivec2 nearestCoord = ivec2(floor(stableUV));
            texColor = fetchTexelAt(nearestCoord);
            ivec2 refCoord = clamp(nearestCoord, uvBounds.xy, uvBounds.zw);
            if (isSmartTerrain)
            {
                // Smart Hybrid 3D terrain (paletted/unscaled): up to 16x analytical AF + CAS.
                vec2 filterUV = stableUV - vec2(0.5 + 1.0 / 4096.0);
                vec2 major;
                int taps;
                computeAnisoAxis(dFdx(rawUV), dFdy(rawUV), 16.0, major, taps);
                vec3 accum = vec3(0.0);
                float stpAccum = 0.0;
                float covSum = 0.0;
                for (int i = 0; i < taps; ++i)
                {
                    float frac = (float(i) + 0.5) / float(taps) - 0.5;
                    vec4 tapCol;
                    float tapCov;
                    if (sampleVramBilinear(filterUV + major * frac, refCoord, tapCol, tapCov))
                    {
                        accum += tapCol.rgb * tapCov;
                        stpAccum += tapCol.a * tapCov;
                        covSum += tapCov;
                    }
                }
                if (covSum < 0.5 * float(taps))
                {
                    discard;
                }
                vec3 filtered = accum / covSum;
                float outAlpha = rgb5551ToU16(texColor) == 0u
                                     ? (stpAccum / covSum >= 0.5 ? 1.0 : 0.0)
                                     : texColor.a;
                vec4 b = fetchTexelAt(clampTapToPage(refCoord + ivec2(0, -1), refCoord));
                vec4 d = fetchTexelAt(clampTapToPage(refCoord + ivec2(-1, 0), refCoord));
                vec4 f = fetchTexelAt(clampTapToPage(refCoord + ivec2(1, 0), refCoord));
                vec4 h = fetchTexelAt(clampTapToPage(refCoord + ivec2(0, 1), refCoord));
                texColor = vec4(applySmartCas(filtered, b, d, f, h), outAlpha);
            }
            else if (useTexFilter)
            {
                vec2 filterUV = isPoly
                    ? (stableUV - vec2(0.5 + 1.0 / 4096.0))
                    : (rawUV + vec2(0.5 / rscale - 0.5));
                ivec2 baseUV = ivec2(floor(filterUV));
                vec2 f = ComputeFilterFrac(filterUV, vec2(baseUV), effectiveFilter);
                vec4 c00 = fetchTexelAt(clampTapToPage(baseUV, refCoord));
                vec4 c10 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 0), refCoord));
                vec4 c01 = fetchTexelAt(clampTapToPage(baseUV + ivec2(0, 1), refCoord));
                vec4 c11 = fetchTexelAt(clampTapToPage(baseUV + ivec2(1, 1), refCoord));
                vec4 weights;
                if (!blendFilteredTaps(c00, c10, c01, c11, f, texColor, weights))
                {
                    discard;
                }
            }
            else if (rgb5551ToU16(texColor) == 0u)
            {
                discard;
            }
        }
    }

    ivec3 col8 = ivec3(floor(vertexColor.rgb * 255.0 + 0.5));
    ivec3 rgb8;
    if (textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        // Preserve fractional Gouraud lighting until after texture modulation.
        vec3 lit = texColor.rgb * vertexColor.rgb * (255.0 * 255.0 / 128.0);
        lit += emissive * max(vec3(0.0), 128.0 - vertexColor.rgb * 255.0) * (255.0 / 128.0);
        rgb8 = min(ivec3(floor(lit + 0.5)), ivec3(255));
    }
    else
    {
        ivec3 tex5 = ivec3(floor(texColor.rgb * 31.0 + 0.5));
        ivec3 emissive5 = ivec3(floor(emissive * 31.0 + 0.5));
        ivec3 light = tex5 * col8 + emissive5 * max(ivec3(0), 128 - col8);
        rgb8 = min(light >> 4, ivec3(255));
    }

    bool applyDither =
        (ditherOverride == 2u && (dither & 2u) != 0u) || (ditherOverride == 0u && (dither & 1u) != 0u);
    if (applyDither && !color24)
    {
        int scale = max(int(fragCtrl.w), 1);
        int dx = ((int(gl_FragCoord.x) / scale) - ditherOffX) & 3;
        int dy = (int(gl_FragCoord.y) / scale) & 3;
        rgb8 = clamp(rgb8 + ivec3(int(ditherMatrix[dy][dx])), ivec3(0), ivec3(255));
    }
    ivec3 c5 = rgb8 >> 3;

    bool isSemiTrans = vertexColor.a < 0.75;
    bool texStp = (textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((textureMode == 0u) || texStp);

    if (hwBlend)
    {
        if (doBlend && (((tpage >> 5u) & 3u) == 3u))
        {
            rgb8 = rgb8 >> 2;
            c5 = c5 >> 2;
        }
    }
    else if (fragCtrl.y != 0u || doBlend)
    {
#ifdef PSX_MSAA_DST
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), gl_SampleID);
#else
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), 0);
#endif
        if (fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard;
        }
        if (doBlend)
        {
            uint abr = (tpage >> 5u) & 3u;
            if (color24)
            {
                ivec3 b8 = ivec3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(ivec3(255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(ivec3(0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(ivec3(255), b8 + (rgb8 >> 2));
                }
            }
            else
            {
                ivec3 b5 = ivec3(floor(dst.rgb * 31.0 + 0.5));
                if (abr == 0u)
                {
                    c5 = (b5 + c5) >> 1;
                }
                else if (abr == 1u)
                {
                    c5 = min(ivec3(31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(ivec3(0), b5 - c5);
                }
                else
                {
                    c5 = min(ivec3(31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    vec3 outRgb = color24 ? (vec3(rgb8) / 255.0) : (vec3(c5) / 31.0);
    FragColor = vec4(outRgb, outStp);
}
#endif
