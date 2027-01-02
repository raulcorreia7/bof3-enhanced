import psx_texel;
import scene_surface;
import color_space;
import pbr_brdf;

[[vk::binding(1, 2)]] Sampler2D texNormal;
[[vk::binding(2, 2)]] Sampler2D texOrm;

// The orthogonal part of the screen-to-UV transform keeps tangent detail
// attached to rotating tiles and mirrored sprites without stretching the lobe.
float2 orientNormal(float2 n, float2 dx, float2 dy)
{
    float handed = dx.x * dy.y < dx.y * dy.x ? -1.0 : 1.0;
    float2 u = float2(dx.x + handed * dy.y, dy.x - handed * dx.y);
    float len2 = dot(u, u);
    u = len2 > 1e-8 ? u * rsqrt(len2) : float2(1.0, 0.0);
    float2 xy = n.x * u + n.y * handed * float2(-u.y, u.x);
    return 0.5 + 0.5 * xy;
}

// Preserve full sub-texel detail for 2x/4x/8x authored maps while keeping 1x native identical.
int2 sampleAuxTexelPos(PsxVertOut v, int2 local, int2 resolved, float2 subFrac, int scale,
                       int2 texSize)
{
    int2 maxPos = max(texSize - 1, int2(0, 0));
    if (spriteArt())
    {
        if (scale <= 1)
            return spriteSample(v, resolved, texSize);
        float2 uv = (float2(resolved) + subFrac) / float2(v.uvBounds.zw + 1);
        return clamp(int2(floor(uv * float2(texSize))), int2(0, 0), maxPos);
    }
    if (scale <= 1)
        return clamp(local, int2(0, 0), maxPos);
    int2 extent = max(texSize / scale, int2(1, 1));
    int2 pos = int2(floor((float2(local) + subFrac) * float(scale)));
    return clamp(pos, int2(0, 0), min(extent * scale - 1, maxPos));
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
        __target_switch
        {
        case spirv:
            dx = spirv_asm { result:$$float2 = OpDPdx $uv; };
            dy = spirv_asm { result:$$float2 = OpDPdy $uv; };
            break;
        default:
            dx = ddx(uv);
            dy = ddy(uv);
            break;
        }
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
        float2 stableUV = resolveAuxStableUV(v, details);
        int2 rawCoord = int2(floor(stableUV));
        int2 clampedCoord = clamp(rawCoord, v.uvBounds.xy, v.uvBounds.zw);
        int2 resolved = int2(resolveTexelAt(v, rawCoord));
        float4 texel = spriteArt() ? spriteTexel(v, resolved) : fetchResolvedTexel(v, resolved);
        if (!isTexelOpaque(texel))
            discard;
        if (overlay)
            return float4(0.5, 0.5, 0.85, 0.0);
        int scale = fragUbo.texScaleRect.w;
        if (scale > 0)
        {
            int2 local = resolved - int2(fragUbo.fragCtrl.xy);
            float2 clampedUV = clamp(stableUV, float2(v.uvBounds.xy),
                                     float2(v.uvBounds.zw) + float2(1.0, 1.0));
            float2 subFrac = saturate(clampedUV - float2(clampedCoord));
            // RG = (0, 0) is outside the unit normal disk and marks ORM alone.
            float2 nxy = details ? float2(0.0, 0.0) : float2(0.5, 0.5);
            float roughness = 0.85;
            float metallic = 0.0;
            float extraAlpha2 = 0.0;
            if (hasNormal && details)
            {
                uint width, height, levels;
                texNormal.GetDimensions(0, width, height, levels);
                float2 size = float2(width, height);
                float2 texels = spriteArt() ? size / float2(v.uvBounds.zw + 1) : float2(scale);
                float2 uv = (float2(spriteArt() ? resolved : local) + subFrac) * texels / size;
                float2 gx = dx * texels;
                float2 gy = dy * texels;
                float footprint2 = max(dot(gx, gx), dot(gy, gy));
                float lod = min(0.5 * log2(max(footprint2, 1.0)), float(levels - 1u));
                // RGB mip averages retain normal length. Alpha remains authored height.
                float3 mean = texNormal.SampleLevel(uv, lod).rgb * 2.0 - 1.0;
                extraAlpha2 = mipAlpha2(length(mean), lod);
                float3 unit = safeNormalize(mean, float3(0.0, 0.0, 1.0));
                nxy = orientNormal(unit.xy, dx, dy);
                // Without ORM the classifier supplies roughness later. Byte 1 marks
                // this layout below ORM555, leaving B for the mip contribution.
                if (!hasOrm)
                    return float4(nxy, extraAlpha2, 1.0 / 255.0);
            }
            else if (hasNormal)
            {
                int2 pos = sampleAuxTexelPos(v, local, resolved, subFrac, scale, texSize2D(texNormal));
                nxy = texNormal.Load(int3(pos, 0)).xy;
            }
            if (hasOrm)
            {
                int2 oPos =
                    sampleAuxTexelPos(v, local, resolved, subFrac, scale, texSize2D(texOrm));
                float4 oTex = texOrm.Load(int3(oPos, 0));
                roughness = extraAlpha2 > 0.0 ? mipRoughness(oTex.g, extraAlpha2) : oTex.g;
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
