#version 450
#extension GL_GOOGLE_include_directive : require

#include "psx_texel.glsl"

layout(set = 2, binding = 1) uniform sampler2D texNormal;
layout(set = 2, binding = 2) uniform sampler2D texOrm;

void main()
{
    // Honor LightMask fade/dim/wide-wing pass-through and non-luminous battle effect discards.
    if (vertexColor.a < 0.25)
        discard;
    float tag = vertexColor.a * 255.0;
    if (int(round(tag)) == 131)
        discard;

    bool overlay = fragCtrl.z == 0u;
    if (textureMode != 0u)
    {
        float bias = (tpage & 0x2000u) != 0u ? (0.5 + 1.0 / 4096.0) : (1.0 / 512.0);
        ivec2 resolved = ivec2(resolveTexelAt(ivec2(floor(rawUV + bias))));
        vec4 texel = fetchResolvedTexel(resolved);
        if (!isTexelOpaque(texel))
            discard;
        if (overlay)
        {
            FragColor = vec4(0.5, 0.5, 0.85, 0.0);
            return;
        }
        int scale = texScaleRect.w;
        if (scale > 0)
        {
            ivec2 local = resolved - ivec2(fragCtrl.xy);
            ivec2 extent = textureSize(texNormal, 0) / scale;
            ivec2 pos = clamp(local, ivec2(0), max(extent - 1, ivec2(0))) * scale + scale / 2;
            vec2 nxy = vec2(0.5, 0.5);
            float roughness = 0.85;
            float metallic = 0.0;
            bool authored = false;
            if ((texScaleRect.z & 1) != 0)
            {
                vec4 nTex = texelFetch(texNormal, pos, 0);
                nxy = nTex.xy;
                authored = true;
            }
            if ((texScaleRect.z & 2) != 0)
            {
                ivec2 oExtent = textureSize(texOrm, 0) / scale;
                ivec2 oPos = clamp(local, ivec2(0), max(oExtent - 1, ivec2(0))) * scale + scale / 2;
                vec4 oTex = texelFetch(texOrm, oPos, 0);
                roughness = oTex.g;
                metallic = oTex.b;
                authored = true;
            }
            // Encode valid authored texels with alpha in [0.5, 1.0] carrying metallic.
            FragColor = vec4(nxy, roughness, authored ? (0.5 + 0.5 * clamp(metallic, 0.0, 1.0)) : 0.0);
            return;
        }
    }
    FragColor = vec4(0.5, 0.5, 0.85, 0.0);
}
