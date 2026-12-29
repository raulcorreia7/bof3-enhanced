#include "engine/ui/toolkit/widgets.h"

#include "engine/core/math/math.h"
#include "engine/core/text/utf8.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{
constexpr float kWidgetsHalf = 0.5F;
constexpr float kWidgetsDouble = 2.0F;
constexpr float kFocusBorderPx = 2.5F;
constexpr float kArrowSizeFrac = 0.28F;
constexpr float kBadgePadXFrac = 0.45F;
constexpr float kBadgePadYFrac = 0.18F;
constexpr float kBadgeRadiusFrac = 0.35F;
constexpr float kTileBgTintAlpha = 0.94F;
constexpr float kFrameBorderScale = 2.0F;
constexpr float kTileInsetFrac = 0.35F;
constexpr float kCursorHeightFrac = 0.95F;
constexpr float kCursorGapFrac = 0.25F;
constexpr float kGameRefHeightPx = 360.0F;
constexpr int kMaxGamePixelScale = 4;
constexpr float kGlyphBaseH = 12.0F;
constexpr float kGlyphBaseW = 8.0F;
constexpr float kDefaultGlyphAdv = 6.0F;
constexpr float kNtscRate = 60.0F;
constexpr float kOpenOutlineCutoff = 0.85F;
constexpr float kTileBrightness = 1.0F;
constexpr float kScrimDarkAlpha = 0.82F;
constexpr float kSubBoxDarkAlpha = 0.72F;
constexpr float kPulseMinFrac = 0.35F;
constexpr float kPulseSpanFrac = 0.65F;
constexpr float kChamferPx = 4.0F;
constexpr float kMinThumbFrac = 0.14F;
constexpr float kPulseBorderScale = 1.5F;
constexpr float kSubBoxTileAlpha = 0.72F;
constexpr float kFocusedTileAlpha = 0.32F;
constexpr float kScrollbarBorderAlpha = 0.7F;
constexpr Color4 kGrowBgColor{0.05F, 0.06F, 0.05F, 0.65F};
constexpr Color4 kWindowScrimColor{0.05F, 0.055F, 0.045F, kScrimDarkAlpha};
constexpr Color4 kSubBoxFillColor{0.045F, 0.050F, 0.042F, kSubBoxDarkAlpha};
constexpr Color4 kScrollbarBgColor{0.05F, 0.05F, 0.04F, 0.85F};
constexpr Color4 kSliderTrackBgColor{0.06F, 0.06F, 0.05F, 0.92F};
constexpr Color4 kSliderGoldBotColor{0.68F, 0.56F, 0.22F, 1.0F};
constexpr Color4 kPulseWarmBase{0.72F, 0.58F, 0.25F, 1.0F};

void DrawChamferedOutline(const Canvas& c, const Rect& r, float cut, Color32 col, float thickness)
{
    const float k = std::min({cut, r.W() * kWidgetsHalf, r.H() * kWidgetsHalf});
    const std::array<Vec2, 6> pts = {{
        {r.x0 + k, r.y0},
        {r.x1, r.y0},
        {r.x1, r.y1},
        {r.x0, r.y1},
        {r.x0, r.y0 + k},
        {r.x0 + k, r.y0},
    }};
    c.Polyline(pts, col, thickness, false);
}

void DrawTiledTile(const Canvas& c, const Rect& inner, const runtime::SkinUvRect& tile, float scale,
                   Color32 tint, TextureHandle tex)
{
    if (inner.Empty() || !tile.Valid())
    {
        return;
    }
    const float tw = static_cast<float>(tile.width) * scale;
    const float th = static_cast<float>(tile.height) * scale;
    c.DrawTiled(tex, inner, {tile.u0, tile.v0}, {tile.u1, tile.v1}, {tw, th}, tint);
}

NineSlice ScaleNineSlice(NineSlice ns, float scale) noexcept
{
    ns.border_l *= scale;
    ns.border_t *= scale;
    ns.border_r *= scale;
    ns.border_b *= scale;
    return ns;
}

void DrawSkinIcon(const Canvas& c, Vec2 pos, const runtime::SkinUvRect& uv, int px_scale,
                  TextureHandle tex, float alpha)
{
    if (!uv.Valid())
    {
        return;
    }
    const auto sf = static_cast<float>(std::max(1, px_scale));
    const float x = std::floor(pos.x);
    const float y = std::floor(pos.y);
    c.Image(
        tex,
        {x, y, x + (static_cast<float>(uv.width) * sf), y + (static_cast<float>(uv.height) * sf)},
        {uv.u0, uv.v0}, {uv.u1, uv.v1}, Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
}

void DrawOrnateWindowFrame(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float scale,
                           Color32 tint)
{
    const runtime::SkinWindowFrame& wf = theme.window_frame;
    const float cw = static_cast<float>(wf.tl.width) * scale;
    const float ch = static_cast<float>(wf.tl.height) * scale;
    const float ew = static_cast<float>(wf.t.width) * scale;
    const float eh = static_cast<float>(wf.t.height) * scale;
    if (rect.W() < cw * kWidgetsDouble || rect.H() < ch * kWidgetsDouble)
    {
        c.DrawNineSlice(theme.skin_tex, rect, ScaleNineSlice(theme.frame, scale), tint);
        return;
    }
    const std::array<std::pair<Rect, const runtime::SkinUvRect*>, 4> edges = {{
        {{rect.x0 + cw, rect.y0, rect.x1 - cw, rect.y0 + eh}, &wf.t},
        {{rect.x0 + cw, rect.y1 - eh, rect.x1 - cw, rect.y1}, &wf.b},
        {{rect.x0, rect.y0 + ch, rect.x0 + ew, rect.y1 - ch}, &wf.l},
        {{rect.x1 - ew, rect.y0 + ch, rect.x1, rect.y1 - ch}, &wf.r},
    }};
    for (const auto& [er, uv] : edges)
    {
        DrawTiledTile(c, er, *uv, scale, tint, theme.skin_tex);
    }
    const std::array<std::pair<Rect, const runtime::SkinUvRect*>, 4> corners = {{
        {{rect.x0, rect.y0, rect.x0 + cw, rect.y0 + ch}, &wf.tl},
        {{rect.x1 - cw, rect.y0, rect.x1, rect.y0 + ch}, &wf.tr},
        {{rect.x0, rect.y1 - ch, rect.x0 + cw, rect.y1}, &wf.bl},
        {{rect.x1 - cw, rect.y1 - ch, rect.x1, rect.y1}, &wf.br},
    }};
    for (const auto& [cr, uv] : corners)
    {
        c.Image(theme.skin_tex, cr, {uv->u0, uv->v0}, {uv->u1, uv->v1}, tint);
    }
}

const runtime::SkinGlyph* GameTextGlyph(char32_t cp, const ui::UITheme& theme)
{
    if (!theme.UsesSkinFont())
    {
        return nullptr;
    }
    const auto code = static_cast<std::size_t>(cp);
    if (code < runtime::kSkinAsciiStart ||
        code >= runtime::kSkinAsciiStart + runtime::kSkinAsciiCount)
    {
        return nullptr;
    }
    const auto& glyph = theme.font_ascii[code - runtime::kSkinAsciiStart];
    return cp == U' ' || glyph.Valid() ? &glyph : nullptr;
}

struct GameTextPaint
{
    Vec2 position;
    Color32 color;
};

float SkinGlyphAdvance(const runtime::SkinGlyph& glyph, float scale) noexcept
{
    return glyph.advance > 0U ? static_cast<float>(glyph.advance) * scale
                              : kDefaultGlyphAdv * scale;
}

float LayoutSkinGlyph(const Canvas& c, const ui::UITheme& theme, const runtime::SkinGlyph& glyph,
                      char32_t cp, Vec2 position, float scale, const GameTextPaint* paint)
{
    if (paint != nullptr && cp != U' ')
    {
        const float x = position.x - (static_cast<float>(glyph.bearing_x) * scale);
        const float y = position.y;
        c.Image(theme.skin_tex, {x, y, x + (kGlyphBaseW * scale), y + (kGlyphBaseH * scale)},
                {glyph.uv.u0, glyph.uv.v0}, {glyph.uv.u1, glyph.uv.v1}, paint->color);
    }
    return SkinGlyphAdvance(glyph, scale);
}

std::size_t GameTextFallbackEnd(std::string_view text, std::size_t pos, const ui::UITheme& theme)
{
    while (pos < text.size())
    {
        std::size_t after = pos;
        const char32_t next = core::string::NextUTF8Codepoint(text, after);
        if (next == U'\r' || next == U'\n' || GameTextGlyph(next, theme) != nullptr)
        {
            break;
        }
        pos = after;
    }
    return pos;
}

Vec2 LayoutGameText(const Canvas& c, int scale, std::string_view text, const ui::UITheme& theme,
                    bool bold, const GameTextPaint* paint = nullptr)
{
    c.SetPixelFontHQ(theme.UsesGameHQFont());
    const auto sf = static_cast<float>(scale);
    const float height = kGlyphBaseH * sf;
    const Vec2 origin = paint != nullptr
                            ? Vec2{std::floor(paint->position.x), std::floor(paint->position.y)}
                            : Vec2{};
    float x = 0.0F;
    float y = 0.0F;
    float widest = 0.0F;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t start = pos;
        const char32_t cp = core::string::NextUTF8Codepoint(text, pos);
        if (cp == U'\r')
        {
            continue;
        }
        if (cp == U'\n')
        {
            widest = std::max(widest, x);
            x = 0.0F;
            y += height;
            continue;
        }
        const Vec2 position{origin.x + x, origin.y + y};
        if (const auto* glyph = GameTextGlyph(cp, theme))
        {
            x += LayoutSkinGlyph(c, theme, *glyph, cp, position, sf, paint);
            continue;
        }
        pos = GameTextFallbackEnd(text, pos, theme);
        const auto run = text.substr(start, pos - start);
        if (paint != nullptr)
        {
            const Vec2 shadow_pos{position.x + sf, position.y + sf};
            c.GameTextFallback(shadow_pos, height, Color(GameTextShadowColor()), run, bold);
            c.GameTextFallback(position, height, paint->color, run, bold);
        }
        x += c.MeasureGameTextFallback(run, height, bold).x;
    }
    return {std::max(widest, x), y + height};
}

}

int GamePixelScale(const Canvas& c) noexcept
{
    const float base_h = c.Frame().safe.H() > 0.0F ? c.Frame().safe.H() : c.Frame().size.y;
    const float user_font =
        base_h > 0.0F ? (c.Frame().font_scale / core::math::Clamp(base_h / 720.0F, 0.5F, 3.0F))
                      : 1.0F;
    const int s = static_cast<int>(std::floor((base_h / kGameRefHeightPx) * user_font));
    return core::math::Clamp(s, 1, kMaxGamePixelScale);
}

int GameFontScale(const Canvas& c, float requested_px) noexcept
{
    if (requested_px <= 0.0F)
    {
        return GamePixelScale(c);
    }
    const int target = static_cast<int>(std::round(requested_px / kGlyphBaseH));
    return core::math::Clamp(target, 1, kMaxGamePixelScale);
}

float GamePulseWave(float anim_time_sec) noexcept
{
    constexpr unsigned kWidgetsHalfMask = 8U;
    constexpr unsigned kStepMask = 6U;
    constexpr unsigned kStepShift = 1U;
    constexpr float kMaxStep = 3.0F;
    const auto frame = static_cast<unsigned>(std::max(0.0F, anim_time_sec) * kNtscRate);
    const unsigned step = ((frame & kWidgetsHalfMask) != 0U)
                              ? ((frame & kStepMask) >> kStepShift)
                              : (((~frame) & kStepMask) >> kStepShift);
    return kPulseMinFrac + (kPulseSpanFrac * (static_cast<float>(step) / kMaxStep));
}

Vec2 MeasureUIText(const Canvas& c, std::string_view text, float size, const ui::UITheme& theme,
                   bool bold)
{
    if (!theme.HasGameFont())
    {
        return c.Measure(text, size, bold);
    }
    return LayoutGameText(c, GameFontScale(c, size), text, theme, bold);
}

float FitLabelSize(const Canvas& c, std::string_view text, float size, float max_w,
                   const ui::UITheme& theme, bool bold)
{
    const float width = MeasureUIText(c, text, size, theme, bold).x;
    if (width <= max_w + 0.5F || width <= 0.0F)
    {
        return size;
    }
    const float ratio = max_w / width;
    if (theme.HasGameFont())
    {
        const auto scale = static_cast<float>(GameFontScale(c, size));
        return kGlyphBaseH * std::max(1.0F, std::floor(scale * ratio));
    }
    constexpr float kMinLabelScale = 0.85F;
    return size * std::max(kMinLabelScale, ratio);
}

std::string_view FitUITextInto(std::string& scratch, const Canvas& c, std::string_view text,
                               float size, float max_w, const ui::UITheme& theme, bool bold)
{
    if (!theme.HasGameFont())
    {
        if (c.Measure(text, size, bold).x <= max_w)
        {
            return text;
        }
        scratch = c.Fit(text, size, max_w, bold);
        return scratch;
    }
    constexpr float kSlack = 0.5F;
    constexpr std::string_view kEllipsis = "...";
    const int scale = GameFontScale(c, size);
    const auto sf = static_cast<float>(scale);
    const float height = kGlyphBaseH * sf;
    c.SetPixelFontHQ(theme.UsesGameHQFont());
    const float ellipsis_w = LayoutGameText(c, scale, kEllipsis, theme, bold).x;
    float line_w = 0.0F;
    float prev_max_w = 0.0F;
    std::size_t best_prefix = 0U;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        if (std::max(prev_max_w, line_w + ellipsis_w) <= max_w)
        {
            best_prefix = pos;
        }
        const std::size_t start = pos;
        const char32_t cp = core::string::NextUTF8Codepoint(text, pos);
        if (cp == U'\r')
        {
            continue;
        }
        if (cp == U'\n')
        {
            prev_max_w = std::max(prev_max_w, line_w);
            line_w = 0.0F;
            continue;
        }
        if (const auto* glyph = GameTextGlyph(cp, theme))
        {
            line_w += SkinGlyphAdvance(*glyph, sf);
        }
        else
        {
            line_w += c.MeasureGameTextFallback(text.substr(start, pos - start), height, bold).x;
        }
        if (std::max(prev_max_w, line_w) > max_w + kSlack &&
            std::max(prev_max_w, line_w + ellipsis_w) > max_w)
        {
            break;
        }
    }
    if (std::max(prev_max_w, line_w) <= max_w + kSlack)
    {
        return text;
    }
    if (ellipsis_w > max_w)
    {
        return {};
    }
    scratch.clear();
    scratch.reserve(best_prefix + kEllipsis.size());
    scratch.append(text.substr(0U, best_prefix));
    scratch.append(kEllipsis);
    return scratch;
}

std::string FitUIText(const Canvas& c, std::string_view text, float size, float max_w,
                      const ui::UITheme& theme, bool bold)
{
    std::string out;
    const std::string_view fitted = FitUITextInto(out, c, text, size, max_w, theme, bold);
    if (fitted.data() == out.data())
    {
        return out;
    }
    return std::string(fitted);
}

void DrawUIText(const Canvas& c, Vec2 pos, float size, Color4 col, float alpha,
                std::string_view text, const ui::UITheme& theme, bool bold, bool lifted)
{
    if (text.empty())
    {
        return;
    }
    if (!theme.HasGameFont())
    {
        c.Text(pos, size, Color(col, alpha), text, bold);
        return;
    }
    const int scale = GameFontScale(c, size);
    GameTextPaint paint{pos, Color(col, alpha)};
    if (lifted)
    {
        constexpr Color4 kLiftShadow{0.24F, 0.24F, 0.24F, 0.85F};
        const GameTextPaint shadow{pos, Color(kLiftShadow, alpha)};
        (void)LayoutGameText(c, scale, text, theme, bold, &shadow);
        paint.position.y -= static_cast<float>(scale);
    }
    (void)LayoutGameText(c, scale, text, theme, bold, &paint);
}

void DrawGameWindow(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    int style_idx, bool open_anim)
{
    if (rect.Empty())
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    if (open_anim && alpha < kOpenOutlineCutoff)
    {
        const float t = core::math::Clamp(alpha / kOpenOutlineCutoff, 0.1F, 1.0F);
        const float cx = (rect.x0 + rect.x1) * kWidgetsHalf;
        const float cy = (rect.y0 + rect.y1) * kWidgetsHalf;
        const float hw = rect.W() * kWidgetsHalf * t;
        const float hh = rect.H() * kWidgetsHalf * t;
        const Rect growing{cx - hw, cy - hh, cx + hw, cy + hh};
        constexpr Color4 kGrowOuter{0.55F, 0.55F, 0.55F, 0.95F};
        constexpr Color4 kGrowInner{0.82F, 0.82F, 0.78F, 1.0F};
        c.Fill(growing, Color(kGrowBgColor, alpha));
        c.Border(growing, Color(kGrowOuter, alpha), scale);
        c.Border(growing.Inset(scale), Color(kGrowInner, alpha), scale);
        return;
    }
    const auto st = static_cast<std::size_t>(
        core::math::Clamp(style_idx, 0, static_cast<int>(runtime::kSkinWindowStyleCount) - 1));
    const runtime::SkinUvRect& tile =
        theme.panel_tiles[st].Valid() ? theme.panel_tiles[st] : theme.panel_tile;
    const float inset = std::min(scale * 4.0F, std::min(rect.W(), rect.H()) * kWidgetsHalf);
    const Rect inner = rect.Inset(inset);
    c.Fill(inner, Color(kWindowScrimColor, alpha));
    DrawTiledTile(
        c, inner, tile, scale,
        Color(Color4{kTileBrightness, kTileBrightness, kTileBrightness, kTileBgTintAlpha}, alpha),
        theme.skin_tex);
    const Color32 frame_tint = Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha);
    if (theme.window_frame.Valid())
    {
        DrawOrnateWindowFrame(c, rect, theme, scale, frame_tint);
    }
    else
    {
        c.DrawNineSlice(theme.skin_tex, rect, ScaleNineSlice(theme.frame, scale), frame_tint);
    }
}

void DrawGameSubBox(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    bool focused, bool double_border)
{
    if (rect.Empty())
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    c.Fill(rect, Color(focused ? theme.card_active : kSubBoxFillColor, alpha));
    if (theme.HasSkin() && theme.panel_tile.Valid())
    {
        const float opacity = focused ? kFocusedTileAlpha : kSubBoxTileAlpha;
        DrawTiledTile(c, rect.Inset(scale), theme.panel_tile, scale,
                      Color(Color4{1.0F, 1.0F, 1.0F, opacity}, alpha), theme.skin_tex);
    }
    if (double_border)
    {
        constexpr Color4 kMsgDarkOuter{0.18F, 0.19F, 0.16F, 0.98F};
        constexpr Color4 kMsgOuter{0.58F, 0.59F, 0.56F, 0.98F};
        constexpr Color4 kMsgInner{0.86F, 0.86F, 0.82F, 1.0F};
        c.Border(rect, Color(kMsgDarkOuter, alpha), scale);
        c.Border(rect.Inset(scale), Color(kMsgOuter, alpha), scale);
        c.Border(rect.Inset(scale * kWidgetsDouble), Color(kMsgInner, alpha), scale);
    }
    else
    {
        constexpr Color4 kBevelHi{0.62F, 0.60F, 0.50F, 0.58F};
        constexpr Color4 kBevelLo{0.24F, 0.24F, 0.20F, 0.95F};
        c.Line({rect.x0, rect.y0}, {rect.x1, rect.y0}, Color(kBevelHi, alpha), scale);
        c.Line({rect.x0, rect.y0}, {rect.x0, rect.y1}, Color(kBevelHi, alpha), scale);
        c.Line({rect.x0, rect.y1}, {rect.x1, rect.y1}, Color(kBevelLo, alpha), scale);
        c.Line({rect.x1, rect.y0}, {rect.x1, rect.y1}, Color(kBevelLo, alpha), scale);
    }
    if (focused)
    {
        const float pulse = GamePulseWave(theme.anim_time_sec);
        const float inv = 1.0F - pulse;
        const Color4 col{(theme.accent.r * pulse) + (inv * kPulseWarmBase.r),
                         (theme.accent.g * pulse) + (inv * kPulseWarmBase.g),
                         (theme.accent.b * pulse) + (inv * kPulseWarmBase.b), 1.0F};
        DrawChamferedOutline(c, rect.Inset(scale * kWidgetsHalf), kChamferPx * scale,
                             Color(col, alpha), scale * kPulseBorderScale);
    }
}

void DrawUIBox(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
               float radius, bool focused, bool double_border)
{
    if (rect.Empty())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        DrawGameSubBox(c, rect, theme, alpha, focused, double_border);
        return;
    }
    c.Fill(rect, Color(focused ? theme.card_active : theme.card, alpha), radius);
    c.Border(rect, Color(focused ? theme.accent : theme.border, alpha),
             focused ? c.Px(kFocusBorderPx) : 1.0F, radius);
}

void DrawGameIcon8(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                   const ui::UITheme& theme, float alpha)
{
    if (theme.HasSkin() && icon_id < theme.icons8.size())
    {
        DrawSkinIcon(c, pos, theme.icons8[icon_id], px_scale, theme.skin_tex, alpha);
    }
}

void DrawGameIcon16(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                    const ui::UITheme& theme, float alpha)
{
    if (theme.HasSkin() && icon_id < theme.icons16.size())
    {
        DrawSkinIcon(c, pos, theme.icons16[icon_id], px_scale, theme.skin_tex, alpha);
    }
}

void DrawGameScrollbar(const Canvas& c, const Rect& track, float scroll, float visible_h,
                       float content_h, const ui::UITheme& theme, float alpha)
{
    if (track.Empty() || content_h <= visible_h + 1.0F)
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    c.Fill(track, Color(kScrollbarBgColor, alpha));
    c.Border(track, Color(theme.border, alpha * kScrollbarBorderAlpha), scale);
    const float frac_vis = core::math::Clamp(visible_h / content_h, kMinThumbFrac, 1.0F);
    const float max_scroll = std::max(1.0F, content_h - visible_h);
    const float frac_pos = core::math::Clamp(scroll / max_scroll, 0.0F, 1.0F);
    const float thumb_h = std::min(track.H(), std::max(scale * 8.0F, track.H() * frac_vis));
    const float thumb_y = track.y0 + ((track.H() - thumb_h) * frac_pos);
    const Rect thumb{track.x0, thumb_y, track.x1, thumb_y + thumb_h};
    if (theme.HasSkin() && theme.scrollbar_thumb.Valid())
    {
        const runtime::SkinUvRect& uv = theme.scrollbar_thumb;
        c.Image(theme.skin_tex, thumb, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
    }
    else
    {
        c.Fill(thumb.Inset(scale), Color(theme.accent, alpha));
    }
}

void DrawThemedPanel(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                     float radius)
{
    if (rect.Empty())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        DrawGameWindow(c, rect, theme, alpha, 0, false);
        return;
    }
    if (theme.HasSkin())
    {
        const float scale = std::max(1.0F, c.Frame().scale * kFrameBorderScale);
        const Color32 tile_tint = Color(Color4{1.0F, 1.0F, 1.0F, kTileBgTintAlpha}, alpha);
        const Color32 frame_tint = Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha);
        const NineSlice scaled = ScaleNineSlice(theme.frame, scale);
        const float inset =
            std::min(scaled.border_l * kTileInsetFrac, std::min(rect.W(), rect.H()) * kWidgetsHalf);
        DrawTiledTile(c, rect.Inset(inset), theme.panel_tile, scale, tile_tint, theme.skin_tex);
        c.DrawNineSlice(theme.skin_tex, rect, scaled, frame_tint);
        return;
    }
    c.Fill(rect, Color(theme.backdrop, alpha), radius);
    c.Border(rect, Color(theme.border, alpha), 1.0F, radius);
}

void DrawFocusFrame(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    float radius, bool focused)
{
    if (!focused || rect.Empty())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        DrawGameSubBox(c, rect, theme, alpha, true, false);
        return;
    }
    const Rect r = rect.Inset(1.0F);
    c.Fill(r, Color(theme.accent_tint, alpha), radius);
    c.Border(r, Color(theme.accent, alpha), c.Px(kFocusBorderPx), radius);
}

void DrawCursorSprite(const Canvas& c, Vec2 tip_right_center, float font, const ui::UITheme& theme,
                      float alpha)
{
    if (!theme.HasSkin() || !theme.cursor.Valid())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        const auto sf = static_cast<float>(GamePixelScale(c));
        const auto frame = static_cast<unsigned>(std::max(0.0F, theme.anim_time_sec) * kNtscRate);
        constexpr unsigned kBlinkPeriod = 16U;
        constexpr unsigned kBlinkWidgetsHalf = 8U;
        const bool blink_alt =
            ((frame % kBlinkPeriod) >= kBlinkWidgetsHalf) && theme.cursor_alt.Valid();
        const float bob = ((frame % kBlinkPeriod) >= kBlinkWidgetsHalf) ? -sf : 0.0F;
        const runtime::SkinUvRect& uv = blink_alt ? theme.cursor_alt : theme.cursor;
        const float w = static_cast<float>(uv.width) * sf;
        const float h = static_cast<float>(uv.height) * sf;
        const float x1 = std::floor(tip_right_center.x - (sf * 2.0F) + bob);
        const float y0 = std::floor(tip_right_center.y - (h * kWidgetsHalf));
        c.Image(theme.skin_tex, Rect{x1 - w, y0, x1, y0 + h}, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
        return;
    }
    const float h = font * kCursorHeightFrac;
    const float w =
        h * static_cast<float>(theme.cursor.width) / static_cast<float>(theme.cursor.height);
    const float x1 = tip_right_center.x - (font * kCursorGapFrac);
    const float y0 = tip_right_center.y - (h * kWidgetsHalf);
    c.Image(theme.skin_tex, Rect{x1 - w, y0, x1, y0 + h}, {theme.cursor.u0, theme.cursor.v0},
            {theme.cursor.u1, theme.cursor.v1}, Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
}

void DrawChevron(const Canvas& c, const Rect& area, float dir, bool at_edge, float font,
                 const ui::UITheme& theme, float alpha)
{
    if (theme.HasGameStyle())
    {
        const std::size_t sym_idx = dir < 0.0F ? 2U : 3U;
        if (sym_idx < theme.font_symbols.size() && theme.font_symbols[sym_idx].Valid())
        {
            const runtime::SkinUvRect& uv = theme.font_symbols[sym_idx];
            const auto sf = static_cast<float>(GameFontScale(c, font));
            const float w = static_cast<float>(uv.width) * sf;
            const float h = static_cast<float>(uv.height) * sf;
            const float x0 = std::floor(((area.x0 + area.x1) * kWidgetsHalf) - (w * kWidgetsHalf));
            const float y0 = std::floor(((area.y0 + area.y1) * kWidgetsHalf) - (h * kWidgetsHalf));
            const Color4 col = at_edge ? theme.text_muted : theme.accent;
            c.Image(theme.skin_tex, {x0, y0, x0 + w, y0 + h}, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                    Color(col, alpha));
            return;
        }
    }
    const Color32 col = Color(at_edge ? theme.text_muted : theme.accent, alpha);
    const float cx = (area.x0 + area.x1) * kWidgetsHalf;
    const float cy = (area.y0 + area.y1) * kWidgetsHalf;
    const float s = font * kArrowSizeFrac;
    if (dir < 0.0F)
    {
        c.TriangleFilled({cx - s, cy}, {cx + s, cy - s}, {cx + s, cy + s}, col);
    }
    else
    {
        c.TriangleFilled({cx + s, cy}, {cx - s, cy + s}, {cx - s, cy - s}, col);
    }
}

void DrawSliderTrack(const Canvas& c, const Rect& track, float fraction, const ui::UITheme& theme,
                     float alpha)
{
    if (track.Empty())
    {
        return;
    }
    const float t = core::math::Clamp(fraction, 0.0F, 1.0F);
    if (theme.HasGameStyle())
    {
        const auto scale = static_cast<float>(GamePixelScale(c));
        c.Fill(track, Color(kSliderTrackBgColor, alpha));
        c.Border(track, Color(theme.border, alpha), scale);
        const Rect inner = track.Inset(scale);
        if (t > 0.0F && !inner.Empty())
        {
            const Rect fill{inner.x0, inner.y0, inner.x0 + (inner.W() * t), inner.y1};
            c.FillMultiColor(fill, Color(theme.accent, alpha), Color(theme.accent, alpha),
                             Color(kSliderGoldBotColor, alpha), Color(kSliderGoldBotColor, alpha));
        }
        return;
    }
    const float radius = track.H() * kWidgetsHalf;
    c.Fill(track, Color(theme.border, alpha), radius);
    if (t > 0.0F)
    {
        c.Fill(Rect{track.x0, track.y0, track.x0 + (track.W() * t), track.y1},
               Color(theme.accent, alpha), radius);
    }
}

float MeasurePillBadge(const Canvas& c, std::string_view text, float font)
{
    const float pad_x = font * kBadgePadXFrac;
    return c.Measure(text, font, true).x + (kWidgetsDouble * pad_x);
}

Rect DrawPillBadge(const Canvas& c, Vec2 pos, std::string_view text, float font, Color4 fill,
                   Color4 text_col, float alpha)
{
    const Vec2 sz = c.Measure(text, font, true);
    const float pad_x = font * kBadgePadXFrac;
    const float pad_y = font * kBadgePadYFrac;
    const Rect r{pos.x, pos.y, pos.x + sz.x + (kWidgetsDouble * pad_x),
                 pos.y + sz.y + (kWidgetsDouble * pad_y)};
    c.Fill(r, Color(fill, alpha), font * kBadgeRadiusFrac);
    c.Text({r.x0 + pad_x, r.y0 + pad_y}, font, Color(text_col, alpha), text, true);
    return r;
}

std::vector<std::string> WrapTextLines(std::string_view text, float max_w,
                                       const std::function<float(std::string_view)>& measure_width,
                                       const WrapTextOptions& options)
{
    std::vector<std::string> lines;
    if (text.empty() || max_w <= 1.0F)
    {
        return lines;
    }

    auto push_line = [&](std::string& line)
    {
        if (options.max_lines > 0U && lines.size() >= options.max_lines)
        {
            if (options.collapse_overflow && !line.empty())
            {
                if (!lines.back().empty())
                {
                    lines.back().push_back(' ');
                }
                lines.back().append(line);
            }
            line.clear();
            return;
        }
        lines.push_back(std::move(line));
        line.clear();
    };

    auto flush_word = [&](std::string& line, std::string& word)
    {
        if (word.empty())
        {
            return;
        }
        if (options.max_lines > 0U && options.collapse_overflow &&
            lines.size() + 1U >= options.max_lines)
        {
            if (!line.empty())
            {
                line.push_back(' ');
            }
            line.append(word);
            word.clear();
            return;
        }
        std::string candidate = line.empty() ? word : (line + ' ' + word);
        if (!line.empty() && measure_width(candidate) > max_w)
        {
            push_line(line);
            line = std::move(word);
        }
        else
        {
            line = std::move(candidate);
        }
        word.clear();
    };

    std::string line;
    std::string word;
    for (const char ch : text)
    {
        if (ch != ' ' && ch != '\n' && ch != '\r' && ch != '\t')
        {
            word.push_back(ch);
            continue;
        }
        flush_word(line, word);
        if (options.preserve_newlines && ch == '\n' && (options.allow_empty_lines || !line.empty()))
        {
            push_line(line);
        }
    }
    flush_word(line, word);
    if (!line.empty())
    {
        push_line(line);
    }
    return lines;
}

std::vector<std::string> WrapTextLines(const Canvas& c, std::string_view text, float size,
                                       float max_w, const ui::UITheme& theme,
                                       const WrapTextOptions& options)
{
    return WrapTextLines(
        text, max_w, [&](std::string_view s) { return MeasureUIText(c, s, size, theme).x; },
        options);
}

}
