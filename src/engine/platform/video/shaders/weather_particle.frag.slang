import particle_sdf;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    [[vk::location(1)]] float4 vColor : LOCATION1;
    [[vk::location(2)]] nointerpolation float vKind : LOCATION2;
    [[vk::location(3)]] nointerpolation float vEmissive : LOCATION3;
    [[vk::location(4)]] nointerpolation float2 vFlow : LOCATION4;
};

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target0
{
    float2 p = input.vUv * 2.0 - 1.0;
    float2 dx = ddx(p);
    float2 dy = ddy(p);
    float2 footprint = abs(dx) + abs(dy);
    float aa = clamp(0.5 * max(footprint.x, footprint.y), 0.01, 0.24);
    int kind = int(input.vKind + 0.5);
    float phase = input.vKind - float(kind);
    float3 pigment = input.vColor.rgb;
    float mask;
    if (kind == 28) // Sunlit dust
    {
        float r2 = dot(p, p);
        mask = exp2(-5.0 * r2) * saturate(1.0 - r2);
    }
    else if (phase >= 0.125 && phase <= 0.375 && (kind == 1 || (kind >= 4 && kind <= 27)))
    {
        float age = (phase - 0.125) * 4.0;
        float2 invSize = 0.5 * sqrt(dx * dx + dy * dy);
        float2 ink = evalCombatParticle(kind, p, aa, age, invSize);
        // The corona is composited after lighting. Keep the floor visible
        // through overlapping halos while retaining the sharp particle core.
        static const float kCoronaGain = 0.18;
        static const float kCoronaFalloff = 3.8;
        static const float kFacetLight = 0.74;
        float radial = saturate(1.0 - dot(p, p));
        float corona = radial * exp2(-kCoronaFalloff * dot(p, p));
        mask = lerp(ink.x, 1.0, corona * kCoronaGain * saturate(input.vEmissive) * (1.0 - age));
        // A facet catches only the brightest value already in the pigment.
        // Dark effects and authored pigments must never become white flashes.
        float peak = max(pigment.r, max(pigment.g, pigment.b));
        pigment = lerp(pigment, peak, kFacetLight * saturate(ink.y));
        pigment *= 1.0 - 0.32 * saturate(-ink.y);
    }
    else
    {
        float2 flow = input.vFlow * (1.0 - smoothstep(0.13, 0.24, aa) * 0.65);
        mask = evalParticleKindMask(kind, ambientShape(kind, p, flow), aa);
    }
    float a = mask * input.vColor.a;
    if (a < 0.004)
    {
        discard;
    }
    float boost = 1.0 + input.vEmissive * 0.45;
    return float4(pigment * boost * a, a);
}
