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
            {
                // Electric/cyan bolts carry crisp chroma; preserve neutral white only at high peak.
                float chroma = peak - min(color.r, min(color.g, color.b));
                return smoothstep(0.10, 0.62, peak) * (0.85 + 0.25 * smoothstep(0.10, 0.45, chroma));
            }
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
            float shimmer = 0.94 + 0.06 * sin(float(fragCtrl.w) * 0.21 + float(clut & 7u));
            // Light transmitted through chrysm stays violet even at white specular highlights.
            color *= vec3(0.82, 0.65, 1.0) * shimmer;
            return (shard ? 0.80 : 0.58) * smoothstep(0.28, 0.78, peak);
        }
    }
    if (!battle)
    {
        // Plant sparks share a palette with the crystal but use a single radial cell.
        if (page == 0x3bu && clut == 0x78c5u && all(equal(uvBounds, ivec4(224, 48, 255, 79))))
            return 0.72 * smoothstep(0.12, 0.48, peak);
        // Dragon shrine / healing spring / save point soft luminous aura on field effect pages.
        float chroma = peak - min(color.r, min(color.g, color.b));
        if (chroma > 0.14 && peak > 0.35 && (tag == 129 || tag == 130))
        {
            bool coolBeacon = color.b > color.r + 0.10 && color.g > color.r;
            bool warmBeacon = color.r > color.b + 0.18 && color.g > color.b + 0.06;
            if (coolBeacon)
            {
                color *= vec3(0.76, 0.94, 1.0);
                return 0.52 * smoothstep(0.32, 0.82, peak);
            }
            if (warmBeacon)
            {
                color *= vec3(1.0, 0.72, 0.32);
                return 0.48 * smoothstep(0.35, 0.86, peak);
            }
        }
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

bool isInterfaceSprite(uint page)
{
    uint pageIdx = page & 0x1fu;
    // Font and selection panels can appear on effect layers.
    return textureMode != 0u && (pageIdx == 0x0fu ||
           (texScaleRect.y != 0 && pageIdx == 0x1eu && clut == 0x7e81u));
}

bool isTransparentOverlay(uint page)
{
    return page == 0x3bu && clut == 0x78cbu && all(equal(uvBounds, ivec4(0, 160, 79, 239)));
}

void applyFieldSources(uint pageKey, float tag, inout bool additive, inout vec3 color)
{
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
        float flame = 0.90 + 0.055 * sin(time * 0.31) + 0.032 * sin(time * 0.73) +
                      0.018 * sin(time * 1.47);
        color = vec3(1.0, 0.54, 0.14) * wick * flame;
    }
    if (tag > 252.5 && tag < 253.5)
    {
        additive = true;
        float wick = smoothstep(0.60, 0.84, color.r) * smoothstep(0.27, 0.45, color.g) *
                     smoothstep(0.12, 0.30, color.r - color.b);
        float time = float(fragCtrl.w);
        float flicker = 0.91 + 0.06 * sin(time * 0.37) + 0.03 * sin(time * 0.91);
        color = vec3(1.0, 0.50, 0.11) * wick * (clut == 0x78c7u ? flicker : 0.86);
    }
    // Spectral legacy brightmap extraction for field campfires, braziers, torches,
    // magma/lava glow, and chrysm crystals/consoles (strictly rejects neutral white UI/terrain).
    if (!additive && texScaleRect.y == 0)
    {
        float peak = max(color.r, max(color.g, color.b));
        float minC = min(color.r, min(color.g, color.b));
        float chroma = peak - minC;
        float time = float(fragCtrl.w);
        // Warm flame / brazier / magma signature (high red, warm green, low blue).
        float warmCore = smoothstep(0.72, 0.95, color.r) * smoothstep(0.22, 0.55, color.g) *
                         smoothstep(0.30, 0.58, color.r - color.b) * smoothstep(0.28, 0.55, chroma);
        if (warmCore > 0.25)
        {
            float pulse = 0.93 + 0.07 * sin(time * 0.29);
            additive = true;
            color = vec3(1.0, 0.48, 0.12) * (warmCore * 0.58 * pulse);
        }
        else
        {
            // Cool chrysm crystal / teleporter / shrine signature (high blue/cyan chroma).
            float coolCore = smoothstep(0.68, 0.94, color.b) *
                             smoothstep(0.24, 0.52, color.b - color.r) *
                             smoothstep(0.24, 0.50, chroma);
            if (coolCore > 0.30)
            {
                float shimmer = 0.94 + 0.06 * sin(time * 0.19);
                additive = true;
                color = vec3(0.45, 0.82, 1.0) * (coolCore * 0.44 * shimmer);
            }
        }
    }
}
