#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

namespace platform::gfx
{

inline constexpr std::size_t kQuadVertices = 4U;
inline constexpr std::size_t kQuadIndices = 6U;
inline constexpr std::size_t kQuadLastCornerIndex = kQuadVertices - 1U;
inline constexpr std::uint16_t kQuadCornerTL = 0U;
inline constexpr std::uint16_t kQuadCornerTR = 1U;
inline constexpr std::uint16_t kQuadCornerBR = 2U;
inline constexpr std::uint16_t kQuadCornerBL = 3U;
inline constexpr std::array<std::uint16_t, kQuadIndices> kQuadLoopIndices = {
    kQuadCornerTL, kQuadCornerTR, kQuadCornerBR, kQuadCornerTL, kQuadCornerBR, kQuadCornerBL,
};

// Populates out with triangle-list indices for quad_count indexed quads starting at base_vertex.
// Returns the number of indices written, or 0 if out is too small or any index would overflow
// IndexT.
template <typename IndexT>
    requires(std::is_same_v<IndexT, std::uint16_t> || std::is_same_v<IndexT, std::uint32_t>)
[[nodiscard]] constexpr std::size_t FillQuadIndices(std::span<IndexT> out, std::size_t quad_count,
                                                    std::size_t base_vertex = 0U) noexcept
{
    if (quad_count == 0U || quad_count > (out.size() / kQuadIndices))
    {
        return 0U;
    }
    constexpr std::size_t kMaxIndex = std::numeric_limits<IndexT>::max();
    if (base_vertex > kMaxIndex || (kMaxIndex - base_vertex) < kQuadLastCornerIndex)
    {
        return 0U;
    }
    const std::size_t max_quads =
        ((kMaxIndex - base_vertex - kQuadLastCornerIndex) / kQuadVertices) + 1U;
    if (quad_count > max_quads)
    {
        return 0U;
    }
    std::size_t written = 0U;
    for (std::size_t q = 0U; q < quad_count; ++q)
    {
        const std::size_t base = base_vertex + (q * kQuadVertices);
        for (const std::uint16_t corner : kQuadLoopIndices)
        {
            out[written++] = static_cast<IndexT>(base + corner);
        }
    }
    return written;
}

} // namespace platform::gfx
