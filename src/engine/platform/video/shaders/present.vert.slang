struct VsOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 vUv : TEXCOORD0;
};

[shader("vertex")]
VsOut main(uint vertexId : SV_VulkanVertexID)
{
    VsOut o;
    float2 uv = float2((vertexId << 1u) & 2u, vertexId & 2u);
    o.vUv = uv;
    o.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
