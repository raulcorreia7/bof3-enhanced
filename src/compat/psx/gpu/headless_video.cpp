#include "compat/psx/gpu/video.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/endian.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

namespace psx
{
namespace
{
constexpr int kVRAMWidth = static_cast<int>(kCanonicalVRAMWidth);
constexpr int kVRAMHeight = static_cast<int>(kCanonicalVRAMHeight);

bool RectFitsVRAM(const VideoRect& rect)
{
    return rect.x >= 0 && rect.y >= 0 && rect.w > 0 && rect.h > 0 &&
           rect.x + rect.w <= kVRAMWidth && rect.y + rect.h <= kVRAMHeight;
}

std::size_t VRAMOffset(int x, int y)
{
    return (static_cast<std::size_t>(y) * kCanonicalVRAMWidth) + static_cast<std::size_t>(x);
}

std::uint16_t PackRgb555(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    constexpr unsigned kDiscardBits = 3U;
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    return static_cast<std::uint16_t>((r >> kDiscardBits) | ((g >> kDiscardBits) << kGreenShift) |
                                      ((b >> kDiscardBits) << kBlueShift));
}

int PrimitiveWordCount(unsigned opcode)
{
    constexpr unsigned kPrimitiveTypeMask = 0x60U;
    constexpr unsigned kPolygon = 0x20U;
    constexpr unsigned kLine = 0x40U;
    constexpr unsigned kRectangle = 0x60U;
    constexpr unsigned kTextured = 0x04U;
    constexpr unsigned kQuad = 0x08U;
    constexpr unsigned kGouraud = 0x10U;
    constexpr unsigned kLinePointMask = 0x0CU;
    constexpr unsigned kLinePointShift = 2U;
    constexpr unsigned kRectangleSizeMask = 0x18U;
    const int texture_words = static_cast<int>((opcode & kTextured) != 0U);
    const int shade_words = static_cast<int>((opcode & kGouraud) != 0U);
    switch (opcode & kPrimitiveTypeMask)
    {
    case kPolygon:
    {
        const int vertices = 3 + static_cast<int>((opcode & kQuad) != 0U);
        return 1 + vertices + (vertices * texture_words) + ((vertices - 1) * shade_words);
    }
    case kLine:
    {
        const int encoded_points = static_cast<int>((opcode & kLinePointMask) >> kLinePointShift);
        const int points = std::max(2, encoded_points + 1);
        const int pad_word = static_cast<int>(encoded_points != 0);
        return 1 + points + ((points - 1) * shade_words) + pad_word;
    }
    case kRectangle:
        return 2 + texture_words + static_cast<int>((opcode & kRectangleSizeMask) == 0U);
    default:
        return 1;
    }
}

class HeadlessVideo final : public IVideo
{
public:
    void Reset() override { m_gpu = kReset; }

    void HardReset() override
    {
        Reset();
        m_vram.fill(0U);
    }

    void DisplayEnable(bool on) override { m_gpu.disp_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        m_gpu.disp_x = static_cast<int>(x);
        m_gpu.disp_y = static_cast<int>(y);
    }

    void SetDisplayMode(const VideoDisplayMode& mode) override { m_gpu.SetDisplayMode(mode); }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_gpu.SetHorizontalRange(start, end);
    }

    void DisplayVerticalRange(unsigned int /*start*/, unsigned int /*end*/) override {}

    void SetTexpageMode(const VideoTexpageMode& mode) override { m_gpu.SetTexpageMode(mode); }

    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override
    {
        m_gpu.SetTextureWindow(mask_x, mask_y, off_x, off_y);
    }

    void SetAreaStart(int x, int y) override
    {
        m_gpu.area_start_x = x;
        m_gpu.area_start_y = y;
    }

    void SetAreaEnd(int x, int y) override
    {
        m_gpu.area_end_x = x;
        m_gpu.area_end_y = y;
    }

    void SetOffset(int x, int y) override
    {
        m_gpu.draw_offset_x = core::math::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        m_gpu.draw_offset_y = core::math::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
    }

    void SetMask(int set_mask, int check_mask) override
    {
        m_gpu.set_mask = set_mask != 0;
        m_gpu.check_mask = check_mask != 0;
    }

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    void ClearImage(const VideoRect& rect, std::uint8_t r, std::uint8_t g, std::uint8_t b) override
    {
        const auto color = PackRgb555(r, g, b);
        ForRect(rect, [&](std::size_t offset, std::size_t) { m_vram[offset] = color; });
    }

    void LoadImage(const VideoRect& rect, const std::uint32_t* pixels) override
    {
        if (!RectFitsVRAM(rect))
        {
            return;
        }
        const std::uint16_t* src = ResolveLoadImagePointer(pixels);
        if (src == nullptr)
        {
            return;
        }
        const auto* bytes = reinterpret_cast<const unsigned char*>(src);
        ForRect(rect,
                [&](std::size_t offset, std::size_t index)
                {
                    std::memcpy(&m_vram[offset], bytes + (index * sizeof(std::uint16_t)),
                                sizeof(std::uint16_t));
                });
    }

    void StoreImage(const VideoRect& rect, std::uint32_t* pixels) override
    {
        if (pixels == nullptr || !RectFitsVRAM(rect))
        {
            return;
        }
        auto* bytes = reinterpret_cast<unsigned char*>(pixels);
        ForRect(rect,
                [&](std::size_t offset, std::size_t index)
                {
                    std::memcpy(bytes + (index * sizeof(std::uint16_t)), &m_vram[offset],
                                sizeof(std::uint16_t));
                });
    }

    void MoveImage(const VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override
    {
        if (rect.w <= 0 || rect.h <= 0)
        {
            return;
        }
        const int w = std::min<int>(rect.w, static_cast<int>(kCanonicalVRAMWidth));
        const int h = std::min<int>(rect.h, static_cast<int>(kCanonicalVRAMHeight));
        const unsigned sx0 = static_cast<unsigned>(rect.x) % kCanonicalVRAMWidth;
        const unsigned sy0 = static_cast<unsigned>(rect.y) % kCanonicalVRAMHeight;
        const unsigned dx0 = dst_x % kCanonicalVRAMWidth;
        const unsigned dy0 = dst_y % kCanonicalVRAMHeight;
        // Authentic PS1 GPU copies top-to-bottom row-by-row so downward overlaps propagate.
        std::array<std::uint16_t, kCanonicalVRAMWidth> row_buf{};
        for (int row = 0; row < h; ++row)
        {
            const std::size_t sy = (sy0 + static_cast<unsigned>(row)) % kCanonicalVRAMHeight;
            const std::size_t dy = (dy0 + static_cast<unsigned>(row)) % kCanonicalVRAMHeight;
            for (int col = 0; col < w; ++col)
            {
                const std::size_t sx = (sx0 + static_cast<unsigned>(col)) % kCanonicalVRAMWidth;
                row_buf[static_cast<std::size_t>(col)] = m_vram[(sy * kCanonicalVRAMWidth) + sx];
            }
            for (int col = 0; col < w; ++col)
            {
                const std::size_t dx = (dx0 + static_cast<unsigned>(col)) % kCanonicalVRAMWidth;
                m_vram[(dy * kCanonicalVRAMWidth) + dx] = row_buf[static_cast<std::size_t>(col)];
            }
        }
    }

    int PushPrim(const std::uint32_t* packets, int max_len) override
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
        constexpr unsigned kOpcodeShift = 24U;
        constexpr unsigned kOpaquePixel = 0x68U;
        constexpr int kPixelWords = 2;
        const unsigned opcode = packets[0] >> kOpcodeShift;
        if (opcode == kOpaquePixel && max_len >= kPixelWords)
        {
            DrawPixel(packets[0], packets[1]);
        }
        // Keep consuming other primitives so the SDK can reach subsequent packets.
        return std::min(PrimitiveWordCount(opcode), max_len);
    }

    [[nodiscard]] FrameInfo GetFrameInfo() const override { return m_gpu.Frame(); }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out) override
    {
        if (!m_gpu.Encode(gpu_out))
        {
            return false;
        }
        vram_out.resize(kCanonicalVRAMBytes);
        if constexpr (std::endian::native == std::endian::little)
        {
            std::memcpy(vram_out.data(), m_vram.data(), kCanonicalVRAMBytes);
        }
        else
        {
            for (std::size_t i = 0; i < m_vram.size(); ++i)
            {
                core::endian::WriteLe16(vram_out.data() + (i * sizeof(std::uint16_t)), m_vram[i]);
            }
        }
        return true;
    }

    [[nodiscard]] bool
    ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                     std::span<const std::uint8_t> gpu_in) const noexcept override
    {
        return GPURegisters::Decode(vram_in, gpu_in).has_value();
    }

    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in) override
    {
        const auto registers = GPURegisters::Decode(vram_in, gpu_in);
        if (!registers)
        {
            return false;
        }
        core::endian::CopyLe16ToNative(vram_in, m_vram);
        m_gpu = *registers;
        return true;
    }

private:
    static constexpr unsigned kCoordBits = 11U;
    static constexpr GPURegisters kReset{
        .disp_w = kRetailViewportWidth, .area_end_x = 0, .area_end_y = 0};

    void DrawPixel(std::uint32_t command, std::uint32_t position)
    {
        constexpr unsigned kHalfWordShift = 16U;
        const int x = core::math::SignExtend<kCoordBits>(position) + m_gpu.draw_offset_x;
        const int y =
            core::math::SignExtend<kCoordBits>(position >> kHalfWordShift) + m_gpu.draw_offset_y;
        if (x < m_gpu.area_start_x || x > m_gpu.area_end_x || y < m_gpu.area_start_y ||
            y > m_gpu.area_end_y || x < 0 || y < 0 || x >= kVRAMWidth || y >= kVRAMHeight)
        {
            return;
        }
        constexpr unsigned kGreenShift = 8U;
        constexpr unsigned kBlueShift = 16U;
        m_vram[VRAMOffset(x, y)] = PackRgb555(static_cast<std::uint8_t>(command),
                                              static_cast<std::uint8_t>(command >> kGreenShift),
                                              static_cast<std::uint8_t>(command >> kBlueShift));
    }

    template <typename Fn> static void ForRect(const VideoRect& rect, Fn visit)
    {
        const auto width = static_cast<std::size_t>(std::clamp<int>(rect.w, 0, kVRAMWidth));
        const auto height = static_cast<std::size_t>(std::clamp<int>(rect.h, 0, kVRAMHeight));
        const auto origin_x = static_cast<std::uint16_t>(rect.x);
        const auto origin_y = static_cast<std::uint16_t>(rect.y);
        for (std::size_t row = 0; row < height; ++row)
        {
            const std::size_t y = (origin_y + row) % kCanonicalVRAMHeight;
            for (std::size_t col = 0; col < width; ++col)
            {
                const std::size_t x = (origin_x + col) % kCanonicalVRAMWidth;
                visit((y * kCanonicalVRAMWidth) + x, (row * width) + col);
            }
        }
    }

    GPURegisters m_gpu = kReset;
    std::array<std::uint16_t, kCanonicalVRAMWidth * kCanonicalVRAMHeight> m_vram{};
};

} // namespace

std::unique_ptr<IVideo> MakeHeadlessVideo()
{
    return std::make_unique<HeadlessVideo>();
}
} // namespace psx
