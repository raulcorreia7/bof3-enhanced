#version 450
#extension GL_GOOGLE_include_directive : require

#include "psx_texel.glsl"

layout(set = 3, binding = 1) uniform BattleActorUbo
{
    vec4 roleInfo;
};

void main()
{
    // Only opaque textured battle combatant pixels participate in behind-occluder reveal.
    if (textureMode == 0u || vertexColor.a < 0.75)
        discard;
    ivec2 resolved = ivec2(resolveTexelAt(ivec2(floor(resolveAuxStableUV()))));
    vec4 texel = fetchResolvedTexel(resolved);
    if (!isTexelOpaque(texel))
        discard;
    vec3 color = min(texel.rgb * vertexColor.rgb * (255.0 / 128.0), vec3(1.0));
    FragColor = vec4(color, roleInfo.x);
}
