struct UI2dVertIn
{
    [[vk::location(0)]] float2 aPos : POSITION;
    [[vk::location(1)]] float2 aUv : TEXCOORD0;
    [[vk::location(2)]] float4 aCol : COLOR0;
};

struct UI2dUboData
{
    float2 scale;
    float2 translate;
};

[[vk::binding(0, 1)]] ConstantBuffer<UI2dUboData> ui2dUbo;

struct UI2dVertOut
{
    float4 pos : SV_Position;
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
    [[vk::location(1)]] float4 vCol : COLOR0;
};

[shader("vertex")]
UI2dVertOut main(UI2dVertIn input)
{
    UI2dVertOut output;
    output.vUv = input.aUv;
    output.vCol = input.aCol;
    output.pos = float4((input.aPos * ui2dUbo.scale) + ui2dUbo.translate, 0.0, 1.0);
    return output;
}
