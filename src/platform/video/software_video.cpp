// SPDX-License-Identifier: MIT
// Integer rasterization adapted from bof3-player, psx-machine/src/gpu/raster.rs.
// Copyright (c) 2026 Raúl Correia and BOF3 contributors. See NOTICE.
#include "console/gpu/video.h"

#include "base/bits.h"
#include "base/endian.h"
#include "base/log.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace frontend
{
namespace
{
constexpr int kWidth = static_cast<int>(psx::kCanonicalVramWidth);
constexpr int kHeight = static_cast<int>(psx::kCanonicalVramHeight);
constexpr int kXMask = kWidth - 1;
constexpr int kYMask = kHeight - 1;
constexpr int kDefaultLines = psx::GpuRegisters::kDefaultHeight;
constexpr int kMaxDisplayWidth = 640;
constexpr int kMaxDisplayHeight = 480;
constexpr unsigned kCoordBits = 11U;
constexpr int kMask = 0x8000;
constexpr int kFracBits = 12;
constexpr int kOne = 1 << kFracBits;

constexpr int kChannelBits = 5;
constexpr int kChannelMax = (1 << kChannelBits) - 1;
constexpr int kColorMax = 0xFF;
constexpr int kColorDropBits = 3;
constexpr int kModulateShift = 4;
constexpr std::size_t kColorChannels = 3;
constexpr std::size_t kU = 3;
constexpr std::size_t kV = 4;
constexpr std::size_t kAttributeCount = 5;

constexpr unsigned kByteBits = 8U;
constexpr unsigned kHalfShift = 16U;
constexpr unsigned kTopByteShift = 24U;
constexpr std::uint32_t kByteMask = 0xFFU;

constexpr int kDitherMask = 3;
constexpr int kDither[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};

constexpr int kPageDepthShift = 7;
constexpr int kPageSemiShift = 5;
constexpr int kTwoBitMask = 3;
constexpr int kPageXMask = 0xF;
constexpr int kPageXStep = 64;
constexpr int kPageYBit = 0x10;
constexpr int kPageYStep = 256;
constexpr int kDirectDepth = 2;
constexpr int kIndexBitsBase = 4;
constexpr int kPixelBits = 16;
constexpr int kClutXMask = 0x3F;
constexpr int kClutXStep = 16;
constexpr int kClutYShift = 6;

constexpr unsigned kOpcodeShift = 24U;
constexpr std::uint32_t kShapeMask = 0x60U;
constexpr std::uint32_t kShapeLine = 0x40U;
constexpr std::uint32_t kShapeRectangle = 0x60U;
constexpr std::uint32_t kShadedBit = 0x10U;
constexpr std::uint32_t kQuadBit = 0x08U;
constexpr std::uint32_t kTexturedBit = 0x04U;
constexpr std::uint32_t kSemiBit = 0x02U;
constexpr std::uint32_t kRawBit = 0x01U;
constexpr unsigned kPolylineShift = 2U;
constexpr unsigned kRectSizeShift = 3U;
constexpr std::uint32_t kTwoBitField = 3U;
constexpr unsigned kTriangleVertices = 3U;
constexpr unsigned kQuadVertices = 4U;
constexpr std::array kRectSizes{0, 1, 8, 16};
constexpr std::uint32_t kTexpageBits = 0x1FFU;
constexpr std::uint32_t kRectWidthMask = 0x3FFU;
constexpr std::uint32_t kRectHeightMask = 0x1FFU;

constexpr int kLineFracBits = 32;
constexpr std::int64_t kLineOne = std::int64_t{1} << kLineFracBits;
constexpr std::int64_t kLineHalf = kLineOne / 2;
constexpr std::int64_t kLineBias = 1024;

constexpr int kRgb24Bytes = 3;
constexpr unsigned kRedShift = 16U;

using Word = std::uint32_t;
using Pixel = std::uint16_t;
using Attributes = std::array<int, kAttributeCount>; // R, G, B, U, V

struct Vertex
{
    int x;
    int y;
    Attributes attributes;
};

struct Paint
{
    bool textured;
    bool raw;
    bool semi;
    bool dither;
    int clut;
};

enum class Shape : std::uint8_t
{
    Polygon,
    Line,
    Rectangle,
};

struct Command
{
    Word code;
    Shape shape;
    bool shaded;
    bool textured;
    unsigned line_count;
    unsigned vertices;
};

struct Plane
{
    std::int64_t base;
    std::int64_t dx;
    std::int64_t dy;

    [[nodiscard]] int At(int x, int y) const
    {
        return static_cast<int>((base + (dx * x) + (dy * y)) >> kFracBits);
    }
};

// Interpolate from the leftmost vertex, with 12 fractional bits and truncating gradients.
Plane AttributePlane(const Vertex& a, const Vertex& b, const Vertex& c, int area, std::size_t index)
{
    const auto u = static_cast<std::int64_t>(b.attributes[index] - a.attributes[index]) * kOne;
    const auto v = static_cast<std::int64_t>(c.attributes[index] - a.attributes[index]) * kOne;
    const auto dx = ((u * (c.y - a.y)) - (v * (b.y - a.y))) / area;
    const auto dy = ((v * (b.x - a.x)) - (u * (c.x - a.x))) / area;
    const auto base = (static_cast<std::int64_t>(a.attributes[index]) * kOne) + (kOne / 2) -
                      (a.x * dx) - (a.y * dy);
    return {base, dx, dy};
}

int FloorDiv(int numerator, int denominator)
{
    return (numerator / denominator) - (numerator % denominator < 0 ? 1 : 0);
}

// A shared edge belongs to exactly one triangle, including for translucent quads.
void ClipRow(const Vertex& a, const Vertex& b, int y, int& left, int& right)
{
    const int dx = b.x - a.x;
    const int dy = b.y - a.y;
    const int threshold = dy < 0 || (dy == 0 && dx > 0) ? 0 : 1;
    const int rest = (dx * (y - a.y)) + (dy * a.x) - threshold;
    if (dy < 0)
    {
        left = std::max(left, -FloorDiv(rest, -dy));
    }
    else if (dy > 0)
    {
        right = std::min(right, FloorDiv(rest, dy));
    }
    else if (rest < 0)
    {
        right = left - 1;
    }
}

// Orders a triangle counter-clockwise from its leftmost vertex; returns 0 for a degenerate one.
int OrderTriangle(Vertex& a, Vertex& b, Vertex& c)
{
    if (std::pair{b.x, b.y} < std::pair{a.x, a.y})
    {
        std::swap(a, b);
    }
    if (std::pair{c.x, c.y} < std::pair{a.x, a.y})
    {
        std::swap(a, c);
    }
    const int area = ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
    if (area < 0)
    {
        std::swap(b, c);
    }
    return std::abs(area);
}

int Blend(int mode, int back, int front)
{
    switch (mode)
    {
    case 0:
        return (back + front) / 2;
    case 1:
        return std::min(kChannelMax, back + front);
    case 2:
        return std::max(0, back - front);
    default:
        return std::min(kChannelMax, back + (front >> 2));
    }
}

int ShadeChannel(int sample, int color, const Paint& paint, int dither)
{
    const int value = paint.textured ? (sample * color) >> kModulateShift : color;
    return paint.raw ? sample : std::clamp(value + dither, 0, kColorMax) >> kColorDropBits;
}

Word ExpandChannel(Word channel)
{
    return (channel << kColorDropBits) | (channel >> 2U);
}

Pixel PackColor(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    return static_cast<Pixel>((r >> kColorDropBits) | ((g >> kColorDropBits) << kChannelBits) |
                              ((b >> kColorDropBits) << (2 * kChannelBits)));
}

std::size_t Address(int x, int y)
{
    return (static_cast<std::size_t>(y & kYMask) * psx::kCanonicalVramWidth) +
           static_cast<std::size_t>(x & kXMask);
}

std::int64_t LineStep(std::int64_t delta, int steps)
{
    if (steps == 0)
    {
        return 0;
    }
    return ((delta * kLineOne) + (delta < 0 ? 1 - steps : steps - 1)) / steps;
}

Command DecodeCommand(Word code)
{
    Command cmd{.code = code,
                .shape = Shape::Polygon,
                .shaded = false,
                .textured = false,
                .line_count = 0U,
                .vertices = 0U};
    if ((code & kShapeMask) == kShapeLine)
    {
        cmd.shape = Shape::Line;
    }
    else if ((code & kShapeMask) == kShapeRectangle)
    {
        cmd.shape = Shape::Rectangle;
    }
    cmd.shaded = cmd.shape != Shape::Rectangle && (code & kShadedBit) != 0U;
    cmd.textured = cmd.shape != Shape::Line && (code & kTexturedBit) != 0U;
    cmd.line_count = ((code >> kPolylineShift) & kTwoBitField) + 1U;
    if (cmd.shape == Shape::Rectangle)
    {
        cmd.vertices = 1U;
    }
    else if (cmd.shape == Shape::Line)
    {
        cmd.vertices = std::max(2U, cmd.line_count);
    }
    else
    {
        cmd.vertices = (code & kQuadBit) != 0U ? kQuadVertices : kTriangleVertices;
    }
    return cmd;
}

unsigned CommandWords(const Command& cmd)
{
    return 1U + cmd.vertices + (cmd.textured ? cmd.vertices : 0U) +
           (cmd.shaded ? cmd.vertices - 1U : 0U);
}

class SoftwareVideo final : public IHostVideo
{
public:
    SoftwareVideo() { HardReset(); }

    bool Open(SDL_Window* window);
    void Present(bool /*flush_pending*/) override;
    void Reset() override;
    void HardReset() override;

    void DisplayEnable(bool on) override { m_gpu.disp_on = on; }

    void DisplayArea(unsigned x, unsigned y) override
    {
        m_gpu.disp_x = static_cast<int>(x) & kXMask;
        m_gpu.disp_y = static_cast<int>(y) & kYMask;
    }

    void DisplayHorizontalRange(unsigned start, unsigned end) override
    {
        m_gpu.SetHorizontalRange(start, end);
    }

    void DisplayVerticalRange(unsigned start, unsigned end) override
    {
        m_vertical = end > start ? static_cast<int>(end - start) : kDefaultLines;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        m_gpu.SetDisplayMode(mode);
        m_pal = mode.pal != 0;
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        m_gpu.SetTexpageMode(mode);
        Sync();
    }

    void SetTextureWindow(unsigned mx, unsigned my, unsigned ox, unsigned oy) override
    {
        m_gpu.SetTextureWindow(mx, my, ox, oy);
        Sync();
    }

    void SetAreaStart(int x, int y) override
    {
        m_gpu.area_start_x = x;
        m_gpu.area_start_y = y;
        Sync();
    }

    void SetAreaEnd(int x, int y) override
    {
        m_gpu.area_end_x = x;
        m_gpu.area_end_y = y;
        Sync();
    }

    void SetOffset(int x, int y) override
    {
        m_gpu.draw_offset_x = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        m_gpu.draw_offset_y = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
    }

    void SetMask(int set, int check) override
    {
        m_gpu.set_mask = set != 0;
        m_gpu.check_mask = check != 0;
        Sync();
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const Word* pixels) override;
    void StoreImage(const psx::VideoRect& rect, Word* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y) override;
    int PushPrim(const Word* packets, int count) override;

    void FlushBuffer() override {}

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_gpu.Frame(); }

    bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                         std::vector<std::uint8_t>& gpu_out) override
    {
        if (!m_gpu.Encode(gpu_out))
        {
            return false;
        }
        vram_out.resize(psx::kCanonicalVramBytes);
        for (std::size_t i = 0; i < m_vram.size(); ++i)
        {
            core::WriteLe16(vram_out.data() + (i * sizeof(Pixel)), m_vram[i]);
        }
        return true;
    }

    [[nodiscard]] bool
    ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                     std::span<const std::uint8_t> gpu_in) const noexcept override
    {
        return psx::GpuRegisters::Decode(vram_in, gpu_in).has_value();
    }

    bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                         std::span<const std::uint8_t> gpu_in) override
    {
        const auto registers = psx::GpuRegisters::Decode(vram_in, gpu_in);
        if (!registers)
        {
            return false;
        }
        core::CopyLe16ToNative(vram_in, m_vram);
        m_gpu = *registers;
        Sync();
        return true;
    }

private:
    // Caches the clip, mask and texture window that rasterization reads per pixel.
    void Sync() noexcept;
    [[nodiscard]] Pixel Texel(int u, int v, int clut) const;
    void Plot(int x, int y, const Attributes& attr, const Paint& paint);
    void Rect(Vertex a, int w, int h, const Paint& paint);
    void Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint);
    void Line(Vertex a, Vertex b, const Paint& paint);
    int ReadVertices(const Word* packets, const Command& cmd, std::span<Vertex> out, Paint& paint);
    void DrawPolyline(std::span<const Vertex> points, const Paint& paint);
    void DrawPolygon(std::span<const Vertex> corners, const Paint& paint);
    int DrawRectangle(const Word* packets, int count, int at, const Vertex& origin,
                      const Paint& paint);
    bool Scanout();
    [[nodiscard]] Word DisplayPixel(int x, int y) const;

    void Write(int x, int y, Pixel value)
    {
        Pixel& p = m_vram[Address(x, y)];
        if ((p & m_check) == 0)
        {
            p = static_cast<Pixel>(value | m_set);
        }
    }

    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> m_renderer{nullptr,
                                                                             SDL_DestroyRenderer};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> m_texture{nullptr,
                                                                          SDL_DestroyTexture};
    std::array<Pixel, psx::kCanonicalVramWidth * psx::kCanonicalVramHeight> m_vram{};
    psx::GpuRegisters m_gpu{};
    int m_vertical = kDefaultLines;
    bool m_pal = false;
    int m_left = 0;
    int m_top = 0;
    int m_right = kXMask;
    int m_bottom = kYMask;
    int m_set = 0;
    int m_check = 0;
    int m_keep_u = kColorMax;
    int m_keep_v = kColorMax;
    int m_set_u = 0;
    int m_set_v = 0;
};

void SoftwareVideo::Sync() noexcept
{
    m_left = std::max(0, m_gpu.area_start_x);
    m_top = std::max(0, m_gpu.area_start_y);
    m_right = std::min(kXMask, m_gpu.area_end_x);
    m_bottom = std::min(kYMask, m_gpu.area_end_y);
    m_set = m_gpu.set_mask ? kMask : 0;
    m_check = m_gpu.check_mask ? kMask : 0;
    m_keep_u = static_cast<int>(m_gpu.cur_twin & kByteMask);
    m_keep_v = static_cast<int>((m_gpu.cur_twin >> kByteBits) & kByteMask);
    m_set_u = static_cast<int>((m_gpu.cur_twin >> kHalfShift) & kByteMask);
    m_set_v = static_cast<int>(m_gpu.cur_twin >> kTopByteShift);
}

void SoftwareVideo::Reset()
{
    SetTexpageMode({});
    SetTextureWindow(0, 0, 0, 0);
    SetMask(0, 0);
}

void SoftwareVideo::HardReset()
{
    m_gpu = psx::GpuRegisters{.disp_w = psx::kRetailViewportWidth};
    m_vram.fill(0);
    m_vertical = kDefaultLines;
    m_pal = false;
    Reset();
}

void SoftwareVideo::ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                               std::uint8_t b)
{
    const Pixel color = PackColor(r, g, b);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x)
        {
            m_vram[Address(rect.x + x, rect.y + y)] = color;
        }
    }
}

void SoftwareVideo::LoadImage(const psx::VideoRect& rect, const Word* pixels)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(pixels);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            Write(rect.x + x, rect.y + y, core::ReadLe16(bytes));
        }
    }
}

void SoftwareVideo::StoreImage(const psx::VideoRect& rect, Word* pixels)
{
    auto* bytes = reinterpret_cast<std::uint8_t*>(pixels);
    for (int y = 0; y < rect.h; ++y)
    {
        for (int x = 0; x < rect.w; ++x, bytes += 2)
        {
            core::WriteLe16(bytes, m_vram[Address(rect.x + x, rect.y + y)]);
        }
    }
}

void SoftwareVideo::MoveImage(const psx::VideoRect& rect, unsigned x, unsigned y)
{
    const int width = std::min<int>(rect.w, kWidth);
    const int height = std::min<int>(rect.h, kHeight);
    const int dst_x = static_cast<int>(x) & kXMask;
    const int dst_y = static_cast<int>(y) & kYMask;
    std::array<Pixel, psx::kCanonicalVramWidth> row{};
    for (int j = 0; j < height; ++j)
    {
        for (int i = 0; i < width; ++i)
        {
            row[static_cast<std::size_t>(i)] = m_vram[Address(rect.x + i, rect.y + j)];
        }
        for (int i = 0; i < width; ++i)
        {
            Write(dst_x + i, dst_y + j, row[static_cast<std::size_t>(i)]);
        }
    }
}

Pixel SoftwareVideo::Texel(int u, int v, int clut) const
{
    u = (u & m_keep_u) | m_set_u;
    v = (v & m_keep_v) | m_set_v;
    const int page = m_gpu.cur_tpage;
    const int depth = (page >> kPageDepthShift) & kTwoBitMask;
    const int page_x = (page & kPageXMask) * kPageXStep;
    const int page_y = (page & kPageYBit) != 0 ? kPageYStep : 0;
    if (depth >= kDirectDepth)
    {
        return m_vram[Address(page_x + u, page_y + v)];
    }
    const int bits = kIndexBitsBase << depth;
    const int group = kPixelBits / bits;
    const int packed = m_vram[Address(page_x + (u / group), page_y + v)];
    const int index = (packed >> ((u % group) * bits)) & ((1 << bits) - 1);
    return m_vram[Address(((clut & kClutXMask) * kClutXStep) + index, clut >> kClutYShift)];
}

void SoftwareVideo::Plot(int x, int y, const Attributes& attr, const Paint& paint)
{
    Pixel& dest = m_vram[Address(x, y)];
    if ((dest & m_check) != 0)
    {
        return;
    }
    const int texel = paint.textured ? Texel(attr[kU], attr[kV], paint.clut) : 0;
    if (paint.textured && texel == 0)
    {
        return;
    }
    const bool semi = paint.semi && (!paint.textured || (texel & kMask) != 0);
    const int dither = paint.dither ? kDither[y & kDitherMask][x & kDitherMask] : 0;
    const int mode = (m_gpu.cur_tpage >> kPageSemiShift) & kTwoBitMask;
    int result = m_set | (texel & kMask);
    for (std::size_t i = 0; i < kColorChannels; ++i)
    {
        const auto shift = static_cast<int>(i) * kChannelBits;
        int front = ShadeChannel((texel >> shift) & kChannelMax, attr[i], paint, dither);
        if (semi)
        {
            front = Blend(mode, (dest >> shift) & kChannelMax, front);
        }
        result |= front << shift;
    }
    dest = static_cast<Pixel>(result);
}

void SoftwareVideo::Rect(Vertex a, int w, int h, const Paint& paint)
{
    auto attr = a.attributes;
    for (int y = std::max(a.y, m_top); y <= std::min(m_bottom, a.y + h - 1); ++y)
    {
        attr[kV] = a.attributes[kV] + (m_gpu.tex_flip_y ? a.y - y : y - a.y);
        for (int x = std::max(a.x, m_left); x <= std::min(m_right, a.x + w - 1); ++x)
        {
            attr[kU] = a.attributes[kU] + (m_gpu.tex_flip_x ? 1 + a.x - x : x - a.x);
            Plot(x, y, attr, paint);
        }
    }
}

void SoftwareVideo::Triangle(Vertex a, Vertex b, Vertex c, const Paint& paint)
{
    const int left = std::min({a.x, b.x, c.x});
    const int right = std::max({a.x, b.x, c.x});
    const int top = std::min({a.y, b.y, c.y});
    const int bottom = std::max({a.y, b.y, c.y});
    if (right - left >= kWidth || bottom - top >= kHeight)
    {
        return;
    }
    const int area = OrderTriangle(a, b, c);
    if (area == 0)
    {
        return;
    }
    std::array<Plane, kAttributeCount> planes{};
    for (std::size_t i = 0; i < planes.size(); ++i)
    {
        planes[i] = AttributePlane(a, b, c, area, i);
    }
    for (int y = std::max(top, m_top); y <= std::min(bottom, m_bottom); ++y)
    {
        int start = std::max(left, m_left);
        int end = std::min(right, m_right);
        ClipRow(a, b, y, start, end);
        ClipRow(b, c, y, start, end);
        ClipRow(c, a, y, start, end);
        for (int x = start; x <= end; ++x)
        {
            Attributes attr{};
            for (std::size_t i = 0; i < attr.size(); ++i)
            {
                attr[i] = planes[i].At(x, y);
            }
            Plot(x, y, attr, paint);
        }
    }
}

void SoftwareVideo::Line(Vertex a, Vertex b, const Paint& paint)
{
    const int dx = b.x - a.x;
    const int dy = b.y - a.y;
    if (std::abs(dx) >= kWidth || std::abs(dy) >= kHeight)
    {
        return;
    }
    const int steps = std::max(std::abs(dx), std::abs(dy));
    const std::int64_t step_x = LineStep(dx, steps);
    const std::int64_t step_y = LineStep(dy, steps);
    const std::int64_t bias_y = dy < 0 ? kLineBias : 0;
    for (int i = 0; i <= steps; ++i)
    {
        const int x =
            a.x + static_cast<int>(((step_x * i) + kLineHalf - kLineBias) >> kLineFracBits);
        const int y = a.y + static_cast<int>(((step_y * i) + kLineHalf - bias_y) >> kLineFracBits);
        if (x < m_left || x > m_right || y < m_top || y > m_bottom)
        {
            continue;
        }
        auto attr = a.attributes;
        for (std::size_t j = 0; j < kColorChannels; ++j)
        {
            const int gradient = (b.attributes[j] - attr[j]) * kOne / std::max(1, steps);
            attr[j] += ((gradient * i) + (kOne / 2)) >> kFracBits;
        }
        Plot(x, y, attr, paint);
    }
}

int SoftwareVideo::ReadVertices(const Word* packets, const Command& cmd, std::span<Vertex> out,
                                Paint& paint)
{
    Word rgb = packets[0];
    int at = 1;
    for (unsigned i = 0; i < cmd.vertices; ++i)
    {
        if (i != 0U && cmd.shaded)
        {
            rgb = packets[at++];
        }
        const Word xy = packets[at++];
        const Word uv = cmd.textured ? packets[at++] : 0U;
        if (cmd.textured && i == 0U)
        {
            paint.clut = static_cast<int>(uv >> kHalfShift);
        }
        if (cmd.textured && i == 1U)
        {
            m_gpu.cur_tpage = static_cast<std::uint16_t>((uv >> kHalfShift) & kTexpageBits);
        }
        out[i] = {
            core::SignExtend<kCoordBits>(xy) + m_gpu.draw_offset_x,
            core::SignExtend<kCoordBits>(xy >> kHalfShift) + m_gpu.draw_offset_y,
            {static_cast<int>(rgb & kByteMask), static_cast<int>((rgb >> kByteBits) & kByteMask),
             static_cast<int>((rgb >> kHalfShift) & kByteMask), static_cast<int>(uv & kByteMask),
             static_cast<int>((uv >> kByteBits) & kByteMask)}};
    }
    return at;
}

int SoftwareVideo::DrawRectangle(const Word* packets, int count, int at, const Vertex& origin,
                                 const Paint& paint)
{
    const int size = kRectSizes[(packets[0] >> (kOpcodeShift + kRectSizeShift)) & kTwoBitField];
    if (size != 0)
    {
        Rect(origin, size, size, paint);
        return at;
    }
    if (at == count)
    {
        return count;
    }
    const Word wh = packets[at++];
    Rect(origin, static_cast<int>(wh & kRectWidthMask),
         static_cast<int>((wh >> kHalfShift) & kRectHeightMask), paint);
    return at;
}

int SoftwareVideo::PushPrim(const Word* packets, int count)
{
    if (packets == nullptr || count <= 0)
    {
        return 0;
    }
    const Command cmd = DecodeCommand(packets[0] >> kOpcodeShift);
    if (std::cmp_greater(CommandWords(cmd), count))
    {
        return count;
    }
    const bool raw = cmd.textured && (cmd.code & kRawBit) != 0U;
    Paint paint{.textured = cmd.textured,
                .raw = raw,
                .semi = (cmd.code & kSemiBit) != 0U,
                .dither = m_gpu.dither_flag && cmd.shape != Shape::Rectangle && !raw &&
                          (cmd.shape == Shape::Line || cmd.textured || cmd.shaded),
                .clut = 0};
    std::array<Vertex, kQuadVertices> v{};
    int at = ReadVertices(packets, cmd, v, paint);
    switch (cmd.shape)
    {
    case Shape::Rectangle:
        return DrawRectangle(packets, count, at, v[0], paint);
    case Shape::Line:
        DrawPolyline(std::span(v).first(cmd.vertices), paint);
        return cmd.line_count > 1U && at < count ? at + 1 : at;
    case Shape::Polygon:
        DrawPolygon(std::span(v).first(cmd.vertices), paint);
        return at;
    }
    return at;
}

void SoftwareVideo::DrawPolyline(std::span<const Vertex> points, const Paint& paint)
{
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        Line(points[i - 1], points[i], paint);
    }
}

void SoftwareVideo::DrawPolygon(std::span<const Vertex> corners, const Paint& paint)
{
    Triangle(corners[0], corners[1], corners[2], paint);
    if (corners.size() == kQuadVertices)
    {
        Triangle(corners[1], corners[2], corners.back(), paint);
    }
}

bool SoftwareVideo::Open(SDL_Window* window)
{
    if (window == nullptr)
    {
        return true;
    }
    m_renderer.reset(SDL_CreateRenderer(window, "software"));
    if (!m_renderer)
    {
        return false;
    }
    m_texture.reset(SDL_CreateTexture(m_renderer.get(), SDL_PIXELFORMAT_XRGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, kMaxDisplayWidth,
                                      kMaxDisplayHeight));
    return m_texture && SDL_SetTextureScaleMode(m_texture.get(), SDL_SCALEMODE_NEAREST);
}

Word SoftwareVideo::DisplayPixel(int x, int y) const
{
    const int row = m_gpu.disp_y + y;
    if (m_gpu.display_rgb24)
    {
        const auto byte = [&](int i) -> Word
        {
            const int pos = (x * kRgb24Bytes) + i;
            const auto shift = static_cast<unsigned>(pos & 1) * kByteBits;
            return (m_vram[Address(m_gpu.disp_x + (pos / 2), row)] >> shift) & kByteMask;
        };
        return (byte(0) << kRedShift) | (byte(1) << kByteBits) | byte(2);
    }
    const Word p = m_vram[Address(m_gpu.disp_x + x, row)];
    const Word r = p & static_cast<Word>(kChannelMax);
    const Word g = (p >> kChannelBits) & static_cast<Word>(kChannelMax);
    const Word b = (p >> (2 * kChannelBits)) & static_cast<Word>(kChannelMax);
    return (ExpandChannel(r) << kRedShift) | (ExpandChannel(g) << kByteBits) | ExpandChannel(b);
}

bool SoftwareVideo::Scanout()
{
    const int w = m_gpu.disp_w;
    const int h = m_gpu.disp_h;
    SDL_Rect pixels{0, 0, w, h};
    void* buffer = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(m_texture.get(), &pixels, &buffer, &pitch))
    {
        return false;
    }
    for (int y = 0; y < h; ++y)
    {
        auto* row = reinterpret_cast<Word*>(static_cast<std::uint8_t*>(buffer) +
                                            (static_cast<std::ptrdiff_t>(y) * pitch));
        for (int x = 0; x < w; ++x)
        {
            row[x] = DisplayPixel(x, y);
        }
    }
    SDL_UnlockTexture(m_texture.get());
    int width = 0;
    int height = 0;
    if (!SDL_GetCurrentRenderOutputSize(m_renderer.get(), &width, &height))
    {
        return false;
    }
    const auto layout =
        ComputePresentLayout(AspectMode::ConsolePar, width, height, {0, 0, w, h}, w, h,
                             ConsoleDisplayAspect(m_gpu.disp_horiz, m_vertical, m_pal));
    const SDL_FRect src{0, 0, static_cast<float>(w), static_cast<float>(h)};
    const SDL_FRect dst{static_cast<float>(layout.dst.x), static_cast<float>(layout.dst.y),
                        static_cast<float>(layout.dst.w), static_cast<float>(layout.dst.h)};
    return SDL_RenderTexture(m_renderer.get(), m_texture.get(), &src, &dst);
}

void SoftwareVideo::Present(bool /*flush_pending*/)
{
    if (!m_renderer)
    {
        return;
    }
    if (!SDL_RenderClear(m_renderer.get()) || (m_gpu.disp_on && !Scanout()) ||
        !SDL_RenderPresent(m_renderer.get()))
    {
        core::Log::Error("video", "Software presentation failed: {}", SDL_GetError());
        RequestQuit();
    }
}

} // namespace

std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window)
{
    auto video = std::make_unique<SoftwareVideo>();
    if (!video->Open(window))
    {
        return nullptr;
    }
    return video;
}
} // namespace frontend
