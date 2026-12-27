import particle_sdf;

struct FragmentInput
{
    [[vk::location(0)]] float2 vUv : LOCATION0;
    [[vk::location(1)]] float4 vColor : LOCATION1;
    [[vk::location(2)]] nointerpolation float vKind : LOCATION2;
    [[vk::location(3)]] nointerpolation float vEmissive : LOCATION3;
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
    if (phase >= 0.125 && phase <= 0.375 && (kind == 1 || (kind >= 4 && kind <= 27)))
    {
        float age = (phase - 0.125) * 4.0;
        float2 invSize = 0.5 * sqrt(dx * dx + dy * dy);
        float2 ink = evalCombatParticle(kind, p, aa, age, invSize);
        mask = ink.x;
        // A facet catches only the brightest value already in the pigment.
        // Dark effects and authored pigments must never become white flashes.
        float peak = max(pigment.r, max(pigment.g, pigment.b));
        pigment = lerp(pigment, peak, 0.46 * saturate(ink.y));
        pigment *= 1.0 - 0.32 * saturate(-ink.y);
    }
    else
        mask = evalParticleKindMask(kind, p, aa);
    float a = mask * input.vColor.a;
    if (a < 0.004)
    {
        discard;
    }
    float boost = 1.0 + input.vEmissive * 0.45;
    return float4(pigment * boost * a, a);
}
