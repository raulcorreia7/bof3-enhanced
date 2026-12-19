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
                      const theme::UITheme& ui_theme);

void DrawSectionHeader(const Canvas& c, const Rect& area, std::string_view title, float font,
                       float pad_x, float alpha, const theme::UITheme& ui_theme,
                       bool draw_divider = true, bool note_probe = true);

struct SearchBarSpec
{
    Rect bar;
    Rect prev_btn;
    Rect next_btn;
    std::string_view text{};
    float font = kComponentDefaultHeaderFontPx;
    float mono_font = kComponentDefaultMonoFontPx;
    float pad = kComponentDefaultPadPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = kComponentDefaultPanelAlpha;
    bool active = false;
    bool has_text = false;
    bool has_matches = false;
};

void DrawSearchBarBox(const Canvas& c, const SearchBarSpec& spec, const theme::UITheme& ui_theme);

struct FooterHintBarSpec
{
    Rect area;
    float font = kComponentDefaultHeaderFontPx;
    float hint_font = kComponentDefaultHintFontPx;
    float status_font = kComponentDefaultHintFontPx;
    float alpha = 1.0F;
    float pad = kComponentDefaultFooterPadPx;
    std::span<const HintSpec> hints;
    std::string_view status{};
    std::string_view probe_name{};
    bool draw_box = true;
};

void DrawFooterHintBar(const Canvas& c, const FooterHintBarSpec& spec, Device device,
                       const Keybindings& bindings, const theme::UITheme& ui_theme);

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
                          const theme::UITheme& ui_theme);

struct BadgeListSpec
{
    Vec2 pos{0.0F, 0.0F};
    std::span<const std::string> labels;
    float font = kComponentDefaultHintFontPx;
    float alpha = 1.0F;
};

[[nodiscard]] float MeasureBadgeList(const Canvas& c, std::span<const std::string> labels,
                                     float font);
float DrawBadgeList(const Canvas& c, const BadgeListSpec& spec, const theme::UITheme& ui_theme);

struct GridCardSpec
{
    Rect card;
    std::string_view title{};
    std::string_view subtitle{};
    std::string_view badge{};
    TextureHandle thumbnail = kInvalidTexture;
    float font = kComponentDefaultFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    float thumb_ratio = 0.52F;
    bool occupied = false;
    bool corrupted = false;
    bool active = false;
    bool focused = false;
    bool enabled = true;
    bool note_probe = false;
    bool note_title_probe = false;
};

void DrawGridCardComponent(const Canvas& c, const GridCardSpec& spec,
                           const theme::UITheme& ui_theme);

struct EmptyStateSpec
{
    Rect area;
    std::string_view title{};
    std::string_view help{};
    float font = kComponentDefaultFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    bool draw_box = true;
    bool note_probe = true;
};

void DrawEmptyState(const Canvas& c, const EmptyStateSpec& spec, const theme::UITheme& ui_theme);

struct ProgressBarSpec
{
    Rect bar;
    std::string_view label{};
    float fraction = 0.0F;
    float font = kComponentDefaultHintFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    bool indeterminate = false;
    std::string_view probe_name{};
};

void DrawProgressBar(const Canvas& c, const ProgressBarSpec& spec, const theme::UITheme& ui_theme);

enum class StatusTone : std::uint8_t
{
    Info = 0,
    Success,
    Warning,
    Error,
};

struct StatusBadgeSpec
{
    Vec2 pos{0.0F, 0.0F};
    std::string_view text{};
    StatusTone tone = StatusTone::Info;
    float font = kComponentDefaultHintFontPx;
    float alpha = 1.0F;
};

[[nodiscard]] float MeasureStatusBadge(const Canvas& c, std::string_view text, float font);
float DrawStatusBadge(const Canvas& c, const StatusBadgeSpec& spec, const theme::UITheme& ui_theme);

struct ActionButtonSpec
{
    Rect rect;
    std::string_view label{};
    std::string_view probe_name{};
    float font = kComponentDefaultHeaderFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    bool focused = false;
    bool hovered = false;
    bool primary = false;
    bool disabled = false;
};

void DrawActionButton(const Canvas& c, const ActionButtonSpec& spec,
                      const theme::UITheme& ui_theme);

struct DropZoneSpec
{
    Rect zone;
    std::string_view title{};
    std::string_view hint{};
    float font = kComponentDefaultHeaderFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    bool drag_over = false;
    bool disabled = false;
    std::string_view probe_name{};
};

void DrawDropZone(const Canvas& c, const DropZoneSpec& spec, const theme::UITheme& ui_theme);

struct SetupCardSpec
{
    Rect panel;
    std::string_view title{};
    std::string_view body{};
    float font = kComponentDefaultHeaderFontPx;
    float radius = kComponentDefaultDialogRadiusPx;
    float alpha = 1.0F;
    bool focused = false;
    std::string_view probe_name{};
};

void DrawSetupCard(const Canvas& c, const SetupCardSpec& spec, const theme::UITheme& ui_theme);

struct ReaderPanelSpec
{
    Rect panel;
    Rect sidebar;
    Rect content;
    std::string_view title{};
    std::string_view breadcrumb{};
    float font = kComponentDefaultHeaderFontPx;
    float radius = kComponentDefaultRadiusPx;
    float alpha = 1.0F;
    bool sidebar_focused = true;
    std::string_view probe_name{};
};

void DrawReaderPanel(const Canvas& c, const ReaderPanelSpec& spec, const theme::UITheme& ui_theme);

} // namespace engine::ui
