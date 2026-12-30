import color_space;
import scene_surface;
import shader_noise;

struct BattleRevealIn
{
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
};

[[vk::binding(0, 2)]] Sampler2D scene;
[[vk::binding(1, 2)]] Sampler2D mask;
[[vk::binding(2, 2)]] Sampler2D texBattleActor;
[[vk::binding(3, 2)]] Sampler2D texDepth;

struct BattleRevealUboData
{
    float4 srcRect;
    float4 maskRect;
    float4 params; // mode, linear input, wall depth valid or echo phase, HDR output
};

[[vk::binding(0, 3)]] ConstantBuffer<BattleRevealUboData> battleRevealUbo;

bool isOpaqueOccluderAlpha(float a)
{
    return a > 0.91 && abs(a - (253.0 / 255.0)) > 0.003;
}

// Both video pages share these textures. A fractional silhouette tap at
// a screen boundary must stay on the page owning the current pose.
int2 withinView(int2 p, int2 last)
{
    float4 rect = battleRevealUbo.maskRect;
    int2 lo = clamp(int2(floor(rect.xy)), int2(0), last);
    int2 hi = clamp(int2(ceil(rect.xy + rect.zw)) - int2(1), lo, last);
    return clamp(p, lo, hi);
}

bool hasUiNeighbor(int2 px, int2 maxPx)
{
    return mask.Load(int3(withinView(px + int2(-1, 0), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(withinView(px + int2(1, 0), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(withinView(px + int2(0, -1), maxPx), 0)).a < 0.1 ||
           mask.Load(int3(withinView(px + int2(0, 1), maxPx), 0)).a < 0.1;
}

float blocksActor(int2 p, int2 maxPx)
{
    float4 m = mask.Load(int3(withinView(p, maxPx), 0));
    return isOpaqueOccluderAlpha(m.a) && max3(m.rgb) <= 0.04 ? 1.0 : 0.0;
}

// Alpha is a team ID, not coverage. Filtering the ID first would turn a
// partially covered enemy into a party member and mix the two palettes.
float4 actorAt(int2 px, int2 maxPx)
{
    return texBattleActor.Load(int3(withinView(px, maxPx), 0));
}

float sideAt(int2 px, int2 maxPx, bool party)
{
    float a = actorAt(px, maxPx).a;
    return a >= 0.25 && ((a < 0.8) == party) ? 1.0 : 0.0;
}

float actorSample(int2 cell, float2 f, int2 maxPx, int2 maskMax, out bool party,
                  out float4 side, out float3 color)
{
    float4 a = actorAt(cell, maxPx);
    float4 b = actorAt(cell + int2(1, 0), maxPx);
    float4 c = actorAt(cell + int2(0, 1), maxPx);
    float4 d = actorAt(cell + int2(1, 1), maxPx);
    float4 weights = float4(1.0 - f.x, f.x, 1.0 - f.x, f.x) *
                     float4(1.0 - f.y, 1.0 - f.y, f.y, f.y);
    float4 ids = float4(a.a, b.a, c.a, d.a);
    float4 foes = step(0.8, ids);
    float4 allies = step(0.25, ids) - foes;
    party = dot(weights, allies) >= dot(weights, foes);
    side = party ? allies : foes;
    // A visible sprite beside bare terrain is not hidden. Pair the actor and
    // blocker at each logical texel before filtering, including subpixel edges.
    float4 occluded = float4(blocksActor(cell, maskMax),
                             blocksActor(cell + int2(1, 0), maskMax),
                             blocksActor(cell + int2(0, 1), maskMax),
                             blocksActor(cell + int2(1, 1), maskMax));
    weights *= side * occluded;
    float coverage = dot(weights, float4(1.0));
    color = (a.rgb * weights.x + b.rgb * weights.y + c.rgb * weights.z +
             d.rgb * weights.w) / max(coverage, 0.001);
    return coverage;
}

float3 sideRow(int2 p, int2 maxPx, bool party, float2 middle, float x)
{
    float4 row = float4(sideAt(p + int2(-1, 0), maxPx, party), middle,
                        sideAt(p + int2(2, 0), maxPx, party));
    return lerp(row.xyz, row.yzw, x);
}

float2 innerPair(int2 p, int2 maxPx, bool party)
{
    return float2(sideAt(p, maxPx, party), sideAt(p + int2(1, 0), maxPx, party));
}

// Four rows cover the complete bilinear Scharr footprint. The central samples
// are shared with the actor color, leaving twelve additional mask reads.
float4 outlineAt(int2 p, float2 f, int2 hi, bool party, float4 side, float footprint)
{
    int2 dy = int2(0, 1);
    float3 a = sideRow(p - dy, hi, party, innerPair(p - dy, hi, party), f.x);
    float3 b = sideRow(p, hi, party, side.xy, f.x);
    float3 c = sideRow(p + dy, hi, party, side.zw, f.x);
    float3 d = sideRow(p + 2 * dy, hi, party, innerPair(p + 2 * dy, hi, party), f.x);
    float3 top = lerp(a, b, f.y);
    float3 mid = lerp(b, c, f.y);
    float3 bottom = lerp(c, d, f.y);
    float3 weights = float3(3.0, 10.0, 3.0) / 16.0;
    float gx = dot(weights, float3(top.z - top.x, mid.z - mid.x, bottom.z - bottom.x));
    float gy = dot(weights, bottom - top);
    // Opposite gradients cancel across a one-dot crest. Coverage still sees the stroke.
    float inside = min(min(top.y, bottom.y), min(mid.x, mid.z));
    float edge = max(length(float2(gx, gy)), mid.y - inside);
    float aa = 0.12 + 0.18 * footprint;
    float line = smoothstep(0.50 - aa, 0.50 + aa, edge);
    float surround = dot(weights, top + bottom + 2.0 * mid) * 0.25;
    return float4(line, smoothstep(0.46, 1.0, surround), gx, gy);
}

// Keep the grain of the covering wall. A frost tap cannot cross a depth break,
// a bright fixture or the edge of the hidden actor, even on a cropped page.
float3 paneTap(int2 offset, int2 px, int2 hi, bool party, float z, float2 sceneUv,
               float2 stepUv, float3 center, bool linearIn)
{
    int2 q = px + offset;
    float4 rect = battleRevealUbo.maskRect;
    // At fractional wide-view edges only full texels own a complete scene footprint.
    if (any(float2(q) < rect.xy) || any(float2(q) + 1.0 > rect.xy + rect.zw) ||
        any(q < 0) || any(q > hi) || sideAt(q, hi, party) == 0.0 || blocksActor(q, hi) == 0.0)
        return center;
    float dz = abs(texDepth.Load(int3(q, 0)).r - z);
    float w = 1.0 - smoothstep(0.003 * z, 0.012 * z, dz);
    float4 tap = scene.SampleLevel(sceneUv + float2(offset) * stepUv, 0.0);
    if (!matchesSceneSample(tap.a, false))
        return center;
    return lerp(center, linearIn ? sceneRgb(tap.rgb) : tap.rgb, w);
}

float3 frost(int2 px, int2 hi, bool party, float2 sceneUv, float2 invSize,
             float3 center, bool linearIn)
{
    if (battleRevealUbo.params.z < 0.5)
        return center;
    float z = texDepth.Load(int3(px, 0)).r;
    if (z <= 0.0)
        return center;
    float2 stepUv = invSize * battleRevealUbo.srcRect.zw / battleRevealUbo.maskRect.zw;
    float3 taps = paneTap(int2(-1, 0), px, hi, party, z, sceneUv, stepUv, center, linearIn) +
                  paneTap(int2( 1, 0), px, hi, party, z, sceneUv, stepUv, center, linearIn) +
                  paneTap(int2( 0,-1), px, hi, party, z, sceneUv, stepUv, center, linearIn) +
                  paneTap(int2( 0, 1), px, hi, party, z, sceneUv, stepUv, center, linearIn);
    return lerp(center, taps * 0.25, 0.34);
}

// One soft facet per cell. The phase wraps only while that facet is invisible.
// Centered logical coordinates preserve its size and position across aspect ratios.
float echoGlint(float2 p, float phase, float aa)
{
    if (phase < 0.0)
        return 0.0;
    float2 span = float2(9.0, 13.0);
    float2 cell = floor(p / span);
    float2 seed = hash22(cell);
    float age = frac(phase * 2.0 + seed.y);
    float lift = age * (1.0 - age) * 4.0;
    float2 center = (cell + float2(0.25 + 0.5 * seed.x, 0.85 - 0.70 * age)) * span;
    float2 q = abs(p - center);
    float spark = 1.0 - smoothstep(0.38, 1.04 + aa * 0.45, q.x + 0.62 * q.y);
    return spark * lift * lift;
}

// The actor page has team IDs but no per-sprite bounds. Opposing spans
// approximate an inscribed ellipse without joining disconnected silhouettes.
float actorSpan(int2 px, int2 axis, int2 hi, bool party)
{
    static const int kRadius = 16;
    for (int i = 1; i <= kRadius; ++i)
    {
        int2 q = px + i * axis;
        if (any(withinView(q, hi) != q) || sideAt(q, hi, party) == 0.0)
            return float(i) - 0.5;
    }
    return float(kRadius) + 0.5;
}

float actorWindow(int2 px, float2 position, int2 hi, bool party)
{
    int2 x = int2(1, 0);
    int2 y = int2(0, 1);
    float2 lo = float2(actorSpan(px, -x, hi, party), actorSpan(px, -y, hi, party));
    float2 upper = float2(actorSpan(px, x, hi, party), actorSpan(px, y, hi, party));
    float2 delta = 2.0 * (position - float2(px) - 0.5) + lo - upper;
    float2 radius = delta / max(upper + lo, 1.0);
    return (1.0 - smoothstep(0.06, 0.96, dot(radius, radius))) *
           smoothstep(0.5, 3.5, min(min(lo.x, lo.y), min(upper.x, upper.y)));
}

float stipple(float2 p, float window)
{
    static const float kBayer[16] = {
         0,  8,  2, 10, 12,  4, 14,  6,
         3, 11,  1,  9, 15,  7, 13,  5
    };
    int2 cell = int2(floor(p)) & 3;
    float threshold = (kBayer[cell.y * 4 + cell.x] + 0.5) / 16.0;
    return smoothstep(threshold - 0.03, threshold + 0.03, window * 0.60);
}

// Only the continuous interior of a wall can open. Missing depth and
// discontinuities retain the rim, including at the junction of two pillars.
float wallFace(int2 px, int2 hi)
{
    if (battleRevealUbo.params.z < 0.5)
        return 0.0;
    float z = texDepth.Load(int3(px, 0)).r;
    if (z <= 0.0)
        return 0.0;
    static const int2 kAxis[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    float change = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        int2 q = withinView(px + kAxis[i], hi);
        if (blocksActor(q, hi) == 0.0)
            return 0.0;
        change = max(change, abs(texDepth.Load(int3(q, 0)).r - z));
    }
    return 1.0 - smoothstep(0.006, 0.036, change / z);
}

float3 backlight(float3 ink, float3 dark, float bright, float bevel)
{
    float3 lit = lerp(ink, float3(1.0, 0.97, 0.86), 0.32 * bevel);
    return lerp(lit, dark * (0.32 + 0.24 * bevel), bright);
}

[shader("fragment")]
float4 main(BattleRevealIn input) : SV_Target0
{
    float2 invSceneSize = 1.0 / max(float2(texSize2D(scene)), float2(1.0, 1.0));
    float2 sceneUv = clamp(battleRevealUbo.srcRect.xy + input.vUv * battleRevealUbo.srcRect.zw,
                           battleRevealUbo.srcRect.xy + float2(0.5, 0.5),
                           battleRevealUbo.srcRect.xy + battleRevealUbo.srcRect.zw - float2(0.5, 0.5)) *
                     invSceneSize;
    float4 base = scene.SampleLevel(sceneUv, 0.0);
    float4 result = base;

    int mode = int(battleRevealUbo.params.x + 0.5);
    if (mode <= 0)
        return result;

    float2 p = input.vUv * battleRevealUbo.maskRect.zw;
    int2 maskSize = texSize2D(mask);
    int2 maskMax = max(maskSize - int2(1, 1), int2(0, 0));
    int2 actorSize = texSize2D(texBattleActor);
    int2 actorMax = max(actorSize - int2(1, 1), int2(0, 0));
    float2 mp = battleRevealUbo.maskRect.xy + p;
    float2 ap = clamp(mp, battleRevealUbo.maskRect.xy + 0.5,
                      battleRevealUbo.maskRect.xy + battleRevealUbo.maskRect.zw - 0.5);
    int2 px = withinView(int2(mp), maskMax);

    // Derivatives must be evaluated before any per-pixel discard or early return.
    // Native Slang derivatives promote this Vulkan 1.1 target to SPIR-V 1.4.
    float2 pixel;
    __target_switch
    {
    case spirv:
        pixel = spirv_asm { result:$$float2 = OpFwidth $p; };
        break;
    default:
        pixel = fwidth(p);
        break;
    }
    float footprint = saturate(max(pixel.x, pixel.y));
    float4 maskTex = mask.Load(int3(px, 0));
    if (!isOpaqueOccluderAlpha(maskTex.a) || max3(maskTex.rgb) > 0.04)
        return result;

    // Linear alpha can reject an empty footprint, never classify a team.
    if (texBattleActor.SampleLevel(ap / float2(actorSize), 0.0).a < 0.001)
        return result;
    if (hasUiNeighbor(px, maskMax))
        return result;

    int2 cell = int2(floor(ap - 0.5));
    float2 f = frac(ap - 0.5);
    bool party;
    float4 side;
    float3 sprite;
    float cov = actorSample(cell, f, actorMax, maskMax, party, side, sprite);
    if (cov < 0.01)
        return result;

    float4 shape = outlineAt(cell, f, actorMax, party, side, footprint);
    float rim = shape.x;
    float interior = shape.y;
    if (mode == 3 && rim == 0.0)
        return result;
    bool linearIn = battleRevealUbo.params.y > 0.5;
    float3 behind = linearIn ? sceneRgb(base.rgb) : base.rgb;
    float bright = smoothstep(0.40, 0.90, luma709(saturate(behind)));
    float value = saturate(luma709(sprite));
    float weight = lerp(smoothstep(0.02, 0.98, cov), cov, 0.35 * footprint);

    // Slate and clay keep the teams distinguishable over timber, stone and grass.
    float3 dark = party ? float3(0.15, 0.26, 0.35) : float3(0.41, 0.22, 0.17);
    float3 light = party ? float3(0.51, 0.70, 0.74) : float3(0.83, 0.59, 0.41);
    float3 ink = party ? float3(0.48, 0.76, 0.86) : float3(0.94, 0.68, 0.43);
    float3 wash = lerp(dark, light, 0.18 + 0.82 * value);
    float3 n = normalize(float3(-shape.zw, max(interior, 0.08)));
    float grazing = 1.0 - n.z;
    float square = grazing * grazing;
    float fresnel = square * square * grazing;
    float bevel = saturate(dot(n.xy, float2(-0.56, -0.83)));
    float3 edge = backlight(ink, dark, bright, bevel);
    float3 reveal;
    if (mode == 1) // Silhouette
    {
        float3 body = lerp(behind, wash, 0.24 + 0.18 * interior + 0.08 * value);
        reveal = lerp(body, edge, (0.70 + 0.16 * bevel) * rim);
    }
    else if (mode == 2) // Translucent
    {
        float3 pigment = lerp(sprite, wash, 0.10);
        float3 body = lerp(behind, pigment, 0.43 + 0.09 * bright);
        reveal = lerp(body, ink, 0.62 * rim);
    }
    else if (mode == 3) // Contour
    {
        reveal = lerp(behind, lerp(ink, dark, bright), 0.82 * rim);
    }
    else if (mode == 4) // Watercolor
    {
        float3 paper = lerp(float3(0.34, 0.25, 0.20), float3(1.0, 0.91, 0.72), value);
        float3 pigment = lerp(paper, sprite, 0.24);
        reveal = lerp(behind, lerp(pigment, wash, 0.24 + 0.32 * rim), 0.53 + 0.14 * bright);
    }
    else if (mode == 5) // Soft Window
    {
        reveal = lerp(behind, sprite, lerp(0.23, 0.94, interior));
    }
    else
    {
        // The glints and glass live strictly inside the hidden silhouette.
        if (sideAt(px, actorMax, party) == 0.0 || !matchesSceneSample(base.a, false))
            return result;
        if (mode == 6) // Fresnel Glass
        {
            float3 pane = frost(px, maskMax, party, sceneUv, invSceneSize, behind, linearIn);
            float3 body = lerp(pane, lerp(wash, sprite, 0.32), 0.10 + 0.14 * value * interior);
            reveal = lerp(body, edge, rim * (0.50 + 0.32 * fresnel + 0.14 * bevel));
        }
        else if (mode == 7) // Crystal Echo
        {
            float2 centered = p - 0.5 * battleRevealUbo.maskRect.zw;
            float spark = echoGlint(centered, battleRevealUbo.params.z, footprint);
            float3 facet = party ? float3(0.63, 0.91, 0.96) : float3(0.99, 0.77, 0.53);
            float3 body = lerp(behind, lerp(wash, sprite, 0.25), 0.18 + 0.18 * value);
            float3 enamel = lerp(body, backlight(facet, dark, bright, bevel), 0.82 * rim);
            reveal = lerp(enamel, facet, spark * 0.54 * interior);
        }
        else if (mode == 8) // Backlit Rim
        {
            float3 body = lerp(behind, lerp(ink, dark, bright), 0.08 + 0.04 * value);
            float halo = 0.18 * (1.0 - interior);
            float line = rim * (0.68 + 0.18 * fresnel + 0.12 * bevel);
            reveal = lerp(body, edge, max(halo, line));
        }
        else
        {
            float window = actorWindow(px, ap, actorMax, party) * interior;
            float opening = mode == 9 ? stipple(p, window) : window * wallFace(px, maskMax);
            float3 body = lerp(behind, sprite, 0.86 * opening);
            reveal = lerp(body, edge, rim * (0.48 + 0.12 * bevel));
        }
    }
    float3 outRgb = lerp(behind, reveal, weight);
    if (linearIn)
        return float4(sceneLinear(outRgb), result.a);
    return float4(battleRevealUbo.params.w > 0.5 ? max(outRgb, 0.0) : saturate(outRgb), result.a);
}
