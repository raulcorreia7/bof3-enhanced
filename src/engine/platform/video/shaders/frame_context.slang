module frame_context;

import color_space;
import lighting_budget;

// Shared per-frame render context consumed by lighting, water, weather, and post passes.
// Matches FrameRenderContextUbo in shader_contracts.h byte-for-byte (240 bytes std140).

public static const uint kSceneFlagOutdoor = 1u << 0u;
public static const uint kSceneFlagIndoor = 1u << 1u;
public static const uint kSceneFlagHasWater = 1u << 2u;
public static const uint kSceneFlagArena = 1u << 3u;
public static const uint kSceneFlagWorldMap = 1u << 4u;
public static const uint kSceneFlagHdrActive = 1u << 5u;
public static const uint kSceneFlagBoatScroll = 1u << 6u;
public static const uint kSceneFlagModernShadows = 1u << 7u;
public static const uint kSceneFlagModernLighting = 1u << 8u;
public static const uint kSceneFlagDetails = 1u << 9u;
public static const uint kSceneFlagGlassFacets = 1u << 10u;
public static const uint kSceneFlagFilterGlass = 1u << 11u;

public struct FrameRenderContext
{
    // Row 0 (bytes 0..15): xyz = camera world position, w = camera yaw in radians
    public float4 cameraWorldPos;
    // Row 1 (bytes 16..31): xyz = per-frame camera world delta, w = valid / scale
    public float4 cameraDelta;
    // Row 2 (bytes 32..47): xy = world-anchored vessel scroll UV, zw = current velocity UV
    public float4 boatScrollUV;
    // Row 3 (bytes 48..63): xy = viewport pixels, zw = inverse viewport pixels
    public float4 viewportSize;

    // Row 4 (bytes 64..79): frame clock, scene bitflags, shadow reach, solar height
    public float animTime;
    public uint sceneFlags;
    public float maxShadowReach;
    public float solarHeight;

    // Row 5 (bytes 80..95): biome water mask range (minBlue, minCyanExcess, minChroma, tealWeight)
    public float4 waterMaskRange;
    // Row 6 (bytes 96..111): Oklab shadow tint shift (xyz) and weight (w)
    public float4 oklabGradeShadow;
    // Row 7 (bytes 112..127): Oklab midtone tint shift (xyz) and weight (w)
    public float4 oklabGradeMid;
    // Row 8 (bytes 128..143): Oklab highlight tint shift (xyz) and weight (w)
    public float4 oklabGradeHigh;
    // Row 9 (bytes 144..159): sky grade parameters (dayFactor, cloudCover, warmHorizon, skyMix)
    public float4 skyGradeParams;
    // Row 10 (bytes 160..175): indoor default key direction (xy), elevation (z), indoorWeight (w)
    public float4 indoorDefaultDir;

    // Rows 11..14 (bytes 176..239): embedded 64-byte LightingBudget
    public LightingBudget lightingBudget;
};

public bool isOutdoorScene(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagOutdoor) != 0u;
}

public bool isIndoorScene(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagIndoor) != 0u;
}

public bool hasSceneWater(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagHasWater) != 0u;
}

public bool isArenaScene(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagArena) != 0u;
}

public bool isWorldMapScene(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagWorldMap) != 0u;
}

public bool hasBoatScroll(uint sceneFlags)
{
    return (sceneFlags & kSceneFlagBoatScroll) != 0u;
}

// Evaluate precomputed 3-band Oklab biome grade from FrameRenderContext without region branches.
public float3 applyFrameOklabGrade(float3 linearRgb, FrameRenderContext ctx)
{
    float totalWeight = abs(ctx.oklabGradeShadow.w) + abs(ctx.oklabGradeMid.w) +
                        abs(ctx.oklabGradeHigh.w);
    if (totalWeight <= 1e-5)
        return linearRgb;

    float3 clamped = max(linearRgb, float3(0.0, 0.0, 0.0));
    float3 lab = linearToOklab(clamped);
    float l = saturate(lab.x);
    float wShadow = (1.0 - smoothstep(0.18, 0.52, l)) * ctx.oklabGradeShadow.w;
    float wHigh = smoothstep(0.55, 0.90, l) * ctx.oklabGradeHigh.w;
    float wMid = saturate(1.0 - wShadow - wHigh) * ctx.oklabGradeMid.w;

    float3 shifted = lab + ctx.oklabGradeShadow.xyz * wShadow + ctx.oklabGradeMid.xyz * wMid +
                     ctx.oklabGradeHigh.xyz * wHigh;
    shifted.x = max(shifted.x, 0.0);
    return max(oklabToLinear(shifted), float3(0.0, 0.0, 0.0));
}
