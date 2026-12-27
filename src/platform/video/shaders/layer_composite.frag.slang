import color_space;

struct LayerCompositeIn
{
    float4 fragCoord : SV_Position;
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
};

[[vk::binding(0, 2)]] Sampler2D texWorld;
[[vk::binding(1, 2)]] Sampler2D texGameUI;
[[vk::binding(2, 2)]] Sampler2D texTopFade;

struct LayerCompositeUboData
{
    float4 srcRect;     // x, y, w, h in world pixels
    float4 layerUvRect; // u0, v0, du, dv in normalized per-page layer UVs
    float2 texSize;     // world texture width, height
    float2 flags;       // x = has_ui (0/1), y = has_top (0/1)
    float4 modeInfo;    // debug view, scene curve, HDR and linear input bits, headroom relative to paper white
};

[[vk::binding(0, 3)]] ConstantBuffer<LayerCompositeUboData> layerCompositeUbo;

float3 CheckerBackdrop(float2 px)
{
    int2 cell = int2(floor(px / 12.0));
    float odd = float((cell.x + cell.y) & 1);
    return lerp(float3(0.06, 0.07, 0.09), float3(0.11, 0.13, 0.16), odd);
}

[shader("fragment")]
float4 main(LayerCompositeIn input) : SV_Target0
{
    float2 worldUv =
        (layerCompositeUbo.srcRect.xy + input.vUv * layerCompositeUbo.srcRect.zw) /
        max(layerCompositeUbo.texSize, float2(1.0, 1.0));
    float2 layerUv = layerCompositeUbo.layerUvRect.xy + input.vUv * layerCompositeUbo.layerUvRect.zw;
    float3 world = texWorld.Sample(worldUv).rgb;
    float4 uiLayer =
        layerCompositeUbo.flags.x > 0.5 ? texGameUI.Sample(layerUv) : float4(0.0, 0.0, 0.0, 1.0);
    float4 topLayer =
        layerCompositeUbo.flags.y > 0.5 ? texTopFade.Sample(layerUv) : float4(0.0, 0.0, 0.0, 1.0);

    int mode = int(layerCompositeUbo.modeInfo.x + 0.5);
    int colorFlags = int(layerCompositeUbo.modeInfo.z + 0.5);
    bool linearIn = (colorFlags & 2) != 0;
    if (mode == 1)
        return float4(linearIn ? sceneRgb(world) : world, 1.0);
    if (mode == 2)
    {
        float3 bg = CheckerBackdrop(input.fragCoord.xy);
        float3 col = clamp(bg * uiLayer.a + uiLayer.rgb, 0.0, 1.0);
        return float4(col, 1.0);
    }
    if (mode == 3)
    {
        float3 bg = CheckerBackdrop(input.fragCoord.xy);
        float3 col = clamp(bg * topLayer.a + topLayer.rgb, 0.0, 1.0);
        return float4(col, 1.0);
    }

    int toneMode = int(layerCompositeUbo.modeInfo.y + 0.5);
    if (toneMode != 0 || linearIn)
    {
        bool sdr = (colorFlags & 1) == 0;
        world = sceneRgb(sceneTone(linearIn ? world : sceneLinear(world), toneMode,
                                   layerCompositeUbo.modeInfo.w, sdr));
    }
    float3 outCol = world;
    if (layerCompositeUbo.flags.x > 0.5)
    {
        // Keep opaque GameUI at paper-white (<= 1.0) while passing HDR world bloom (> 1.0)
        // through transparent areas untouched.
        float3 uiRgb = uiLayer.a < 0.01 ? clamp(uiLayer.rgb, 0.0, 1.0) : uiLayer.rgb;
        outCol = max(outCol * uiLayer.a + uiRgb, float3(0.0, 0.0, 0.0));
    }
    if (layerCompositeUbo.flags.y > 0.5)
    {
        float3 topRgb = topLayer.a < 0.01 ? clamp(topLayer.rgb, 0.0, 1.0) : topLayer.rgb;
        outCol = max(outCol * topLayer.a + topRgb, float3(0.0, 0.0, 0.0));
    }
    return float4(outCol, 1.0);
}
