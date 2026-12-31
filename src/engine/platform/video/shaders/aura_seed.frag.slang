import color_space;
import depth_normals;
import scene_surface;
import water_surface;

[[vk::binding(0, 2)]] Sampler2D texMask;
[[vk::binding(1, 2)]] Sampler2D texSurfaceAux;
[[vk::binding(2, 2)]] Sampler2D texDepth;
[[vk::binding(3, 2)]] Sampler2D texScene;

[[vk::binding(0, 3)]]
cbuffer AuraSeedUbo
{
    float4 maskRect;           // xy = origin, zw = logical extent
    float4 srcRect;            // xy = origin, zw = scene extent
    float4 viewParams;         // xy = proj center, z = focalPixels, w = depthValid
    float4 ctrl;               // x = anchorCount, y = hasWater, z = floorNormY, w = unused
    int4 slotToRow[3];         // 12 entries: slot 0..11 -> (row + 1) or 0
    float4 ownerFootZClear[6]; // xy = foot logical px, z = viewZ, w = clearancePx
    float4 ownerBounds[6];     // xy = min logical px, zw = max logical px (expanded by 14 px)
};

int lookupSlotRow(uint slot)
{
    if (slot >= 12u)
        return 0;
    int4 pack = slotToRow[slot / 4u];
    uint lane = slot & 3u;
    if (lane == 0u)
        return pack.x;
    if (lane == 1u)
        return pack.y;
    if (lane == 2u)
        return pack.z;
    return pack.w;
}

float4 loadMaskAt(Sampler2D tex, float2 pc)
{
    int2 maxPos = max(texSize2D(tex) - int2(1, 1), int2(0, 0));
    int2 pos = clamp(int2(maskRect.xy + pc), int2(0, 0), maxPos);
    return tex.Load(int3(pos, 0));
}

float sampleDepthAt(float2 pc)
{
    float d = loadMaskAt(texDepth, pc).r;
    return d > 0.0 ? d : 0.0;
}

float3 reconstructNormal(float2 pc, float z0)
{
    float zL = sampleDepthAt(pc + float2(-1.0, 0.0));
    float zR = sampleDepthAt(pc + float2(1.0, 0.0));
    float zU = sampleDepthAt(pc + float2(0.0, -1.0));
    float zD = sampleDepthAt(pc + float2(0.0, 1.0));
    float f = max(viewParams.z, 1.0);
    float dzdx = (zL > 0.0 && zR > 0.0) ? 0.5 * (zR - zL)
                                        : (zR > 0.0 ? (zR - z0) : (zL > 0.0 ? (z0 - zL) : 0.0));
    float dzdy = (zU > 0.0 && zD > 0.0) ? 0.5 * (zD - zU)
                                        : (zD > 0.0 ? (zD - z0) : (zU > 0.0 ? (z0 - zU) : 0.0));
    float stepWorld = z0 / f;
    float3 tX = float3(stepWorld, 0.0, dzdx);
    float3 tY = float3(0.0, stepWorld, dzdy);
    float3 n = cross(tY, tX);
    float len2 = dot(n, n);
    if (len2 <= 1e-10)
        return float3(0.0, 0.0, -1.0);
    n *= rsqrt(len2);
    if (n.z > 0.0)
        n = -n;
    return n;
}

// Output RGBA16F:
// R = 1 for eligible visible matte receiver, 0 for actor / occluder / excluded surface.
// G = diffuse bounce transfer confidence in [0, 1], 0 by default.
// B = signed logical height above support for visible aura-owner body pixels, 0 elsewhere.
// A = owner row + 1 as exact integer for visible aura-owner body pixels, 0 elsewhere.
[shader("fragment")]
float4 main(float4 sv : SV_Position) : SV_Target0
{
    float2 pc = floor(sv.xy) + float2(0.5, 0.5);
    float4 nil = float4(0.0, 0.0, 0.0, 0.0);
    if (pc.x < 0.0 || pc.y < 0.0 || pc.x >= maskRect.z || pc.y >= maskRect.w)
        return nil;

    float4 material = loadMaskAt(texMask, pc);
    float4 aux = loadMaskAt(texSurfaceAux, pc);
    bool hasAux = aux.a > 0.01;
    SurfaceSample surf =
        hasAux ? decodeSurfaceAux(aux, material.rgb) : decodeLegacyMaskCoverage(material.a, 0u);
    uint slot = hasAux ? decodeSurfaceOwnerSlot(aux) : 0u;
    int anchorCount = clamp(int(ctrl.x + 0.5), 0, 6);

    if (surf.isActorCaster)
    {
        int rowPlus1 = lookupSlotRow(slot);
        if (rowPlus1 >= 1 && rowPlus1 <= anchorCount)
        {
            float4 footZClear = ownerFootZClear[rowPlus1 - 1];
            float signedH = hasAux ? (surf.actorHeight + max(footZClear.w, 0.0))
                                   : (footZClear.y - pc.y);
            return float4(0.0, 0.0, signedH, float(rowPlus1));
        }
        return nil;
    }

    int code = int(material.a * 255.0 + 0.5);
    if (material.a < 0.1 || code == 253 || surf.isUi || surf.isWater || surf.isGlassFacet ||
        surf.isTransientSpell || surf.isPersistentEmitter ||
        (!surf.isGroundReceiver && !surf.isRaisedReceiver))
    {
        return nil;
    }

    if (ctrl.y > 0.5 && surf.isGroundReceiver)
    {
        int2 srcMax = max(texSize2D(texScene) - int2(1, 1), int2(0, 0));
        float2 uv = pc / max(maskRect.zw, float2(1.0, 1.0));
        int2 srcPos = clamp(int2(srcRect.xy + uv * srcRect.zw), int2(0, 0), srcMax);
        float3 sceneRgb = texScene.Load(int3(srcPos, 0)).rgb;
        if (evalWaterMaskSimple(sceneRgb) > 0.25)
            return nil;
    }

    bool hasDepth = viewParams.w > 0.5 && viewParams.z > 0.0;
    float zRec = hasDepth ? sampleDepthAt(pc) : 0.0;
    if (!hasDepth || zRec <= 0.0)
    {
        return float4(1.0, 0.0, 0.0, 0.0);
    }

    bool anyCandidate = false;
    bool allBlocked = true;
    float bestBounce = 0.0;
    float3 nRec = reconstructNormal(pc, zRec);
    float f = max(viewParams.z, 1.0);
    float3 pRec = float3((pc - viewParams.xy) * (zRec / f), zRec);

    [loop] for (int i = 0; i < 6; ++i)
    {
        if (i >= anchorCount)
            break;
        float4 b = ownerBounds[i];
        if (pc.x < b.x || pc.x > b.z || pc.y < b.y || pc.y > b.w)
            continue;
        anyCandidate = true;
        float4 fzc = ownerFootZClear[i];
        float zSrc = fzc.z;
        if (zSrc <= 0.0)
        {
            allBlocked = false;
            continue;
        }
        // Reject foreground occluders strictly closer than the owner beyond depth quantization.
        if (zRec < zSrc * 0.96)
            continue;
        allBlocked = false;
        float3 pSrc = float3((fzc.xy - viewParams.xy) * (zSrc / f), zSrc);
        float3 toSrc = pSrc - pRec;
        float dist2 = dot(toSrc, toSrc);
        float3 lDir = dist2 > 1e-8 ? toSrc * rsqrt(dist2) : float3(0.0, 0.0, -1.0);
        float ndotl = saturate(dot(nRec, lDir));
        float zBand = 1.0 - smoothstep(0.012, 0.04, abs(zRec - zSrc) / max(zSrc, 1e-4));
        float surfVis = surf.isGroundReceiver ? 1.0 : saturate(-nRec.z * 0.85 + 0.15);
        bestBounce = max(bestBounce, ndotl * zBand * surfVis);
    }

    if (anyCandidate && allBlocked)
        return nil;
    return float4(1.0, saturate(bestBounce), 0.0, 0.0);
}
