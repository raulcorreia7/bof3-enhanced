module scene_surface;

import color_space;

// Canonical cooperative surface classification and portable gather helpers.
// Pure engine-core module with zero global bindings or game-specific constants.

// Orthogonal surface bitflags shared across mask, AO/shadow, GI, water, lighting, and post passes.
public static const uint kSurfaceFlagReceiver = 1u << 0u;
public static const uint kSurfaceFlagCaster = 1u << 1u;
public static const uint kSurfaceFlagWater = 1u << 2u;
public static const uint kSurfaceFlagWorldEmit = 1u << 3u;
public static const uint kSurfaceFlagSpellEmit = 1u << 4u;
public static const uint kSurfaceFlagUi = 1u << 5u;
public static const uint kSurfaceFlagGlassFacet = 1u << 6u;
public static const uint kSurfaceFlagRaised = 1u << 7u;

// Canonical surface classes (non-overlapping semantic primary class).
public static const uint kSurfaceClassEmpty = 0u;
public static const uint kSurfaceClassUi = 1u;
public static const uint kSurfaceClassGround = 2u;
public static const uint kSurfaceClassRaised = 3u;
public static const uint kSurfaceClassActor = 4u;
public static const uint kSurfaceClassWater = 5u;
public static const uint kSurfaceClassEmitter = 6u;
public static const uint kSurfaceClassTransientFx = 7u;
public static const uint kSurfaceClassGlassFacet = 8u;

// Generic per-draw classification bitflags supplied by host geometry metadata.
public static const uint kDrawFlagWorld = 1u << 0u;
public static const uint kDrawFlagGlassFacet = 1u << 1u;
public static const uint kDrawFlagAllLighting = 1u << 2u;
public static const uint kDrawFlagArena = 1u << 3u;
public static const uint kDrawFlagDetails = 1u << 4u;
public static const uint kDrawFlagModernShadows = 1u << 5u;
public static const uint kDrawFlagModernLighting = 1u << 6u;
public static const uint kDrawFlagIndoor = 1u << 7u;
public static const uint kDrawFlagSpellImpact = 1u << 8u;
public static const uint kDrawFlagWaterSurface = 1u << 9u;

// Signed logical actor height range encoded at exact 1-row precision in RGBA8_UNORM:
// [-100, +155] preserves deep below-anchor rows for tall/wide bosses at 1-row resolution.
public static const float kMinActorHeight = -100.0;
public static const float kMaxActorHeight = 155.0;

// Legacy 8-bit coverage layout constants kept in sync for transitional decoding.
public static const int kLegacyFootCode = 88;
public static const float kLegacyMaxActorHeight = 141.0;
public static const float kLegacyStanceRows = 100.0;
public static const float kFirstReceiver = 0.1;
public static const float kRaisedCoverage = 0.9;
public static const float kGroundCoverage = 253.5 / 255.0;
public static const int kSpellCoverage = 253;
public static const float kActorSample = 0.375;
public static const float kScenerySample = 0.125;
// Only the linear FP16 scene carries this marker. It cannot alias actor
// coverage, STP, a fade, or any interpolation of ordinary alpha values.
public static const float kLinearGlassSample = -1.0;
public static const float kAlphaTolerance = 1.0 / 255.0;
public static const float kFirstActorTag = 135.5;
public static const float kActorTagEnd = 251.5;
public static const float kSemiActorOffset = 128.0;
public static const uint kWorldCoverageBit = 1u << 24u;

public struct SpriteFloorData
{
    public float4 planes[2];
    public float4 invAxes;
};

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

public bool actorCoverage(float tag)
{
    return tag >= kFirstReceiver && tag < kRaisedCoverage;
}

public bool matchesSceneSample(float alpha, bool actor)
{
    float marker = min(alpha, 1.0 - alpha);
    return abs(marker - (actor ? kScenerySample : kActorSample)) > kAlphaTolerance;
}

public bool weightedEmission(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    return (code >= 26 && code < 64) || (code >= kLegacyFootCode + 38 && code <= 229) ||
           code == 241 || code == 253 || code == 254;
}

public float encodeLegacyActorTag(float height)
{
    float row = clamp(floor(height), -kLegacyStanceRows, kLegacyMaxActorHeight);
    if (row < -8.0)
        row = -8.0 - round((-row - 8.0) / 6.0);
    return (float(kLegacyFootCode) + row) / 255.0;
}

public float decodeLegacyStanceOffset(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    int rows = code < 64 ? 0 : max(0, kLegacyFootCode - code);
    return float(rows <= 8 ? rows : 8 + (rows - 8) * 6);
}

public struct SurfaceSample
{
    public uint surfaceClass;
    public uint flags;
    public bool isGroundReceiver;
    public bool isRaisedReceiver;
    public bool isActorCaster;
    public bool isWater;
    public bool isPersistentEmitter;
    public bool isTransientSpell;
    public bool isUi;
    public bool isGlassFacet;
    public float actorHeight;
    public float emissiveWeight;
};

public bool surfaceHasFlag(SurfaceSample s, uint flag)
{
    return (s.flags & flag) != 0u;
}

public bool surfaceReceivesShadows(SurfaceSample s)
{
    return !s.isUi && (s.flags & kSurfaceFlagReceiver) != 0u;
}

public uint resolveSurfaceClass(uint flags)
{
    if ((flags & kSurfaceFlagUi) != 0u)
        return kSurfaceClassUi;
    if ((flags & kSurfaceFlagCaster) != 0u)
        return kSurfaceClassActor;
    if ((flags & kSurfaceFlagWater) != 0u)
        return kSurfaceClassWater;
    if ((flags & kSurfaceFlagGlassFacet) != 0u)
        return kSurfaceClassGlassFacet;
    if ((flags & kSurfaceFlagSpellEmit) != 0u)
        return kSurfaceClassTransientFx;
    if ((flags & kSurfaceFlagWorldEmit) != 0u)
        return kSurfaceClassEmitter;
    if ((flags & kSurfaceFlagRaised) != 0u)
        return kSurfaceClassRaised;
    if ((flags & kSurfaceFlagReceiver) != 0u)
        return kSurfaceClassGround;
    return kSurfaceClassEmpty;
}

// Construct a SurfaceSample directly from orthogonal surface flags and full-range height.
// This is the native Stage 2 surface contract with zero 8-bit alpha code overloading.
public SurfaceSample makeSurfaceSample(uint flags, float actorHeight, float emissiveWeight)
{
    SurfaceSample s;
    s.flags = flags;
    s.isUi = (flags & kSurfaceFlagUi) != 0u;
    s.isActorCaster = !s.isUi && (flags & kSurfaceFlagCaster) != 0u;
    s.isWater = !s.isUi && (flags & kSurfaceFlagWater) != 0u;
    s.isPersistentEmitter = !s.isUi && (flags & kSurfaceFlagWorldEmit) != 0u;
    s.isTransientSpell = !s.isUi && (flags & kSurfaceFlagSpellEmit) != 0u;
    s.isGlassFacet = !s.isUi && (flags & kSurfaceFlagGlassFacet) != 0u;
    bool receiver = !s.isUi && (flags & kSurfaceFlagReceiver) != 0u;
    s.isRaisedReceiver = receiver && (flags & kSurfaceFlagRaised) != 0u;
    s.isGroundReceiver = receiver && !s.isRaisedReceiver && !s.isActorCaster;
    s.actorHeight = s.isActorCaster ? clamp(actorHeight, kMinActorHeight, kMaxActorHeight) : 0.0;
    s.emissiveWeight = s.isUi ? 0.0 : saturate(emissiveWeight);
    s.surfaceClass = resolveSurfaceClass(flags);
    return s;
}

// Pack orthogonal surface metadata into an RGBA8 / RGBA16F auxiliary attachment:
// r = flags / 255.0, g = biased signed actorHeight [-100..155], b = emissiveWeight,
// a = 0.0 (UI), 1.0 (valid non-actor / unowned), or (128 + ownerSlot) / 255.0 (visible combatant).
public float4 packSurfaceAuxWithOwner(SurfaceSample s, uint ownerSlot)
{
    float heightNorm = saturate((s.actorHeight - kMinActorHeight) /
                                (kMaxActorHeight - kMinActorHeight));
    float alpha = s.isUi ? 0.0
                         : ((s.isActorCaster && ownerSlot >= 1u && ownerSlot <= 15u)
                                ? float(128u + ownerSlot) / 255.0
                                : 1.0);
    return float4(float(s.flags & 255u) / 255.0, heightNorm, saturate(s.emissiveWeight), alpha);
}

public float4 packSurfaceAux(SurfaceSample s)
{
    return packSurfaceAuxWithOwner(s, 0u);
}

public uint decodeSurfaceOwnerSlot(float4 auxTexel)
{
    uint a = uint(clamp(round(auxTexel.a * 255.0), 0.0, 255.0));
    return (a >= 129u && a <= 143u) ? (a - 128u) : 0u;
}

public SurfaceSample decodeSurfaceAux(float4 auxTexel, float3 emissionRgb)
{
    uint flags = uint(clamp(round(auxTexel.r * 255.0), 0.0, 255.0));
    float height = auxTexel.g * (kMaxActorHeight - kMinActorHeight) + kMinActorHeight;
    float emitW = max(auxTexel.b, max3(max(emissionRgb, float3(0.0, 0.0, 0.0))));
    if (auxTexel.a <= 0.01 && flags == 0u)
        flags = kSurfaceFlagUi;
    return makeSurfaceSample(flags, height, emitW);
}

// Decode signed actor height from legacy single-channel coverage codes.
// Positive codes map to rows above anchor (+0.5 texel center); codes below kLegacyFootCode
// decode negative signed stanceOffset rows down to -100.
public float decodeLegacyActorHeight(float coverage)
{
    int code = int(coverage * 255.0 + 0.5);
    if (code >= 26 && code < 64)
        return float(code - 26);
    if (code >= 64 && code <= 229)
    {
        if (code >= kLegacyFootCode)
            return float(code - kLegacyFootCode) + 0.5;
        return -decodeLegacyStanceOffset(coverage);
    }
    return 0.0;
}

public float decodeLegacyPositiveActorHeight(float coverage)
{
    return max(decodeLegacyActorHeight(coverage), 0.0);
}

// Transitional compatibility bridge for legacy single-channel coverage masks.
// Preserves shadow receivers on raised geometry and translucent FX (zero receiver holes)
// while lifting tall-actor height decoding cleanly.
public SurfaceSample decodeLegacyMaskCoverage(float coverage, uint drawFlags)
{
    int code = int(coverage * 255.0 + 0.5);
    if (coverage < 0.1 || code < 26)
        return makeSurfaceSample(kSurfaceFlagUi, 0.0, 0.0);

    uint flags = 0u;
    float height = 0.0;
    float emitWeight = 0.0;

    if (code == 253)
    {
        // Translucent FX and water sheets keep ground shadow-receiver status so they
        // never punch holes in cast shadows on the underlying floor.
        flags = kSurfaceFlagReceiver | kSurfaceFlagSpellEmit;
        if ((drawFlags & kDrawFlagWaterSurface) != 0u)
            flags |= kSurfaceFlagWater;
        emitWeight = 1.0;
    }
    else if (code == 254)
    {
        flags = kSurfaceFlagReceiver | kSurfaceFlagWorldEmit;
        emitWeight = 1.0;
    }
    else if (code == 241)
    {
        flags = kSurfaceFlagReceiver | kSurfaceFlagRaised | kSurfaceFlagWorldEmit;
        emitWeight = 1.0;
    }
    else if (coverage >= 0.9 && coverage <= 0.98)
    {
        // Raised platforms, bridges, and decks remain valid shadow receivers.
        flags = kSurfaceFlagReceiver | kSurfaceFlagRaised;
    }
    else if (coverage > 0.98)
    {
        flags = kSurfaceFlagReceiver;
        if ((drawFlags & kDrawFlagWaterSurface) != 0u)
            flags |= kSurfaceFlagWater;
    }
    else
    {
        // Actor caster range [0.1, 0.9). Actors cast and receive shadows cleanly.
        flags = kSurfaceFlagCaster | kSurfaceFlagReceiver;
        height = decodeLegacyActorHeight(coverage);
        bool weightedEmit = (code >= 26 && code < 64) || (code >= 184 && code <= 206);
        if (weightedEmit)
        {
            flags |= kSurfaceFlagWorldEmit;
            emitWeight = 1.0;
        }
    }

    if ((drawFlags & kDrawFlagGlassFacet) != 0u)
        flags |= kSurfaceFlagGlassFacet;

    return makeSurfaceSample(flags, height, emitWeight);
}

public SurfaceSample decodeLegacyMaskSample(float4 maskTexel, uint drawFlags)
{
    SurfaceSample s = decodeLegacyMaskCoverage(maskTexel.a, drawFlags);
    if (s.isUi)
        return s;
    float emitPeak = max3(max(maskTexel.rgb, float3(0.0, 0.0, 0.0)));
    s.emissiveWeight = max(s.emissiveWeight, emitPeak);
    if (emitPeak > 0.04 && !s.isTransientSpell)
    {
        s.isPersistentEmitter = true;
        s.flags |= kSurfaceFlagWorldEmit;
    }
    return s;
}

float selectChannel(float4 v, int channel)
{
    if (channel == 0)
        return v.r;
    if (channel == 1)
        return v.g;
    if (channel == 2)
        return v.b;
    return v.a;
}

// Portable 2x2 single-channel gather.
// Uses core Vulkan 1.1 OpImageGather on SPIR-V without extended gather capabilities,
// and falls back to exact 2x2 bilinear-footprint texel loads on WGSL, Metal, and DXIL.
public float4 gatherChannel(Sampler2D source, float2 uv, int channel)
{
    __target_switch
    {
    case spirv:
        if (channel == 0)
        {
            const int c0 = 0;
            return spirv_asm { result:$$float4 = OpImageGather $source $uv $c0; };
        }
        if (channel == 1)
        {
            const int c1 = 1;
            return spirv_asm { result:$$float4 = OpImageGather $source $uv $c1; };
        }
        if (channel == 2)
        {
            const int c2 = 2;
            return spirv_asm { result:$$float4 = OpImageGather $source $uv $c2; };
        }
        {
            const int c3 = 3;
            return spirv_asm { result:$$float4 = OpImageGather $source $uv $c3; };
        }
    default:
        int2 dims = max(texSize2D(source), int2(1, 1));
        float2 coord = uv * float2(dims) - float2(0.5, 0.5);
        int2 base = int2(floor(coord));
        int2 maxCoord = dims - int2(1, 1);
        int2 p00 = clamp(base, int2(0, 0), maxCoord);
        int2 p10 = clamp(base + int2(1, 0), int2(0, 0), maxCoord);
        int2 p11 = clamp(base + int2(1, 1), int2(0, 0), maxCoord);
        int2 p01 = clamp(base + int2(0, 1), int2(0, 0), maxCoord);
        // Match OpImageGather component order: (x0,y1), (x1,y1), (x1,y0), (x0,y0).
        return float4(selectChannel(source.Load(int3(p01, 0)), channel),
                      selectChannel(source.Load(int3(p11, 0)), channel),
                      selectChannel(source.Load(int3(p10, 0)), channel),
                      selectChannel(source.Load(int3(p00, 0)), channel));
    }
}
