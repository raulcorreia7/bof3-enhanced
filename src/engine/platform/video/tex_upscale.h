#pragma once

#include "engine/platform/api/video_types.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace platform::gfx
{

struct TexWindowParams
{
    std::uint8_t mask_x = 0xFFU;
    std::uint8_t mask_y = 0xFFU;
    std::uint8_t off_x = 0U;
    std::uint8_t off_y = 0U;
    int origin_u = 0;
    int origin_v = 0;
    bool active = false;
};

namespace detail
{
// Every MMPX pass doubles both axes. With an odd number of passes left the destination
// holds the result, so one half-size scratch image suffices for both backends.
template <class Pass>
[[nodiscard]] bool RunMmpxPasses(int width, int height, int scale, TexWindowParams window,
                                 Pass pass)
{
    if (scale < 2 || !std::has_single_bit(static_cast<unsigned>(scale)))
    {
        return false;
    }
    for (int level = std::countr_zero(static_cast<unsigned>(scale)); level > 0; --level)
    {
        if (!pass(width, height, window, (level & 1) != 0))
        {
            return false;
        }
        // Only native texels use the PlayStation texture window.
        window = {};
        width *= 2;
        height *= 2;
    }
    return true;
}
} // namespace detail

enum class UpscalerComputeKind : std::uint8_t
{
    None = 0U,
    Mmpx = 1U,
};

struct TextureUpscaleRequest
{
    std::span<const std::uint32_t> src;
    int width = 0;
    int height = 0;
    int scale = 0;
    TexWindowParams twin{};
    std::span<std::uint32_t> dst;
    std::span<std::uint32_t> scratch;
};

class ITextureUpscaler
{
public:
    virtual ~ITextureUpscaler() = default;
    [[nodiscard]] virtual const char* Name() const noexcept = 0;

    [[nodiscard]] virtual UpscalerComputeKind ComputeKind() const noexcept
    {
        return UpscalerComputeKind::None;
    }

    [[nodiscard]] virtual std::size_t ScratchPixels(int width, int height,
                                                    int scale) const noexcept = 0;
    virtual void Upscale(const TextureUpscaleRequest& req) const noexcept = 0;
};

[[nodiscard]] const ITextureUpscaler* FindTextureUpscaler(TextureScaleAlgo algo) noexcept;
void RegisterTextureUpscalerImpl(TextureScaleAlgo algo, const ITextureUpscaler* impl) noexcept;

void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept;
void DecodePsxRegionToRgbaScalar(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                                 int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                                 std::span<std::uint32_t> out_rgba) noexcept;
[[nodiscard]] const char* ActiveTexDecodeSimdName() noexcept;

void UpscaleTextureRgba(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, std::span<std::uint32_t> dst,
                        TextureScaleAlgo algo = TextureScaleAlgo::Mmpx,
                        std::span<std::uint32_t> scratch = {}) noexcept;

} // namespace platform::gfx
