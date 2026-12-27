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

public float evalParticleKindMask(int kind, float2 p, float aa)
{
    if (kind == 0)
    {
        // Crisp slanted rain streak
        float core = 1.0 - smoothstep(0.15, 0.95, abs(p.x));
        float tail = smoothstep(-1.0, 0.2, p.y) * (1.0 - smoothstep(0.65, 1.0, p.y));
        return core * tail;
    }
    if (kind == 1)
    {
        // Expanding water splash ring
        float d = length(float2(p.x, p.y * 1.8));
        float ring = 1.0 - smoothstep(0.08, 0.34, abs(d - 0.62));
        return ring * (1.0 - smoothstep(0.3, 1.0, d));
    }
    if (kind == 2)
    {
        // Soft snowflake disc
        float d = length(p);
        float m = 1.0 - smoothstep(0.15, 1.0, d);
        return m * m;
    }
    if (kind == 3 || kind == 4)
    {
        // Glowing firefly / volcanic ember core + halo
        float d = length(p);
        float halo = exp(-d * d * 3.4);
        float core = 1.0 - smoothstep(0.0, 0.35, d);
        return clamp(core * 0.85 + halo * 0.65, 0.0, 1.0);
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
        float d = length(p);
        float star = max(exp(-abs(p.x) * 6.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.y))),
                         exp(-abs(p.y) * 6.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.x))));
        float core = exp(-d * d * 6.0);
        return clamp(star * 0.75 + core * 0.75, 0.0, 1.0);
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
        // ArcaneSpark: sharp cobalt-gold 4-point electric/mana diamond glint.
        float diamond = abs(p.x) + abs(p.y);
        float core = 1.0 - smoothstep(0.0, 0.40, diamond);
        float spikes = max(exp(-abs(p.x) * 9.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.y))),
                           exp(-abs(p.y) * 9.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.x))));
        return clamp(core * 0.85 + spikes * 0.95, 0.0, 1.0);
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
        return yoshikawaCelStarGlimmerMask(p);
    }
    if (kind >= 16 && kind <= 27)
        return battleParticle(kind, p, aa);
    // ShimmerGlint (13): crisp delicate diamond glint with fine cross rays.
    float diamond = abs(p.x) + abs(p.y);
    float core = 1.0 - smoothstep(0.0, 0.36, diamond);
    float rays = max(exp(-abs(p.x) * 11.0) * (1.0 - smoothstep(0.0, 0.92, abs(p.y))),
                     exp(-abs(p.y) * 11.0) * (1.0 - smoothstep(0.0, 0.92, abs(p.x))));
    return clamp(core * 0.90 + rays * 0.82, 0.0, 1.0);
}
