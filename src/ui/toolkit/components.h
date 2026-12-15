#pragma once

#include "engine/input/keybindings.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <span>
#include <string_view>

namespace engine::ui
{

inline constexpr float kComponentDefaultFontPx = 16.0F;
inline constexpr float kComponentDefaultHeaderFontPx = 15.0F;
inline constexpr float kComponentDefaultMonoFontPx = 13.5F;
inline constexpr float kComponentDefaultHintFontPx = 13.0F;
inline constexpr float kComponentDefaultPadPx = 12.0F;
inline constexpr float kComponentDefaultFooterPadPx = 10.0F;
inline constexpr float kComponentDefaultRadiusPx = 6.0F;
inline constexpr float kComponentDefaultDialogRadiusPx = 7.0F;
inline constexpr float kComponentDefaultPanelAlpha = 0.96F;

struct StepperValueSpec
{
    Rect row;
    Rect value;
    Rect arrow_l;
    Rect arrow_r;
    Rect track;
    std::string_view label;
    std::string_view value_text;
    float font = kComponentDefaultFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    float slider_fraction = 0.0F;
    bool has_slider = false;
    bool show_arrows = true;
    bool at_min = false;
    bool at_max = false;
    bool focused = false;
    bool hovered = false;
    bool editing = false;
};

void DrawStepperValue(const Canvas& c, const StepperValueSpec& spec,
                      const theme::UiTheme& ui_theme);

void DrawSectionHeader(const Canvas& c, const Rect& area, std::string_view title, float font,
                       float pad_x, float alpha, const theme::UiTheme& ui_theme,
                       bool draw_divider = true, bool note_probe = true);

struct SearchBarSpec
{
    Rect bar;
    Rect prev_btn;
    Rect next_btn;
    std::string_view text;
    float font = kComponentDefaultHeaderFontPx;
    float mono_font = kComponentDefaultMonoFontPx;
    float pad = kComponentDefaultPadPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = kComponentDefaultPanelAlpha;
    bool active = false;
    bool has_text = false;
    bool has_matches = false;
};

void DrawSearchBarBox(const Canvas& c, const SearchBarSpec& spec, const theme::UiTheme& ui_theme);

struct FooterHintBarSpec
{
    Rect area;
    float font = kComponentDefaultHeaderFontPx;
    float hint_font = kComponentDefaultHintFontPx;
    float status_font = kComponentDefaultHintFontPx;
    float alpha = 1.0F;
    float pad = kComponentDefaultFooterPadPx;
    std::span<const HintSpec> hints;
    std::string_view status;
    std::string_view probe_name;
    bool draw_box = true;
};

void DrawFooterHintBar(const Canvas& c, const FooterHintBarSpec& spec, Device device,
                       const Keybindings& bindings, const theme::UiTheme& ui_theme);

struct ConfirmDialogSpec
{
    Rect scrim;
    Rect box;
    std::array<Rect, 2> buttons{};
    std::span<const std::string> lines;
    std::array<std::string_view, 2> labels{"Cancel", "Confirm"};
    int selected = 0;
    float font = kComponentDefaultFontPx;
    float radius = kComponentDefaultDialogRadiusPx;
    float alpha = 1.0F;
};

void DrawConfirmDialogBox(const Canvas& c, const ConfirmDialogSpec& spec,
                          const theme::UiTheme& ui_theme);

} // namespace engine::ui
