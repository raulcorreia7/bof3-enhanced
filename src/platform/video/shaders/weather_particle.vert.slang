import color_space;

struct VertexInput
{
    [[vk::location(0)]] float2 pos : LOCATION0;
    [[vk::location(1)]] float2 uv : LOCATION1;
    [[vk::location(2)]] float4 color : LOCATION2;
    [[vk::location(3)]] float2 meta : LOCATION3; // x = particle kind, y = emissive gain
};

[[vk::binding(0, 1)]]
cbuffer ParticleUbo
{
    float2 viewSize;
    float linearTarget;
    float pad;
};

struct VertexOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 vUv : LOCATION0;
    [[vk::location(1)]] float4 vColor : LOCATION1;
    [[vk::location(2)]] nointerpolation float vKind : LOCATION2;
    [[vk::location(3)]] nointerpolation float vEmissive : LOCATION3;
};

[shader("vertex")]
VertexOutput main(VertexInput input)
{
    float2 ndc = (input.pos / max(viewSize, float2(1.0, 1.0))) * 2.0 - 1.0;
    VertexOutput output;
    output.position = float4(ndc.x, -ndc.y, 0.0, 1.0);
    output.vUv = input.uv;
    output.vColor = input.color;
    if (linearTarget > 0.5)
        output.vColor.rgb = sceneLinear(input.color.rgb);
    output.vKind = input.meta.x;
    output.vEmissive = input.meta.y;
    return output;
}
