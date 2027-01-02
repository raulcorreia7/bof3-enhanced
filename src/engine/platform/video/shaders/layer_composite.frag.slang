import color_space;

#ifdef FACET_COMPOSITE
import scene_surface;
import material_crystal_lava;
[[vk::binding(3, 2)]] Sampler2D texSurfaceAux;
#endif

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
    float4 modeInfo;    // debug view, scene curve, color flags, headroom relative to paper white
#ifdef FACET_COMPOSITE
    float4 facetRect; // logical surface coordinates within the selected page
    float facetGain;
#endif
};

[[vk::binding(0, 3)]] ConstantBuffer<LayerCompositeUboData> layerCompositeUbo;

#ifdef FACET_COMPOSITE
static const int kCarryFacet = 4;
static const int kShadowPlane = 8;

bool facetLighting(float2 uv, bool shadowPlane, float paintAlpha, out float light, out float emission)
{
    emission = 0.0;
    if (shadowPlane)
    {
        light = texSurfaceAux.Sample(uv).a;
        return light < 1.0;
    }

    float4 rect = layerCompositeUbo.facetRect;
    int2 px = int2(rect.xy + uv * rect.zw);
    SurfaceSample surface = decodeSurfaceAux(texSurfaceAux.Load(int3(px, 0)), float3(0.0));
    bool emitter = surface.isGlassFacet && surface.isPersistentEmitter;
    // Filter neighbors carry their own light but never inherit facet emission.
    light = paintAlpha < 0.0 ? -paintAlpha : 1.0;
    emission = emitter ? surface.emissiveWeight * layerCompositeUbo.facetGain : 0.0;
    return (emitter || paintAlpha < 0.0) && !surface.isActorCaster &&
           !surface.isTransientSpell && !surface.isUi;
}
#endif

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
    float4 paint = texWorld.Sample(worldUv);
    float3 world = paint.rgb;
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
    float alpha = 1.0;
#ifdef FACET_COMPOSITE
    // Carry only the visible surface weight through scaling. UI and fades own covered pixels.
    bool shadowPlane = (colorFlags & kShadowPlane) != 0;
    float light, emission;
    if (facetLighting(input.vUv, shadowPlane, paint.a, light, emission))
    {
        static const float kMaxGlint = 0.15;
        float weight = min(kMaxGlint, light * (1.0 + kMaxGlint * emission) - 1.0);
        if (!isVioletPigment(world, true))
            world *= light;
        else if ((colorFlags & kCarryFacet) == 0)
            world = liftVioletFacet(world, weight);
        else if (uiLayer.a == 1.0 && topLayer.a == 1.0 &&
                 !any(uiLayer.rgb > 0.0) && !any(topLayer.rgb > 0.0))
            alpha = shadowPlane ? light : 1.0 - weight;
    }
#endif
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
    return float4(outCol, alpha);
}
