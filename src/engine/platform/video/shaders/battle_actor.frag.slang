import psx_texel;
import light_coverage;

struct BattleActorUboData
{
    float4 roleInfo;
    SpriteFloorData floors;
};

[[vk::binding(1, 3)]] ConstantBuffer<BattleActorUboData> battleActorUbo;

[shader("fragment")]
float4 main(PsxVertOut v, float4 pixel : SV_Position) : SV_Target0
{
    // Only opaque textured battle combatant pixels participate in behind-occluder reveal.
    if (v.textureMode == 0u || semiTransparentTag(v.vertexColor.a))
        discard;
    // A rider's support cannot also reveal its own sprite as a hidden enemy.
    if (spriteFloor(battleActorUbo.floors, pixel.xy, v.vInvViewDepth) > 0.0)
        discard;
    int2 resolved = int2(resolveTexelAt(v, int2(floor(resolveAuxStableUV(v)))));
    float4 texel = spriteArt() ? spriteTexel(v, resolved) : fetchResolvedTexel(v, resolved);
    if (!isTexelOpaque(texel))
        discard;
    float3 color = min(texel.rgb * v.vertexColor.rgb * (255.0 / 128.0), float3(1.0, 1.0, 1.0));
    return float4(color, battleActorUbo.roleInfo.x);
}
