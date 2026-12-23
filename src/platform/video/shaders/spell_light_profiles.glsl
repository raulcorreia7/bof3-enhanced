// Pure BoF3 battle spell light emitter profiles (zero uniform dependencies).
// Classifies untextured bolts/fans and textured magic atlas strips across all
// luminous spell families while rejecting flat damage flashes, smoke, and UI.

float evalUntexturedBattleSpellGain(uint page, uint primTpage, uint primDither, inout vec3 color)
{
    if (page != 0x35u && page != 0xb5u)
    {
        return -1.0;
    }
    float peak = max(color.r, max(color.g, color.b));
    float chroma = peak - min(color.r, min(color.g, color.b));
    bool polygon = (primTpage & 0x2000u) != 0u;
    bool line = !polygon && (primDither & 2u) != 0u;
    if (line)
    {
        // Electric and psionic bolts carry crisp chroma; keep neutral white only at high peak.
        color *= mix(vec3(0.92, 0.94, 1.0), vec3(1.0), smoothstep(0.65, 0.95, peak));
        return smoothstep(0.10, 0.62, peak) * (0.85 + 0.25 * smoothstep(0.10, 0.45, chroma));
    }
    if (!polygon)
    {
        // Flat tiles (including full-screen white damage flashes) never emit.
        return -1.0;
    }
    float chromaGate = smoothstep(0.08, 0.22, chroma);
    float energy = smoothstep(0.20, 0.78, peak) * chromaGate;
    // Ice/Frost cyan.
    if (color.b > color.r + 0.14 && color.g > color.r + 0.06)
    {
        color *= vec3(0.68, 0.92, 1.0);
        return 0.78 * energy;
    }
    // Thunder/Psionic cobalt.
    if (color.b > color.g + 0.10 && color.b > color.r + 0.08)
    {
        color *= vec3(0.76, 0.72, 1.0);
        return 0.76 * energy;
    }
    // Shadow/DarkFlame/Myria/Death violet-crimson.
    if (color.r > color.g + 0.12 && color.b > color.g + 0.10)
    {
        color *= vec3(0.92, 0.56, 1.0);
        return 0.75 * energy;
    }
    // Fire/Flare/Magma cinnabar-amber.
    if (color.r > color.g + 0.12 && color.g >= color.b && color.r > color.b + 0.20)
    {
        color *= vec3(1.0, 0.68, 0.36);
        return 0.76 * energy;
    }
    // Holy/Heal gold-celadon.
    bool holyGold = color.r > color.b + 0.12 && color.g > color.b + 0.08;
    bool healEmerald = color.g > color.r + 0.10 && color.g > color.b + 0.05;
    if (holyGold || healEmerald)
    {
        return 0.76 * energy;
    }
    return 0.72 * energy;
}

float evalAtlasBattleSpellGain(uint page, uint primClut, ivec4 bounds, inout vec3 color)
{
    float peak = max(color.r, max(color.g, color.b));
    // Whelp and Flame Breath scroll two eight-row strips. The impact puffs dissipate faster.
    if (page == 0x3eu && primClut == 0x7e80u && (bounds.x == 0 || bounds.x == 64) &&
        bounds.z - bounds.x == 64 && bounds.w - bounds.y == 8)
    {
        return smoothstep(0.25, 0.75, peak);
    }
    if (page == 0x3du && primClut == 0x7e82u && all(equal(bounds, ivec4(8, 64, 40, 96))))
    {
        return 0.58 * smoothstep(0.32, 0.85, peak);
    }
    // Firebreath motes, Simoon and the long Inferno flame strip.
    if (page == 0x3du && (primClut == 0x7e80u || primClut == 0x7e81u) &&
        all(equal(bounds, ivec4(1, 1, 31, 31))))
    {
        return 0.80 * smoothstep(0.18, 0.65, peak);
    }
    if (page == 0xbdu && primClut == 0x7e80u &&
        (all(equal(bounds, ivec4(64, 64, 192, 255))) ||
         all(equal(bounds, ivec4(64, 48, 192, 64)))))
    {
        return 0.75 * smoothstep(0.36, 0.85, peak);
    }
    // Lavaburst, Meteor, Ragnarok, Geo Breath and Combustion share a spark cell.
    if (page == 0x3du && primClut == 0x7880u && all(equal(bounds, ivec4(0, 128, 32, 160))))
    {
        return 0.88 * smoothstep(0.16, 0.68, peak);
    }
    // Narrow strips build Burn, rings and domes. Wider textured spells (waves,
    // auras and columns) cover many more probes, so keep their spill restrained.
    if ((page == 0x3du || page == 0xbdu) && (primClut == 0x7e80u || primClut == 0x7880u))
    {
        int width = bounds.z - bounds.x;
        if (width == 4 || width == 8)
        {
            return 0.70 * smoothstep(0.22, 0.78, peak);
        }
        if (width >= 64)
        {
            return 0.56 * smoothstep(0.48, 0.92, peak);
        }
    }
    // General battle magic page classifier across all 7 luminous elemental families.
    if (page != 0x3du && page != 0xbdu && page != 0x3eu && page != 0xbeu)
    {
        return -1.0;
    }
    float chroma = peak - min(color.r, min(color.g, color.b));
    if (chroma <= 0.18 || peak <= 0.32)
    {
        return -1.0;
    }
    // 1. Ice/Frost cyan.
    if (color.b > color.r + 0.16 && color.g > color.r + 0.05)
    {
        color *= vec3(0.68, 0.92, 1.0);
        return 0.70 * smoothstep(0.28, 0.80, peak);
    }
    // 2. Water/Tsunami cerulean.
    if (color.b > color.r + 0.18 && color.b > color.g + 0.10 && color.r < 0.42)
    {
        color *= vec3(0.56, 0.84, 1.0);
        return 0.66 * smoothstep(0.28, 0.80, peak);
    }
    // 3. Thunder/Plasma cobalt-violet.
    if (color.b > color.g + 0.10 && color.r >= 0.32 && color.b >= color.r - 0.08)
    {
        color *= vec3(0.78, 0.72, 1.0);
        return 0.68 * smoothstep(0.28, 0.80, peak);
    }
    // 4. Shadow/DarkFlame/Death/Ebonfire/Myria violet-crimson.
    if (color.r > color.g + 0.14 && color.b > color.g + 0.10)
    {
        color *= vec3(0.92, 0.54, 0.98);
        return 0.68 * smoothstep(0.26, 0.80, peak);
    }
    // 5. Wind/Heal celadon-emerald.
    if (color.g > color.r + 0.12 && color.g > color.b + 0.04)
    {
        color *= vec3(0.58, 1.0, 0.74);
        return 0.66 * smoothstep(0.30, 0.82, peak);
    }
    // 6. Holy/Sanctuary parchment-gold.
    if (color.r > color.b + 0.18 && color.g > color.b + 0.12 && color.g >= color.r * 0.68)
    {
        color *= vec3(1.0, 0.88, 0.52);
        return 0.66 * smoothstep(0.30, 0.82, peak);
    }
    // 7. Fire/Magma/Dragon Flame cinnabar-amber.
    if (color.r > color.g + 0.14 && color.r > color.b + 0.22)
    {
        color *= vec3(1.0, 0.64, 0.30);
        return 0.68 * smoothstep(0.28, 0.80, peak);
    }
    return -1.0;
}
