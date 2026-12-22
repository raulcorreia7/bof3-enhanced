#version 450
#extension GL_GOOGLE_include_directive : require

#include "psx_texel.glsl"
#include "bof3_light_sources.glsl"
#include "color_space.glsl"

layout(set = 2, binding = 1) uniform sampler2D texEmission;

void main()
{
    // Pass-through translucent fades, tints, and screen dims (tagged a == 0) preserve the
    // underlying world light, height, and emission mask across transitions.
    if (vertexColor.a < 0.25)
        discard;
    bool overlay = fragCtrl.z == 0u;
    uint pageKey = tpage & 0x1ffu;
    if (overlay)
    {
        if (texScaleRect.z == 0)
        {
            FragColor = vec4(0.0);
            return;
        }
        if (isTransparentOverlay(pageKey))
            discard;
    }
    vec4 texel;
    ivec2 resolved;
    if (textureMode != 0u)
    {
        float bias = (tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
        resolved = ivec2(resolveTexelAt(ivec2(floor(rawUV + bias))));
        texel = fetchResolvedTexel(resolved);
        if (!isTexelOpaque(texel))
            discard;
    }
    // Visible UI blocks light. Transparent texels leave the surface behind them intact.
    if (overlay || isInterfaceSprite(pageKey))
    {
        FragColor = vec4(0.0);
        return;
    }
    vec3 color = vertexColor.rgb;
    bool semi = vertexColor.a > 0.25 && vertexColor.a < 0.75;
    uint blend = (tpage >> 5u) & 3u;
    bool additive = (blend == 1u || blend == 3u) && semi;
    vec3 keyedLight = vec3(0.0);
    if (textureMode != 0u)
    {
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
        else if (brightmapKeys.x >= 0)
        {
            uint word = rgb5551ToU16(texel);
            if (any(equal(ivec4(int(word & 0x7fffu)), brightmapKeys)))
                keyedLight = texel.rgb;
        }
        additive = additive && texel.a >= 0.5;
        color = min(texel.rgb * color * (255.0 / 128.0), vec3(1.0));
    }
    float tag = vertexColor.a * 255.0;
    // Tag 131 marks non-luminous translucent effects that should not emit light
    // or overwrite underlying light-mask occluders.
    if (int(round(tag)) == 131)
        discard;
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
    bool keyed = any(greaterThan(keyedLight, vec3(0.0)));
    if (additive && !keyed)
    {
        float gain;
        if (blend == 3u)
        {
            // PSX quarter-add contributes one quarter of the foreground, in linear light here.
            float peak = max3(color);
            gain = 0.25 * smoothstep(0.62, 0.92, peak);
        }
        else
            gain = effectGain(pageKey, int(round(tag)), color);
        if (gain >= 0.0)
        {
            if (gain * max3(color) < 0.035)
                discard;
            // Code 253 carries weighted light through translucent effects.
            FragColor = vec4(color * pow(gain, 1.0 / 2.2), 253.0 / 255.0);
            return;
        }
    }
    if (keyed)
    {
        additive = true;
        color = keyedLight;
    }
    else
        applyFieldSources(pageKey, tag, additive, color);
    // Non-emitting translucent overlays must preserve the underlying height tag.
    float emitThreshold = texScaleRect.y != 0 ? 0.72 : 0.62;
    if (semi && (!additive || max3(color) < emitThreshold))
        discard;
    FragColor = vec4(additive ? color : vec3(0.0), coverage);
}
