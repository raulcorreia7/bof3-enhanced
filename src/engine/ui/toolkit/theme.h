#pragma once

#include "engine/ui/toolkit/draw_backend.h"
#include "sdk/runtime/ui_skin.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace ui
{
class SkinAtlas;
struct UIFrame;
}

namespace ui
{
inline constexpr ui::Color4 kBackdrop{0.055F, 0.063F, 0.075F, 0.86F};
inline constexpr ui::Color4 kBackdropOpaque{0.055F, 0.063F, 0.075F, 1.0F};
inline constexpr ui::Color4 kRail{0.078F, 0.086F, 0.102F, 0.98F};
inline constexpr ui::Color4 kCard{0.102F, 0.114F, 0.133F, 0.98F};
inline constexpr ui::Color4 kCardHover{0.133F, 0.149F, 0.176F, 1.0F};
inline constexpr ui::Color4 kCardActive{0.165F, 0.184F, 0.220F, 1.0F};
inline constexpr ui::Color4 kBorder{0.173F, 0.188F, 0.224F, 1.0F};
inline constexpr ui::Color4 kAccent{0.784F, 0.737F, 0.659F, 1.0F};
inline constexpr ui::Color4 kAccentTint{0.784F, 0.737F, 0.659F, 0.12F};
inline constexpr ui::Color4 kTextPrimary{0.918F, 0.925F, 0.937F, 1.0F};
inline constexpr ui::Color4 kTextSecondary{0.580F, 0.604F, 0.651F, 1.0F};
inline constexpr ui::Color4 kTextMuted{0.420F, 0.447F, 0.498F, 1.0F};
inline constexpr ui::Color4 kDanger{0.722F, 0.353F, 0.353F, 1.0F};
inline constexpr ui::Color4 kDangerFill{0.275F, 0.133F, 0.141F, 0.92F};
inline constexpr ui::Color4 kDangerHover{0.369F, 0.173F, 0.184F, 1.0F};

inline constexpr ui::Color4 kSurfaceElevated{0.135F, 0.150F, 0.182F, 0.99F};
inline constexpr ui::Color4 kShadow{0.0F, 0.0F, 0.0F, 0.42F};
inline constexpr ui::Color4 kSurfaceTop{0.122F, 0.136F, 0.162F, 0.98F};
inline constexpr ui::Color4 kSurfaceBottom{0.088F, 0.098F, 0.118F, 0.98F};
inline constexpr ui::Color4 kToneInfo{0.376F, 0.647F, 0.980F, 1.0F};
inline constexpr ui::Color4 kToneSuccess{0.345F, 0.784F, 0.525F, 1.0F};
inline constexpr ui::Color4 kToneWarning{0.941F, 0.725F, 0.314F, 1.0F};
inline constexpr ui::Color4 kToneError{0.878F, 0.388F, 0.388F, 1.0F};
inline constexpr ui::Color4 kCodeBg{0.060F, 0.068F, 0.084F, 0.96F};
inline constexpr ui::Color4 kCodeText{0.816F, 0.875F, 0.960F, 1.0F};
inline constexpr ui::Color4 kQuoteRail{0.784F, 0.737F, 0.659F, 0.85F};
inline constexpr ui::Color4 kTableStripe{0.145F, 0.160F, 0.192F, 0.55F};

inline constexpr ui::Color4 kGameBackdrop{0.067F, 0.094F, 0.169F, 0.92F};
inline constexpr ui::Color4 kGameRail{0.086F, 0.122F, 0.220F, 0.96F};
inline constexpr ui::Color4 kGameCard{0.110F, 0.153F, 0.275F, 0.96F};
inline constexpr ui::Color4 kGameCardActive{0.169F, 0.231F, 0.384F, 1.0F};
inline constexpr ui::Color4 kGameBorder{0.490F, 0.431F, 0.294F, 1.0F};
inline constexpr ui::Color4 kGameAccent{0.918F, 0.808F, 0.510F, 1.0F};
inline constexpr ui::Color4 kGameAccentTint{0.918F, 0.808F, 0.510F, 0.16F};
inline constexpr ui::Color4 kGameTextPrimary{0.965F, 0.953F, 0.910F, 1.0F};
inline constexpr ui::Color4 kGameTextSecondary{0.710F, 0.741F, 0.820F, 1.0F};
inline constexpr ui::Color4 kGameTextMuted{0.451F, 0.490F, 0.588F, 1.0F};

inline constexpr ui::Color4 kGameNativeBackdrop{0.094F, 0.098F, 0.086F, 0.94F};
inline constexpr ui::Color4 kGameNativeRail{0.145F, 0.145F, 0.118F, 0.96F};
inline constexpr ui::Color4 kGameNativeCard{0.196F, 0.196F, 0.157F, 0.95F};
inline constexpr ui::Color4 kGameNativeCardActive{0.286F, 0.278F, 0.212F, 1.0F};
inline constexpr ui::Color4 kGameNativeBorder{0.620F, 0.592F, 0.467F, 1.0F};
inline constexpr ui::Color4 kGameNativeGold{0.953F, 0.867F, 0.369F, 1.0F};

inline constexpr ui::Color4 kGameSurfaceTop{0.220F, 0.216F, 0.168F, 0.96F};
inline constexpr ui::Color4 kGameSurfaceBottom{0.132F, 0.130F, 0.104F, 0.96F};
inline constexpr ui::Color4 kGameCodeBg{0.072F, 0.078F, 0.068F, 0.96F};
inline constexpr ui::Color4 kGameTableStripe{0.240F, 0.236F, 0.188F, 0.50F};

struct ThemeSpriteOverrides
{
    std::string panel;
    std::string card;
    std::string button;
    std::string badge;
    std::string banner;
    float panel_border = 0.0F;
    float card_border = 0.0F;
    float button_border = 0.0F;
    float badge_border = 0.0F;
};

enum class UIFontMode : std::uint8_t
{
    Game = 0,
    Pixel = 1,
    Modern = 2,
    GameHQ = 3,
};

enum class UILayoutStyle : std::uint8_t
{
    Modern = 0,
    Compact = 1,
    Handheld = 2,
    Classic = 3,
};

enum class UIThemeStyle : std::uint8_t
{
    MidnightSlate = 0,
    ChrysmAzure = 1,
    WarmPaper = 2,
    HighContrast = 3,
};

enum class UIMotionFeel : std::uint8_t
{
    Instant = 0,
    Crisp = 1,
    Fluid = 2,
};

struct UILayoutSpec
{
    float panel_width_frac = 0.76F;
    float panel_height_frac = 0.84F;
    float panel_max_width_px = 920.0F;
    float panel_max_height_px = 640.0F;
    float preview_width_frac = 0.27F;
    float preview_min_width_px = 240.0F;
    float preview_max_width_px = 360.0F;
    float safe_inset_frac = 0.035F;
    float max_card_aspect = 1.78F;
    float min_font_px = 12.0F;
    float row_height_scale = 1.0F;
    float pad_px = 18.0F;
    float radius_sm = 6.0F;
    float radius_md = 10.0F;
    float radius_lg = 14.0F;
    float space_xs = 4.0F;
    float space_sm = 8.0F;
    float space_md = 14.0F;
    float space_lg = 22.0F;
};

struct UITheme
{
    static constexpr unsigned kEmblemSize = 16U;
    std::array<char, kEmblemSize * kEmblemSize> emblem{};
    bool game_skin = false;
    bool game_style = false;
    bool strong_focus_outline = false;
    bool flash_reduction = false;
    bool mod_theme_active = false;
    UIFontMode ui_font = UIFontMode::Game;
    UILayoutStyle layout_style = UILayoutStyle::Modern;
    UIThemeStyle theme_style = UIThemeStyle::MidnightSlate;
    UIMotionFeel motion_feel = UIMotionFeel::Crisp;
    float anim_time_sec = 0.0F;
    ui::Color4 backdrop = kBackdrop;
    ui::Color4 rail = kRail;
    ui::Color4 card = kCard;
    ui::Color4 card_active = kCardActive;
    ui::Color4 border = kBorder;
    ui::Color4 accent = kAccent;
    ui::Color4 accent_tint = kAccentTint;
    ui::Color4 text_primary = kTextPrimary;
    ui::Color4 text_secondary = kTextSecondary;
    ui::Color4 text_muted = kTextMuted;
    ui::Color4 danger = kDanger;

    ui::Color4 surface_elevated = kSurfaceElevated;
    ui::Color4 shadow = kShadow;
    ui::Color4 surface_top = kSurfaceTop;
    ui::Color4 surface_bottom = kSurfaceBottom;
    ui::Color4 info = kToneInfo;
    ui::Color4 success = kToneSuccess;
    ui::Color4 warning = kToneWarning;
    ui::Color4 error = kToneError;
    ui::Color4 code_bg = kCodeBg;
    ui::Color4 code_text = kCodeText;
    ui::Color4 quote_rail = kQuoteRail;
    ui::Color4 table_stripe = kTableStripe;

    float radius_sm = 4.0F;
    float radius_md = 6.0F;
    float radius_lg = 10.0F;
    float space_xs = 4.0F;
    float space_sm = 8.0F;
    float space_md = 12.0F;
    float space_lg = 20.0F;

    std::shared_ptr<const ThemeSpriteOverrides> sprite_overrides{};

    ui::TextureHandle skin_tex = ui::kInvalidTexture;
    ui::NineSlice frame{};
    runtime::SkinWindowFrame window_frame{};
    runtime::SkinUvRect scrollbar_thumb{};
    runtime::SkinUvRect panel_tile{};
    ui::TextureHandle panel_tile_tex = ui::kInvalidTexture;
    std::array<runtime::SkinUvRect, runtime::kSkinWindowStyleCount> panel_tiles{};
    runtime::SkinUvRect cursor{};
    runtime::SkinUvRect cursor_alt{};
    std::array<runtime::SkinUvRect, runtime::kSkinPsButtonCount> ps_buttons{};
    std::array<runtime::SkinGlyph, runtime::kSkinAsciiCount> font_ascii{};
    std::array<runtime::SkinUvRect, runtime::kSkinSymbolCount> font_symbols{};
    std::array<runtime::SkinUvRect, runtime::kSkinIcon8Count> icons8{};
    std::array<runtime::SkinUvRect, runtime::kSkinIcon16Count> icons16{};

    [[nodiscard]] bool HasSkin() const noexcept
    {
        return game_skin && skin_tex != ui::kInvalidTexture;
    }

    [[nodiscard]] bool HasGameStyle() const noexcept { return game_style && HasSkin(); }

    [[nodiscard]] bool HasGameFont() const noexcept
    {
        if (ui_font == UIFontMode::Pixel || ui_font == UIFontMode::GameHQ)
        {
            return true;
        }
        if (ui_font == UIFontMode::Modern)
        {
            return false;
        }
        return HasGameStyle();
    }

    [[nodiscard]] bool UsesGameHQFont() const noexcept { return ui_font == UIFontMode::GameHQ; }

    [[nodiscard]] bool UsesSkinFont() const noexcept
    {
        return ui_font == UIFontMode::Game && HasGameStyle() &&
               font_ascii[static_cast<std::size_t>('A') - runtime::kSkinAsciiStart].Valid();
    }
};

[[nodiscard]] std::shared_ptr<const UITheme> ActiveModTheme();

[[nodiscard]] inline const UITheme& NeutralTheme() noexcept
{
    static const UITheme s_neutral{};
    return s_neutral;
}

[[nodiscard]] inline UITheme MakeNeutralTheme() noexcept
{
    return NeutralTheme();
}

[[nodiscard]] UITheme MakeGameTheme(const ui::SkinAtlas* skin, bool game_style = true,
                                    float anim_time_sec = 0.0F) noexcept;

[[nodiscard]] constexpr UILayoutStyle ClampUILayoutStyle(int value) noexcept
{
    if (value < 0 || value > static_cast<int>(UILayoutStyle::Classic))
    {
        return UILayoutStyle::Modern;
    }
    return static_cast<UILayoutStyle>(value);
}

[[nodiscard]] constexpr UIThemeStyle ClampUIThemeStyle(int value) noexcept
{
    if (value < 0 || value > static_cast<int>(UIThemeStyle::HighContrast))
    {
        return UIThemeStyle::MidnightSlate;
    }
    return static_cast<UIThemeStyle>(value);
}

[[nodiscard]] constexpr UIMotionFeel ClampUIMotionFeel(int value) noexcept
{
    if (value < 0 || value > static_cast<int>(UIMotionFeel::Fluid))
    {
        return UIMotionFeel::Crisp;
    }
    return static_cast<UIMotionFeel>(value);
}

[[nodiscard]] UILayoutSpec ResolveLayoutSpec(UILayoutStyle style) noexcept;
void ApplyLayoutStyle(UITheme& theme, UILayoutStyle style) noexcept;
void ApplyThemeStyle(UITheme& theme, UIThemeStyle style) noexcept;
[[nodiscard]] float MotionFadeSpeedPerSec(UIMotionFeel feel, bool flash_reduction) noexcept;
[[nodiscard]] float StepMotionSpring(float current, float& velocity, float target, float dt_sec,
                                     UIMotionFeel feel, bool flash_reduction) noexcept;
[[nodiscard]] float RelativeLuminance(Color4 c) noexcept;
[[nodiscard]] float ContrastRatio(Color4 a, Color4 b) noexcept;
[[nodiscard]] bool IsHandheldViewport(const UIFrame& frame, const UITheme& theme) noexcept;
[[nodiscard]] Rect ComputeClientSafeArea(const UIFrame& frame, bool handheld) noexcept;
[[nodiscard]] Rect ComputeMenuPanelRect(const UIFrame& frame, UILayoutStyle style, bool game_style,
                                        float game_pixel_scale,
                                        float layout_frame_width_frac) noexcept;

}
