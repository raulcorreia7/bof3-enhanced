[[vk::binding(0, 0)]] Sampler2D lightField;
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> cells;

// One group owns the interval table. A row is a bit set of columns with
// nonzero emission. Blockers alone must never count as light sources.
static const uint kTileCount = 32u;
static const uint kLanes = 128u;
static const uint kLanesPerRow = kLanes / kTileCount;
static const uint kBatch = 8u;
groupshared uint rows[kTileCount];

[numthreads(16, 8, 1)]
void main(uint id : SV_GroupIndex)
{
    if (id < kTileCount)
        rows[id] = 0u;
    GroupMemoryBarrierWithGroupSync();

    uint width, height;
    lightField.GetDimensions(width, height);
    uint row = id / kLanesPerRow;
    uint result = 0u;
    uint startY = row * height / kTileCount;
    uint endY = (row + 1u) * height / kTileCount;
    for (uint x = id % kLanesPerRow; x < width; x += kLanesPerRow)
    {
        uint3 bits = 0u;
        // The 240-row field occupies seven or eight samples per tile.
        // Grouping them keeps independent image reads in flight.
        for (uint base = startY; base < endY; base += kBatch)
        {
            [unroll]
            for (uint i = 0u; i < kBatch; ++i)
            {
                uint y = min(base + i, endY - 1u);
                bits |= asuint(lightField.Load(int3(x, y, 0)).rgb);
            }
        }
        if (any(bits != 0u))
            result |= 1u << (x * kTileCount / width);
    }
    if (result != 0u)
        InterlockedOr(rows[row], result);
    GroupMemoryBarrierWithGroupSync();

    // The inclusive range [first,last] can be queried with one fetch.
    // RGBA8 stores the 32 columns losslessly without a storage buffer.
    for (uint offset = id; offset < kTileCount * kTileCount; offset += kLanes)
    {
        uint first = offset % kTileCount;
        uint last = offset / kTileCount;
        uint bits = 0u;
        for (uint j = first; j <= last; ++j)
            bits |= rows[j];
        cells[uint2(first, last)] = float4((bits >> uint4(0, 8, 16, 24)) & 255u) / 255.0;
    }
}
