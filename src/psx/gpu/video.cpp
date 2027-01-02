#include "psx/gpu/video.h"

#include "engine/core/math/math.h"
#include "psx/bus/address_space.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>

namespace psx
{
void DisplayPages::Copy(const VideoRect& source, int x, int y) noexcept
{
    constexpr int kHeight = GPURegisters::kDefaultHeight;
    if (source.x == 0 && x == 0 && source.w == kRetailViewportWidth && source.h == kHeight &&
        (source.y == 0 || source.y == kHeight) && y == kHeight - source.y)
    {
        m_pages[Index(y)] = At(source.y);
    }
}

namespace
{
std::atomic<int> s_widescreen_host_extra_cols{0};
std::atomic<int> s_widescreen_visible_extra_cols{0};
std::atomic<bool> s_world_map_depth_culling{false};
std::atomic<bool> s_wide_boss_framing{false};
} // namespace

void SetWidescreenHostExtraCols(int extra_cols) noexcept
{
    s_widescreen_host_extra_cols.store(
        core::math::Clamp(extra_cols, 0, kMaxWidescreenRenderExtraCols), std::memory_order_relaxed);
}

int WidescreenHostExtraCols() noexcept
{
    return s_widescreen_host_extra_cols.load(std::memory_order_relaxed);
}

void SetWideBossFraming(bool enabled) noexcept
{
    s_wide_boss_framing.store(enabled, std::memory_order_relaxed);
}

bool WideBossFraming() noexcept
{
    return s_wide_boss_framing.load(std::memory_order_relaxed);
}

void SetWorldMapDepthCulling(bool enabled) noexcept
{
    s_world_map_depth_culling.store(enabled, std::memory_order_relaxed);
}

bool WorldMapDepthCulling() noexcept
{
    return s_world_map_depth_culling.load(std::memory_order_relaxed);
}

void SetWidescreenVisibleExtraCols(int extra_cols) noexcept
{
    s_widescreen_visible_extra_cols.store(core::math::Clamp(extra_cols, 0, kMaxWidescreenExtraCols),
                                          std::memory_order_relaxed);
}

int WidescreenVisibleExtraCols() noexcept
{
    return s_widescreen_visible_extra_cols.load(std::memory_order_relaxed);
}

void GPURegisters::SetDisplayMode(const VideoDisplayMode& mode) noexcept
{
    constexpr std::array kWidths{kDefaultWidth, kRetailViewportWidth, 512, 640};
    constexpr unsigned kWidthMask = 3U;
    constexpr int kAlternateWidth = 384;
    disp_w = mode.horizontal_resolution_384 != 0U
                 ? kAlternateWidth
                 : kWidths[mode.horizontal_resolution & kWidthMask];
    disp_h = mode.vertical_resolution != 0U ? 2 * kDefaultHeight : kDefaultHeight;
    display_rgb24 = mode.rgb24 != 0U;
}

void GPURegisters::SetHorizontalRange(unsigned int start, unsigned int end) noexcept
{
    constexpr int kHorizRangeDivisor = 10;
    disp_horiz = static_cast<int>(end - start) / kHorizRangeDivisor;
}

void GPURegisters::SetTexpageMode(const VideoTexpageMode& mode) noexcept
{
    constexpr unsigned kTexYShift = 4U;
    constexpr unsigned kSemiShift = 5U;
    constexpr unsigned kVideoBppShift = 7U;
    constexpr std::uint32_t kMask4 = 0xFU;
    constexpr std::uint32_t kMask2 = 0x3U;
    cur_tpage =
        static_cast<std::uint16_t>((mode.tex_x & kMask4) | ((mode.tex_y & 1U) << kTexYShift) |
                                   ((mode.semi_transparency & kMask2) << kSemiShift) |
                                   ((mode.bpp & kMask2) << kVideoBppShift));
    dither_flag = (mode.dither & 1U) != 0U;
    tex_flip_x = mode.tex_flip_x != 0U;
    tex_flip_y = mode.tex_flip_y != 0U;
}

void GPURegisters::SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                    unsigned int off_y) noexcept
{
    constexpr unsigned kVideoByteShift = 8U;
    constexpr unsigned kHalfWordShift = 16U;
    constexpr unsigned kTopByteShift = 24U;
    constexpr unsigned kMask5 = 0x1FU;
    constexpr unsigned kStep = 8U;
    const auto mx = static_cast<std::uint8_t>(~((mask_x & kMask5) * kStep));
    const auto my = static_cast<std::uint8_t>(~((mask_y & kMask5) * kStep));
    const auto ox = static_cast<std::uint8_t>(((off_x & mask_x) & kMask5) * kStep);
    const auto oy = static_cast<std::uint8_t>(((off_y & mask_y) & kMask5) * kStep);
    cur_twin = static_cast<std::uint32_t>(mx) |
               (static_cast<std::uint32_t>(my) << kVideoByteShift) |
               (static_cast<std::uint32_t>(ox) << kHalfWordShift) |
               (static_cast<std::uint32_t>(oy) << kTopByteShift);
}

const std::uint16_t* ResolveLoadImagePointer(const std::uint32_t* p) noexcept
{
    const auto raw_addr = reinterpret_cast<std::uintptr_t>(p);
    if (raw_addr <= std::numeric_limits<std::uint32_t>::max())
    {
        const auto guest = static_cast<std::uint32_t>(raw_addr);
        if (InRam(guest) || InScratchpad(guest))
        {
            return reinterpret_cast<const std::uint16_t*>(HostPointer(guest));
        }
    }
    return reinterpret_cast<const std::uint16_t*>(p);
}
}
