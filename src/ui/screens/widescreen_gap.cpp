#include "ui/screens/widescreen_gap.h"

#include "base/geometry.h"
#include "base/math.h"
#include "ui/screens/hud_layout.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <cmath>

namespace ui
{
namespace
{
constexpr float kMinGapWidthPx = 1.0F;
constexpr float kSeamWidthPx = 1.0F;
constexpr float kGapGradientAlphaTop = 0.88F;
constexpr float kGapGradientAlphaBottom = 0.96F;
constexpr float kGapTileAlpha = 0.28F;
constexpr float kSeamAlpha = 0.42F;
constexpr float kBannerAlpha = 0.28F;
constexpr ui::Color4 kAzureTop{0.035F, 0.055F, 0.095F, 1.0F};
constexpr ui::Color4 kAzureBottom{0.016F, 0.026F, 0.048F, 1.0F};
constexpr ui::Color4 kBrassSeam{0.780F, 0.650F, 0.390F, 1.0F};

void DrawTiledSkinPanel(const Canvas& canvas, const core::Rect& gap, const UITheme& theme,
                        float alpha)
{
    const auto tile_w = static_cast<float>(theme.panel_tile.width);
    const auto tile_h = static_cast<float>(theme.panel_tile.height);
    if (tile_w <= 0.0F || tile_h <= 0.0F)
    {
        return;
    }
    const ui::Color32 tint = ui::Color(ui::Color4{1.0F, 1.0F, 1.0F, kGapTileAlpha * alpha});
    const float u_span = theme.panel_tile.u1 - theme.panel_tile.u0;
    const float v_span = theme.panel_tile.v1 - theme.panel_tile.v0;
    const int rows = static_cast<int>(std::ceil(gap.H() / tile_h));
    const int cols = static_cast<int>(std::ceil(gap.W() / tile_w));
    for (int row = 0; row < rows; ++row)
    {
        const float y = gap.y0 + (static_cast<float>(row) * tile_h);
        const float h = std::min(tile_h, gap.y1 - y);
        const float v1 = theme.panel_tile.v0 + (v_span * (h / tile_h));
        for (int col = 0; col < cols; ++col)
        {
            const float x = gap.x0 + (static_cast<float>(col) * tile_w);
            const float w = std::min(tile_w, gap.x1 - x);
            const float u1 = theme.panel_tile.u0 + (u_span * (w / tile_w));
            canvas.Image(theme.skin_tex, {x, y, x + w, y + h},
                         {theme.panel_tile.u0, theme.panel_tile.v0}, {u1, v1}, tint);
        }
    }
}

void DrawGapPanel(const Canvas& canvas, const core::Rect& gap, float seam_x, const UITheme& theme,
                  const UITextureBank* textures, float alpha)
{
    if (gap.W() < kMinGapWidthPx || gap.H() < kMinGapWidthPx)
    {
        return;
    }
    const ui::Color4 top = theme.game_skin ? kAzureTop : theme.backdrop;
    const ui::Color4 bottom = theme.game_skin ? kAzureBottom : theme.rail;
    const ui::Color32 c_top = ui::Color(top, kGapGradientAlphaTop * alpha);
    const ui::Color32 c_bottom = ui::Color(bottom, kGapGradientAlphaBottom * alpha);
    canvas.FillMultiColor(gap, c_top, c_top, c_bottom, c_bottom);
    if (theme.HasSkin() && theme.panel_tile.Valid())
    {
        DrawTiledSkinPanel(canvas, gap, theme, alpha);
    }
    if (textures != nullptr && theme.sprite_overrides && !theme.sprite_overrides->banner.empty())
    {
        const auto tint = ui::Color(ui::Color4{1.0F, 1.0F, 1.0F, kBannerAlpha * alpha});
        (void)textures->DrawSprite(canvas, theme.sprite_overrides->banner, gap, ImageFit::Cover,
                                   tint);
    }
    const ui::Color4 seam_col = theme.game_skin ? kBrassSeam : theme.accent;
    const core::Rect seam{seam_x, gap.y0, seam_x + kSeamWidthPx, gap.y1};
    canvas.Fill(seam, ui::Color(seam_col, kSeamAlpha * alpha), 0.0F);
    canvas.Note(ProbeKind::Region, "widescreen_gap", gap);
}
} // namespace

ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept
{
    if (const auto active = ActiveWidescreenHUDLayout())
    {
        return active->ResolveForAspect(aspect);
    }
    static const WidescreenHUDLayout s_default = WidescreenHUDLayout::MakeDefault();
    return s_default.ResolveForAspect(aspect);
}

void DrawWidescreenGapFrame(const Canvas& canvas, const UIFrame& frame, const UITheme& theme,
                            const UITextureBank* textures, float alpha)
{
    const float clamped_alpha = core::Clamp(alpha, 0.0F, 1.0F);
    if (clamped_alpha <= 0.0F || frame.game.Empty() || frame.size.x <= 0.0F || frame.size.y <= 0.0F)
    {
        return;
    }
    const float left_w = std::max(0.0F, frame.game.x0);
    const float right_w = std::max(0.0F, frame.size.x - frame.game.x1);
    if (left_w < kMinGapWidthPx && right_w < kMinGapWidthPx)
    {
        return;
    }
    if (left_w >= kMinGapWidthPx)
    {
        const core::Rect left_gap{0.0F, 0.0F, frame.game.x0, frame.size.y};
        DrawGapPanel(canvas, left_gap, frame.game.x0 - kSeamWidthPx, theme, textures,
                     clamped_alpha);
    }
    if (right_w >= kMinGapWidthPx)
    {
        const core::Rect right_gap{frame.game.x1, 0.0F, frame.size.x, frame.size.y};
        DrawGapPanel(canvas, right_gap, frame.game.x1, theme, textures, clamped_alpha);
    }
}

} // namespace ui
