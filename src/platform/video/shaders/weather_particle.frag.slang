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
    float2 footprint = abs(ddx(p)) + abs(ddy(p));
    float aa = clamp(0.5 * max(footprint.x, footprint.y), 0.01, 0.24);
    float mask = evalParticleKindMask(int(input.vKind + 0.5), p, aa);
    float a = mask * input.vColor.a;
    if (a < 0.004)
    {
        discard;
    }
    float boost = 1.0 + input.vEmissive * 0.45;
    return float4(input.vColor.rgb * boost * a, a);
}
