#include "engine/ui/screens/text_layer.h"

#include "engine/core/text/utf8.h"
#include "engine/platform/video/video.h"
#include "engine/runtime/machine.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/localization.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kDefaultCellHeight = 12.0F;
constexpr float kHalf = 0.5F;

void RenderRun(const ui::Canvas& canvas, const ui::Rect& game_rect, float src_x0, float src_y0,
               float sx, float sy, std::string_view text, int run_x, int run_y, int run_width,
               int run_height, int palette)
{
    if (text.empty() || run_width <= 0 || run_height <= 0)
    {
        return;
    }
    const float base_font = static_cast<float>(run_height) * sy;
    const float max_width = static_cast<float>(run_width) * sx;
    if (base_font <= 0.0F || max_width <= 0.0F)
    {
        return;
    }
    const auto measured = canvas.MeasureGameTextFallback(text, base_font, false);
    if (measured.x <= 0.0F)
    {
        return;
    }
    float draw_font = base_font;
    if (measured.x > max_width)
    {
        draw_font *= max_width / measured.x;
    }
    if (draw_font <= 0.0F)
    {
        return;
    }
    const float draw_x = std::floor(game_rect.x0 + ((static_cast<float>(run_x) - src_x0) * sx));
    const float base_y = game_rect.y0 + ((static_cast<float>(run_y) - src_y0) * sy);
    const float draw_y = std::floor(base_y + ((base_font - draw_font) * kHalf));
    const float shadow_off =
        std::max(1.0F, std::floor(draw_font / static_cast<float>(ui::kGamePixelGlyphHeight)));
    const ui::Color32 shadow = ui::Color(ui::GameTextShadowColor());
    const ui::Color32 fg = ui::Color(ui::GameTextPaletteColor(palette));
    canvas.GameTextFallback({draw_x + shadow_off, draw_y + shadow_off}, draw_font, shadow, text,
                            false);
    canvas.GameTextFallback({draw_x, draw_y}, draw_font, fg, text, false);
}
} // namespace

runtime::TextOutputApi TextLayer::Api() noexcept
{
    const auto face = m_owner.localization.ResolveOutlineFontRegular();
    m_outline = !m_owner.cfg.host.vanilla && !face.empty() && FontAtlas::ValidateOutlineFont(face);
    return runtime::MakeTextOutputApi(*this);
}

bool TextLayer::Contains(std::string_view prefix) const
{
    return m_owner.localization.ContainsPrefix(prefix);
}

std::string_view TextLayer::Lookup(std::string_view key) const
{
    return m_owner.localization.Text(key, {});
}

runtime::TextCluster TextLayer::MeasureNext(std::string_view text) const
{
    if (m_owner.active_backend == nullptr)
    {
        return {};
    }
    std::size_t end = 0;
    const auto cp = core::string::NextUTF8Codepoint(text, end);
    if (cp < U' ' || cp == core::string::kReplacementCodepoint)
    {
        return {};
    }
    while (end < text.size())
    {
        auto after = end;
        const auto mark = core::string::NextUTF8Codepoint(text, after);
        if (mark < U'\u0300' || mark > U'\u036f')
        {
            break;
        }
        end = after;
    }
    const auto size = m_owner.active_backend->MeasureGameTextFallback(text.substr(0, end),
                                                                      kDefaultCellHeight, false);
    return {end, static_cast<int>(std::ceil(size.x)), cp == U' ' || cp >= U'\u2e80'};
}

bool TextLayer::Draw(std::string_view text, int x, int y, int width, int height, int palette)
{
    if (m_owner.cfg.host.machine == nullptr || m_owner.active_backend == nullptr)
    {
        return false;
    }
    const auto frame = m_owner.cfg.host.machine->FrameCount();
    if (m_frame != frame)
    {
        m_runs.clear();
        m_text_arena.Reset();
        m_frame = frame;
    }
    const std::string_view stored = m_text_arena.Get().AllocString(text);
    if (stored.empty() && !text.empty())
    {
        return false;
    }
    m_runs.push_back({stored, x, y, width, height, palette});
    return true;
}

void TextLayer::Render()
{
    if (m_runs.empty() || m_owner.cfg.host.machine == nullptr || m_owner.active_backend == nullptr)
    {
        return;
    }
    const auto current = m_owner.cfg.host.machine->FrameCount();
    if (current < m_frame || current > m_frame + 1)
    {
        m_runs.clear();
        m_text_arena.Reset();
        return;
    }
    const auto frame = ui::detail::CurrentFrame(m_owner);
    const auto vp = platform::gfx::GetDisplayViewport();
    if (frame.game.Empty() || vp.disp_w <= 0 || vp.disp_h <= 0)
    {
        return;
    }
    const float src_w = vp.src_w > 0.0F ? vp.src_w : static_cast<float>(vp.disp_w);
    const float src_h = vp.src_h > 0.0F ? vp.src_h : static_cast<float>(vp.disp_h);
    const auto sx = frame.game.W() / src_w;
    const auto sy = frame.game.H() / src_h;
    const ui::Canvas canvas(m_owner.active_backend, frame, nullptr, ui::Layer::Background);
    for (const auto& run : m_runs)
    {
        RenderRun(canvas, frame.game, vp.src_x0, vp.src_y0, sx, sy, run.text, run.x, run.y,
                  run.width, run.height, run.palette);
    }
}
} // namespace ui
