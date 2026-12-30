// Shared view-depth sampling and multi-scale surface normal reconstruction.
// Requires Sampler2D texDepth, float4 maskRect, color_space, and light_surface.slang.

// Positive Z belongs to terrain. A negative value stores a billboard's
// projected foot plane without turning the sprite into a solid surface.
float layerDepth(float2 p)
{
    int2 sz = texSize2D(texDepth);
    float2 local = clamp(p, float2(0.0, 0.0), max(maskRect.zw - 1.0, float2(0.0, 0.0)));
    int2 c = clamp(int2(maskRect.xy + local), int2(0, 0), sz - int2(1, 1));
    return texDepth.Load(int3(c, 0)).r;
}

float sampleViewDepth(float2 p)
{
    return max(0.0, layerDepth(p));
}

float sampleActorDepth(float2 p)
{
    return max(0.0, -layerDepth(p));
}

// Both points are expressed in logical pixels at the emitter's depth. The last
// component of the displacement is positive away from the camera.
float3 toLocalLight(float2 p, float receiverZ, float4 posZR, float4 view)
{
    float depthRatio = receiverZ / posZR.z;
    return float3(posZR.xy - view.xy - (p - view.xy) * depthRatio,
                  (1.0 - depthRatio) * view.z);
}

bool inLightView(float2 p)
{
    return all(p >= 0.0) && all(p < maskRect.zw);
}

// Four gathers cover a clamped 3x3 neighbourhood. The AO mask tests for
// uncovered UI pixels, while the bilateral filter tests for any shadow.
bool coverageNearby(Sampler2D source, float2 p, float4 rect, bool checkGuard)
{
    float2 invSize = 1.0 / float2(texSize2D(source));
    float2 low = (rect.xy + max(floor(p), 1.0)) * invSize;
    float2 high = (rect.xy + min(floor(p) + 1.0, rect.zw - 1.0)) * invSize;
    float4 a = gatherCoverage(source, low);
    float4 b = gatherCoverage(source, high);
    float4 c = gatherCoverage(source, float2(low.x, high.y));
    float4 d = gatherCoverage(source, float2(high.x, low.y));
    if (checkGuard)
        return any(min(min(a, b), min(c, d)) < 0.1);
    return any(max(max(a, b), max(c, d)) > 0.0);
}

// A point load on an incline can put the receiver behind its own surface. Only
// refine potential hits. Depth zero separates sprites, spells and UI from geometry.
float continuousDepth(float2 p, float nearestZ)
{
    float2 at = maskRect.xy + p;
    float2 offset = frac(at) - 0.5;
    float2 weight = abs(offset);
    if (max(weight.x, weight.y) < 0.001)
        return nearestZ;
    int2 stepDir = int2(sign(offset));
    int2 cell = int2(at);
    float2 diagonal = float2(cell + stepDir) + 0.5 - maskRect.xy;
    if (!inLightView(diagonal))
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

// Keep the billboard height independent of R8 rounding. Authored masks
// carry integer heights, while native masks include the half-texel centre.
float spriteFootRow(float y, float height)
{
    return floor(y) + floor(height) + 1.0;
}

// An actor's interpolated height changes every row, but its foot row is stable.
// Unknown depth and projected geometry cannot share a reconstruction footprint.
static const float kReceiverDepthBreak = 0.024;

// The viewport can start between mask texels. Clamp a tap in the
// physical image so its last column keeps the same owner as surface().
float receiverTag(float2 p)
{
    float2 at = maskRect.xy + p;
    int2 size = texSize2D(mask);
    int2 cell = clamp(int2(at), 0, size - 1);
    bool valid = all(bool4(at >= 0.0, at < float2(size)));
    return select(valid, mask.Load(int3(cell, 0)).a, 0.0);
}

bool sameReceiver(float2 p, float tag, float depth, float2 q)
{
    // The mask and signed depth are independent reads. Clamped taps are
    // safe to issue together, but a tap outside the view owns no surface.
    float other = receiverTag(q);
    float z = layerDepth(q);
    bool valid = inLightView(q);
    if (actorCoverage(tag))
    {
        // Two actors on the same scanline can stand on separate ledges.
        float actorZ = sampleActorDepth(p);
        return all(bool4(valid, actorCoverage(other),
                         spriteFootRow(p.y, actorHeight(tag)) == spriteFootRow(q.y, actorHeight(other)),
                         abs(max(-z, 0.0) - actorZ) <= actorZ * kReceiverDepthBreak));
    }
    bool solid = all(bool2(valid, other >= kRaisedCoverage));
    bool floorMatch = (tag >= kGroundCoverage) == (other >= kGroundCoverage);
    bool spellMatch = (int(round(tag * 255.0)) == kSpellCoverage) ==
                      (int(round(other * 255.0)) == kSpellCoverage);
    bool samePlane = abs(max(z, 0.0) - depth) <= depth * kReceiverDepthBreak;
    return all(bool4(solid, floorMatch, spellMatch, samePlane));
}

float2 spriteSupport(float2 p, float height)
{
    return float2(floor(p.x) + 0.5, spriteFootRow(p.y, height) + 0.5);
}

bool raisedSurface(float tag)
{
    // Raised scenery and its authored material counterpart. Effects and
    // actor heights use separate codes even when they share the same atlas.
    int code = int(tag * 255.0 + 0.5);
    return code == 240 || code == 241;
}

bool supportTexel(float tag, bool deck)
{
    return deck ? raisedSurface(tag) : tag >= 253.5 / 255.0;
}

// The soles on taller poses can extend several logical rows below
// anchor_y with clamped height 0. Step past only those low-foot sprite rows
// onto the floor beneath the sole without crossing solid geometry or tall actors.
float2 resolveSpriteFloorSupport(float2 support, bool deck = false, float actorZ = 0.0)
{
    float2 cur = support;
    int limit = actorZ > 0.0 ? int(kStanceRows) : 8;
    for (int dy = 0; dy < limit; ++dy)
    {
        if (!inLightView(cur))
            break;
        float m = surface(cur).a;
        if (supportTexel(m, deck))
            return cur;
        if (!actorCoverage(m) || actorHeight(m) > 2.5)
            break;
        if (actorZ > 0.0 && sampleActorDepth(cur) != actorZ)
            break;
        cur.y += 1.0;
    }
    return cur;
}

// Two consecutive floor texels below the feet distinguish a supporting
// surface from a missing tile, another actor, or the edge of a prop.
float floorSupportDepth(float2 support, bool deck = false)
{
    float2 next = support + float2(0.0, 1.0);
    if (!inLightView(support) || !inLightView(next) ||
        !supportTexel(surface(support).a, deck) || !supportTexel(surface(next).a, deck))
        return 0.0;
    float z = sampleViewDepth(support);
    float nextZ = sampleViewDepth(next);
    return z > 0.0 && abs(z - nextZ) <= z * 0.025 ? z : 0.0;
}

float spriteSupportDepth(float2 p, float height)
{
    float z = sampleActorDepth(p);
    return z > 0.0 ? z : floorSupportDepth(resolveSpriteFloorSupport(spriteSupport(p, height)));
}

float lightViewFade(float2 p, float width)
{
    float2 edge = min(p, maskRect.zw - p);
    return smoothstep(0.0, width, min(edge.x, edge.y));
}

float depthSlope(float lo, float center, float hi)
{
    // Opposite edges of a silhouette belong to different receivers.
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

float2 relativeDepthGradient(float2 p, float dC, float radius)
{
    float dR = sampleViewDepth(p + float2(radius, 0.0));
    float dL = sampleViewDepth(p + float2(-radius, 0.0));
    float dD = sampleViewDepth(p + float2(0.0, radius));
    float dU = sampleViewDepth(p + float2(0.0, -radius));
    return float2(depthSlope(dL, dC, dR), depthSlope(dU, dC, dD)) / max(dC * radius, 1e-3);
}

// Reciprocal Z is affine on a projected plane. A steep face can move by
// more than two percent per pixel and still have two matching slopes.
float planeDerivative(float lo, float center, float hi, float span)
{
    float left = center / max(lo, 1e-4) - 1.0;
    float right = 1.0 - center / max(hi, 1e-4);
    if (lo > 0.0 && hi > 0.0 && abs(left - right) < 0.002)
        return (left + right) * 0.5;
    float candidate = abs(left) < abs(right) ? left : right;
    return abs(candidate) < 0.025 * span ? candidate : 0.0;
}

float2 planeGradient(float2 p, float z, float span = 1.0)
{
    // A clamped edge tap repeats the centre and invents a flat gradient.
    float left = select(p.x >= span, sampleViewDepth(p - float2(span, 0.0)), 0.0);
    float right = select(p.x + span < maskRect.z, sampleViewDepth(p + float2(span, 0.0)), 0.0);
    float above = select(p.y >= span, sampleViewDepth(p - float2(0.0, span)), 0.0);
    float below = select(p.y + span < maskRect.w, sampleViewDepth(p + float2(0.0, span)), 0.0);
    return float2(planeDerivative(left, z, right, span), planeDerivative(above, z, below, span)) / span;
}

// A panel or a foreground prop can cover both support texels. Require
// corroborating floor beside it at the actor's depth. A hole in measured
// terrain or a depth discontinuity must still cut the shadow.
float nearbySupport(float2 anchor, bool deck, float actorZ, inout float2 support)
{
    for (int i = 0; i < 8; ++i)
    {
        float dx = float(3 << (i / 2)) * ((i & 1) == 0 ? -1.0 : 1.0);
        float2 probe = anchor + float2(dx, 0.0);
        if (!inLightView(probe))
            continue;
        if (actorZ <= 0.0 && !actorCoverage(surface(probe - float2(0.0, 1.0)).a))
            continue;
        float2 candidate = resolveSpriteFloorSupport(probe, deck, actorZ);
        float z = floorSupportDepth(candidate, deck);
        if (z > 0.0 && (actorZ <= 0.0 || abs(z - actorZ) <= actorZ * 0.015))
        {
            support = candidate;
            return z;
        }
    }
    return 0.0;
}

// A boot print can cross a continuous incline but cannot jump a ledge or
// paint a wall. Even coplanar endpoints can straddle a hole in the depth map.
float floorVisibility(float2 p, float receiverZ, float2 support, float focal,
                      float actorZ = 0.0, float belowAnchor = 0.0)
{
    if (receiverZ <= 0.0 || !inLightView(support))
        return 0.0;
    bool deck = raisedSurface(surface(p).a);
    if (deck && actorZ <= 0.0)
        return 0.0;
    p = floor(p) + 0.5;
    float2 anchor = support - float2(0.0, belowAnchor);
    support = resolveSpriteFloorSupport(support, deck, actorZ);
    float footZ = floorSupportDepth(support, deck);
    if (footZ <= 0.0)
    {
        if (!inLightView(support))
            return 0.0;
        float tag = surface(support).a;
        // A sprite or spell hides the floor without changing its plane.
        if (actorZ > 0.0 && (actorCoverage(tag) || int(round(tag * 255.0)) == kSpellCoverage))
        {
            support = anchor;
            footZ = actorZ;
        }
        else
        {
            if (supportTexel(tag, deck) && sampleViewDepth(support) <= 0.0)
                return 0.0;
            footZ = nearbySupport(anchor, deck, actorZ, support);
            if (footZ <= 0.0)
                return 0.0;
        }
    }
    float2 span = support - p;
    float extent = max(abs(span.x), abs(span.y));
    // A longer baseline limits R16 rounding on a receding floor.
    float baseline = extent > 8.0 || support.y > anchor.y + 2.0 ? 4.0 : 1.0;
    float2 slope = planeGradient(p, receiverZ, baseline);
    float2 tilt = slope * focal;
    float wall = max(tilt.y, abs(tilt.x) - max(-tilt.y, 0.0));
    float visible = 1.0 - smoothstep(0.85, 1.85, wall);
    // A desk or ledge can hide the boots and look continuous in screen space.
    // Fade as the supporting surface separates from the actor's own plane.
    if (actorZ > 0.0)
    {
        // Compare both depths at the same row. The visible edge of a wide
        // stance can be many rows closer to the camera than the anchor.
        float descent = max(0.0, support.y - anchor.y);
        float atFoot = 1.0 - dot(slope, span);
        float atAnchor = atFoot + min(slope.y, 0.0) * descent;
        float error = abs(footZ * atFoot / max(atAnchor, 0.25) - actorZ) / actorZ;
        visible *= 1.0 - smoothstep(0.01, 0.025, error);
    }
    float planeError = abs((1.0 - dot(slope, span)) * (footZ / receiverZ) - 1.0);
    // R16 rounding in the local slope is amplified over a long shadow.
    float tolerance = 0.008 + min(extent, 48.0) * 0.001;
    visible *= 1.0 - smoothstep(tolerance, 2.0 * tolerance, planeError);
    if (visible <= 0.0)
        return 0.0;
    float2 invZ = 1.0 / float2(receiverZ, footZ);
    // A one-texel seam must break the contact even when both sides agree.
    // The entire segment lies between two validated, on-screen texel centres.
    int steps = clamp(int(ceil(extent)), 1, 160);
    float stride = 1.0 / float(steps);
    for (int i = 1; i < steps; ++i)
    {
        float t = float(i) * stride;
        float2 sampleP = p + span * t;
        float z = sampleViewDepth(sampleP);
        if (z <= 0.0)
        {
            float m = surface(sampleP).a;
            // A sprite or transient spell standing on continuous floor writes depth 0
            // without creating a void or cliff beneath it.
            if ((m >= 0.1 && m < 0.9) || int(m * 255.0 + 0.5) == 253)
                continue;
        }
        float error = abs(z * lerp(invZ.x, invZ.y, t) - 1.0);
        visible = min(visible, 1.0 - smoothstep(0.010, 0.024, error));
    }
    return visible * lightViewFade(support, 3.0);
}

float3 reconstructDepthNormal(float2 p, float dC, float focal, float2 principal, bool cameraFacing)
{
    float2 slope = cameraFacing ? planeGradient(p, dC, 1.0) : relativeDepthGradient(p, dC, 1.0);
    // Lighting normals face the viewer (+Z in the shading frame), while camera
    // depth increases away from the viewer. Keep the original frame for flat lights.
    float signedFocal = cameraFacing ? focal : -focal;
    return safeNormalize(float3(signedFocal * slope, 1.0 + dot(p - principal, slope)),
                         float3(0.0, 0.0, 1.0));
}

struct SurfacePaint
{
    int2 pixel;
    float2 position;
    float tag;
    float depth;
    float luma;
};

// At a cutout the normal kernel extends the receiver's own paint. Source taps
// are measured in rendered pixels, while the depth and ownership maps are logical.
float receiverLuma(SurfacePaint paint, int2 offset)
{
    int2 texel = paint.pixel + offset;
    float2 q = (float2(texel) + 0.5 - srcRect.xy) * (maskRect.zw / srcRect.zw);
    float4 sample = scene.Load(int3(clamp(texel, 0, texSize2D(scene) - 1), 0));
    bool valid = all(bool2(sameReceiver(paint.position, paint.tag, paint.depth, q),
                           matchesSceneSample(sample.a, actorCoverage(paint.tag))));
    return valid ? luma709(sample.rgb) : paint.luma;
}

float2 microReliefGradient(SurfacePaint paint)
{
    return float2(receiverLuma(paint, int2(1, 0)) - receiverLuma(paint, int2(-1, 0)),
                  receiverLuma(paint, int2(0, 1)) - receiverLuma(paint, int2(0, -1)));
}

// Edge-preserving 3x3 Scharr luminance normal synthesis (eliminates duplicate kernels).
float3 synthesizeScharrNormal(SurfacePaint paint,
                              float attenMul, out float outNormVar, out float2 reliefGradient)
{
    float tl = receiverLuma(paint, int2(-1, -1));
    float tc = receiverLuma(paint, int2(0, -1));
    float tr = receiverLuma(paint, int2(1, -1));
    float ml = receiverLuma(paint, int2(-1, 0));
    float mr = receiverLuma(paint, int2(1, 0));
    float bl = receiverLuma(paint, int2(-1, 1));
    float bc = receiverLuma(paint, int2(0, 1));
    float br = receiverLuma(paint, int2(1, 1));
    reliefGradient = float2(mr - ml, bc - tc);
    float gx = (3.0 * tl + 10.0 * ml + 3.0 * bl) - (3.0 * tr + 10.0 * mr + 3.0 * br);
    float gy = (3.0 * tl + 10.0 * tc + 3.0 * tr) - (3.0 * bl + 10.0 * bc + 3.0 * br);
    float edgeMag = length(float2(gx, gy));
    outNormVar = clamp(edgeMag * edgeMag * 0.18, 0.0, 0.42);
    float edgeAtten = 1.0 / (1.0 + edgeMag * attenMul);
    return safeNormalize(float3(float2(gx, gy) * (0.28 * edgeAtten), 1.0), float3(0.0, 0.0, 1.0));
}

float3 synthesizeWideMacroNormal(SurfacePaint paint)
{
    float wl = receiverLuma(paint, int2(-3, 0));
    float wr = receiverLuma(paint, int2(3, 0));
    float wu = receiverLuma(paint, int2(0, -3));
    float wd = receiverLuma(paint, int2(0, 3));
    return safeNormalize(float3(float2(wl - wr, wu - wd) * 1.4, 1.0), float3(0.0, 0.0, 1.0));
}

float3 sampleSpriteSilhouetteNormal(float2 p, float sx, float sy)
{
    static const float kSilhouetteTapX = 1.25;
    static const float kSilhouetteTapY = 1.5;
    float aL = surface(p + float2(-kSilhouetteTapX, 0.0)).a;
    float aR = surface(p + float2(kSilhouetteTapX, 0.0)).a;
    float aU = surface(p + float2(0.0, -kSilhouetteTapY)).a;
    float aD = surface(p + float2(0.0, kSilhouetteTapY)).a;
    float sL = (aL >= 0.1 && aL < 0.9) ? 1.0 : 0.0;
    float sR = (aR >= 0.1 && aR < 0.9) ? 1.0 : 0.0;
    float sU = (aU >= 0.1 && aU < 0.9) ? 1.0 : 0.0;
    float sD = (aD >= 0.1 && aD < 0.9) ? 1.0 : 0.0;
    return safeNormalize(float3((sL - sR) * sx, (sU - sD) * sy, 1.0), float3(0.0, 0.0, 1.0));
}

// The automatic window backplane in applyFieldSources has a warm mask
// behind a raised frame. Allow for UNORM8 rounding without dimming a wick,
// an authored pane or a similarly coloured patch of floor.
float windowTransmission(float4 material)
{
    static const float4 kPane = float4(0.77, 0.65, 0.46, 0.94);
    return all(abs(material - kPane) <= 0.5 / 255.0) ? 0.40 : 1.0;
}

static const float kMaxProjectedOpacity = 0.87;

// Reflected light softens a cast on open paint. Dark grates need the
// full contact range to distinguish a boot from the first exposed row.
float castOpacity(float shadow, float luma)
{
    return min(shadow, kMaxProjectedOpacity) * (1.0 - 0.22 * smoothstep(0.18, 0.34, luma));
}

// Projected coverage is optical depth. A soft shoulder preserves the
// strength control on dense silhouettes and leaves room for bounced light.
float projectedOpacity(float coverage, float strength)
{
    float density = coverage * strength * (1.75 + 3.50 * strength);
    float shoulder = lerp(0.76, kMaxProjectedOpacity, smoothstep(0.65, 1.90, strength));
    return shoulder * density / (1.0 + density);
}
