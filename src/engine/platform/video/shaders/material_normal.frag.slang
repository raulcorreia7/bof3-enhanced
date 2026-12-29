import psx_texel;
import light_coverage;
import color_space;

[[vk::binding(1, 2)]] Sampler2D texNormal;
[[vk::binding(2, 2)]] Sampler2D texOrm;

// The orthogonal part of the screen-to-UV transform keeps tangent detail
// attached to rotating tiles and mirrored sprites without stretching the lobe.
float2 orientNormal(float2 encoded, float2 dx, float2 dy)
{
    float handed = dx.x * dy.y < dx.y * dy.x ? -1.0 : 1.0;
    float2 u = float2(dx.x + handed * dy.y, dy.x - handed * dx.y);
    float len2 = dot(u, u);
    u = len2 > 1e-8 ? u * rsqrt(len2) : float2(1.0, 0.0);
    float2 n = encoded * 2.0 - 1.0;
    float2 xy = n.x * u + n.y * handed * float2(-u.y, u.x);
    return 0.5 + 0.5 * xy * rsqrt(max(dot(xy, xy), 1.0));
}

[shader("fragment")]
float4 main(PsxVertOut v) : SV_Target0
{
    // UV derivatives must precede coverage discards.
    bool details = (fragUbo.texScaleRect.z & 4) != 0;
    bool hasNormal = (fragUbo.texScaleRect.z & 1) != 0;
    bool hasOrm = (fragUbo.texScaleRect.z & 2) != 0;
    float2 dx = 0.0;
    float2 dy = 0.0;
    if (details && hasNormal)
    {
        float2 uv = v.rawUV;
        dx = spirv_asm { result:$$float2 = OpDPdx $uv; };
        dy = spirv_asm { result:$$float2 = OpDPdy $uv; };
    }
    // Honor LightMask fade/dim/wide-wing pass-through and non-luminous battle effect discards.
    if (passThroughTag(v.vertexColor.a))
        discard;
    float tag = v.vertexColor.a * 255.0;
    if (int(round(tag)) == 131)
        discard;

    bool overlay = fragUbo.fragCtrl.z == 0u;
    if (v.textureMode != 0u)
    {
        int2 resolved = int2(resolveTexelAt(v, int2(floor(resolveAuxStableUV(v, details)))));
        float4 texel = spriteArt() ? spriteTexel(v, resolved) : fetchResolvedTexel(v, resolved);
        if (!isTexelOpaque(texel))
            discard;
        if (overlay)
            return float4(0.5, 0.5, 0.85, 0.0);
        int scale = fragUbo.texScaleRect.w;
        if (scale > 0)
        {
            int2 local = resolved - int2(fragUbo.fragCtrl.xy);
            // RG = (0, 0) is outside the unit normal disk and marks ORM alone.
            float2 nxy = details ? float2(0.0, 0.0) : float2(0.5, 0.5);
            float roughness = 0.85;
            float metallic = 0.0;
            if (hasNormal)
            {
                int2 extent = texSize2D(texNormal) / scale;
                int2 pos = clamp(local, int2(0, 0), max(extent - 1, int2(0, 0))) * scale + scale / 2;
                if (spriteArt()) pos = spriteSample(v, resolved, texSize2D(texNormal));
                nxy = texNormal.Load(int3(pos, 0)).xy;
                if (details)
                {
                    nxy = orientNormal(nxy, dx, dy);
                    // Alpha byte 1 is below the first ORM555 code (4).
                    if (!hasOrm)
                        return float4(nxy, 0.0, 1.0 / 255.0);
                }
            }
            if (hasOrm)
            {
                int2 oExtent = texSize2D(texOrm) / scale;
                int2 oPos =
                    clamp(local, int2(0, 0), max(oExtent - 1, int2(0, 0))) * scale + scale / 2;
                if (spriteArt()) oPos = spriteSample(v, resolved, texSize2D(texOrm));
                float4 oTex = texOrm.Load(int3(oPos, 0));
                roughness = oTex.g;
                metallic = oTex.b;
                if (details && oTex.r < 1.0)
                {
                    // B/A hold ORM555 in the unused alpha range 4..127. Zero is
                    // unassigned. White AO keeps the full legacy roughness and metal.
                    uint ao = 1u + uint(round(saturate(oTex.r) * 30.0));
                    uint orm = (ao << 10u) | (uint(round(saturate(roughness) * 31.0)) << 5u) |
                               uint(round(saturate(metallic) * 31.0));
                    return float4(nxy, float2(orm & 255u, orm >> 8u) / 255.0);
                }
            }
            // Encode valid authored texels with alpha in [0.5, 1.0] carrying metallic.
            return float4(nxy, roughness, hasNormal || hasOrm ? 0.5 + 0.5 * saturate(metallic) : 0.0);
        }
    }
    return float4(0.5, 0.5, 0.85, 0.0);
}
