import psx_texel;
import color_space;

[[vk::binding(1, 2)]] Sampler2D texNormal;
[[vk::binding(2, 2)]] Sampler2D texOrm;

[shader("fragment")]
float4 main(PsxVertOut v) : SV_Target0
{
    // Honor LightMask fade/dim/wide-wing pass-through and non-luminous battle effect discards.
    if (v.vertexColor.a < 0.25)
        discard;
    float tag = v.vertexColor.a * 255.0;
    if (int(round(tag)) == 131)
        discard;

    bool overlay = fragUbo.fragCtrl.z == 0u;
    if (v.textureMode != 0u)
    {
        int2 resolved = int2(resolveTexelAt(v, int2(floor(resolveAuxStableUV(v)))));
        float4 texel = fetchResolvedTexel(v, resolved);
        if (!isTexelOpaque(texel))
            discard;
        if (overlay)
            return float4(0.5, 0.5, 0.85, 0.0);
        int scale = fragUbo.texScaleRect.w;
        if (scale > 0)
        {
            int2 local = resolved - int2(fragUbo.fragCtrl.xy);
            int2 extent = texSize2D(texNormal) / scale;
            int2 pos = clamp(local, int2(0, 0), max(extent - 1, int2(0, 0))) * scale + scale / 2;
            float2 nxy = float2(0.5, 0.5);
            float roughness = 0.85;
            float metallic = 0.0;
            bool authored = false;
            if ((fragUbo.texScaleRect.z & 1) != 0)
            {
                float4 nTex = texNormal.Load(int3(pos, 0));
                nxy = nTex.xy;
                authored = true;
            }
            if ((fragUbo.texScaleRect.z & 2) != 0)
            {
                int2 oExtent = texSize2D(texOrm) / scale;
                int2 oPos =
                    clamp(local, int2(0, 0), max(oExtent - 1, int2(0, 0))) * scale + scale / 2;
                float4 oTex = texOrm.Load(int3(oPos, 0));
                roughness = oTex.g;
                metallic = oTex.b;
                if ((fragUbo.texScaleRect.z & 4) != 0 && oTex.r < 1.0)
                {
                    // B/A hold ORM555 in the unused alpha range 1..127. Zero is
                    // unassigned. White AO keeps the full legacy roughness and metal.
                    uint ao = 1u + uint(round(saturate(oTex.r) * 30.0));
                    uint orm = (ao << 10u) | (uint(round(saturate(roughness) * 31.0)) << 5u) |
                               uint(round(saturate(metallic) * 31.0));
                    return float4(nxy, float2(orm & 255u, orm >> 8u) / 255.0);
                }
                authored = true;
            }
            // Encode valid authored texels with alpha in [0.5, 1.0] carrying metallic.
            return float4(nxy, roughness, authored ? (0.5 + 0.5 * clamp(metallic, 0.0, 1.0)) : 0.0);
        }
    }
    return float4(0.5, 0.5, 0.85, 0.0);
}
