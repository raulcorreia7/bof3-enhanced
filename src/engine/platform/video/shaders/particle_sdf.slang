module particle_sdf;

import yoshikawa_stylize;

// Battle particles use local +X for travel, including velocity-stretched quads.
float stroke(float d, float radius, float aa)
{
    return 1.0 - smoothstep(max(0.0, radius - aa), radius + aa, abs(d));
}

float segmentDistance(float2 p, float2 a, float2 b)
{
    float2 axis = b - a;
    return length(p - a - axis * saturate(dot(p - a, axis) / dot(axis, axis)));
}

float battleParticle(int kind, float2 p, float aa)
{
    float2 q = abs(p);
    if (kind == 16) // SlashArc
    {
        float arc = p.y + 0.30 - 0.88 * p.x * p.x;
        float taper = saturate(1.0 - 1.22 * p.x * p.x);
        float edge = stroke(arc, 0.14 * taper, aa);
        float echo = stroke(arc - 0.23, 0.05, aa) * saturate(0.75 - p.x);
        return max(edge, echo * 0.55) * smoothstep(0.0, 0.26, taper);
    }
    if (kind == 17) // ImpactRing
    {
        float r = length(p);
        float spokes = min(min(q.x, q.y), abs(q.x - q.y) * 0.85);
        float burst = stroke(spokes, 0.063, aa) * smoothstep(0.28, 0.58, r);
        return max(stroke(r - 0.56, 0.095, aa), burst * (1.0 - smoothstep(0.62, 0.96, r)));
    }
    if (kind == 18) // ClawRend
    {
        float depth = 1.0 - smoothstep(0.18, 0.92, q.x);
        float y = p.y + 0.15 - 0.34 * p.x * p.x;
        float side = abs(y) - (0.36 - 0.07 * p.x);
        return max(stroke(y, 0.096, aa) * depth,
                   stroke(side, 0.078, aa) * (1.0 - smoothstep(0.14, 0.78, q.x)));
    }
    if (kind == 19) // LightningBolt
    {
        float2 a = float2(0.16, -0.36);
        float2 b = -a;
        float d = min(segmentDistance(p, float2(-0.88, 0.14), a),
                      segmentDistance(p, b, float2(0.88, -0.14)));
        d = min(d, segmentDistance(p, a, b));
        return stroke(d, 0.077, aa) * 0.77 + stroke(d, 0.16, aa) * 0.23;
    }
    if (kind == 20) // VenomBubble
    {
        float r = length(p);
        float gleam = stroke(length(p + float2(0.27, 0.27)), 0.14, aa);
        float body = 0.22 * (1.0 - smoothstep(0.32, 0.69, r));
        return max(gleam, saturate(body + stroke(r - 0.62, 0.091, aa) * 0.86));
    }
    if (kind == 21) // VoidWisp
    {
        float y = p.y + 0.25 * sin(p.x * 4.0);
        float width = 0.14 + 0.24 * smoothstep(-0.78, 0.34, p.x);
        float plume = stroke(y, width, aa) * (1.0 - smoothstep(0.48, 0.94, q.x));
        return plume * (1.0 - 0.88 * stroke(y - 0.06, 0.12, aa) * smoothstep(-0.32, 0.5, p.x));
    }
    if (kind == 22) // RockDebris
    {
        float bevel = max(q.x + 0.44 * q.y, 0.72 * q.x + q.y);
        float chip = max(bevel - 0.78, p.y - p.x * 0.31 - 0.54);
        float facet = smoothstep(-aa, aa, 0.36 * p.x - p.y - 0.15);
        return (1.0 - smoothstep(-aa, aa, chip)) * (0.61 + 0.39 * facet);
    }
    if (kind == 23) // WaterDroplet
    {
        float cap = length(float2(max(0.0, p.x - 0.32), p.y)) - 0.43;
        float drop = max(cap, q.y - 0.36 * (p.x + 0.88));
        float highlight = stroke(length(p - float2(0.36, -0.17)), 0.105, aa);
        return (1.0 - smoothstep(-aa, aa, drop)) * (0.58 + 0.42 * highlight);
    }
    if (kind == 24) // SacredSigil
    {
        float diamond = stroke((q.x + q.y - 0.80) * 0.7071, 0.055, aa);
        float star = 1.0 - smoothstep(0.40 - aa, 0.46 + aa, max(q.x, q.y) + 2.8 * min(q.x, q.y));
        return max(diamond, star);
    }
    if (kind == 25) // StatusSpiral
    {
        float r = length(p);
        float phase = atan2(p.y, p.x + 1e-5) * 0.15915494;
        float winding = abs(frac(r * 2.1 - phase + 0.5) - 0.5) / 2.1;
        return max(stroke(r, 0.10, aa), stroke(winding, 0.07, aa) *
                   (1.0 - smoothstep(0.62, 0.91, r)));
    }
    if (kind == 26) // SoundWave
    {
        float arc = p.x + 0.72 * q.y * q.y;
        float ripple = min(abs(arc), abs(abs(arc) - 0.48));
        float envelope = 1.0 - smoothstep(0.46, 0.87, q.y - 0.17 * arc);
        return stroke(ripple, 0.075, aa) * envelope * (1.0 - smoothstep(0.8, 1.0, q.x));
    }
    // ShieldHex
    float hex = max(0.866025 * q.x + 0.5 * q.y, q.y);
    return max(stroke(hex - 0.66, 0.067, aa),
               0.22 * (1.0 - smoothstep(0.48, 0.66, hex)) + 0.49 * stroke(hex - 0.39, 0.04, aa));
}

// Pixel-averaged exponential rays keep thin glints from blinking out between texels.
float filteredGlint(float2 p, float aa, float falloff, float reach)
{
    float2 q = abs(p);
    float2 lo = q - aa;
    float2 avg = (1.0 - exp(-falloff * (q + aa)) -
                  sign(lo) * (1.0 - exp(-falloff * abs(lo)))) / (2.0 * aa * falloff);
    return dot(avg, 1.0 - smoothstep(0.0, reach, q.yx));
}

// Wind flexes a streak about its velocity axis. Motes and petals roll
// inside their own footprint so their light and their center stay together.
public float2 ambientShape(int kind, float2 p, float2 flow)
{
    float2 bend = flow * saturate(1.0 - p * p);
    if (kind == 0)
        p.x += 0.28 * p.y * bend.x;
    else if (kind == 1)
        p.y *= 1.0 + 0.14 * flow.y;
    else if (kind == 5)
        p.y += 0.29 * p.x * bend.y;
    else if (kind == 7)
    {
        p.x += 0.42 * bend.x * p.y;
        p.x *= 1.0 + 0.44 * abs(flow.y);
    }
    else if (kind == 2 || kind == 3 || kind == 4 || kind == 8)
        p += 0.18 * bend * float2(p.y, -p.x + p.y);
    else if (kind == 11 || kind == 12 || kind == 14 || kind == 24 || kind == 25)
        p += 0.13 * bend * p.yx;
    return p;
}

public float evalParticleKindMask(int kind, float2 p, float aa)
{
    if (kind == 0)
    {
        // A drop travels down local Y. The tapered wake remains aligned
        // with wind even when the drop is narrower than one output pixel.
        static const float kTip = 0.58;
        static const float kWakeWidth = 0.24;
        static const float kTipRadius = 0.48;
        static const float kTipAspect = 2.4;
        float wake = smoothstep(-1.0, kTip, p.y);
        float tip = length(float2(p.x, (p.y - kTip) * kTipAspect));
        float filament = stroke(p.x, kWakeWidth + wake * kWakeWidth, aa);
        return max(stroke(tip, kTipRadius, aa), filament * wake * (1.0 - smoothstep(kTip, 1.0, p.y)));
    }
    if (kind == 1)
    {
        static const float kCrown = 0.64;
        static const float kRingWidth = 0.10;
        static const float kReflection = 0.46;
        float d = length(float2(p.x, p.y * 1.8));
        float rim = stroke(d - kCrown, kRingWidth, aa);
        float echo = stroke(d - kCrown * kReflection, kRingWidth * kReflection, aa);
        return max(rim, echo * kReflection) * saturate(1.0 - p.y);
    }
    if (kind == 2)
    {
        // Six facets resolve to a soft core on distant flakes.
        static const float2 kDiagonal = float2(0.5, 0.8660254);
        static const float kArmWidth = 0.10;
        static const float kFlakeCore = 0.36;
        float2 q = abs(p);
        float arm = min(q.x, abs(dot(q, kDiagonal * float2(1.0, -1.0))));
        float radius = length(p);
        float flake = stroke(arm, kArmWidth, aa) * (1.0 - smoothstep(kFlakeCore, 1.0, radius));
        return max(flake, stroke(radius, kFlakeCore, aa));
    }
    if (kind == 3 || kind == 4)
    {
        static const float kCoreRadius = 0.32;
        static const float kHaloGain = 0.74;
        static const float kHaloFalloff = 3.8;
        float d2 = dot(p,p);
        float halo = saturate(1.0 - d2) * exp2(-kHaloFalloff * d2);
        float core = stroke(length(p), kCoreRadius, aa);
        return lerp(core, 1.0, kHaloGain * halo);
    }
    if (kind == 5)
    {
        // Wind-blown sand streak
        float core = 1.0 - smoothstep(0.1, 0.95, abs(p.y));
        float len = 1.0 - smoothstep(0.2, 1.0, abs(p.x));
        return core * len;
    }
    if (kind == 6)
    {
        // Twinkling four-point chrysm sparkle
        float star = filteredGlint(p, aa, 6.0, 1.0);
        float core = exp(-dot(p, p) * 6.0);
        return saturate(star * 0.55 + core * 0.75);
    }
    if (kind == 7)
    {
        // Tapered leaf / petal silhouette
        float w = max(0.08, 1.0 - abs(p.y));
        float body = 1.0 - smoothstep(w * 0.55, w, abs(p.x));
        float tip = 1.0 - smoothstep(0.75, 1.0, abs(p.y));
        return body * tip;
    }
    if (kind == 8)
    {
        // FlameCinder: flickering ruby-amber glowing ember with tapered rising tail.
        float2 q = float2(p.x * (1.1 + 0.55 * clamp(p.y, 0.0, 1.0)), p.y);
        float d = length(q);
        float core = 1.0 - smoothstep(0.0, 0.42, d);
        float halo = exp(-d * d * 4.2);
        return clamp(core * 0.90 + halo * 0.65, 0.0, 1.0);
    }
    if (kind == 9)
    {
        // FrostShard: 6-faceted cerulean hexagonal ice prism SDF.
        float2 ap = abs(p);
        float hex = max(ap.x * 0.866025 + ap.y * 0.5, ap.y);
        float prism = 1.0 - smoothstep(0.58, 0.82, hex);
        float facet = 1.0 - smoothstep(0.08, 0.34, abs(hex - 0.52));
        return clamp(prism * 0.82 + facet * 0.38, 0.0, 1.0);
    }
    if (kind == 10)
    {
        // ArcaneSpark has broader rays than the fine ShimmerGlint.
        return saturate(0.88 * filteredGlint(p, aa, 9.0, 1.0));
    }
    if (kind == 11)
    {
        // HolyMote: emerald-gold halo ring with soft star core.
        float d = length(p);
        float core = exp(-d * d * 7.5);
        float ring = (1.0 - smoothstep(0.06, 0.24, abs(d - 0.58))) * 0.55;
        float glow = exp(-d * d * 2.8) * 0.45;
        return clamp(core * 0.92 + ring + glow, 0.0, 1.0);
    }
    if (kind == 12)
    {
        // AuraMote: soft crescent jewel mote floating gently around active actors.
        float outer = 1.0 - smoothstep(0.32, 0.88, length(p));
        float cut = 1.0 - smoothstep(0.18, 0.72, length(p - float2(0.24, 0.18)));
        float crescent = clamp(outer * (1.0 - cut * 0.65), 0.0, 1.0);
        float core = exp(-dot(p, p) * 6.5) * 0.55;
        return clamp(crescent * 0.80 + core, 0.0, 1.0);
    }
    if (kind == 14)
    {
        return yoshikawaBrushBeamMask(p);
    }
    if (kind == 15)
    {
        // Preserve the mineral facets where a pixel can actually resolve them.
        float facets = 1.0 - smoothstep(0.06, 0.16, aa);
        float glint = 0.78 * filteredGlint(p, aa, 11.0, 0.96);
        float core = 0.60 * exp(-dot(p, p) * 14.0);
        return lerp(saturate(glint + core), yoshikawaCelStarGlimmerMask(p), facets);
    }
    if (kind >= 16 && kind <= 27)
        return battleParticle(kind, p, aa);
    // ShimmerGlint (13) has fine cross rays.
    return saturate(0.84 * filteredGlint(p, aa, 11.0, 0.92));
}

// The red component describes coverage and the green component a signed
// facet highlight. The emitter owns the palette, opacity envelope and motion.
float2 turnGlyph(float2 p, float slope)
{
    float2 axis = float2(1.0, slope) * rsqrt(1.0 + slope * slope);
    return float2(dot(p, axis), dot(p, float2(-axis.y, axis.x)));
}

float plate(float d, float aa)
{
    return 1.0 - smoothstep(-aa, aa, d);
}

float2 elementalParticle(int kind, float2 p, float aa, float t)
{
    float2 q = abs(p);
    if (kind == 1) // RainSplash: a tidal impact, independent of ambient rain.
    {
        float r = length(p * float2(1.0, 1.72));
        float rim = stroke(r - (0.32 + t * 0.53), 0.11 - t * 0.06, aa);
        float2 bead = float2(q.x - 0.54 * t, p.y + 1.8 * t * (1.0 - t) + 0.20);
        return float2(max(rim, stroke(length(bead), 0.09, aa)), -p.y);
    }
    if (kind == 4 || kind == 8) // Ember, FlameCinder
    {
        float rise = saturate((0.23 - p.y) * 0.93);
        float sway = rise * (0.34 - 0.66 * t + 0.22 * sin(6.6 * rise + 4.1 * t));
        float2 core = float2(p.x - sway, p.y - 0.23);
        float width = kind == 8 ? 0.49 : 0.29;
        float cap = length(float2(core.x, max(core.y, 0.0))) - width;
        float wick = abs(core.x) - width * (1.0 - rise * (1.52 - 0.52 * rise));
        float d = max(cap, max(wick, -p.y - 0.82));
        float heat = stroke(length(core * float2(1.0, 0.77)), width * 0.49, aa);
        float tongue = abs(p.x + 0.34 - 0.13 * p.y) - 0.15 * saturate((p.y + 0.49) * 1.7);
        if (kind == 8)
            d = min(d, max(tongue, abs(p.y + 0.10) - 0.37));
        float flame = plate(d, aa);
        float glow = 1.0 - smoothstep(0.0, 0.26, d);
        return float2(max(flame, 0.34 * glow), 1.56 * heat - 0.56);
    }
    if (kind == 5) // DesertSand: a low ground burst with a trailing grit chip.
    {
        float2 v = turnGlyph(p, -0.25 + 0.46 * t);
        float d = abs(v.y) + abs(v.x - 0.08) * 0.49;
        float grit = length(v + float2(0.41 + t * 0.34, 0.37 * t));
        return float2(max(plate(d - 0.39, aa), 0.73 * stroke(grit, 0.14, aa)), -v.y * 2.4);
    }
    if (kind == 7) // LeafPetal: two folded vanes and a curved spine.
    {
        float2 v = turnGlyph(p, 0.98 - 1.92 * t);
        float spine = v.y + 0.43 * (v.x * v.x - 0.27);
        float width = (0.41 - 0.24 * t) * (1.0 - 1.34 * v.x * v.x);
        return float2(plate(abs(spine) - width, aa), -clamp(spine * 7.0, -0.8, 0.8));
    }
    if (kind == 9) // FrostShard: a pointed crystal cleaved along its long axis.
    {
        float2 v = turnGlyph(p, -0.45 + 0.85 * t);
        float d = max(abs(v.x) + 0.16 * abs(v.y) - 0.38, 1.45 * abs(v.x) + abs(v.y) - 0.88);
        float edge = stroke(v.x - v.y * 0.16, 0.055, aa);
        float face = smoothstep(-aa, aa, v.x + v.y * 0.23);
        return float2(plate(d, aa), max(edge, 0.64 - 1.35 * face));
    }
    if (kind == 11) // HolyMote: a small rising blossom inside a healing pulse.
    {
        float r = length(p);
        float halo = stroke(r - (0.34 + 0.47 * t), 0.082, aa);
        float bud = max(max(q.x, q.y) - 0.42, min(q.x, q.y) + r * 0.19 - 0.18);
        return float2(max(plate(bud, aa), 0.66 * halo), 1.0 - smoothstep(0.0, 0.41, r));
    }
    if (kind == 12) // AuraMote
    {
        float2 v = turnGlyph(p, 1.4 * (t - 0.5));
        float moon = max(length(v) - 0.65, 0.55 - length(v - float2(0.28, -0.19)));
        float spark = stroke(length(v - float2(0.26, 0.52 * t - 0.40)), 0.15, aa);
        return float2(max(plate(moon, aa), spark), spark - v.y * 0.5);
    }
    if (kind == 14) // LightBeam
    {
        float crest = 0.58 - 1.30 * t;
        float bar = plate(q.x - 0.20 - 0.14 * p.y, aa) * (1.0 - smoothstep(0.58, 0.92, q.y));
        float rays = stroke(q.x - 0.48, 0.053, aa) *
                     (1.0 - smoothstep(0.08, 0.48, abs(p.y - crest)));
        return float2(max(bar, 0.67 * rays), 1.0 - smoothstep(0.0, 0.35, abs(p.y - crest)));
    }
    // ChrysmSparkle, ArcaneSpark, ShimmerGlint and StarGlimmer.
    float2 v = abs(turnGlyph(p, (t - 0.42) * (kind == 6 ? 1.42 : 0.62)));
    float falloff = lerp(1.0, 0.76, smoothstep(0.08, 0.20, aa));
    float star = saturate(filteredGlint(v, aa, (kind == 13 ? 16.0 : 10.0) * falloff, 0.96));
    float gem = plate(v.x + v.y - (kind == 6 ? 0.54 : 0.34), aa);
    float diag = stroke(v.x - v.y, 0.051, aa) * (1.0 - smoothstep(0.3, 0.59, length(v)));
    float streak = kind == 10 ? plate(q.y + q.x * 0.26 - 0.20, 1.35 * aa) : 0.0;
    float glint = kind == 15 ? 0.78 * diag : streak;
    return float2(max(max(star, gem), glint), gem - 0.3 * star);
}

float2 impactParticle(int kind, float2 p, float aa, float t)
{
    float2 q = abs(p);
    if (kind == 16 || kind == 18) // SlashArc and ClawRend
    {
        float head = min(0.94, t * 3.2 - 0.12);
        float tail = -0.91 + 1.24 * t * t;
        float line = p.y + 0.27 - (kind == 16 ? 0.85 : 0.42) * p.x * p.x;
        float taper = saturate(1.0 - 1.18 * p.x * p.x);
        float blade = stroke(line, taper * (kind == 16 ? 0.16 : 0.10), aa);
        float sweep = plate(max(p.x - head, tail - p.x), aa);
        float nick = stroke(line, 0.040, aa);
        float echo;
        if (kind == 18)
        {
            float side = abs(line) - (0.36 - 0.095 * p.x);
            echo = stroke(side, 0.087 * taper, aa) * plate(q.x - 0.77, aa);
        }
        else
            echo = 0.56 * stroke(line - 0.23, 0.048, aa) * saturate(0.66 - p.x);
        // The glint moves with the cutting edge and leaves a fading wake.
        static const float kTipWidth = 0.095;
        static const float kTipLift = 0.26;
        static const float kTrailFalloff = 3.5;
        float tip = stroke(length(float2(p.x - head, line)), kTipWidth, aa);
        float wake = exp2(-kTrailFalloff * abs(line)) * taper * (1.0 - t);
        float ink = max(blade, echo) * sweep * smoothstep(0.0, 0.18, taper);
        ink = max(ink, max(tip * taper, kTipLift * wake * sweep));
        return float2(ink, max(nick, tip) - 0.48 * echo);
    }
    if (kind == 17) // ImpactRing
    {
        float r = length(p);
        float front = 0.24 + 0.56 * t;
        float spokes = min(min(q.x, q.y), abs(q.x - q.y) * 0.81);
        float ring = stroke(r - front, 0.14 - 0.09 * t, aa);
        float rays = stroke(spokes, 0.06, aa) * plate(abs(r - front - 0.07) - 0.17, aa);
        static const float kEchoOffset = 0.19;
        static const float kEchoWidth = 0.038;
        static const float kEchoWeight = 0.58;
        static const float kWakeFalloff = 32.0;
        float echo = stroke(r - front + kEchoOffset, kEchoWidth, aa);
        float wake = exp2(-kWakeFalloff * (r - front) * (r - front));
        float shell = max(ring, rays) + kEchoWeight * max(echo, wake * (1.0 - t));
        return float2(shell * (1.0 - smoothstep(0.88, 1.0, r)), rays + ring - echo);
    }
    if (kind == 19) // LightningBolt: one travelling front, no repeated flashes.
    {
        float2 a = float2(0.11, -0.33 + 0.10 * t);
        float2 b = float2(-0.15, 0.34 - 0.15 * t);
        float stem = min(segmentDistance(p, float2(-0.86, 0.12), a),
                         segmentDistance(p, b, float2(0.86, -0.16)));
        stem = min(stem, segmentDistance(p, a, b));
        float fork = min(segmentDistance(p, b, float2(0.25, 0.45)),
                         segmentDistance(p, float2(0.25, 0.45), float2(0.36, 0.74)));
        static const float2 kLeaderElbow = float2(-0.40, -0.44);
        static const float2 kLeaderTip = float2(-0.54, -0.77);
        fork = min(fork, min(segmentDistance(p, a, kLeaderElbow),
                             segmentDistance(p, kLeaderElbow, kLeaderTip)));
        float head = min(1.14, 0.02 + t * 2.45);
        float core = stroke(stem, 0.082, aa);
        float edge = 0.29 * stroke(stem, 0.18, aa);
        float split = stroke(fork, 0.046, aa) * (1.0 - smoothstep(0.4, 0.98, t));
        float ink = max(0.72 * core + edge, 0.78 * split);
        return float2(ink * plate(p.x - head, aa), core - edge - split * 0.65);
    }
    if (kind == 20) // VenomBubble
    {
        float r = length(p);
        float radius = 0.36 + 0.39 * t;
        float bead = stroke(length(p + radius * float2(0.36, 0.44)), 0.125, aa);
        float burst = smoothstep(0.64, 0.98, t);
        float shell = stroke(r - radius, 0.105 - t * 0.044, aa);
        float gap = smoothstep(0.04, 0.28, min(q.x, q.y));
        float mask = max(shell, max(bead, 0.20 * plate(r - radius, aa)));
        return float2(mask * lerp(1.0, gap, burst), bead - 0.35 * shell);
    }
    if (kind == 21) // VoidWisp
    {
        float y = p.y + 0.27 * sin(p.x * 4.2 + t * 3.6);
        float width = 0.14 + 0.26 * smoothstep(-0.83, 0.34, p.x);
        float body = stroke(y, width, aa) * (1.0 - smoothstep(0.44, 0.92, q.x));
        float hollow = stroke(y - 0.04, 0.13, aa) * smoothstep(-0.43, 0.40, p.x);
        return float2(body * (1.0 - hollow * 0.91), -0.35 - hollow * 0.64);
    }
    if (kind == 22) // RockDebris
    {
        float2 v = turnGlyph(p, -0.72 + 1.82 * t);
        float2 u = abs(v);
        float chip = max(max(u.x + u.y * 0.46, u.y + 0.68 * u.x) - 0.75,
                         v.y - 0.33 * v.x - 0.49);
        float plane = smoothstep(-aa, aa, 0.37 * v.x - v.y - 0.12);
        return float2(plate(chip, aa), 1.68 * plane - 0.93);
    }
    if (kind == 23) // WaterDroplet
    {
        float width = 0.30 + 0.17 * t;
        float cap = length(float2(max(0.0, p.x - 0.33), p.y)) - width;
        float body = max(cap, q.y - width * 0.86 * (p.x + 0.96 - 0.41 * t));
        float gleam = stroke(length(p - float2(0.38, -width * 0.42)), 0.10, aa);
        return float2(plate(body, aa) * (0.73 + 0.27 * gleam), gleam - p.y);
    }
    if (kind == 24) // SacredSigil
    {
        float reach = 0.46 + 0.40 * t;
        float outline = stroke((q.x + q.y - reach) * 0.7071, 0.064, aa);
        float core = plate(max(q.x, q.y) + 2.8 * min(q.x, q.y) - 0.51, aa);
        float facet = plate(abs(max(q.x, q.y) - reach) + min(q.x, q.y) - 0.11, aa);
        return float2(max(max(core, facet), 0.80 * outline), max(core, facet) - 0.25 * outline);
    }
    if (kind == 25) // StatusSpiral
    {
        float r = length(p);
        float angle = atan2(p.y, p.x + 1e-5) * 0.15915494;
        float spiral = abs(frac(r * 2.1 - angle + t * 0.64 + 0.5) - 0.5) / 2.1;
        float tail = stroke(spiral, 0.077, aa) * (1.0 - smoothstep(0.56, 0.90, r));
        return float2(max(stroke(r, 0.105, aa), tail), 0.57 - 1.36 * r);
    }
    if (kind == 26) // SoundWave
    {
        float x = p.x + 0.68 * p.y * p.y - (t - 0.50) * 0.56;
        float d = min(abs(x), abs(abs(x) - 0.44));
        float wave = stroke(d, 0.085, aa) * (1.0 - smoothstep(0.42, 0.85, q.y - 0.16 * x));
        return float2(wave * (1.0 - smoothstep(0.8, 0.99, q.x)), x);
    }
    // ShieldHex
    float hex = max(0.866025 * q.x + 0.5 * q.y, q.y);
    float radius = 0.43 + 0.25 * smoothstep(0.0, 0.58, t);
    float glint = stroke(p.x + p.y * 0.55 + 0.81 - 1.62 * t, 0.12, aa);
    float edge = stroke(hex - radius, 0.079, aa);
    float body = (0.14 + 0.44 * glint) * plate(hex - radius, aa);
    return float2(max(edge, body), glint - 0.36 * (1.0 - edge));
}

// Subpixel details become intermittent dots on a rotated weapon only one
// logical pixel tall. Keep a travelling stroke or compact core at that size.
public float2 evalCombatParticle(int kind, float2 p, float aa, float age, float2 invSize)
{
    float t = age * (2.0 - age);
    // A velocity-aligned quad travels along +X. Its flame trails behind the
    // hot core, while a standing flame still rises vertically. A flying ward,
    // bubble or spiral keeps a round head with a short taper in its wake.
    bool stretched = invSize.y > 2.5 * invSize.x;
    bool axial = kind == 4 || kind == 8 || kind == 9;
    bool roundHead = stretched && (kind == 11 || kind == 12 || kind == 20 || kind == 25);
    float2 local = (stretched && axial) ? float2(-p.y, p.x) : p;
    if (roundHead)
        local.x = (p.x - 0.34) * min(4.0, invSize.y / max(invSize.x, 1e-5));
    if (kind == 11 || kind == 12 || kind == 14 || kind == 24 || kind == 25)
    {
        // Only a fraction of a turn over the lifetime, including short casts.
        float2 phase = age * float2(4.2, 6.1) + local.yx * float2(1.8, -1.3);
        float2 flow = sin(phase + 0.42 * sin(phase.yx));
        local += 0.09 * flow * saturate(1.0 - local * local);
    }
    float2 ink = kind >= 16 ? impactParticle(kind, local, aa, t)
                            : elementalParticle(kind, local, aa, t);
    if (roundHead)
    {
        float tail = plate(abs(p.y) - 0.31 * (p.x + 0.85), aa);
        float falloff = smoothstep(-0.88, 0.10, p.x) * (1.0 - smoothstep(0.08, 0.27, p.x));
        float haze = saturate(1.0 - dot(p * p, float2(1.28, 1.65)));
        ink.x = max(ink.x, 0.58 * tail * falloff + 0.32 * haze * haze);
    }
    if (stretched && !roundHead)
    {
        // A narrow inner filament and a wider wake share the particle's velocity axis.
        static const float kWakeWidth = 0.34;
        static const float kWakeGain = 0.56;
        static const float kFilamentWidth = 0.072;
        float taper = saturate(1.0 - dot(p, p));
        float trail = stroke(p.y, taper * kWakeWidth, aa) * taper;
        float filament = stroke(p.y, kFilamentWidth, aa) * taper;
        ink.x = max(ink.x, kWakeGain * trail + filament * (1.0 - t));
        ink.y += filament;
    }
    float small = smoothstep(0.10, 0.235, max(invSize.x, invSize.y));
    float border = smoothstep(0.87, 0.985, max(abs(p.x), abs(p.y)));
    ink.x *= 1.0 - border * (1.0 - small);
    if (small > 0.0)
    {
        bool streak = kind == 5 || kind == 16 || kind == 18 || kind == 19 || kind == 23;
        float center = streak ? (t - 0.5) * 0.42 : 0.0;
        float2 delta = float2(p.x - center, p.y) / max(1.0, 3.0 * invSize);
        float d = dot(delta * delta, streak ? float2(1.0, 1.65) : float2(1.55, 1.55));
        float core = 1.0 - smoothstep(0.03, 1.0, d);
        ink.x = max(ink.x, 0.68 * core * small);
    }
    return float2(saturate(ink.x), ink.y);
}
