module light_coverage;

// Shared bitflags for LightAoModUbo.shadowParams.w / LightCompositeModUbo.modernParams.y
// (kept in sync with scene_lights.cpp PackSceneLightFlags).
public static const int kLightFlagDiorama = 1;
public static const int kLightFlagModernShadows = 2;
public static const int kLightFlagModernLighting = 4;
public static const int kLightFlagModernShadowMask = kLightFlagDiorama | kLightFlagModernShadows;
public static const int kLightFlagWorldLightsMask = kLightFlagDiorama | kLightFlagModernLighting;

// Shared bitflags for FragUbo.fragCtrl.z (kept in sync with draw.cpp LightMaskUniforms).
public static const uint kMaskFlagWorld = 1u << 0u;
public static const uint kMaskFlagChrysm = 1u << 1u;
public static const uint kMaskFlagAllLighting = 1u << 2u;
public static const uint kMaskFlagBattleArena = 1u << 3u;
public static const uint kMaskFlagDiorama = 1u << 4u;
public static const uint kMaskFlagModernShadows = 1u << 5u;
public static const uint kMaskFlagModernLighting = 1u << 6u;
public static const uint kMaskFlagIndoorScene = 1u << 7u;
public static const uint kMaskFlagWorldLights = kMaskFlagDiorama | kMaskFlagModernLighting;
public static const uint kMaskFlagShadowMask = kMaskFlagDiorama | kMaskFlagModernShadows;

// See the reserved LightMask coverage codes in light_mask.frag.slang.
public bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= 184 && code <= 206) || code == 241 ||
           code == 253 || code == 254;
}

public float actorHeight(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    if (code < 64)
        return float(code - 26);
    if (code >= 184 && code <= 206)
        return float(code - 184 + 38);
    return tag * 128.0 - 32.0;
}
