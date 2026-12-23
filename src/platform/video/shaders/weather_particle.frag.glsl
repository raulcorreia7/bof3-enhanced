#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float vKind;
layout(location = 3) flat in float vEmissive;

layout(location = 0) out vec4 FragColor;

// Particle kind indices match platform::ParticleKind:
// 0=Rain, 1=RainSplash, 2=Snow, 3=Firefly, 4=Ember, 5=DesertSand, 6=ChrysmSparkle, 7=LeafPetal,
// 8=FlameCinder, 9=FrostShard, 10=ArcaneSpark, 11=HolyMote, 12=AuraMote, 13=ShimmerGlint
void main()
{
    vec2 p = vUv * 2.0 - 1.0;
    int kind = int(vKind + 0.5);
    float mask = 0.0;

    if (kind == 0)
    {
        // Crisp slanted rain streak
        float core = 1.0 - smoothstep(0.15, 0.95, abs(p.x));
        float tail = smoothstep(-1.0, 0.2, p.y) * (1.0 - smoothstep(0.65, 1.0, p.y));
        mask = core * tail;
    }
    else if (kind == 1)
    {
        // Expanding water splash ring
        float d = length(vec2(p.x, p.y * 1.8));
        float ring = 1.0 - smoothstep(0.08, 0.34, abs(d - 0.62));
        mask = ring * smoothstep(1.0, 0.3, d);
    }
    else if (kind == 2)
    {
        // Soft snowflake disc
        float d = length(p);
        mask = 1.0 - smoothstep(0.15, 1.0, d);
        mask *= mask;
    }
    else if (kind == 3 || kind == 4)
    {
        // Glowing firefly / volcanic ember core + halo
        float d = length(p);
        float halo = exp(-d * d * 3.4);
        float core = 1.0 - smoothstep(0.0, 0.35, d);
        mask = clamp(core * 0.85 + halo * 0.65, 0.0, 1.0);
    }
    else if (kind == 5)
    {
        // Wind-blown sand streak
        float core = 1.0 - smoothstep(0.1, 0.95, abs(p.y));
        float len = 1.0 - smoothstep(0.2, 1.0, abs(p.x));
        mask = core * len;
    }
    else if (kind == 6)
    {
        // Twinkling four-point chrysm sparkle
        float d = length(p);
        float star = max(exp(-abs(p.x) * 6.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.y))),
                         exp(-abs(p.y) * 6.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.x))));
        float core = exp(-d * d * 6.0);
        mask = clamp(star * 0.75 + core * 0.75, 0.0, 1.0);
    }
    else if (kind == 7)
    {
        // Tapered leaf / petal silhouette
        float w = max(0.08, 1.0 - abs(p.y));
        float body = 1.0 - smoothstep(w * 0.55, w, abs(p.x));
        float tip = 1.0 - smoothstep(0.75, 1.0, abs(p.y));
        mask = body * tip;
    }
    else if (kind == 8)
    {
        // FlameCinder: flickering ruby-amber glowing ember with tapered rising tail.
        vec2 q = vec2(p.x * (1.1 + 0.55 * clamp(p.y, 0.0, 1.0)), p.y);
        float d = length(q);
        float core = 1.0 - smoothstep(0.0, 0.42, d);
        float halo = exp(-d * d * 4.2);
        mask = clamp(core * 0.90 + halo * 0.65, 0.0, 1.0);
    }
    else if (kind == 9)
    {
        // FrostShard: 6-faceted cerulean hexagonal ice prism SDF.
        vec2 ap = abs(p);
        float hex = max(ap.x * 0.866025 + ap.y * 0.5, ap.y);
        float prism = 1.0 - smoothstep(0.58, 0.82, hex);
        float facet = 1.0 - smoothstep(0.08, 0.34, abs(hex - 0.52));
        mask = clamp(prism * 0.82 + facet * 0.38, 0.0, 1.0);
    }
    else if (kind == 10)
    {
        // ArcaneSpark: sharp cobalt-gold 4-point electric/mana diamond glint.
        float diamond = abs(p.x) + abs(p.y);
        float core = 1.0 - smoothstep(0.0, 0.40, diamond);
        float spikes = max(exp(-abs(p.x) * 9.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.y))),
                           exp(-abs(p.y) * 9.0) * (1.0 - smoothstep(0.0, 1.0, abs(p.x))));
        mask = clamp(core * 0.85 + spikes * 0.95, 0.0, 1.0);
    }
    else if (kind == 11)
    {
        // HolyMote: emerald-gold halo ring with soft star core.
        float d = length(p);
        float core = exp(-d * d * 7.5);
        float ring = (1.0 - smoothstep(0.06, 0.24, abs(d - 0.58))) * 0.55;
        float glow = exp(-d * d * 2.8) * 0.45;
        mask = clamp(core * 0.92 + ring + glow, 0.0, 1.0);
    }
    else if (kind == 12)
    {
        // AuraMote: soft crescent jewel mote floating gently around active actors.
        float outer = 1.0 - smoothstep(0.32, 0.88, length(p));
        float cut = 1.0 - smoothstep(0.18, 0.72, length(p - vec2(0.24, 0.18)));
        float crescent = clamp(outer * (1.0 - cut * 0.65), 0.0, 1.0);
        float core = exp(-dot(p, p) * 6.5) * 0.55;
        mask = clamp(crescent * 0.80 + core, 0.0, 1.0);
    }
    else
    {
        // ShimmerGlint: crisp delicate diamond glint with fine cross rays.
        float diamond = abs(p.x) + abs(p.y);
        float core = 1.0 - smoothstep(0.0, 0.36, diamond);
        float rays = max(exp(-abs(p.x) * 11.0) * (1.0 - smoothstep(0.0, 0.92, abs(p.y))),
                         exp(-abs(p.y) * 11.0) * (1.0 - smoothstep(0.0, 0.92, abs(p.x))));
        mask = clamp(core * 0.90 + rays * 0.82, 0.0, 1.0);
    }

    float a = mask * vColor.a;
    if (a < 0.004)
    {
        discard;
    }
    float boost = 1.0 + vEmissive * 0.45;
    FragColor = vec4(vColor.rgb * boost * a, a);
}
