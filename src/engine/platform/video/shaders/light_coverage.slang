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
public static const uint kMaskFlagSpellImpact = 1u << 8u;
public static const uint kMaskFlagWorldLights = kMaskFlagDiorama | kMaskFlagModernLighting;
public static const uint kMaskFlagShadowMask = kMaskFlagDiorama | kMaskFlagModernShadows;

// R8 reserves 26..63 for authored emitters and 64..229 for sprite rows.
// Above the first 38 rows, nonzero actor emission carries its own weight.
public static const int kFootCode = 88;
public static const float kMaxActorHeight = 229 - kFootCode;
public static const float kStanceRows = 100.0;

public bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= kFootCode + 38 && code <= 229) ||
           code == 241 || code == 253 || code == 254;
}

// Keep each row above the anchor and the first eight below it exact.
// Farther down the stance only the depth correction needs the distance.
public float actorTag(float height)
{
    float row = clamp(floor(height), -kStanceRows, kMaxActorHeight);
    if (row < -8.0)
        row = -8.0 - round((-row - 8.0) / 6.0);
    return (kFootCode + row) / 255.0;
}

public float actorHeight(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    return code < 64 ? float(code - 26) : float(max(0, code - kFootCode)) + 0.5;
}

public float stanceOffset(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    int rows = code < 64 ? 0 : max(0, kFootCode - code);
    return float(rows <= 8 ? rows : 8 + (rows - 8) * 6);
}

// Presentation alpha carries the visible sample's owner on either side of the PS1 STP
// threshold. Canonical VRAM, blended fragments and untagged samples keep their own alpha.
public static const uint kWorldCoverageBit = 1u << 24u;
public static const float kActorSample = 0.375;
public static const float kScenerySample = 0.125;
public static const float kAlphaTolerance = 1.0 / 255.0;

// Offset-free alpha gather is core Vulkan. Slang's GatherAlpha overload
// also requests the optional extended gather capability during compilation.
public float4 gatherCoverage(Sampler2D source, float2 uv)
{
    const int channel = 3;
    return spirv_asm { result:$$float4 = OpImageGather $source $uv $channel; };
}

// Raw alpha identifies actors independently of pose height.
// Opaque codes 136..251 correspond to mixed STP codes 8..123.
public static const float kFirstActorTag = 135.5;
public static const float kActorTagEnd = 251.5;
public static const float kSemiActorOffset = 128.0;
public bool passThroughTag(float alpha)
{
    return alpha * 255.0 < kFirstActorTag - kSemiActorOffset;
}

public bool semiTransparentTag(float alpha)
{
    return alpha * 255.0 < kFirstActorTag;
}

public bool isActorTag(float tag)
{
    return tag > kFirstActorTag && tag < kActorTagEnd;
}

public static const float kFirstReceiver = 0.1;
public static const float kRaisedCoverage = 0.9;
public static const float kGroundCoverage = 253.5 / 255.0;
public static const int kSpellCoverage = 253;

public bool actorCoverage(float tag)
{
    return tag >= kFirstReceiver && tag < kRaisedCoverage;
}

public bool matchesSceneSample(float alpha, bool actor)
{
    float marker = min(alpha, 1.0 - alpha);
    return abs(marker - (actor ? kScenerySample : kActorSample)) > kAlphaTolerance;
}

public struct SpriteFloorData
{
    public float4 planes[2]; // centre in mask pixels, carrier Z, support Z
    public float4 invAxes;
};

// The slab is part of the carrier's image. Only the opaque texels of
// that sprite inside the footprint can receive shadows from a rider.
// The console stores sprite Z in units of four and truncates low bits.
public float spriteFloor(SpriteFloorData floors, float2 p, float invZ)
{
    if (floors.planes[0].w <= 0.0 || invZ >= 0.0)
        return 0.0;
    float carrierZ = -1.0 / invZ;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        float4 plane = floors.planes[i];
        float2 axes = i == 0 ? floors.invAxes.xy : floors.invAxes.zw;
        if (plane.w > 0.0 && abs(carrierZ - plane.z) <= 5.0 &&
            dot(abs(p - plane.xy), axes) < 1.0)
            return plane.w;
    }
    return 0.0;
}
