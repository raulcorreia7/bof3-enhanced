#include "engine/ui/provider/game_ui_texture_bridge.h"

#include "engine/media/image_decode.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

constexpr std::size_t kRgbaStride = 4U;
constexpr std::size_t kTokenCount = static_cast<std::size_t>(GameUiTextureToken::Count);
constexpr std::uint8_t kOpaque = 255U;
constexpr std::uint8_t kAlphaMatteCutoff = 12U;
constexpr int kBaseWindowFrameSize = 32;
constexpr int kBaseWindowBorder = 8;
constexpr int kBaseIconSize = 16;
constexpr int kBaseTabIconSize = 8;
constexpr std::size_t kSkinTabIconPlay = 6U;
constexpr std::size_t kSkinTabIconGameplay = 9U;
constexpr std::size_t kSkinTabIconDisplay = 10U;
constexpr std::size_t kSkinTabIconAudio = 15U;
constexpr std::size_t kSkinTabIconControls = 8U;
constexpr std::size_t kSkinTabIconSystem = 14U;
constexpr int kBaseBarWidth = 32;
constexpr int kBaseBarHeight = 8;
constexpr int kBaseDividerWidth = 32;
constexpr int kBaseDividerHeight = 4;
constexpr int kBaseCursorWidth = 16;
constexpr int kBaseCursorHeight = 12;
constexpr int kBaseScrollWidth = 8;
constexpr int kBaseScrollHeight = 16;

struct Rgba8
{
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0U;

    [[nodiscard]] constexpr bool operator==(const Rgba8&) const noexcept = default;
};

struct RawImage
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba; // Straight RGBA8.

    [[nodiscard]] bool Valid() const noexcept
    {
        return width > 0 && height > 0 &&
               rgba.size() ==
                   static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbaStride;
    }

    [[nodiscard]] Rgba8 Get(int x, int y) const noexcept
    {
        const int cx = std::clamp(x, 0, width - 1);
        const int cy = std::clamp(y, 0, height - 1);
        const std::size_t off = (static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) +
                                 static_cast<std::size_t>(cx)) *
                                kRgbaStride;
        return Rgba8{rgba[off], rgba[off + 1U], rgba[off + 2U], rgba[off + 3U]};
    }

    void Set(int x, int y, Rgba8 px) noexcept
    {
        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            return;
        }
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                 static_cast<std::size_t>(x)) *
                                kRgbaStride;
        rgba[off] = px.r;
        rgba[off + 1U] = px.g;
        rgba[off + 2U] = px.b;
        rgba[off + 3U] = px.a;
    }
};

[[nodiscard]] RawImage MakeBlankImage(int w, int h, Rgba8 fill = {})
{
    RawImage img{};
    img.width = w;
    img.height = h;
    img.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * kRgbaStride, 0U);
    if (fill != Rgba8{})
    {
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                img.Set(x, y, fill);
            }
        }
    }
    return img;
}

[[nodiscard]] std::string SanitizePackName(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw)
    {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (ok)
        {
            out.push_back(ch);
        }
    }
    return out.empty() ? std::string{"default"} : out;
}

[[nodiscard]] std::uint8_t PremulChannel(std::uint8_t c, std::uint8_t a) noexcept
{
    return static_cast<std::uint8_t>((static_cast<std::uint32_t>(c) * a + 127U) / 255U);
}

[[nodiscard]] std::vector<std::uint8_t> PremultiplyRgba(const std::vector<std::uint8_t>& straight)
{
    std::vector<std::uint8_t> out(straight.size(), 0U);
    for (std::size_t i = 0U; i + 3U < straight.size(); i += kRgbaStride)
    {
        const std::uint8_t a = straight[i + 3U];
        if (a == 0U)
        {
            continue;
        }
        if (a == kOpaque)
        {
            out[i] = straight[i];
            out[i + 1U] = straight[i + 1U];
            out[i + 2U] = straight[i + 2U];
            out[i + 3U] = kOpaque;
            continue;
        }
        out[i] = PremulChannel(straight[i], a);
        out[i + 1U] = PremulChannel(straight[i + 1U], a);
        out[i + 2U] = PremulChannel(straight[i + 2U], a);
        out[i + 3U] = a;
    }
    return out;
}

[[nodiscard]] bool ColorSimilar(Rgba8 a, Rgba8 b) noexcept
{
    const auto diff = [](std::uint8_t x, std::uint8_t y) noexcept -> int
    { return x > y ? static_cast<int>(x - y) : static_cast<int>(y - x); };
    constexpr int kRgbTol = 18;
    constexpr int kAlphaTol = 24;
    return diff(a.r, b.r) <= kRgbTol && diff(a.g, b.g) <= kRgbTol && diff(a.b, b.b) <= kRgbTol &&
           diff(a.a, b.a) <= kAlphaTol;
}

// Clean alpha matte: suppress stray low-alpha fringe and bleed nearest opaque neighbor RGB
// into transparent boundary pixels so edge filtering never produces dark halos.
void CleanAlphaMatte(RawImage& img)
{
    if (!img.Valid())
    {
        return;
    }
    for (int y = 0; y < img.height; ++y)
    {
        for (int x = 0; x < img.width; ++x)
        {
            Rgba8 px = img.Get(x, y);
            if (px.a < kAlphaMatteCutoff)
            {
                px = Rgba8{0U, 0U, 0U, 0U};
                img.Set(x, y, px);
            }
        }
    }
    const RawImage snapshot = img;
    for (int y = 0; y < img.height; ++y)
    {
        for (int x = 0; x < img.width; ++x)
        {
            const Rgba8 cur = snapshot.Get(x, y);
            if (cur.a != 0U)
            {
                continue;
            }
            std::uint32_t sum_r = 0U;
            std::uint32_t sum_g = 0U;
            std::uint32_t sum_b = 0U;
            std::uint32_t count = 0U;
            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    if (dx == 0 && dy == 0)
                    {
                        continue;
                    }
                    const int nx = x + dx;
                    const int ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= img.width || ny >= img.height)
                    {
                        continue;
                    }
                    const Rgba8 nb = snapshot.Get(nx, ny);
                    if (nb.a >= kAlphaMatteCutoff)
                    {
                        sum_r += nb.r;
                        sum_g += nb.g;
                        sum_b += nb.b;
                        ++count;
                    }
                }
            }
            if (count > 0U)
            {
                img.Set(x, y,
                        Rgba8{
                            static_cast<std::uint8_t>(sum_r / count),
                            static_cast<std::uint8_t>(sum_g / count),
                            static_cast<std::uint8_t>(sum_b / count),
                            0U,
                        });
            }
        }
    }
}

// Clean-room edge-preserving 2x pixel-art upscale (EPX / Scale2x directional rule).
[[nodiscard]] RawImage UpscaleEpx2x(const RawImage& src)
{
    if (!src.Valid())
    {
        return {};
    }
    RawImage dst = MakeBlankImage(src.width * 2, src.height * 2);
    for (int y = 0; y < src.height; ++y)
    {
        for (int x = 0; x < src.width; ++x)
        {
            const Rgba8 p = src.Get(x, y);
            const Rgba8 a = src.Get(x, y - 1);
            const Rgba8 b = src.Get(x + 1, y);
            const Rgba8 c = src.Get(x - 1, y);
            const Rgba8 d = src.Get(x, y + 1);

            Rgba8 p1 = p;
            Rgba8 p2 = p;
            Rgba8 p3 = p;
            Rgba8 p4 = p;

            if (!ColorSimilar(c, b) && !ColorSimilar(a, d))
            {
                if (ColorSimilar(c, a))
                {
                    p1 = a;
                }
                if (ColorSimilar(a, b))
                {
                    p2 = b;
                }
                if (ColorSimilar(d, c))
                {
                    p3 = c;
                }
                if (ColorSimilar(b, d))
                {
                    p4 = d;
                }
            }

            const int dx = x * 2;
            const int dy = y * 2;
            dst.Set(dx, dy, p1);
            dst.Set(dx + 1, dy, p2);
            dst.Set(dx, dy + 1, p3);
            dst.Set(dx + 1, dy + 1, p4);
        }
    }
    return dst;
}

[[nodiscard]] RawImage ModernizeImage(RawImage img, GameUiModernizeScale scale)
{
    if (!img.Valid())
    {
        return {};
    }
    CleanAlphaMatte(img);
    if (scale == GameUiModernizeScale::Scale2x)
    {
        img = UpscaleEpx2x(img);
    }
    else if (scale == GameUiModernizeScale::Scale4x)
    {
        img = UpscaleEpx2x(UpscaleEpx2x(img));
    }
    return img;
}

[[nodiscard]] RawImage CropSkinRect(const runtime::BakedUISkin& skin,
                                    const runtime::SkinUvRect& rect)
{
    if (!skin.Valid() || !rect.Valid())
    {
        return {};
    }
    const int sx = std::clamp(
        static_cast<int>(std::lround(rect.u0 * static_cast<float>(skin.width))), 0, skin.width - 1);
    const int sy =
        std::clamp(static_cast<int>(std::lround(rect.v0 * static_cast<float>(skin.height))), 0,
                   skin.height - 1);
    const int w = std::min(rect.width, skin.width - sx);
    const int h = std::min(rect.height, skin.height - sy);
    if (w <= 0 || h <= 0)
    {
        return {};
    }
    RawImage out = MakeBlankImage(w, h);
    const std::size_t row_bytes = static_cast<std::size_t>(w) * kRgbaStride;
    const std::size_t skin_stride = static_cast<std::size_t>(skin.width) * kRgbaStride;
    for (int y = 0; y < h; ++y)
    {
        const std::size_t src_off = (static_cast<std::size_t>(sy + y) * skin_stride) +
                                    (static_cast<std::size_t>(sx) * kRgbaStride);
        std::memcpy(out.rgba.data() + (static_cast<std::size_t>(y) * row_bytes),
                    skin.rgba.data() + src_off, row_bytes);
    }
    return out;
}

void BlitScaledNearest(const RawImage& src, RawImage& dst, int dst_x, int dst_y, int dst_w,
                       int dst_h) noexcept
{
    if (!src.Valid() || !dst.Valid() || dst_w <= 0 || dst_h <= 0)
    {
        return;
    }
    for (int y = 0; y < dst_h; ++y)
    {
        const int sy = (y * src.height) / dst_h;
        for (int x = 0; x < dst_w; ++x)
        {
            const int sx = (x * src.width) / dst_w;
            dst.Set(dst_x + x, dst_y + y, src.Get(sx, sy));
        }
    }
}

[[nodiscard]] RawImage ExtractWindowFrameFromSkin(const runtime::BakedUISkin& skin)
{
    if (skin.window_frame.Valid())
    {
        RawImage canvas = MakeBlankImage(kBaseWindowFrameSize, kBaseWindowFrameSize);
        const int b = kBaseWindowBorder;
        const int mid = kBaseWindowFrameSize - (2 * b);
        const runtime::SkinWindowFrame& wf = skin.window_frame;
        BlitScaledNearest(CropSkinRect(skin, wf.tl), canvas, 0, 0, b, b);
        BlitScaledNearest(CropSkinRect(skin, wf.t), canvas, b, 0, mid, b);
        BlitScaledNearest(CropSkinRect(skin, wf.tr), canvas, b + mid, 0, b, b);
        BlitScaledNearest(CropSkinRect(skin, wf.l), canvas, 0, b, b, mid);
        // Leave the ninepatch center transparent so tiled game://ui/panel_tile shows through
        // cleanly at 1:1 pixel-art scale behind the beveled border chrome.
        BlitScaledNearest(CropSkinRect(skin, wf.r), canvas, b + mid, b, b, mid);
        BlitScaledNearest(CropSkinRect(skin, wf.bl), canvas, 0, b + mid, b, b);
        BlitScaledNearest(CropSkinRect(skin, wf.b), canvas, b, b + mid, mid, b);
        BlitScaledNearest(CropSkinRect(skin, wf.br), canvas, b + mid, b + mid, b, b);
        return canvas;
    }
    if (skin.frame.Valid())
    {
        const int sx = std::clamp(
            static_cast<int>(std::lround(skin.frame.u0 * static_cast<float>(skin.width))), 0,
            skin.width - 1);
        const int sy = std::clamp(
            static_cast<int>(std::lround(skin.frame.v0 * static_cast<float>(skin.height))), 0,
            skin.height - 1);
        const int ex = std::clamp(
            static_cast<int>(std::lround(skin.frame.u1 * static_cast<float>(skin.width))), sx + 1,
            skin.width);
        const int ey = std::clamp(
            static_cast<int>(std::lround(skin.frame.v1 * static_cast<float>(skin.height))), sy + 1,
            skin.height);
        runtime::SkinUvRect rect{
            .u0 = skin.frame.u0,
            .v0 = skin.frame.v0,
            .u1 = skin.frame.u1,
            .v1 = skin.frame.v1,
            .width = ex - sx,
            .height = ey - sy,
        };
        RawImage cropped = CropSkinRect(skin, rect);
        if (cropped.Valid())
        {
            RawImage norm = MakeBlankImage(kBaseWindowFrameSize, kBaseWindowFrameSize);
            BlitScaledNearest(cropped, norm, 0, 0, kBaseWindowFrameSize, kBaseWindowFrameSize);
            return norm;
        }
    }
    return {};
}

[[nodiscard]] RawImage SynthesizeBarFromSkin(const runtime::BakedUISkin& skin, Rgba8 fill_hi,
                                             Rgba8 fill_lo)
{
    RawImage border_src = skin.window_frame.t.Valid() ? CropSkinRect(skin, skin.window_frame.t)
                                                      : CropSkinRect(skin, skin.panel_tile);
    if (!border_src.Valid())
    {
        return {};
    }
    // Sample a metallic accent border color from the disc skin's authentic chrome.
    Rgba8 rim = border_src.Get(border_src.width / 2, 0);
    if (rim.a < kAlphaMatteCutoff)
    {
        rim = Rgba8{214U, 198U, 152U, kOpaque};
    }
    RawImage bar = MakeBlankImage(kBaseBarWidth, kBaseBarHeight);
    for (int y = 0; y < bar.height; ++y)
    {
        for (int x = 0; x < bar.width; ++x)
        {
            const bool edge = (x == 0 || y == 0 || x == bar.width - 1 || y == bar.height - 1);
            if (edge)
            {
                bar.Set(x, y, rim);
            }
            else
            {
                const Rgba8 c = (y <= 2) ? fill_hi : fill_lo;
                bar.Set(x, y, c);
            }
        }
    }
    return bar;
}

[[nodiscard]] RawImage ExtractTokenFromSkin(const runtime::BakedUISkin& skin,
                                            GameUiTextureToken token)
{
    if (!skin.Valid())
    {
        return {};
    }
    switch (token)
    {
    case GameUiTextureToken::WindowFrame:
        return ExtractWindowFrameFromSkin(skin);
    case GameUiTextureToken::CornerOrnament:
        if (skin.window_frame.tl.Valid())
        {
            return CropSkinRect(skin, skin.window_frame.tl);
        }
        return {};
    case GameUiTextureToken::Cursor:
        if (skin.cursor.Valid())
        {
            return CropSkinRect(skin, skin.cursor);
        }
        if (skin.cursor_alt.Valid())
        {
            return CropSkinRect(skin, skin.cursor_alt);
        }
        return {};
    case GameUiTextureToken::HpBar:
        return SynthesizeBarFromSkin(skin, Rgba8{96U, 224U, 152U, kOpaque},
                                     Rgba8{40U, 152U, 96U, kOpaque});
    case GameUiTextureToken::ApBar:
        return SynthesizeBarFromSkin(skin, Rgba8{104U, 176U, 244U, kOpaque},
                                     Rgba8{48U, 96U, 188U, kOpaque});
    case GameUiTextureToken::IconItem:
        if (skin.icons16[0].Valid())
        {
            return CropSkinRect(skin, skin.icons16[0]);
        }
        if (skin.icons8[0].Valid())
        {
            return CropSkinRect(skin, skin.icons8[0]);
        }
        return {};
    case GameUiTextureToken::IconMagic:
        if (skin.icons16[1].Valid())
        {
            return CropSkinRect(skin, skin.icons16[1]);
        }
        if (skin.icons8[1].Valid())
        {
            return CropSkinRect(skin, skin.icons8[1]);
        }
        return {};
    case GameUiTextureToken::Divider:
        if (skin.window_frame.t.Valid())
        {
            RawImage strip = CropSkinRect(skin, skin.window_frame.t);
            RawImage out = MakeBlankImage(kBaseDividerWidth, kBaseDividerHeight);
            BlitScaledNearest(strip, out, 0, 0, kBaseDividerWidth, kBaseDividerHeight);
            return out;
        }
        return {};
    case GameUiTextureToken::PanelTile:
        if (skin.panel_tile.Valid())
        {
            return CropSkinRect(skin, skin.panel_tile);
        }
        if (skin.panel_tiles[0].Valid())
        {
            return CropSkinRect(skin, skin.panel_tiles[0]);
        }
        return {};
    case GameUiTextureToken::ScrollbarThumb:
        if (skin.scrollbar_thumb.Valid())
        {
            return CropSkinRect(skin, skin.scrollbar_thumb);
        }
        return {};
    case GameUiTextureToken::IconTabPlay:
        return skin.icons8[kSkinTabIconPlay].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconPlay])
                   : RawImage{};
    case GameUiTextureToken::IconTabGameplay:
        return skin.icons8[kSkinTabIconGameplay].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconGameplay])
                   : RawImage{};
    case GameUiTextureToken::IconTabDisplay:
        return skin.icons8[kSkinTabIconDisplay].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconDisplay])
                   : RawImage{};
    case GameUiTextureToken::IconTabAudio:
        return skin.icons8[kSkinTabIconAudio].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconAudio])
                   : RawImage{};
    case GameUiTextureToken::IconTabControls:
        return skin.icons8[kSkinTabIconControls].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconControls])
                   : RawImage{};
    case GameUiTextureToken::IconTabSystem:
        return skin.icons8[kSkinTabIconSystem].Valid()
                   ? CropSkinRect(skin, skin.icons8[kSkinTabIconSystem])
                   : RawImage{};
    case GameUiTextureToken::Count:
    default:
        return {};
    }
}

[[nodiscard]] RawImage BuildProceduralWindowFrame()
{
    RawImage img = MakeBlankImage(kBaseWindowFrameSize, kBaseWindowFrameSize);
    const Rgba8 outer{24U, 26U, 20U, kOpaque};
    const Rgba8 rim_hi{186U, 180U, 140U, kOpaque};
    const Rgba8 rim_mid{136U, 132U, 100U, kOpaque};
    const Rgba8 rim_lo{74U, 72U, 54U, kOpaque};
    const int n = kBaseWindowFrameSize;

    for (int y = 0; y < n; ++y)
    {
        for (int x = 0; x < n; ++x)
        {
            const bool cut_corner = (x == 0 || x == n - 1) && (y == 0 || y == n - 1);
            if (cut_corner)
            {
                continue;
            }
            const int d = std::min({x, y, n - 1 - x, n - 1 - y});
            if (d == 0)
            {
                img.Set(x, y, outer);
            }
            else if (d == 1 || d == 2)
            {
                img.Set(x, y, (y < n / 2 || x < n / 2) ? rim_hi : rim_lo);
            }
            else if (d <= 4)
            {
                img.Set(x, y, rim_mid);
            }
            else if (d == 5)
            {
                img.Set(x, y, rim_lo);
            }
            else if (d == 6)
            {
                img.Set(x, y, outer);
            }
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralCornerOrnament()
{
    RawImage img = MakeBlankImage(kBaseIconSize, kBaseIconSize);
    const Rgba8 brass_hi{220U, 198U, 148U, kOpaque};
    const Rgba8 brass_lo{132U, 114U, 78U, kOpaque};
    for (int i = 1; i < kBaseIconSize - 2; ++i)
    {
        img.Set(i, 1, brass_hi);
        img.Set(i, 2, brass_lo);
        img.Set(1, i, brass_hi);
        img.Set(2, i, brass_lo);
    }
    // Clean geometric diamond accent in corner.
    img.Set(4, 3, brass_hi);
    img.Set(3, 4, brass_hi);
    img.Set(5, 4, brass_lo);
    img.Set(4, 5, brass_lo);
    img.Set(4, 4, Rgba8{246U, 236U, 206U, kOpaque});
    return img;
}

[[nodiscard]] RawImage BuildProceduralCursor()
{
    RawImage img = MakeBlankImage(kBaseCursorWidth, kBaseCursorHeight);
    const Rgba8 edge{26U, 28U, 34U, kOpaque};
    const Rgba8 fill{240U, 224U, 176U, kOpaque};
    const Rgba8 core{255U, 250U, 232U, kOpaque};
    const int cy = kBaseCursorHeight / 2;
    for (int x = 1; x < kBaseCursorWidth - 1; ++x)
    {
        const int half = std::max(0, (kBaseCursorHeight / 2) - 1 - (x / 3));
        for (int y = cy - half; y <= cy + half; ++y)
        {
            const bool border = (x == 1 || y == cy - half || y == cy + half);
            img.Set(x, y, border ? edge : (y < cy ? core : fill));
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralBar(Rgba8 hi, Rgba8 lo)
{
    RawImage img = MakeBlankImage(kBaseBarWidth, kBaseBarHeight);
    const Rgba8 border{202U, 194U, 178U, kOpaque};
    const Rgba8 dark{22U, 24U, 30U, kOpaque};
    for (int y = 0; y < kBaseBarHeight; ++y)
    {
        for (int x = 0; x < kBaseBarWidth; ++x)
        {
            if ((x == 0 || x == kBaseBarWidth - 1) && (y == 0 || y == kBaseBarHeight - 1))
            {
                continue;
            }
            if (x == 0 || y == 0 || x == kBaseBarWidth - 1 || y == kBaseBarHeight - 1)
            {
                img.Set(x, y, dark);
            }
            else if (x == 1 || y == 1 || x == kBaseBarWidth - 2 || y == kBaseBarHeight - 2)
            {
                img.Set(x, y, border);
            }
            else
            {
                img.Set(x, y, y <= 3 ? hi : lo);
            }
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralIconItem()
{
    RawImage img = MakeBlankImage(kBaseIconSize, kBaseIconSize);
    const Rgba8 outline{28U, 32U, 40U, kOpaque};
    const Rgba8 glass{118U, 214U, 168U, kOpaque};
    const Rgba8 glint{224U, 250U, 236U, kOpaque};
    const Rgba8 cork{196U, 152U, 102U, kOpaque};
    for (int x = 6; x <= 9; ++x)
    {
        img.Set(x, 2, cork);
        img.Set(x, 3, cork);
        img.Set(x, 4, outline);
    }
    for (int y = 5; y <= 13; ++y)
    {
        const int span = (y <= 6 || y >= 13) ? 3 : 4;
        for (int x = 8 - span; x <= 7 + span; ++x)
        {
            const bool border = (x == 8 - span || x == 7 + span || y == 5 || y == 13);
            img.Set(x, y, border ? outline : ((x <= 6 && y <= 9) ? glint : glass));
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralIconMagic()
{
    RawImage img = MakeBlankImage(kBaseIconSize, kBaseIconSize);
    const Rgba8 halo{96U, 164U, 240U, kOpaque};
    const Rgba8 core{236U, 246U, 255U, kOpaque};
    const int cx = 8;
    const int cy = 8;
    for (int y = 1; y < kBaseIconSize - 1; ++y)
    {
        for (int x = 1; x < kBaseIconSize - 1; ++x)
        {
            const int dx = std::abs(x - cx);
            const int dy = std::abs(y - cy);
            const bool star = (dx == 0 && dy <= 6) || (dy == 0 && dx <= 6) || (dx + dy <= 3);
            if (star)
            {
                img.Set(x, y, (dx + dy <= 2) ? core : halo);
            }
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralDivider()
{
    RawImage img = MakeBlankImage(kBaseDividerWidth, kBaseDividerHeight);
    const Rgba8 line{182U, 168U, 136U, kOpaque};
    const Rgba8 accent{236U, 224U, 192U, kOpaque};
    const int mid_x = kBaseDividerWidth / 2;
    for (int x = 1; x < kBaseDividerWidth - 1; ++x)
    {
        img.Set(x, 1, line);
        img.Set(x, 2, Rgba8{40U, 36U, 30U, 180U});
    }
    img.Set(mid_x - 1, 1, accent);
    img.Set(mid_x, 0, accent);
    img.Set(mid_x, 1, accent);
    img.Set(mid_x, 2, accent);
    img.Set(mid_x + 1, 1, accent);
    return img;
}

[[nodiscard]] RawImage BuildProceduralPanelTile()
{
    RawImage img = MakeBlankImage(kBaseIconSize, kBaseIconSize);
    const Rgba8 a{28U, 30U, 24U, 242U};
    const Rgba8 b{35U, 37U, 30U, 242U};
    const Rgba8 c{23U, 25U, 20U, 242U};
    for (int y = 0; y < kBaseIconSize; ++y)
    {
        for (int x = 0; x < kBaseIconSize; ++x)
        {
            const int h = ((x * 5) + (y * 3)) & 3;
            img.Set(x, y, h == 0 ? c : (h == 1 ? b : a));
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralTabIcon(GameUiTextureToken token)
{
    RawImage img = MakeBlankImage(kBaseTabIconSize, kBaseTabIconSize);
    const Rgba8 hi{236U, 224U, 184U, kOpaque};
    const Rgba8 accent{112U, 168U, 244U, kOpaque};
    const Rgba8 gold{234U, 204U, 114U, kOpaque};
    const Rgba8 edge{42U, 44U, 38U, kOpaque};
    switch (token)
    {
    case GameUiTextureToken::IconTabPlay:
        for (int y = 2; y <= 5; ++y)
        {
            for (int x = 2; x <= 5; ++x)
            {
                img.Set(x, y, (x == 2 || x == 5 || y == 2 || y == 5) ? edge : hi);
            }
        }
        break;
    case GameUiTextureToken::IconTabGameplay:
        for (int y = 1; y <= 6; ++y)
        {
            for (int x = 2; x <= 5; ++x)
            {
                img.Set(x, y, (y <= 3) ? hi : edge);
            }
        }
        break;
    case GameUiTextureToken::IconTabDisplay:
        for (int y = 1; y <= 5; ++y)
        {
            for (int x = 1; x <= 6; ++x)
            {
                const bool rim = (x == 1 || x == 6 || y == 1 || y == 5);
                img.Set(x, y, rim ? hi : edge);
            }
        }
        img.Set(3, 6, hi);
        img.Set(4, 6, hi);
        break;
    case GameUiTextureToken::IconTabAudio:
        for (int y = 1; y <= 6; ++y)
        {
            for (int x = 2; x <= 5; ++x)
            {
                img.Set(x, y, (x + y <= 6) ? hi : accent);
            }
        }
        break;
    case GameUiTextureToken::IconTabControls:
        for (int i = 1; i <= 6; ++i)
        {
            img.Set(i, 7 - i, gold);
            if (i < 6)
            {
                img.Set(i + 1, 7 - i, hi);
            }
        }
        break;
    case GameUiTextureToken::IconTabSystem:
    default:
        for (int y = 2; y <= 5; ++y)
        {
            for (int x = 2; x <= 5; ++x)
            {
                img.Set(x, y, ((x == 3 || x == 4) && (y == 3 || y == 4)) ? edge : hi);
            }
        }
        break;
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralScrollbarThumb()
{
    RawImage img = MakeBlankImage(kBaseScrollWidth, kBaseScrollHeight);
    const Rgba8 rim{188U, 178U, 158U, kOpaque};
    const Rgba8 body{94U, 102U, 118U, kOpaque};
    for (int y = 1; y < kBaseScrollHeight - 1; ++y)
    {
        for (int x = 1; x < kBaseScrollWidth - 1; ++x)
        {
            const bool edge =
                (x == 1 || x == kBaseScrollWidth - 2 || y == 1 || y == kBaseScrollHeight - 2);
            img.Set(x, y, edge ? rim : body);
        }
    }
    return img;
}

[[nodiscard]] RawImage BuildProceduralToken(GameUiTextureToken token, GameUiModernizeScale scale)
{
    RawImage base{};
    switch (token)
    {
    case GameUiTextureToken::WindowFrame:
        base = BuildProceduralWindowFrame();
        break;
    case GameUiTextureToken::CornerOrnament:
        base = BuildProceduralCornerOrnament();
        break;
    case GameUiTextureToken::Cursor:
        base = BuildProceduralCursor();
        break;
    case GameUiTextureToken::HpBar:
        base = BuildProceduralBar(Rgba8{96U, 224U, 152U, kOpaque}, Rgba8{40U, 152U, 96U, kOpaque});
        break;
    case GameUiTextureToken::ApBar:
        base = BuildProceduralBar(Rgba8{104U, 176U, 244U, kOpaque}, Rgba8{48U, 96U, 188U, kOpaque});
        break;
    case GameUiTextureToken::IconItem:
        base = BuildProceduralIconItem();
        break;
    case GameUiTextureToken::IconMagic:
        base = BuildProceduralIconMagic();
        break;
    case GameUiTextureToken::Divider:
        base = BuildProceduralDivider();
        break;
    case GameUiTextureToken::PanelTile:
        base = BuildProceduralPanelTile();
        break;
    case GameUiTextureToken::ScrollbarThumb:
        base = BuildProceduralScrollbarThumb();
        break;
    case GameUiTextureToken::IconTabPlay:
    case GameUiTextureToken::IconTabGameplay:
    case GameUiTextureToken::IconTabDisplay:
    case GameUiTextureToken::IconTabAudio:
    case GameUiTextureToken::IconTabControls:
    case GameUiTextureToken::IconTabSystem:
        base = BuildProceduralTabIcon(token);
        break;
    case GameUiTextureToken::Count:
    default:
        base = MakeBlankImage(4, 4, Rgba8{255U, 255U, 255U, kOpaque});
        break;
    }
    return ModernizeImage(std::move(base), scale);
}

} // namespace

std::optional<GameUiTextureToken> ParseGameUiTextureUri(std::string_view uri) noexcept
{
    if (!uri.starts_with(kGameUiUriPrefix))
    {
        return std::nullopt;
    }
    std::string_view token = uri.substr(kGameUiUriPrefix.size());
    if (const std::size_t q = token.find_first_of("?#"); q != std::string_view::npos)
    {
        token = token.substr(0U, q);
    }
    if (token.empty() || token.find('/') != std::string_view::npos ||
        token.find('\\') != std::string_view::npos || token.find("..") != std::string_view::npos)
    {
        return std::nullopt;
    }
    if (token == "window_frame")
    {
        return GameUiTextureToken::WindowFrame;
    }
    if (token == "corner_ornament")
    {
        return GameUiTextureToken::CornerOrnament;
    }
    if (token == "cursor")
    {
        return GameUiTextureToken::Cursor;
    }
    if (token == "hp_bar")
    {
        return GameUiTextureToken::HpBar;
    }
    if (token == "ap_bar")
    {
        return GameUiTextureToken::ApBar;
    }
    if (token == "icon_item")
    {
        return GameUiTextureToken::IconItem;
    }
    if (token == "icon_magic")
    {
        return GameUiTextureToken::IconMagic;
    }
    if (token == "divider")
    {
        return GameUiTextureToken::Divider;
    }
    if (token == "panel_tile")
    {
        return GameUiTextureToken::PanelTile;
    }
    if (token == "scrollbar_thumb")
    {
        return GameUiTextureToken::ScrollbarThumb;
    }
    if (token == "icon_tab_play")
    {
        return GameUiTextureToken::IconTabPlay;
    }
    if (token == "icon_tab_gameplay")
    {
        return GameUiTextureToken::IconTabGameplay;
    }
    if (token == "icon_tab_display")
    {
        return GameUiTextureToken::IconTabDisplay;
    }
    if (token == "icon_tab_audio")
    {
        return GameUiTextureToken::IconTabAudio;
    }
    if (token == "icon_tab_controls")
    {
        return GameUiTextureToken::IconTabControls;
    }
    if (token == "icon_tab_system")
    {
        return GameUiTextureToken::IconTabSystem;
    }
    return std::nullopt;
}

std::string_view GameUiTextureTokenName(GameUiTextureToken token) noexcept
{
    switch (token)
    {
    case GameUiTextureToken::WindowFrame:
        return "window_frame";
    case GameUiTextureToken::CornerOrnament:
        return "corner_ornament";
    case GameUiTextureToken::Cursor:
        return "cursor";
    case GameUiTextureToken::HpBar:
        return "hp_bar";
    case GameUiTextureToken::ApBar:
        return "ap_bar";
    case GameUiTextureToken::IconItem:
        return "icon_item";
    case GameUiTextureToken::IconMagic:
        return "icon_magic";
    case GameUiTextureToken::Divider:
        return "divider";
    case GameUiTextureToken::PanelTile:
        return "panel_tile";
    case GameUiTextureToken::ScrollbarThumb:
        return "scrollbar_thumb";
    case GameUiTextureToken::IconTabPlay:
        return "icon_tab_play";
    case GameUiTextureToken::IconTabGameplay:
        return "icon_tab_gameplay";
    case GameUiTextureToken::IconTabDisplay:
        return "icon_tab_display";
    case GameUiTextureToken::IconTabAudio:
        return "icon_tab_audio";
    case GameUiTextureToken::IconTabControls:
        return "icon_tab_controls";
    case GameUiTextureToken::IconTabSystem:
        return "icon_tab_system";
    case GameUiTextureToken::Count:
    default:
        return "";
    }
}

struct GameUiTextureBridge::Impl
{
    GameUiTextureBridgeConfig config{};
    OverlayFileLoader file_loader{};
    const runtime::BakedUISkin* baked_skin = nullptr;
    std::uint64_t revision = 1U;
    std::array<std::optional<GameUiTextureData>, kTokenCount> cache{};

    void Invalidate() noexcept
    {
        for (auto& slot : cache)
        {
            slot.reset();
        }
        ++revision;
    }

    [[nodiscard]] std::optional<GameUiTextureData>
    TryLoadPackOverride(GameUiTextureToken token) const
    {
        if (!config.allow_pack_overrides || file_loader.read == nullptr)
        {
            return std::nullopt;
        }
        const std::string_view name = GameUiTextureTokenName(token);
        if (name.empty())
        {
            return std::nullopt;
        }
        const std::string pack = SanitizePackName(config.active_pack);
        const std::array<std::string_view, 2> exts = {".png", ".webp"};
        for (const std::string_view ext : exts)
        {
            std::string path = "media/ui_textures/" + pack + "/" + std::string{name};
            path.append(ext);
            std::string raw_bytes;
            if (!file_loader.read(file_loader.ctx, path, raw_bytes) || raw_bytes.empty())
            {
                continue;
            }
            const auto span = std::span<const std::uint8_t>{
                reinterpret_cast<const std::uint8_t*>(raw_bytes.data()), raw_bytes.size()};
            const auto decoded = platform::media::DecodeRgba(span);
            if (!decoded || decoded->width <= 0 || decoded->height <= 0 ||
                decoded->rgba.size() != static_cast<std::size_t>(decoded->width) *
                                            static_cast<std::size_t>(decoded->height) * kRgbaStride)
            {
                continue;
            }
            return GameUiTextureData{
                .width = static_cast<std::int32_t>(decoded->width),
                .height = static_cast<std::int32_t>(decoded->height),
                .source = GameUiTextureSource::PackOverride,
                .rgba = PremultiplyRgba(decoded->rgba),
            };
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<GameUiTextureData>
    TryExtractFromDiscSkin(GameUiTextureToken token) const
    {
        if (!config.allow_disc_extraction || baked_skin == nullptr || !baked_skin->Valid())
        {
            return std::nullopt;
        }
        RawImage extracted = ExtractTokenFromSkin(*baked_skin, token);
        if (!extracted.Valid())
        {
            return std::nullopt;
        }
        RawImage modernized = ModernizeImage(std::move(extracted), config.upscale);
        if (!modernized.Valid())
        {
            return std::nullopt;
        }
        return GameUiTextureData{
            .width = static_cast<std::int32_t>(modernized.width),
            .height = static_cast<std::int32_t>(modernized.height),
            .source = GameUiTextureSource::DiscExtracted,
            .rgba = PremultiplyRgba(modernized.rgba),
        };
    }

    [[nodiscard]] GameUiTextureData Resolve(GameUiTextureToken token)
    {
        const auto idx = static_cast<std::size_t>(token);
        if (idx >= kTokenCount)
        {
            return {};
        }
        if (cache[idx].has_value())
        {
            return *cache[idx];
        }
        if (auto pack_tex = TryLoadPackOverride(token); pack_tex && pack_tex->Valid())
        {
            cache[idx] = std::move(pack_tex);
            return *cache[idx];
        }
        if (auto disc_tex = TryExtractFromDiscSkin(token); disc_tex && disc_tex->Valid())
        {
            cache[idx] = std::move(disc_tex);
            return *cache[idx];
        }
        RawImage proc = BuildProceduralToken(token, config.upscale);
        GameUiTextureData fallback{
            .width = static_cast<std::int32_t>(proc.width),
            .height = static_cast<std::int32_t>(proc.height),
            .source = GameUiTextureSource::ProceduralFallback,
            .rgba = PremultiplyRgba(proc.rgba),
        };
        cache[idx] = std::move(fallback);
        return *cache[idx];
    }
};

GameUiTextureBridge::GameUiTextureBridge() : m_impl(std::make_unique<Impl>()) {}

GameUiTextureBridge::~GameUiTextureBridge() = default;

void GameUiTextureBridge::SetConfig(GameUiTextureBridgeConfig config)
{
    m_impl->config = std::move(config);
    m_impl->Invalidate();
}

const GameUiTextureBridgeConfig& GameUiTextureBridge::Config() const noexcept
{
    return m_impl->config;
}

void GameUiTextureBridge::SetFileLoader(OverlayFileLoader loader) noexcept
{
    m_impl->file_loader = loader;
    m_impl->Invalidate();
}

void GameUiTextureBridge::SetBakedSkin(const runtime::BakedUISkin* baked_skin)
{
    m_impl->baked_skin = baked_skin;
    m_impl->Invalidate();
}

void GameUiTextureBridge::ClearCache() noexcept
{
    m_impl->Invalidate();
}

std::uint64_t GameUiTextureBridge::Revision() const noexcept
{
    return m_impl->revision;
}

std::optional<GameUiTextureData> GameUiTextureBridge::ResolveUri(std::string_view uri)
{
    const auto token = ParseGameUiTextureUri(uri);
    if (!token)
    {
        return std::nullopt;
    }
    return ResolveToken(*token);
}

GameUiTextureData GameUiTextureBridge::ResolveToken(GameUiTextureToken token)
{
    return m_impl->Resolve(token);
}

} // namespace ui
