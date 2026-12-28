struct ClearVertIn
{
    [[vk::location(0)]] int2 pos : POSITION;
    [[vk::location(1)]] float4 color : COLOR0;
};

struct ClearUboData
{
    float2 targetSize;
    float2 pad;
};

[[vk::binding(0, 1)]] ConstantBuffer<ClearUboData> clearUbo;

struct ClearVertOut
{
    float4 pos : SV_Position;
    [[vk::location(0)]] float4 clearColor : COLOR0;
};

[shader("vertex")]
ClearVertOut main(ClearVertIn input)
{
    ClearVertOut output;
    float x = (float(input.pos.x) / (clearUbo.targetSize.x * 0.5)) - 1.0;
    float y = (float(input.pos.y) / (clearUbo.targetSize.y * 0.5)) - 1.0;
    output.pos = float4(x, -y, 0.0, 1.0);
    output.clearColor = float4(input.color.rgb, 0.0);
    return output;
}
