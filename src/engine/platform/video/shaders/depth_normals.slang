module depth_normals;

import color_space;
import scene_surface;

// Pure engine-core view-depth sampling, surface ownership, and multi-scale normal reconstruction.
// Zero global texture or UBO bindings; all samplers and rects are passed explicitly.

public static const float kReceiverDepthBreak = 0.024;
public static const float kMaxProjectedOpacity = 0.87;

public float4 loadMaskSurface(Sampler2D mask, float4 maskRect, float2 p)
{
    float mx = maskRect.x + p.x;
    if (p.y < 0.0 || p.y >= maskRect.w || mx < 0.0 || mx >= float(texSize2D(mask).x))
        return float4(0.0, 0.0, 0.0, 0.0);
    return mask.Load(int3(int(mx), int(maskRect.y + p.y), 0));
}

public float4 loadMaskSurfaceClamped(Sampler2D mask, float4 maskRect, float2 p)
{
    float2 c = clamp(p, float2(0.0, 0.0), max(maskRect.zw - float2(1.0, 1.0), float2(0.0, 0.0)));
    return mask.Load(int3(int2(maskRect.xy + c), 0));
}

public float3 sampleSceneColorAt(Sampler2D scene, float4 srcRect, float2 p, float2 maskToSrc)
{
    int2 sz = max(texSize2D(scene), int2(1, 1));
    int2 c = clamp(int2(srcRect.xy + p * maskToSrc), int2(0, 0), sz - int2(1, 1));
    return scene.Load(int3(c, 0)).rgb;
}

public float4 resolveVisibleSurface(Sampler2D mask, float4 srcRect, float4 maskRect,
                                    inout float2 p, inout float alpha)
{
    float4 m = loadMaskSurface(mask, maskRect, p);
    bool actor = actorCoverage(m.a);
    if (all(srcRect.zw == maskRect.zw) || m.a < kFirstReceiver || matchesSceneSample(alpha, actor))
    {
        if (actor)
            alpha = alpha >= 0.5 ? 1.0 - kActorSample : kActorSample;
        return m;
    }

    float2 center = floor(p) + 0.5;
    float2 nearest = center;
    static const float kSearchDiameter = 3.0;
    float best = kSearchDiameter * kSearchDiameter;
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float2 q = center + float2(float(x), float(y));
            if (any(q < 0.0) || any(q >= maskRect.zw))
                continue;
            float4 candidate = loadMaskSurface(mask, maskRect, q);
            float d = dot(q - p, q - p);
            if (d >= best || candidate.a < kFirstReceiver ||
                !matchesSceneSample(alpha, actorCoverage(candidate.a)) ||
                int(round(candidate.a * 255.0)) == kSpellCoverage)
                continue;
            best = d;
            nearest = q;
            result.a = candidate.a;
        }
    }
    p = nearest;
    return result;
}

public float evalWaterMaskSimple(float3 c)
{
    float cyanExcess = min(c.g, c.b) - c.r;
    float chroma = max3(c) - min(c.r, min(c.g, c.b));
    float luma = luma709(c);
    return smoothstep(0.055, 0.135, cyanExcess) * smoothstep(0.18, 0.30, c.b) *
           smoothstep(0.07, 0.16, chroma) * smoothstep(0.06, 0.14, luma);
}

// Positive Z belongs to terrain. Negative Z stores a billboard's projected foot plane.
public float layerDepth(Sampler2D texDepth, float4 maskRect, float2 p)
{
    int2 sz = texSize2D(texDepth);
    float2 local = clamp(p, float2(0.0, 0.0), max(maskRect.zw - 1.0, float2(0.0, 0.0)));
    int2 c = clamp(int2(maskRect.xy + local), int2(0, 0), sz - int2(1, 1));
    return texDepth.Load(int3(c, 0)).r;
}

public float sampleViewDepth(Sampler2D texDepth, float4 maskRect, float2 p)
{
    return max(0.0, layerDepth(texDepth, maskRect, p));
}

public float sampleActorDepth(Sampler2D texDepth, float4 maskRect, float2 p)
{
    return max(0.0, -layerDepth(texDepth, maskRect, p));
}

public float3 toLocalLight(float2 p, float receiverZ, float4 posZR, float4 view)
{
    float depthRatio = receiverZ / posZR.z;
    return float3(posZR.xy - view.xy - (p - view.xy) * depthRatio,
                  (1.0 - depthRatio) * view.z);
}

public bool inLightView(float4 maskRect, float2 p)
{
    return all(p >= 0.0) && all(p < maskRect.zw);
}

public bool coverageNearby(Sampler2D source, float2 p, float4 rect, bool checkGuard)
{
    float2 invSize = 1.0 / float2(texSize2D(source));
    float2 low = (rect.xy + max(floor(p), 1.0)) * invSize;
    float2 high = (rect.xy + min(floor(p) + 1.0, rect.zw - 1.0)) * invSize;
    float4 a = gatherChannel(source, low, 3);
    float4 b = gatherChannel(source, high, 3);
    float4 c = gatherChannel(source, float2(low.x, high.y), 3);
    float4 d = gatherChannel(source, float2(high.x, low.y), 3);
    if (checkGuard)
        return any(min(min(a, b), min(c, d)) < 0.1);
    return any(max(max(a, b), max(c, d)) > 0.0);
}

public float continuousDepth(Sampler2D texDepth, float4 maskRect, float2 p, float nearestZ)
{
    float2 at = maskRect.xy + p;
    float2 offset = frac(at) - 0.5;
    float2 weight = abs(offset);
    if (max(weight.x, weight.y) < 0.001)
        return nearestZ;
    int2 stepDir = int2(sign(offset));
    int2 cell = int2(at);
    float2 diagonal = float2(cell + stepDir) + 0.5 - maskRect.xy;
    if (!inLightView(maskRect, diagonal))
        return nearestZ;
    float zx = texDepth.Load(int3(cell + int2(stepDir.x, 0), 0)).r;
    float zy = texDepth.Load(int3(cell + int2(0, stepDir.y), 0)).r;
    float zxy = texDepth.Load(int3(cell + stepDir, 0)).r;
    float3 adjacent = float3(zx, zy, zxy);
    if (any(adjacent <= 0.0) || any(abs(adjacent - nearestZ) > nearestZ * 0.025) ||
        abs((nearestZ - zx) - (zy - zxy)) > nearestZ * 0.003)
        return nearestZ;
    float row0 = lerp(1.0 / nearestZ, 1.0 / zx, weight.x);
    float row1 = lerp(1.0 / zy, 1.0 / zxy, weight.x);
    return 1.0 / lerp(row0, row1, weight.y);
}

public float spriteFootRow(float y, float height)
{
    return floor(y) + floor(height) + 1.0;
}

public float receiverTag(Sampler2D mask, float4 maskRect, float2 p)
{
    float2 at = maskRect.xy + p;
    int2 size = texSize2D(mask);
    int2 cell = clamp(int2(at), int2(0, 0), size - int2(1, 1));
    bool valid = all(bool4(at >= 0.0, at < float2(size)));
    return select(valid, mask.Load(int3(cell, 0)).a, 0.0);
}

public bool sameReceiver(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                         float2 p, float tag, float depth, float2 q)
{
    float other = receiverTag(mask, maskRect, q);
    float z = layerDepth(texDepth, maskRect, q);
    bool valid = inLightView(maskRect, q);
    if (actorCoverage(tag))
    {
        float actorZ = sampleActorDepth(texDepth, maskRect, p);
        return all(bool4(valid, actorCoverage(other),
                         spriteFootRow(p.y, decodeLegacyPositiveActorHeight(tag)) ==
                             spriteFootRow(q.y, decodeLegacyPositiveActorHeight(other)),
                         abs(max(-z, 0.0) - actorZ) <= actorZ * kReceiverDepthBreak));
    }
    bool solid = all(bool2(valid, other >= kRaisedCoverage));
    bool floorMatch = (tag >= kGroundCoverage) == (other >= kGroundCoverage);
    bool spellMatch = (int(round(tag * 255.0)) == kSpellCoverage) ==
                      (int(round(other * 255.0)) == kSpellCoverage);
    bool samePlane = abs(max(z, 0.0) - depth) <= depth * kReceiverDepthBreak;
    return all(bool4(solid, floorMatch, spellMatch, samePlane));
}

public float2 spriteSupport(float2 p, float height)
{
    // Positive heights already count rows to the anchor. A painted sole
    // on or below that row needs the first sample beneath its own texel.
    return floor(p) + float2(0.5, max(1.0, floor(height)) + 0.5);
}

public bool raisedSurface(float tag)
{
    int code = int(tag * 255.0 + 0.5);
    return code == 240 || code == 241;
}

public bool supportTexel(float tag, bool deck)
{
    return deck ? raisedSurface(tag) : tag >= 253.5 / 255.0;
}

public float2 resolveSpriteFloorSupport(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                                        float2 support, bool deck = false, float actorZ = 0.0)
{
    float2 cur = support;
    int limit = actorZ > 0.0 ? int(kLegacyStanceRows) : 8;
    for (int dy = 0; dy < limit; ++dy)
    {
        if (!inLightView(maskRect, cur))
            break;
        float m = loadMaskSurface(mask, maskRect, cur).a;
        if (supportTexel(m, deck))
            return cur;
        if (!actorCoverage(m) || decodeLegacyPositiveActorHeight(m) > 2.5)
            break;
        if (actorZ > 0.0 && sampleActorDepth(texDepth, maskRect, cur) != actorZ)
            break;
        cur.y += 1.0;
    }
    return cur;
}

public float floorSupportDepth(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                               float2 support, bool deck = false)
{
    float2 next = support + float2(0.0, 1.0);
    if (!inLightView(maskRect, support) ||
        !supportTexel(loadMaskSurface(mask, maskRect, support).a, deck))
        return 0.0;
    float z = sampleViewDepth(texDepth, maskRect, support);
    if (z <= 0.0)
        return 0.0;
    if (!inLightView(maskRect, next))
        return z;
    float nextTag = loadMaskSurface(mask, maskRect, next).a;
    if (!supportTexel(nextTag, deck))
        return actorCoverage(nextTag) ? z : 0.0;
    float nextZ = sampleViewDepth(texDepth, maskRect, next);
    return nextZ > 0.0 && abs(z - nextZ) <= z * 0.045 ? z : 0.0;
}

public float spriteSupportDepth(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                                float2 p, float height)
{
    float z = sampleActorDepth(texDepth, maskRect, p);
    return z > 0.0 ? z
                   : floorSupportDepth(mask, texDepth, maskRect,
                                       resolveSpriteFloorSupport(mask, texDepth, maskRect,
                                                                 spriteSupport(p, height)));
}

public float lightViewFade(float4 maskRect, float2 p, float width)
{
    float2 edge = min(p, maskRect.zw - p);
    return smoothstep(0.0, width, min(edge.x, edge.y));
}

float depthSlope(float lo, float center, float hi)
{
    float limit = center * 0.025;
    float left = center - lo;
    float right = hi - center;
    bool lowValid = lo > 0.0 && abs(left) < limit;
    bool highValid = hi > 0.0 && abs(right) < limit;
    if (lowValid && highValid)
        return abs(left - right) < center * 0.003 ? (left + right) * 0.5
                                                 : (abs(left) < abs(right) ? left : right);
    return lowValid ? left : (highValid ? right : 0.0);
}

public float2 relativeDepthGradient(Sampler2D texDepth, float4 maskRect,
                                    float2 p, float dC, float radius)
{
    float dR = sampleViewDepth(texDepth, maskRect, p + float2(radius, 0.0));
    float dL = sampleViewDepth(texDepth, maskRect, p + float2(-radius, 0.0));
    float dD = sampleViewDepth(texDepth, maskRect, p + float2(0.0, radius));
    float dU = sampleViewDepth(texDepth, maskRect, p + float2(0.0, -radius));
    return float2(depthSlope(dL, dC, dR), depthSlope(dU, dC, dD)) / max(dC * radius, 1e-3);
}

float planeDerivative(float lo, float center, float hi, float span)
{
    float left = center / max(lo, 1e-4) - 1.0;
    float right = 1.0 - center / max(hi, 1e-4);
    if (lo > 0.0 && hi > 0.0 && abs(left - right) < 0.002)
        return (left + right) * 0.5;
    float candidate = abs(left) < abs(right) ? left : right;
    return abs(candidate) < 0.025 * span ? candidate : 0.0;
}

public float2 planeGradient(Sampler2D texDepth, float4 maskRect,
                            float2 p, float z, float span = 1.0)
{
    float left = select(p.x >= span, sampleViewDepth(texDepth, maskRect, p - float2(span, 0.0)), 0.0);
    float right = select(p.x + span < maskRect.z,
                         sampleViewDepth(texDepth, maskRect, p + float2(span, 0.0)), 0.0);
    float above = select(p.y >= span, sampleViewDepth(texDepth, maskRect, p - float2(0.0, span)), 0.0);
    float below = select(p.y + span < maskRect.w,
                         sampleViewDepth(texDepth, maskRect, p + float2(0.0, span)), 0.0);
    return float2(planeDerivative(left, z, right, span), planeDerivative(above, z, below, span)) / span;
}

// Raised geometry includes both walkable decks and vertical wall faces.
public bool deckReceiver(float2 slope, float focal)
{
    float2 incline = slope * focal;
    return incline.y < -0.5 && abs(incline.x) < -incline.y;
}

static const float kSupportTolerance = 0.015;

float nearbySupport(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                    float2 anchor, bool deck, float actorZ, float toward, inout float2 support)
{
    for (int i = 0; i < 8; ++i)
    {
        float dx = float(3 << (i / 2)) * ((i & 1) == 0 ? -1.0 : 1.0);
        float2 probe = anchor + float2(toward < 0.0 ? dx : -dx, 0.0);
        if (!inLightView(maskRect, probe))
            continue;
        if (actorZ <= 0.0 && !actorCoverage(loadMaskSurface(mask, maskRect, probe - float2(0.0, 1.0)).a))
            continue;
        float2 candidate = resolveSpriteFloorSupport(mask, texDepth, maskRect, probe, deck, actorZ);
        float z = floorSupportDepth(mask, texDepth, maskRect, candidate, deck);
        if (z > 0.0 && (actorZ <= 0.0 || abs(z - actorZ) <= actorZ * kSupportTolerance))
        {
            support = candidate;
            return z;
        }
    }
    return 0.0;
}

public float floorVisibility(Sampler2D mask, Sampler2D texDepth, float4 maskRect,
                             float2 p, float receiverZ, float2 support, float focal,
                             float actorZ = 0.0, float belowAnchor = 0.0)
{
    if (receiverZ <= 0.0 || !inLightView(maskRect, support))
        return 0.0;
    bool deck = raisedSurface(loadMaskSurface(mask, maskRect, p).a);
    if (deck && actorZ <= 0.0)
        return 0.0;
    p = floor(p) + 0.5;
    float2 anchor = support - float2(0.0, belowAnchor);
    support = resolveSpriteFloorSupport(mask, texDepth, maskRect, support, deck, actorZ);
    float footZ = floorSupportDepth(mask, texDepth, maskRect, support, deck);
    // A tread can support the boots while the center sees the next step.
    // Compare direct samples only. A lower stance needs slope correction.
    bool displaced = actorZ > 0.0 && support.y == anchor.y &&
                     abs(footZ - actorZ) > actorZ * kSupportTolerance;
    if (footZ <= 0.0 || displaced)
    {
        if (!inLightView(maskRect, support))
            return 0.0;
        float tag = loadMaskSurface(mask, maskRect, support).a;
        if (actorZ > 0.0 && (actorCoverage(tag) || int(round(tag * 255.0)) == kSpellCoverage))
        {
            support = anchor;
            footZ = actorZ;
        }
        else
        {
            if (supportTexel(tag, deck) && sampleViewDepth(texDepth, maskRect, support) <= 0.0)
                return 0.0;
            float nearby = nearbySupport(mask, texDepth, maskRect, anchor, deck, actorZ,
                                         p.x - anchor.x, support);
            if (nearby > 0.0)
                footZ = nearby;
            if (footZ <= 0.0)
            {
                if (actorZ > 0.0)
                {
                    support = anchor;
                    footZ = actorZ;
                }
                else
                {
                    return 0.0;
                }
            }
        }
    }
    float2 span = support - p;
    float extent = max(abs(span.x), abs(span.y));
    float baseline = extent > 8.0 || support.y > anchor.y + 2.0 ? 4.0 : 1.0;
    float2 slope = planeGradient(texDepth, maskRect, p, receiverZ, baseline);
    float2 tilt = slope * focal;
    float wall = max(tilt.y, abs(tilt.x) - max(-tilt.y, 0.0));
    float visible = 1.0 - smoothstep(0.85, 1.85, wall);
    if (actorZ > 0.0)
    {
        float descent = max(0.0, support.y - anchor.y);
        float atFoot = 1.0 - dot(slope, span);
        float atAnchor = atFoot + min(slope.y, 0.0) * descent;
        float error = abs(footZ * atFoot / max(atAnchor, 0.25) - actorZ) / actorZ;
        visible *= 1.0 - smoothstep(0.01, 0.025, error);
    }
    float planeError = abs((1.0 - dot(slope, span)) * (footZ / receiverZ) - 1.0);
    float tolerance = 0.016 + min(extent, 48.0) * 0.0015;
    float samePlane = 1.0 - smoothstep(tolerance, 2.0 * tolerance, planeError);
    if (visible <= 0.004)
        return 0.0;
    // A landing and its ramp can share a continuous depth path without
    // sharing a tangent plane. Hidden spans still need the plane test.
    static const float kDepthGap = 0.042;
    bool hidden = false;
    float previousZ = receiverZ;
    float largestStep = 0.0;
    float chord = 1.0;
    float2 invZ = 1.0 / float2(receiverZ, footZ);
    int steps = clamp(int(ceil(extent)), 1, 160);
    float stride = 1.0 / float(steps);
    for (int i = 1; i < steps; ++i)
    {
        float t = float(i) * stride;
        float2 sampleP = p + span * t;
        float z = sampleViewDepth(texDepth, maskRect, sampleP);
        if (z <= 0.0)
        {
            float m = loadMaskSurface(mask, maskRect, sampleP).a;
            if ((m >= 0.1 && m < 0.9) || int(m * 255.0 + 0.5) == 253)
            {
                hidden = true;
                continue;
            }
        }
        largestStep = max(largestStep, abs(previousZ - z));
        previousZ = z;
        float error = abs(z * lerp(invZ.x, invZ.y, t) - 1.0);
        chord = min(chord, 1.0 - smoothstep(0.018, kDepthGap, error));
        if (hidden && chord <= 0.004)
            break;
    }
    largestStep = max(largestStep, abs(previousZ - footZ));
    float jump = largestStep / max(receiverZ, footZ);
    float connected = hidden ? 0.0 : 1.0 - smoothstep(kReceiverDepthBreak, kDepthGap, jump);
    return visible * max(samePlane * chord, connected) * lightViewFade(maskRect, support, 3.0);
}

public float3 reconstructDepthNormal(Sampler2D texDepth, float4 maskRect,
                                     float2 p, float dC, float focal, float2 principal,
                                     bool cameraFacing)
{
    float2 slope = cameraFacing ? planeGradient(texDepth, maskRect, p, dC, 1.0)
                                : relativeDepthGradient(texDepth, maskRect, p, dC, 1.0);
    float signedFocal = cameraFacing ? focal : -focal;
    return safeNormalize(float3(signedFocal * slope, 1.0 + dot(p - principal, slope)),
                         float3(0.0, 0.0, 1.0));
}

public struct SurfacePaint
{
    public int2 pixel;
    public float2 position;
    public float tag;
    public float depth;
    public float luma;
};

float receiverLuma(Sampler2D scene, Sampler2D mask, Sampler2D texDepth,
                   float4 srcRect, float4 maskRect, SurfacePaint paint, int2 offset)
{
    int2 texel = paint.pixel + offset;
    float2 q = (float2(texel) + 0.5 - srcRect.xy) * (maskRect.zw / srcRect.zw);
    float4 sample = scene.Load(int3(clamp(texel, int2(0, 0), texSize2D(scene) - int2(1, 1)), 0));
    bool valid = all(bool2(sameReceiver(mask, texDepth, maskRect, paint.position, paint.tag,
                                        paint.depth, q),
                           matchesSceneSample(sample.a, actorCoverage(paint.tag))));
    return valid ? luma709(sample.rgb) : paint.luma;
}

public float2 microReliefGradient(Sampler2D scene, Sampler2D mask, Sampler2D texDepth,
                                  float4 srcRect, float4 maskRect, SurfacePaint paint)
{
    return float2(receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(1, 0)) -
                      receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(-1, 0)),
                  receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, 1)) -
                      receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, -1)));
}

public float3 synthesizeScharrNormal(Sampler2D scene, Sampler2D mask, Sampler2D texDepth,
                                     float4 srcRect, float4 maskRect, SurfacePaint paint,
                                     float attenMul, out float outNormVar,
                                     out float2 reliefGradient)
{
    float tl = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(-1, -1));
    float tc = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, -1));
    float tr = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(1, -1));
    float ml = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(-1, 0));
    float mr = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(1, 0));
    float bl = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(-1, 1));
    float bc = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, 1));
    float br = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(1, 1));
    reliefGradient = float2(mr - ml, bc - tc);
    float gx = (3.0 * tl + 10.0 * ml + 3.0 * bl) - (3.0 * tr + 10.0 * mr + 3.0 * br);
    float gy = (3.0 * tl + 10.0 * tc + 3.0 * tr) - (3.0 * bl + 10.0 * bc + 3.0 * br);
    float edgeMag = length(float2(gx, gy));
    outNormVar = clamp(edgeMag * edgeMag * 0.18, 0.0, 0.42);
    float edgeAtten = 1.0 / (1.0 + edgeMag * attenMul);
    return safeNormalize(float3(float2(gx, gy) * (0.28 * edgeAtten), 1.0), float3(0.0, 0.0, 1.0));
}

public float3 synthesizeWideMacroNormal(Sampler2D scene, Sampler2D mask, Sampler2D texDepth,
                                        float4 srcRect, float4 maskRect, SurfacePaint paint)
{
    float wl = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(-3, 0));
    float wr = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(3, 0));
    float wu = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, -3));
    float wd = receiverLuma(scene, mask, texDepth, srcRect, maskRect, paint, int2(0, 3));
    return safeNormalize(float3(float2(wl - wr, wu - wd) * 1.4, 1.0), float3(0.0, 0.0, 1.0));
}

public float3 sampleSpriteSilhouetteNormal(Sampler2D mask, float4 maskRect,
                                           float2 p, float sx, float sy)
{
    static const float kSilhouetteTapX = 1.25;
    static const float kSilhouetteTapY = 1.5;
    float aL = loadMaskSurface(mask, maskRect, p + float2(-kSilhouetteTapX, 0.0)).a;
    float aR = loadMaskSurface(mask, maskRect, p + float2(kSilhouetteTapX, 0.0)).a;
    float aU = loadMaskSurface(mask, maskRect, p + float2(0.0, -kSilhouetteTapY)).a;
    float aD = loadMaskSurface(mask, maskRect, p + float2(0.0, kSilhouetteTapY)).a;
    float sL = (aL >= 0.1 && aL < 0.9) ? 1.0 : 0.0;
    float sR = (aR >= 0.1 && aR < 0.9) ? 1.0 : 0.0;
    float sU = (aU >= 0.1 && aU < 0.9) ? 1.0 : 0.0;
    float sD = (aD >= 0.1 && aD < 0.9) ? 1.0 : 0.0;
    return safeNormalize(float3((sL - sR) * sx, (sU - sD) * sy, 1.0), float3(0.0, 0.0, 1.0));
}

public float windowTransmission(float4 material)
{
    static const float4 kPane = float4(0.77, 0.65, 0.46, 0.94);
    return all(abs(material - kPane) <= 0.5 / 255.0) ? 0.40 : 1.0;
}

public float castOpacity(float shadow, float luma)
{
    return min(shadow, kMaxProjectedOpacity) * (1.0 - 0.22 * smoothstep(0.18, 0.34, luma));
}

public float projectedOpacity(float coverage, float strength)
{
    float density = coverage * strength * (1.75 + 3.50 * strength);
    float shoulder = lerp(0.76, kMaxProjectedOpacity, smoothstep(0.65, 1.90, strength));
    return shoulder * density / (1.0 + density);
}
