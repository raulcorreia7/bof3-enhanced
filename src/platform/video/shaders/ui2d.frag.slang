struct UI2dFragIn
{
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
    [[vk::location(1)]] float4 vCol : COLOR0;
};

[[vk::binding(0, 2)]] Sampler2D texSrc;

struct UI2dFragUboData
{
    float4 texInfo;
};

[[vk::binding(0, 3)]] ConstantBuffer<UI2dFragUboData> ui2dFragUbo;

// Slang's built-in fwidth() bumps SPIR-V output to 1.4; OpFwidth is core SPIR-V 1.0.
float2 spirvFwidth(float2 v)
{
    return spirv_asm
    {
        result:$$float2 = OpFwidth $v;
    };
}

[shader("fragment")]
float4 main(UI2dFragIn input) : SV_Target0
{
    float2 uv = input.vUv;
    if (ui2dFragUbo.texInfo.z > 0.5)
    {
        float2 texel = input.vUv * ui2dFragUbo.texInfo.xy;
        float2 fw = max(spirvFwidth(texel), float2(1e-5, 1e-5));
        float2 seam = floor(texel + 0.5);
        float2 delta = clamp((texel - seam) / fw, -0.5, 0.5);
        uv = (seam + delta) / ui2dFragUbo.texInfo.xy;
    }
    return input.vCol * texSrc.Sample(uv);
}
