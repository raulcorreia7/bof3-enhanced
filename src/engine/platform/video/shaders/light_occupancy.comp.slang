[[vk::binding(0, 0)]] Sampler2D lightField;
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> cells;

groupshared uint lit;

// Each group scans a quarter of the image. An eight-bit row describes
// which columns contain RGB radiance, regardless of wall opacity.
[numthreads(16, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID)
{
    if (all(lane.xy == 0))
        lit = 0u;
    GroupMemoryBarrierWithGroupSync();
    uint width, height;
    lightField.GetDimensions(width, height);
    uint row = group.x + group.y * 2u;
    uint startY = row * height / 4u;
    uint endY = (row + 1u) * height / 4u;
    uint result = 0u;
    for (uint x = lane.x; x < width; x += 16u)
    {
        uint3 bits = 0u;
        for (uint y = startY + lane.y; y < endY; y += 8u)
            bits |= asuint(lightField.Load(int3(x, y, 0)).rgb);
        if (any(bits != 0u))
            result |= 1u << (x * 8u / width);
    }
    if (result != 0u)
        InterlockedOr(lit, result);
    GroupMemoryBarrierWithGroupSync();
    if (all(lane.xy == 0))
        cells[group.xy] = float4(float(lit) / 255.0, 0.0, 0.0, 1.0);
}
