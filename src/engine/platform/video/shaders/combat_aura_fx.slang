module combat_aura_fx;

import color_space;
import lighting_budget;
import scene_surface;
import stylized_shading;

// Pure engine-core combatant aura, presence, foot shadow, and impact wave module.
// Declares zero global textures or uniform buffers; all inputs are passed explicitly.

public static const int kMaxCombatantAnchors = 6;

public static const uint kAuraFlagMuted = 1u << 0u;
public static const uint kAuraFlagDepthValid = 1u << 2u;
public static const uint kAuraFlagTailoredRowShift = 8u;

// Matches TailLayerUbo (96 bytes std140) and TailRowUbo (256 bytes std140).
public struct TailLayer
{
    public float4 radiance;
    public float4 motion;
    public float4 band;
    public float4 segment;
    public float4 shape;
    public float4 trim;
};

public struct TailRow
{
    public float4 pose;
    public float4 guard[2];
    public float4 limits;
    public TailLayer layer[2];
};

// Matches CombatantAnchorUbo in shader_contracts.h (48 bytes std140).
public struct CombatantAnchor
{
    public float4 anchorPos;             // xy = mask position, z = archetype kind, w = status strength
    public float4 anchorCol;             // rgb = linear pigment, w = beam strength
    public float4 footXY_viewZ_teamSign; // xy = projected feet, z = positive view Z, w = team sign
};

// Matches AuraStyleUbo in shader_contracts.h (48 bytes std140).
public struct AuraStyle
{
    // Row 0 (bytes 0..15): primary aura and presence gains
    public float beamGroundGain;
    public float presenceFillGain;
    public float presenceRimGain;
    public float focusGain;

    // Row 1 (bytes 16..31): arena rim, halo, combined cap, and scene fade
    public float arenaRimGain;
    public float auraHaloGain;
    public float combinedAuraCap;
    public float sceneFade;

    // Row 2 (bytes 32..47): effect level, animation clock, flags, and focal length
    public float effectLevel;
    public float animTime;
    public uint auraFlags;
    public float focalPixels;
};

public AuraStyle defaultAuraStyle()
{
    AuraStyle s;
    s.beamGroundGain = 0.056;
    s.presenceFillGain = 0.032;
    s.presenceRimGain = 0.083;
    s.focusGain = 0.085;
    s.arenaRimGain = 0.072;
    s.auraHaloGain = 0.072;
    s.combinedAuraCap = 0.12;
    s.sceneFade = 1.0;
    s.effectLevel = 1.0;
    s.animTime = 0.0;
    s.auraFlags = 0u;
    s.focalPixels = 256.0;
    return s;
}

// Subtle cool atmospheric haze on distant arena floors behind the combat focus plane.
public float3 evalArenaDepthHaze(float surfaceZ, float focusZ, float lumaGate, AuraStyle aura)
{
    if (surfaceZ <= 0.0 || focusZ <= 0.0 || lumaGate <= 0.0 || aura.effectLevel <= 0.001)
        return float3(0.0, 0.0, 0.0);
    float haze = smoothstep(1.08, 1.40, surfaceZ / focusZ);
    return float3(0.45, 0.60, 0.85) * (haze * 0.016 * min(aura.effectLevel, 1.0) * lumaGate);
}

// Two slow currents rise from the anchor foot with bounded combined amplitude.

// Match a pixel to the nearest combatant footprint independent of active status effects.
public int nearestCombatant(CombatantAnchor combatants[kMaxCombatantAnchors], int count, float2 p,
                            SurfaceSample surface, float surfaceZ)
{
    int clampedCount = clamp(count, 0, kMaxCombatantAnchors);
    float2 foot = p + float2(0.0, surface.actorHeight);
    float2 invExtent =
        surface.isActorCaster ? float2(1.0 / 24.0, 1.0 / 12.0) : float2(1.0 / 10.0, 1.0 / 4.0);
    float closest = 1.0;
    int match = -1;
    for (int i = 0; i < clampedCount; ++i)
    {
        float4 anchor = combatants[i].footXY_viewZ_teamSign;
        if (anchor.x < -500.0)
            continue;
        float2 offset = (foot - anchor.xy) * invExtent;
        float d2 = dot(offset, offset);
        if (d2 >= closest)
            continue;
        if (!surface.isActorCaster && surfaceZ > 0.0 && anchor.z > 0.0 &&
            abs(surfaceZ - anchor.z) > 0.04 * surfaceZ)
            continue;
        match = i;
        closest = d2;
    }
    return match;
}

public float evalCombatantFootShadow(float2 p, float3 foot, float surfaceZ, float floorVis,
                                     float strength, bool depthValid)
{
    float2 d = (p - foot.xy - float2(0.0, 0.6)) / float2(8.5, 2.8);
    float weight = 1.0 - smoothstep(0.04, 1.0, dot(d, d));
    if (weight <= 0.0)
        return 0.0;
    if (depthValid)
    {
        if (surfaceZ <= 0.0)
            return 0.0;
        if (foot.z > 0.0)
            weight *= 1.0 - smoothstep(0.02, 0.04, abs(foot.z - surfaceZ) / surfaceZ);
        weight *= saturate(floorVis);
    }
    return min(weight * 0.32 * max(strength, 0.0), 0.38);
}

public float3 evalCombatantPresence(float3 silhouetteNormal, float3 keyDir, float teamSign,
                                    float visibility, float inkGate, float rimStrength,
                                    AuraStyle style)
{
    float side = saturate(dot(silhouetteNormal.xy, keyDir.xy) * 2.0);
    float3 pigment =
        lerp(float3(0.85, 0.94, 1.0), float3(1.0, 0.93, 0.82), saturate(0.5 + teamSign * 0.5));
    float keyFill = style.presenceFillGain * saturate(dot(silhouetteNormal, keyDir)) *
                    min(max(style.effectLevel, 0.0), 1.0);
    float rim = style.presenceRimGain * saturate(side * rimStrength);
    return (keyFill + pigment * rim) * (saturate(visibility) * inkGate * saturate(style.sceneFade));
}


// Pure geometric shockwave/ripple crest strength for combat impacts.
public float evalCombatImpactWave(float2 p, float4 impactPos, float4 impactColor, AuraStyle style)
{
    if (abs(impactPos.w) <= 0.001)
        return 0.0;
    float2 dv = p - impactPos.xy;
    float dist = length(dv);
    float prog = abs(impactPos.w);
    float rad = max(impactPos.z, 12.0);
    float crest = (dist - prog * rad) / 5.5;
    float wave = impactPos.w < 0.0
                     ? exp(-crest * crest) * (1.0 - prog)
                     : exp(-(dist * dist) / max(rad * rad * 0.45, 16.0)) * (1.0 - prog) *
                           sin(dist * 0.45 - prog * 9.0);
    if (impactPos.w < 0.0)
    {
        float echo = crest + 1.65;
        wave += 0.42 * exp(-echo * echo) * (1.0 - prog);
    }
    return max(wave, 0.0) * impactColor.w * min(max(style.effectLevel, 0.0), 1.25);
}

// Append inside combat_aura_fx, with the existing scene_surface and lighting_budget imports.
// field.xy = pixel minus closest visible actor texel, field.z = signed seed height,
// field.w = owner row + 1. meta = body height, lift, stable phase in radians, envelope.
public float3 evalOrganicAura(float2 pixel, float4 field, float4 meta,
                               CombatantAnchor a, SurfaceSample dst, LightingBudget budget,
                               AuraStyle style, float3 priorSpell, float receiverGate,
                               float pathVisibility, float bounceVisibility)
{
    float3 zero = float3(0.0);
    if (field.w < 0.5 || dst.isUi || dst.isActorCaster || dst.isWater ||
        dst.isGlassFacet || dst.isTransientSpell || dst.isPersistentEmitter ||
        (!dst.isGroundReceiver && !dst.isRaisedReceiver) ||
        a.anchorPos.w <= 0.0 || style.effectLevel <= 0.0 || style.sceneFade <= 0.0 ||
        meta.w <= 0.0 || pathVisibility <= 0.0 || receiverGate <= 0.0)
        return zero;

    float d2 = dot(field.xy, field.xy);
    if (d2 < 0.25 || d2 >= 144.0) return zero;
    float d = sqrt(d2);
    float h = max(meta.x, 6.0);
    float u = (field.z - field.y - meta.y) / h; // positive above the soles
    float x = (pixel.x - a.footXY_viewZ_teamSign.x) / h;
    float phase = meta.z;
    float body = smoothstep(-0.02, 0.16, u) * (1.0 - smoothstep(0.92, 1.22, u));
    float shoulders = smoothstep(0.24, 0.68, u) * (1.0 - smoothstep(0.78, 1.13, u));
    float scale = clamp(h / 30.0, 0.72, 1.45);
    float reach = 1.0 - smoothstep(7.5, 12.0, d);
    float side = field.xy.x / d;
    bool quiet = (style.auraFlags & kAuraFlagMuted) != 0u;
    float clockPhase = quiet ? 0.0 : style.animTime * 0.3926990817; // one turn per 16 s
    float motion = quiet ? 0.0 : 1.0;
    int kind = int(floor(a.anchorPos.z + 0.5));
    if (abs(a.anchorPos.z - 1.5) < 0.01) kind = 1;
    if (kind < 1 || kind > 7) return zero;

    // Stationary, actor-local domain warp. Time enters only via bounded traveling waves.
    float p0 = 5.2 * u + 3.1 * x + phase;
    float w0 = sin(p0);
    float w1 = sin(2.0 * p0 - 8.3 * x + 0.74 * w0);
    float w2 = sin(4.0 * p0 + 5.6 * x + 0.62 * w1);
    float warp = 0.58 * w0 + 0.29 * w1 + 0.13 * w2;
    float bend = 0.65 * warp + 0.22 * side * shoulders;
    float lane = d / scale + bend;
    float curl = x * 7.0 + u * 2.8 + bend * 1.7 + phase;
    float grain = 0.5 + 0.5 * sin(curl * 1.6 + w1);
    float flow = 0.5 + motion * (0.32 * sin(8.5 * u - 5.0 * clockPhase + curl) +
                                 0.18 * sin(14.0 * u - 9.0 * clockPhase - bend + phase));
    float glint = 0.5 + motion * 0.5 * sin(11.0 * u + 3.4 * x + warp - 7.0 * clockPhase + phase);
    float rim = (1.0 - smoothstep(1.0, 2.15, d)) * body *
                (0.45 + 0.55 * glint) * (0.45 + 0.55 * grain);
    float veil = exp2(-0.50 * max(lane, 0.0)) * body;
    float strand = 0.5 + 0.5 * sin(curl + 1.28 * lane);
    float3 tint = saturate(a.anchorCol.rgb);
    float energy = 0.0;
    if (kind == 1 || kind == 3)
    {
        // Rising ki or transformation. Narrow, uneven tongues climb each shoulder.
        energy = veil * (0.16 + 0.84 * flow) * (0.38 + 0.62 * strand) *
                 (0.80 + 0.40 * shoulders);
        if (kind == 3) energy += 0.23 * veil * glint * (1.0 - strand);
    }
    else if (kind == 2)
    {
        // Ward. Chromatic variation stays in the veil, never distorts scene samples.
        float prism = 0.5 + motion * 0.5 * sin(curl + 5.0 * u - 4.0 * clockPhase);
        tint = lerp(tint, float3(0.73, 0.93, 1.0), 0.22 * prism);
        energy = veil * (0.30 + 0.38 * shoulders + 0.32 * glint) * (0.72 + 0.28 * grain);
    }
    else if (kind == 4)
    {
        // Static kinked paths with smooth traveling current, no random retrigger.
        float kink = abs(w1 + 0.42 * w2);
        float arc = 1.0 - smoothstep(0.12, 0.48, abs(sin(1.14 * lane + 2.4 * kink + curl)));
        energy = veil * (0.10 + 0.90 * arc * (0.46 + 0.54 * glint)) * (0.45 + 0.55 * grain);
    }
    else if (kind == 5)
    {
        float drift = 0.5 + motion * 0.5 * sin(5.5 * u - 3.0 * clockPhase + curl + w0);
        energy = body * exp2(-0.38 * max(lane, 0.0)) * (0.14 + 0.72 * drift) *
                 (0.24 + 0.76 * grain);
    }
    else if (kind == 6)
    {
        float thread = 1.0 - smoothstep(0.12, 0.56, abs(sin(curl + 0.84 * lane)));
        float bead = 0.5 + motion * 0.5 * sin(16.0 * u + warp - 8.0 * clockPhase + phase);
        energy = veil * (0.13 + thread * (0.27 + 0.60 * bead)) * (0.45 + 0.55 * shoulders);
    }
    else energy = veil * (0.15 + 0.22 * glint);

    // Sparse rising flecks. No per-frame hash, particle emitter, or screen-space refraction.
    float motes = motion * veil * smoothstep(0.84, 0.99, strand * grain) *
                  (0.5 + 0.5 * sin(22.0 * u + bend - 10.0 * clockPhase + phase));
    float strength = saturate(a.anchorPos.w) * saturate(meta.w) * saturate(style.sceneFade);
    float amp = strength * saturate(pathVisibility) * saturate(receiverGate) * reach;
    float lift = max(meta.y, 0.0) / h;
    float transfer = dst.isGroundReceiver
        ? (1.0 - smoothstep(0.0, 0.52, max(u, 0.0))) * exp2(-4.0 * lift)
        : 0.48 * body;
    float bounce = saturate(bounceVisibility) * transfer * exp2(-0.31 * d);
    float stream = energy * lerp(0.76, 1.0, saturate(a.anchorCol.w)) + 0.15 * motes;
    float3 value = tint * (0.037 * rim + 0.093 * stream + 0.012 * bounce) * amp;
    float priorPeak = max(priorSpell.x, max(priorSpell.y, priorSpell.z));
    float room = max(0.0, min(style.combinedAuraCap, budget.spellAccentCap - max(0.0, priorPeak)));
    float peak = max(value.x, max(value.y, value.z));
    return value * min(1.0, room / max(peak, 0.000001));
}

float softStroke(float delta, float halfWidth)
{
    return 1.0 - smoothstep(0.42 * halfWidth, halfWidth, abs(delta));
}

bool guarded(float4 box, float2 a, float2 b)
{
    if (any(box.zw <= box.xy))
        return false;
    return all(max(a, b) >= box.xy) && all(min(a, b) <= box.zw);
}

float3 motifLobe(TailLayer l, float4 pose, float x, float u, float d, float h, float2 seed,
                 float2 ray)
{
    if (l.radiance.w <= 0.0 || d >= l.motion.w)
        return float3(0.0);
    float2 path = l.segment.zw - l.segment.xy;
    float len2 = dot(path, path);
    if (len2 < 1.0 || dot(ray, l.shape.xy) < 0.18 * d)
        return float3(0.0);
    float tLocal = dot(seed - l.segment.xy, path) / len2;
    float2 residual = seed - l.segment.xy - tLocal * path;
    float valid = softStroke(length(residual), l.shape.z) * softStroke(2.0 * tLocal - 1.0, 1.0);
    if (valid <= 0.0)
        return float3(0.0);
    int id = int(l.motion.x + 0.5);
    float phase = l.motion.y;
    float travel = l.motion.z;
    float reach = clamp(l.motion.w, 2.0, 12.0);
    float z = (u - l.band.x) / max(l.band.y, 0.06);
    float facingX = x * pose.x;
    float side = lerp(1.0, smoothstep(-0.08, 0.10, facingX * l.band.w), abs(l.band.w));
    float arc = softStroke(z, 1.0) * side * valid;
    if (arc <= 0.0)
        return float3(0.0);
    float edge = 1.0 - smoothstep(0.63 * reach, reach, d);
    float turn = sin(4.2 * u + 2.1 * x);
    float warp = turn + 0.38 * sin(8.7 * u - 4.0 * x + 0.5 * turn);
    float lane = d + l.band.z * warp;
    float rise = 0.5 + 0.5 * sin(6.6 * u - phase + 1.7 * x + warp);
    float key = 0.5 + 0.5 * cos(phase + 2.3 * x);
    float width = clamp(l.shape.w, 0.5, 1.0);
    float rim = softStroke(d - 1.0, width);
    float a = 0.0;

    if (id == 1)
    {
        float plume = softStroke(lane - 1.9 - 0.6 * z, width);
        a = 0.25 * rim + 0.75 * plume * (0.25 + 0.75 * rise);
    }
    else if (id == 2)
    {
        float facet = abs(z + 0.32 * x);
        float glint = softStroke(lane - 1.2 - 2.4 * facet, width);
        a = 0.82 * glint * (0.35 + 0.65 * key) + 0.18 * rim * saturate(1.0 - facet);
    }
    else if (id == 3)
    {
        float kink = abs(frac(1.65 * z + 0.31 * x) - 0.5);
        float fork = softStroke(lane - 1.0 - 4.3 * kink, width);
        float tine = softStroke(lane - 2.4 + 2.6 * z, width) * softStroke(z + 0.38, 0.42);
        a = max(fork, 0.55 * tine) * (0.46 + 0.54 * rise);
    }
    else if (id == 4)
    {
        float py = z * h * l.band.y;
        float px = lane - 2.1;
        float lo = py + 0.47;
        float hi = py - 0.47;
        float low = 1.0 - smoothstep(0.10, width * width, px * px + lo * lo);
        float high = 1.0 - smoothstep(0.10, width * width, px * px + hi * hi);
        a = lerp(low, high, 0.5 + 0.5 * sin(phase));
    }
    else if (id == 5)
    {
        float shaft = softStroke(lane - 2.0 + 1.4 * z, width);
        float tip = softStroke(lane - 3.3 + 1.8 * z, width);
        a = (0.72 * shaft + 0.28 * tip * softStroke(z - 0.25, 0.55)) * (0.36 + 0.64 * rise);
    }
    else if (id == 6)
    {
        float bevel = softStroke(lane - 1.15 - 0.4 * abs(z), width);
        a = bevel * (0.25 + 0.75 * key) * (0.40 + 0.60 * saturate(1.0 - abs(z)));
    }
    else if (id == 7 || id == 8)
    {
        float t = id == 7 ? 1.0 - travel : travel;
        float stroke = softStroke(lane - 1.0 - t * (reach - 2.0), width);
        float slit = softStroke(z + 0.43 * facingX, 0.74);
        a = stroke * slit * (0.50 + 0.50 * rise);
    }
    float tipMix = smoothstep(0.91, 0.98, tLocal) * l.trim.w;
    float3 pigment = lerp(l.radiance.xyz, l.trim.xyz, tipMix);
    return pigment * (l.radiance.w * saturate(a) * arc * edge);
}

public float3 tailoredLobe(TailRow row, float2 p, float4 f, float4 meta, float2 foot,
                           SurfaceSample dst, float gate, float bounceVis, float remaining)
{
    if (f.w < 1.0 || dst.isUi || dst.isActorCaster || dst.isWater || dst.isGlassFacet ||
        dst.isTransientSpell || dst.isPersistentEmitter ||
        (!dst.isGroundReceiver && !dst.isRaisedReceiver) || gate <= 0.0 || remaining <= 0.0)
        return float3(0.0);
    float d2 = dot(f.xy, f.xy);
    if (d2 < 0.25 || d2 >= 144.0)
        return float3(0.0);
    float2 seed = p - f.xy - foot;
    if (guarded(row.guard[0], seed, p - foot) || guarded(row.guard[1], seed, p - foot))
        return float3(0.0);
    float h = max(6.0, meta.x);
    float u = (f.z - meta.y - f.y) / h;
    float x = (p.x - f.x - foot.x) / h - row.pose.y * u;
    float d = sqrt(d2);
    float3 a = motifLobe(row.layer[0], row.pose, x, u, d, h, seed, f.xy);
    float3 b = motifLobe(row.layer[1], row.pose, x, u, d, h, seed, f.xy);
    float3 c = a + b;
    float spill = saturate(bounceVis) * row.pose.z * row.pose.w *
                  exp2(-0.42 * d - 4.0 * max(meta.y, 0.0) / h) *
                  (1.0 - smoothstep(5.0, 10.0, d));
    float3 Y = float3(0.2126, 0.7152, 0.0722);
    float3 bounced = c * spill;
    bounced *= min(1.0, row.limits.z / max(dot(bounced, Y), 0.000001));
    float3 outRgb = (c + bounced) * saturate(gate);
    outRgb *= min(1.0, row.limits.x / max(dot(outRgb, Y), 0.000001));
    float cap = min(remaining, row.limits.y);
    float peak = max(outRgb.x, max(outRgb.y, outRgb.z));
    return outRgb * min(1.0, cap / max(peak, 0.000001));
}
