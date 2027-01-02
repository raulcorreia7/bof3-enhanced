#pragma once

#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/theme.h"

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

[[nodiscard]] int GamePixelScale(const Canvas& c) noexcept;
[[nodiscard]] int GameFontScale(const Canvas& c, float requested_px) noexcept;
[[nodiscard]] float GamePulseWave(float anim_time_sec) noexcept;

[[nodiscard]] Vec2 MeasureUIText(const Canvas& c, std::string_view text, float size,
                                 const ui::UITheme& theme, bool bold = false);
[[nodiscard]] float FitLabelSize(const Canvas& c, std::string_view text, float size, float max_w,
                                 const ui::UITheme& theme, bool bold = false);
[[nodiscard]] std::string FitUIText(const Canvas& c, std::string_view text, float size, float max_w,
                                    const ui::UITheme& theme, bool bold = false);
[[nodiscard]] std::string_view FitUITextInto(std::string& scratch, const Canvas& c,
                                             std::string_view text, float size, float max_w,
                                             const ui::UITheme& theme, bool bold = false);
[[nodiscard]] std::string_view FitUITextInto(std::span<char> scratch, const Canvas& c,
                                             std::string_view text, float size, float max_w,
                                             const ui::UITheme& theme, bool bold = false);

struct WrapTextOptions
{
    bool preserve_newlines = true;
    bool allow_empty_lines = false;
    bool collapse_overflow = false;
    std::size_t max_lines = 0U;
};

[[nodiscard]] std::vector<std::string>
WrapTextLines(std::string_view text, float max_w,
              const std::function<float(std::string_view)>& measure_width,
              const WrapTextOptions& options = {});
[[nodiscard]] std::vector<std::string> WrapTextLines(const Canvas& c, std::string_view text,
                                                     float size, float max_w,
                                                     const ui::UITheme& theme,
                                                     const WrapTextOptions& options = {});
void DrawUIText(const Canvas& c, Vec2 pos, float size, Color4 col, float alpha,
                std::string_view text, const ui::UITheme& theme, bool bold = false,
                bool lifted = false);

void DrawGameWindow(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    int style_idx = 0, bool open_anim = true);
void DrawGameSubBox(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    bool focused = false, bool double_border = false);
void DrawUIBox(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
               float radius, bool focused = false, bool double_border = false);
void DrawGameIcon8(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                   const ui::UITheme& theme, float alpha);
void DrawGameIcon16(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                    const ui::UITheme& theme, float alpha);
void DrawGameScrollbar(const Canvas& c, const Rect& track, float scroll, float visible_h,
                       float content_h, const ui::UITheme& theme, float alpha);

void DrawThemedPanel(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                     float radius);
void DrawFocusFrame(const Canvas& c, const Rect& rect, const ui::UITheme& theme, float alpha,
                    float radius, bool focused);
void DrawCursorSprite(const Canvas& c, Vec2 tip_right_center, float font, const ui::UITheme& theme,
                      float alpha);
void DrawChevron(const Canvas& c, const Rect& area, float dir, bool at_edge, float font,
                 const ui::UITheme& theme, float alpha);
void DrawSliderTrack(const Canvas& c, const Rect& track, float fraction, const ui::UITheme& theme,
                     float alpha);
Rect DrawPillBadge(const Canvas& c, Vec2 pos, std::string_view text, float font, Color4 fill,
                   Color4 text_col, float alpha);
float MeasurePillBadge(const Canvas& c, std::string_view text, float font);

}
