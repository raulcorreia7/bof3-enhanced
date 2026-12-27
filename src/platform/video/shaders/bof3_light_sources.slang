module bof3_light_sources;

import psx_texel;
import spell_light_profiles;

// Profiles use the modulated texel so palette cycling, Gouraud fades and moving effects
// drive the light. Return a negative gain for the ordinary additive threshold.
public float effectGain(PsxVertOut v, uint page, int tag, int activeLuminous, int elementHint,
                        inout float3 color)
{
    bool battle = fragUbo.texScaleRect.y != 0;
    float peak = max(color.r, max(color.g, color.b));
    if (v.textureMode == 0u)
    {
        if (tag == 130 && !battle)
            return 1.0; // Glow fans and beam ribbons can have dim, neutral centres.
        if (battle)
            return evalUntexturedBattleSpellGain(page, v.tpage, v.dither, activeLuminous, elementHint,
                                                 color);
        return -1.0;
    }

    if (tag == 129 && (fragUbo.fragCtrl.z & 2u) != 0u)
    {
        // Dauna's layered chrysm and the three smaller pieces left after it breaks.
        bool mesh = page == 0x3bu && v.clut >= 0x78c3u && v.clut <= 0x78c5u;
        bool shard = page == 0xbbu && v.clut == 0x7b00u &&
                     (all(v.uvBounds == int4(168, 0, 207, 39)) ||
                      all(v.uvBounds == int4(208, 0, 239, 23)) ||
                      all(v.uvBounds == int4(208, 24, 231, 47)));
        if (mesh || shard)
        {
            float time = float(fragUbo.fragCtrl.w);
            float shimmer = 0.93 + 0.036 * sin(time * 0.193 + float(v.clut & 7u)) +
                            0.022 * sin(time * 0.431 + 1.7) + 0.012 * sin(time * 0.719 + 0.6);
            // Light transmitted through chrysm stays violet even at white specular highlights.
            color *= float3(0.82, 0.65, 1.0) * shimmer;
            return (shard ? 0.80 : 0.58) * smoothstep(0.28, 0.78, peak);
        }
    }
    if (!battle)
    {
        // Plant sparks share a palette with the crystal but use a single radial cell.
        if (page == 0x3bu && v.clut == 0x78c5u && all(v.uvBounds == int4(224, 48, 255, 79)))
            return 0.72 * smoothstep(0.12, 0.48, peak);
        // Dragon shrine / healing spring / save diary / lighthouse beacon on field effect pages.
        // Reject neutral white UI, text, and stone terrain via strict chroma gating.
        float chroma = peak - min(color.r, min(color.g, color.b));
        if (chroma > 0.16 && peak > 0.34 && (tag == 129 || tag == 130))
        {
            bool coolBeacon = color.b > color.r + 0.10 && color.g > color.r;
            bool healBeacon = color.g > color.r + 0.10 && color.g > color.b * 0.85;
            bool warmBeacon = color.r > color.b + 0.18 && color.g > color.b + 0.06;
            if (coolBeacon)
            {
                color *= float3(0.76, 0.94, 1.0);
                return 0.54 * smoothstep(0.32, 0.82, peak);
            }
            if (healBeacon)
            {
                color *= float3(0.56, 1.0, 0.76);
                return 0.48 * smoothstep(0.32, 0.82, peak);
            }
            if (warmBeacon)
            {
                color *= float3(1.0, 0.72, 0.32);
                return 0.50 * smoothstep(0.35, 0.86, peak);
            }
        }
        return -1.0;
    }

    return evalAtlasBattleSpellGain(page, v.clut, v.uvBounds, activeLuminous, elementHint, color);
}

public bool isInterfaceSprite(PsxVertOut v, uint page)
{
    uint pageIdx = page & 0x1fu;
    // Font and selection panels can appear on effect layers.
    return v.textureMode != 0u &&
           (pageIdx == 0x0fu ||
            (fragUbo.texScaleRect.y != 0 && pageIdx == 0x1eu && v.clut == 0x7e81u));
}

public bool isTransparentOverlay(PsxVertOut v, uint page)
{
    return page == 0x3bu && v.clut == 0x78cbu && all(v.uvBounds == int4(0, 160, 79, 239));
}

// Pure white is meaningful only on a known wick. Metal, pale stone, smoke and
// interface glyphs can have exactly the same RGB elsewhere in the atlas.
float3 wickLight(float3 color, float warm, float3 amber, float flicker)
{
    float white = smoothstep(0.82, 0.98, min(color.r, min(color.g, color.b)));
    float3 tint = lerp(amber, float3(1.0, 0.84, 0.55), white);
    return tint * (max(warm, white) * flicker);
}

public void applyFieldSources(PsxVertOut v, uint pageKey, float tag, inout bool additive,
                              inout float3 color)
{
    bool details = (fragUbo.fragCtrl.z & 16u) != 0u;
    float3 pigment = color;
    bool steam =
        pageKey == 0x3bu && v.clut == 0x78cau && all(v.uvBounds == int4(224, 48, 255, 79));
    if (additive && (fragUbo.texScaleRect.y == 0 || steam))
    {
        float peak = max(color.r, max(color.g, color.b));
        float chroma = peak - min(color.r, min(color.g, color.b));
        color *= smoothstep(0.06, 0.18, chroma);
    }
    // The camp lantern uses an averaged sprite, with the flame on a dedicated atlas cell.
    if (fragUbo.texScaleRect.x != 0 && pageKey == 0x9bu && v.clut == 0x7a40u &&
        all(v.uvBounds == int4(128, 216, 143, 255)))
    {
        additive = true;
        float wick = smoothstep(0.77, 0.96, color.r) * smoothstep(0.44, 0.64, color.g);
        float time = float(fragUbo.fragCtrl.w);
        float flame = 0.90 + 0.048 * sin(time * 0.193) + 0.030 * sin(time * 0.431 + 1.1) +
                      0.018 * sin(time * 0.719 + 2.4) + 0.010 * sin(time * 1.13 + 0.5);
        float3 amber = float3(1.0, 0.54, 0.14);
        color = details ? wickLight(pigment, wick, amber, flame) : amber * wick * flame;
    }
    if (tag > 252.5 && tag < 253.5)
    {
        additive = true;
        float wick = smoothstep(0.60, 0.84, color.r) * smoothstep(0.27, 0.45, color.g) *
                     smoothstep(0.12, 0.30, color.r - color.b);
        float time = float(fragUbo.fragCtrl.w);
        float flicker = 0.91 + 0.044 * sin(time * 0.211) + 0.028 * sin(time * 0.487 + 0.9) +
                        0.016 * sin(time * 0.823 + 2.1);
        float3 amber = float3(1.0, 0.50, 0.11);
        float level = v.clut == 0x78c7u ? flicker : 0.86;
        color = details ? wickLight(pigment, wick, amber, level) : amber * wick * level;
    }
    // Spectral brightmap extraction for textured campfires, braziers, torches, hearths,
    // volcanic magma/lava, chrysm crystals/teleporters/consoles, save diaries,
    // healing springs, and lighthouse beacons (strictly rejects neutral white UI/terrain
    // and flat untextured polygons).
    bool battleArena = fragUbo.texScaleRect.y != 0 && (fragUbo.fragCtrl.z & 8u) != 0u;
    if (!additive && (fragUbo.texScaleRect.y == 0 || battleArena) && v.textureMode != 0u)
    {
        // Bright cloth and hair are receivers. Enemy cores come from an explicit
        // lamp, a pack mask, or an active spell rather than a costume colour.
        if (details && tag > 191.5 && tag < 251.5)
            return;
        float peak = max(color.r, max(color.g, color.b));
        float minC = min(color.r, min(color.g, color.b));
        float chroma = peak - minC;
        float time = float(fragUbo.fragCtrl.w);
        float arenaGain = battleArena ? 0.68 : 1.0;
        float warmThr = battleArena ? 0.29 : 0.25;
        float magmaThr = battleArena ? 0.32 : 0.28;
        float coolThr = battleArena ? 0.34 : 0.30;
        float springThr = battleArena ? 0.32 : 0.28;
        // Warm flame / brazier / torch / hearth / lighthouse beacon signature.
        float warmCore = smoothstep(0.72, 0.95, color.r) * smoothstep(0.22, 0.55, color.g) *
                         smoothstep(0.30, 0.58, color.r - color.b) * smoothstep(0.28, 0.55, chroma);
        // Deep volcanic magma / lava signature with slower molten pulse.
        float magmaCore = smoothstep(0.62, 0.90, color.r) * (1.0 - smoothstep(0.38, 0.58, color.g)) *
                          (1.0 - smoothstep(0.14, 0.28, color.b)) * smoothstep(0.40, 0.68, chroma);
        // Cool chrysm crystal / teleporter / console signature.
        float coolCore = smoothstep(0.68, 0.94, color.b) *
                         smoothstep(0.24, 0.52, color.b - color.r) *
                         smoothstep(0.24, 0.50, chroma);
        // Emerald/teal save diary and healing spring signature.
        float springCore = smoothstep(0.60, 0.88, color.g) *
                           smoothstep(0.18, 0.42, color.g - color.r) *
                           smoothstep(0.22, 0.48, chroma);
        // Painted sources feed the ordinary scene threshold (0.62, or 0.72 in
        // battle). Promote only small, saturated cells on elevated geometry.
        int2 size = v.uvBounds.zw - v.uvBounds.xy;
        bool fixture = details && tag > 253.5 && tag < 254.5 && all(size <= 64);
        if (fixture && color.r > 0.84 && color.g > 0.69 && color.b > 0.24 &&
            color.b < 0.63 && color.r > color.g && chroma > 0.32)
        {
            // Lit panes and doorways have a steady straw-coloured centre.
            additive = true;
            color = float3(1.0, 0.79, 0.44) * (0.71 + 0.14 * smoothstep(0.84, 0.99, color.r));
            return;
        }
        if (warmCore > warmThr)
        {
            float flicker = 0.90 + 0.046 * sin(time * 0.193) + 0.028 * sin(time * 0.431 + 1.3) +
                            0.016 * sin(time * 0.787 + 0.7);
            additive = true;
            float gain = fixture ? 0.94 : 0.58 * arenaGain;
            color = float3(1.0, 0.48, 0.12) * (warmCore * gain * flicker);
        }
        else if (magmaCore > magmaThr)
        {
            float molten = 0.88 + 0.065 * sin(time * 0.107) + 0.035 * sin(time * 0.241 + 1.9) +
                           0.020 * sin(time * 0.389 + 0.4);
            additive = true;
            float gain = fixture ? 0.91 : 0.54 * arenaGain;
            color = float3(1.0, 0.30, 0.06) * (magmaCore * gain * molten);
        }
        else if (coolCore > coolThr)
        {
            float shimmer = 0.94 + 0.034 * sin(time * 0.157) + 0.018 * sin(time * 0.347 + 2.0) +
                            0.010 * sin(time * 0.613 + 0.8);
            additive = true;
            float gain = fixture ? 0.87 : 0.46 * arenaGain;
            color = float3(0.45, 0.82, 1.0) * (coolCore * gain * shimmer);
        }
        else if (springCore > springThr)
        {
            float breathe = 0.92 + 0.044 * sin(time * 0.131) + 0.024 * sin(time * 0.293 + 1.6) +
                            0.012 * sin(time * 0.521 + 0.3);
            additive = true;
            float gain = fixture ? 0.88 : 0.40 * arenaGain;
            color = float3(0.42, 0.96, 0.68) * (springCore * gain * breathe);
        }
        else if (!battleArena && (fragUbo.fragCtrl.z & 4u) != 0u && chroma > 0.20 && peak > 0.48)
        {
            float emissive = 0.42 * smoothstep(0.48, 0.88, peak) * smoothstep(0.20, 0.48, chroma);
            additive = true;
            color *= emissive;
        }
    }
}
