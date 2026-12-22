#include "ui/toolkit/text_layer.h"

#include "engine/localization.h"
#include "engine/utf8.h"
#include "platform/video/video.h"
#include "runtime/machine.h"
#include "runtime/text_output.h"
#include "ui/screens/internal.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/game_font.h"

#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace engine
{
bool TextLayer::Contains(std::string_view prefix) const
{
    return m_owner.localization.ContainsPrefix(prefix);
}

std::string_view TextLayer::Lookup(std::string_view key) const
{
    return m_owner.localization.Text(key, {});
}

machine::TextCluster TextLayer::MeasureNext(std::string_view text) const
{
    if (m_owner.active_backend == nullptr)
    {
        return {};
    }
    std::size_t end = 0;
    const auto cp = ui::NextUtf8Codepoint(text, end);
    if (cp < U' ' || cp == ui::kReplacementCodepoint)
    {
        return {};
    }
    while (end < text.size())
    {
        auto after = end;
        const auto mark = ui::NextUtf8Codepoint(text, after);
        if (mark < U'\u0300' || mark > U'\u036f')
        {
            break;
        }
        end = after;
    }
    const auto size =
        m_owner.active_backend->MeasureGameTextFallback(text.substr(0, end), 12.0F, false);
    return {end, static_cast<int>(std::ceil(size.x)), cp == U' ' || cp >= U'\u2e80'};
}

bool TextLayer::Draw(std::string_view text, int x, int y, int width, int height, int palette)
{
    if (m_owner.cfg.machine == nullptr || m_owner.active_backend == nullptr)
    {
        return false;
    }
    const auto frame = m_owner.cfg.machine->FrameCount();
    if (m_frame != frame)
    {
        m_runs.clear();
        m_frame = frame;
    }
    m_runs.push_back({std::string(text), x, y, width, height, palette});
    return true;
}

void TextLayer::Render()
{
    if (m_runs.empty() || m_owner.cfg.machine == nullptr)
    {
        return;
    }
    const auto current = m_owner.cfg.machine->FrameCount();
    if (current < m_frame || current > m_frame + 1)
    {
        m_runs.clear();
        return;
    }
    const auto frame = overlay_detail::CurrentFrame(m_owner);
    const auto vp = frontend::GetDisplayViewport();
    if (frame.game.Empty() || vp.disp_w <= 0 || vp.disp_h <= 0)
    {
        return;
    }
    const auto sx = frame.game.W() / static_cast<float>(vp.disp_w);
    const auto sy = frame.game.H() / static_cast<float>(vp.disp_h);
    const ui::Canvas canvas(m_owner.active_backend, frame, nullptr, ui::Layer::Background);
    for (const auto& run : m_runs)
    {
        const auto x = frame.game.x0 + (static_cast<float>(run.x) * sx);
        const auto y = frame.game.y0 + (static_cast<float>(run.y) * sy);
        float font = static_cast<float>(run.height) * sy;
        const auto measured = canvas.MeasureGameTextFallback(run.text, font, false);
        const auto width = static_cast<float>(run.width) * sx;
        if (measured.x > width)
        {
            font *= width / measured.x;
        }
        const ui::Color32 shadow = ui::Color(ui::GameTextShadowColor());
        const ui::Color32 fg = ui::Color(ui::GameTextPaletteColor(run.palette));
        canvas.GameTextFallback({std::floor(x + sx), std::floor(y + sy)}, font, shadow, run.text,
                                false);
        canvas.GameTextFallback({std::floor(x), std::floor(y)}, font, fg, run.text, false);
    }
}
}
