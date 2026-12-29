#include "compat/psx/pad/pad_bits.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/video.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{
constexpr float kNativeTitleHeight = 240.0F;
constexpr float kRowHalfHeight = 12.0F;
constexpr float kMaxLabelWidth = 144.0F;
constexpr float kFootprintPadding = 4.0F;
constexpr std::uint8_t kConfirmSoundVBlanks = 96U;

bool OffersTitleSettings(const OverlayState& ov)
{
    return ov.IsInstalled() && !ov.cfg.host.vanilla && ov.cfg.host.settings != nullptr &&
           ov.cfg.host.settings->title_settings_shortcut && ov.boot_phase == BootPhase::Running &&
           ov.cfg.host.initial_surface.empty() && ov.cfg.host.game != nullptr &&
           ov.cfg.host.game->read_title_menu != nullptr;
}

std::string_view TitleLabel(const OverlayState& ov)
{
    return ov.localization.Text("title.settings", "Settings");
}

bool UsesGameLettering(std::string_view label)
{
    return label == "Settings" || label == "SETTINGS";
}

int TitleArtScale(const Settings* settings)
{
    if (settings != nullptr &&
        (settings->texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale2x) ||
         settings->texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale4x) ||
         settings->texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale8x) ||
         settings->texture_scale == static_cast<int>(platform::gfx::TextureScale::Scale16x)))
    {
        return settings->texture_scale;
    }
    return 1;
}

ui::Backend::TexFilter TitleArtFilter(const Settings* settings, int scale)
{
    if (settings == nullptr)
    {
        return ui::Backend::TexFilter::PixelArtAA;
    }
    if (settings->linear_filter ||
        settings->present_shader == static_cast<int>(platform::gfx::OutputFilter::Bilinear))
    {
        return ui::Backend::TexFilter::Linear;
    }
    if (scale <= 1 &&
        settings->present_shader == static_cast<int>(platform::gfx::OutputFilter::Nearest))
    {
        return ui::Backend::TexFilter::Nearest;
    }
    return ui::Backend::TexFilter::PixelArtAA;
}

ui::TextureHandle UploadTitleArtTexture(OverlayState& ov, const std::vector<std::uint32_t>& src,
                                        int scale, int algo, ui::Backend::TexFilter filter)
{
    constexpr int kArtW = runtime::kTitleSettingsArtW;
    constexpr int kArtH = runtime::kTitleSettingsArtH;
    int out_w = kArtW;
    int out_h = kArtH;
    const std::vector<std::uint32_t>* pixels = &src;
    std::vector<std::uint32_t> scaled;
    if (scale > 1)
    {
        out_w = kArtW * scale;
        out_h = kArtH * scale;
        scaled.resize(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h));
        platform::gfx::UpscaleTextureRgba(src, kArtW, kArtH, scale, {}, scaled,
                                          static_cast<platform::gfx::TextureScaleAlgo>(algo));
        pixels = &scaled;
    }

    constexpr std::size_t kRgbaBytes = 4U;
    std::vector<std::uint8_t> rgba_bytes(pixels->size() * kRgbaBytes);
    std::memcpy(rgba_bytes.data(), pixels->data(), rgba_bytes.size());
    return ov.active_backend->CreateTextureRgba8(out_w, out_h, rgba_bytes, filter);
}

ui::TextureHandle EnsureTitleArtTexture(OverlayState& ov)
{
    if (ov.active_backend == nullptr || ov.cfg.host.game == nullptr ||
        ov.cfg.host.game->read_title_settings_art == nullptr)
    {
        return ui::kInvalidTexture;
    }

    const int scale = TitleArtScale(ov.cfg.host.settings);
    const int algo = static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx);
    const ui::Backend::TexFilter filter = TitleArtFilter(ov.cfg.host.settings, scale);
    TitleSettingsState& ts = ov.title_settings;
    if (ts.art_texture != ui::kInvalidTexture && ts.art_scale == scale && ts.art_algo == algo &&
        ts.art_filter == static_cast<std::uint8_t>(filter))
    {
        return ts.art_texture;
    }

    ReleaseTitleSettingsTexture(ov);

    std::vector<std::uint32_t> src(static_cast<std::size_t>(runtime::kTitleSettingsArtW) *
                                   static_cast<std::size_t>(runtime::kTitleSettingsArtH));
    if (!ov.cfg.host.game->read_title_settings_art(src.data(), src.size()))
    {
        return ui::kInvalidTexture;
    }

    ts.art_texture = UploadTitleArtTexture(ov, src, scale, algo, filter);
    if (ts.art_texture != ui::kInvalidTexture)
    {
        ts.art_scale = scale;
        ts.art_algo = algo;
        ts.art_filter = static_cast<std::uint8_t>(filter);
    }
    return ts.art_texture;
}

runtime::TitleSettingsRow CurrentTitleRow(const OverlayState& ov)
{
    if (!OffersTitleSettings(ov))
    {
        return runtime::TitleSettingsRow::Hidden;
    }
    const bool lit =
        ov.title_settings.selected || ov.title_settings.hovered || ov.title_settings.opened;
    if (UsesGameLettering(TitleLabel(ov)))
    {
        return lit ? runtime::TitleSettingsRow::Lit : runtime::TitleSettingsRow::Idle;
    }
    return lit ? runtime::TitleSettingsRow::LitLocalized : runtime::TitleSettingsRow::IdleLocalized;
}

void ShowTitleRow(const OverlayState& ov)
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->show_title_settings != nullptr)
    {
        ov.cfg.host.game->show_title_settings(CurrentTitleRow(ov));
    }
}

void StepConfirmSound(OverlayState& ov)
{
    std::uint8_t& vblanks = ov.title_settings.confirm_sound_vblanks;
    if (vblanks == 0U)
    {
        return;
    }
    --vblanks;
    if (vblanks == 0U)
    {
        SyncEffectiveAudio(ov);
    }
}

void ApplyTitleAction(const OverlayState& ov, runtime::TitleMenuAction action)
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->title_menu_action != nullptr)
    {
        ov.cfg.host.game->title_menu_action(action);
    }
}

void UpdateTitleFocus(OverlayState& ov, const runtime::TitleMenu& menu, std::uint16_t pressed)
{
    TitleSettingsState& input = ov.title_settings;
    if (input.selected)
    {
        if ((pressed & menu.cancel_buttons) != 0U)
        {
            input.selected = false;
            ApplyTitleAction(ov, runtime::TitleMenuAction::Cancel);
        }
        else if ((pressed & psx::detail::kUp) != 0U)
        {
            input.selected = false;
            ApplyTitleAction(ov, runtime::TitleMenuAction::SelectLast);
        }
        else if ((pressed & psx::detail::kDown) != 0U)
        {
            input.selected = false;
            ApplyTitleAction(ov, runtime::TitleMenuAction::SelectFirst);
        }
    }
    else if ((menu.last_choice_selected && (pressed & psx::detail::kDown) != 0U) ||
             (menu.first_choice_selected && (pressed & psx::detail::kUp) != 0U))
    {
        input.selected = true;
        ApplyTitleAction(ov, runtime::TitleMenuAction::Move);
    }
}

void DrawLocalizedTitle(const ui::Canvas& canvas, ui::Vec2 pos, ui::Vec2 label_size, float font,
                        std::string_view label, float brightness, float opacity, float scale_y)
{
    constexpr std::array kBands = {
        ui::Color4{0.88F, 0.92F, 0.96F, 1.0F},
        ui::Color4{0.45F, 0.77F, 0.88F, 1.0F},
        ui::Color4{0.15F, 0.64F, 0.82F, 1.0F},
    };
    const ui::Color4 outline{0.02F, 0.06F, 0.10F, opacity};
    canvas.Text({pos.x + scale_y, pos.y + scale_y}, font, ui::Color(outline), label, true, true);
    const float band = label_size.y / static_cast<float>(kBands.size());
    for (std::size_t i = 0; i < kBands.size(); ++i)
    {
        const float y = pos.y + (static_cast<float>(i) * band);
        const auto color = kBands[i];
        canvas.PushClipRect({pos.x - scale_y, y, pos.x + label_size.x + scale_y, y + band});
        canvas.Text(
            pos, font,
            ui::Color({color.r * brightness, color.g * brightness, color.b * brightness, opacity}),
            label, true);
        canvas.PopClipRect();
    }
}

void DrawLocalizedTitleRow(const ui::Canvas& canvas, const runtime::TitleMenu& menu,
                           std::string_view label, ui::Vec2 center, float scale_x, float scale_y)
{
    constexpr float kLocalizedFont = 19.0F;
    float font = kLocalizedFont * scale_y;
    ui::Vec2 label_size = canvas.Measure(label, font, true);
    const float max_width = kMaxLabelWidth * scale_x;
    if (label_size.x > max_width)
    {
        font *= max_width / label_size.x;
        label_size = canvas.Measure(label, font, true);
    }
    const ui::Vec2 top_left(center.x - (label_size.x * kHalf), center.y - (label_size.y * kHalf));
    DrawLocalizedTitle(canvas, top_left, label_size, font, label, menu.brightness, menu.opacity,
                       scale_y);
}
} // namespace

runtime::TitleMenu ReadTitleMenu(const OverlayState& ov)
{
    if (!OffersTitleSettings(ov) || ov.mode != OverlayMode::Hidden)
    {
        return {};
    }
    return ov.cfg.host.game->read_title_menu();
}

void ReleaseTitleSettingsTexture(OverlayState& ov)
{
    if (ov.title_settings.art_texture != ui::kInvalidTexture && ov.active_backend != nullptr)
    {
        ov.active_backend->DestroyTexture(ov.title_settings.art_texture);
    }
    ov.title_settings.art_texture = ui::kInvalidTexture;
    ov.title_settings.art_scale = 0;
}

bool TryDrawTitleSettingsArt(OverlayState& ov, const ui::Canvas& canvas,
                             const runtime::TitleMenu& menu, ui::Vec2 center, float scale_x,
                             float scale_y)
{
    const ui::TextureHandle tex = EnsureTitleArtTexture(ov);
    if (tex == ui::kInvalidTexture)
    {
        return false;
    }
    const float art_w = static_cast<float>(runtime::kTitleSettingsArtW) * scale_x;
    const float art_h = static_cast<float>(runtime::kTitleSettingsArtH) * scale_y;
    const ui::Rect dst{center.x - (art_w * kHalf), center.y - (art_h * kHalf),
                       center.x + (art_w * kHalf), center.y + (art_h * kHalf)};
    canvas.Image(tex, dst, {0.0F, 0.0F}, {1.0F, 1.0F},
                 ui::Color({menu.brightness, menu.brightness, menu.brightness, menu.opacity}));
    return true;
}

void DrawTitleSettings(OverlayState& ov, const ui::UIFrame& frame, bool accept_input)
{
    const runtime::TitleMenu menu = ReadTitleMenu(ov);
    if (menu.opacity <= 0.0F || frame.game.Empty())
    {
        ov.title_settings.hovered = false;
        if (!menu.ready && menu.opacity <= 0.0F)
        {
            ReleaseTitleSettingsTexture(ov);
        }
        return;
    }

    const auto vp = platform::gfx::GetDisplayViewport();
    const float src_w = vp.src_w > 0.0F ? vp.src_w : static_cast<float>(std::max(1, vp.disp_w));
    const float src_h = vp.src_h > 0.0F ? vp.src_h : kNativeTitleHeight;
    const float scale_y = frame.game.H() / src_h;
    const float scale_x = frame.game.W() / src_w;
    const ui::Vec2 center{(frame.game.x0 + frame.game.x1) * kHalf,
                          frame.game.y0 +
                              (((menu.next_choice_y * kNativeTitleHeight) - vp.src_y0) * scale_y)};
    const ui::Canvas canvas(ov.active_backend, frame);
    const std::string_view label = TitleLabel(ov);
    const float half_width = ((kMaxLabelWidth * kHalf) + kFootprintPadding) * scale_x;
    const float half_height = kRowHalfHeight * scale_y;
    const ui::Rect row{center.x - half_width, center.y - half_height, center.x + half_width,
                       center.y + half_height};
    if (accept_input)
    {
        const auto input = canvas.Input();
        ov.title_settings.hovered = menu.ready && row.Contains(input.mouse_pos);
        ov.title_settings.clicked |= ov.title_settings.hovered && input.mouse_left_clicked;
    }
    else
    {
        ov.title_settings.hovered = false;
    }

    if (menu.native_sprite_active)
    {
        ReleaseTitleSettingsTexture(ov);
        return;
    }

    if (UsesGameLettering(label) &&
        TryDrawTitleSettingsArt(ov, canvas, menu, center, scale_x, scale_y))
    {
        return;
    }

    DrawLocalizedTitleRow(canvas, menu, label, center, scale_x, scale_y);
}

bool HandleTitleSettingsModeChange(OverlayState& ov, OverlayMode previous)
{
    if (!ov.title_settings.opened)
    {
        return false;
    }
    if (previous == OverlayMode::Hidden && ov.mode == OverlayMode::MainMenu)
    {
        return true;
    }
    if (ov.mode == OverlayMode::Hidden)
    {
        ov.title_settings.opened = false;
        ov.title_settings.confirm_sound_vblanks = 0U;
        if (ReadTitleMenu(ov).ready)
        {
            ov.title_settings.selected = true;
            ShowTitleRow(ov);
            ApplyTitleAction(ov, runtime::TitleMenuAction::Cancel);
            return true;
        }
    }
    return false;
}
} // namespace ui::detail

namespace ui
{
std::uint16_t OverlayController::FilterTitleSettingsPad(std::uint16_t pad)
{
    OverlayState& ov = *m_state;
    TitleSettingsState& input = ov.title_settings;
    const runtime::TitleMenu menu = ui::detail::ReadTitleMenu(ov);
    const auto pressed = static_cast<std::uint16_t>(pad & ~std::exchange(input.last_pad, pad));
    input.consumed_pad &= pad;
    ui::detail::StepConfirmSound(ov);
    if (!menu.ready)
    {
        input.selected = false;
        input.hovered = false;
        input.clicked = false;
        ui::detail::ShowTitleRow(ov);
        return static_cast<std::uint16_t>(pad & ~input.consumed_pad);
    }

    constexpr std::uint16_t kDirections = psx::detail::kUp | psx::detail::kDown;
    const auto controls =
        static_cast<std::uint16_t>(kDirections | menu.confirm_buttons | menu.cancel_buttons);
    const bool was_selected = input.selected;
    ui::detail::UpdateTitleFocus(ov, menu, pressed);

    const bool activate = std::exchange(input.clicked, false) ||
                          (input.selected && (pressed & menu.confirm_buttons) != 0U);
    if (input.selected || was_selected || activate)
    {
        input.consumed_pad |= static_cast<std::uint16_t>(pad & controls);
    }
    if (activate)
    {
        input.opened = true;
        input.confirm_sound_vblanks = ui::detail::kConfirmSoundVBlanks;
        ui::detail::ApplyTitleAction(ov, runtime::TitleMenuAction::Confirm);
        ui::detail::OpenMenuOnTab(ov, "gameplay");
    }
    ui::detail::ShowTitleRow(ov);
    return static_cast<std::uint16_t>(pad & ~input.consumed_pad);
}
} // namespace ui
