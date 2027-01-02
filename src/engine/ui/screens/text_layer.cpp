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
#include <span>
#include <string_view>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kDefaultCellHeight = 12.0F;
constexpr float kHalf = 0.5F;

bool MergeEdge(Rect& a, const Rect& b)
{
    if (a.y0 == b.y0 && a.y1 == b.y1 && a.x0 <= b.x1 && b.x0 <= a.x1)
    {
        a.x0 = std::min(a.x0, b.x0);
        a.x1 = std::max(a.x1, b.x1);
        return true;
    }
    if (a.x0 == b.x0 && a.x1 == b.x1 && a.y0 <= b.y1 && b.y0 <= a.y1)
    {
        a.y0 = std::min(a.y0, b.y0);
        a.y1 = std::max(a.y1, b.y1);
        return true;
    }
    return false;
}

} // namespace

struct TextLayer::Projection
{
    Vec2 origin;
    Vec2 source;
    Vec2 scale;
    Vec2 density;

    Projection(const Rect& game, const platform::gfx::DisplayViewport& vp)
        : origin{game.x0, game.y0}, source{vp.src_x0, vp.src_y0},
          scale{game.W() / (vp.src_w > 0.0F ? vp.src_w : static_cast<float>(vp.disp_w)),
                game.H() / (vp.src_h > 0.0F ? vp.src_h : static_cast<float>(vp.disp_h))},
          density{vp.w > 0 ? static_cast<float>(vp.w) / game.W() : 1.0F,
                  vp.h > 0 ? static_cast<float>(vp.h) / game.H() : 1.0F}
    {
    }

    [[nodiscard]] Vec2 Point(Vec2 p) const
    {
        return {origin.x + (p.x - source.x) * scale.x, origin.y + (p.y - source.y) * scale.y};
    }

    [[nodiscard]] Rect Map(const Rect& r) const
    {
        // Match the native panel's pixel edges even when the canvas uses logical units.
        const auto a = Point(r.Min());
        const auto b = Point(r.Max());
        return {std::round(a.x * density.x) / density.x, std::round(a.y * density.y) / density.y,
                std::round(b.x * density.x) / density.x, std::round(b.y * density.y) / density.y};
    }
};

void TextLayer::Run::Draw(const Canvas& canvas, const Projection& projection,
                          std::span<const Rect> covers) const
{
    const auto [run_x, run_y, run_width, run_height] = bounds;
    if (text.empty() || run_width <= 0 || run_height <= 0)
    {
        return;
    }
    const float base_font = static_cast<float>(run_height) * projection.scale.y;
    const float max_width = static_cast<float>(run_width) * projection.scale.x;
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
    const auto pos = projection.Point({static_cast<float>(run_x), static_cast<float>(run_y)});
    const float draw_x = std::floor(pos.x);
    const float draw_y = std::floor(pos.y + ((base_font - draw_font) * kHalf));
    const float shadow_off =
        std::max(1.0F, std::floor(draw_font / static_cast<float>(ui::kGamePixelGlyphHeight)));
    const ui::Color32 shadow = ui::Color(ui::GameTextShadowColor());
    const ui::Color32 fg = ui::Color(ui::GameTextPaletteColor(palette));
    canvas.GameTextFallback(
        {{draw_x + shadow_off, draw_y + shadow_off}, draw_font, shadow, text, false, covers});
    canvas.GameTextFallback({{draw_x, draw_y}, draw_font, fg, text, false, covers});
}

runtime::TextOutputApi TextLayer::Api() noexcept
{
    const auto face = m_owner.localization.ResolveOutlineFontRegular();
    m_outline = !m_owner.cfg.host.vanilla && !face.empty() && FontAtlas::ValidateOutlineFont(face);
    auto api = runtime::MakeTextOutputApi(*this);
    api.occlude = [](void* ctx, runtime::TextRect rect) noexcept
    { static_cast<TextLayer*>(static_cast<runtime::TextOutput*>(ctx))->Occlude(rect); };
    return api;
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

bool TextLayer::BeginFrame()
{
    if (m_owner.cfg.host.machine == nullptr || m_owner.active_backend == nullptr)
    {
        return false;
    }
    const auto frame = m_owner.cfg.host.machine->FrameCount();
    if (m_frame != frame)
    {
        m_frame = frame;
        m_runs.clear();
        m_windows.clear();
        m_text_arena.Reset();
    }
    return true;
}

void TextLayer::Occlude(runtime::TextRect rect)
{
    const auto [x, y, width, height] = rect;
    if (!BeginFrame() || m_runs.empty() || width <= 0 || height <= 0)
    {
        return;
    }
    const auto left = static_cast<float>(x);
    const auto top = static_cast<float>(y);
    const Rect cover{left, top, left + static_cast<float>(width), top + static_cast<float>(height)};
    // Consecutive border tiles are one edge only if no label intervenes.
    auto edges = std::span{m_windows}.subspan(m_runs.back().first_window);
    for (auto it = edges.rbegin(); it != edges.rend(); ++it)
    {
        if (cover.Inside(*it) || MergeEdge(*it, cover))
        {
            return;
        }
    }
    m_windows.push_back(cover);
}

bool TextLayer::Draw(std::string_view text, int x, int y, int width, int height, int palette)
{
    if (!BeginFrame())
    {
        return false;
    }
    const std::string_view stored = m_text_arena.Get().AllocString(text);
    if (stored.empty() && !text.empty())
    {
        return false;
    }
    m_runs.push_back({stored, {x, y, width, height}, palette, m_windows.size()});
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
        return;
    }
    const auto frame = ui::detail::CurrentFrame(m_owner);
    const auto vp = platform::gfx::GetDisplayViewport();
    if (frame.game.Empty() || vp.disp_w <= 0 || vp.disp_h <= 0)
    {
        return;
    }
    const Projection projection(frame.game, vp);
    const ui::Canvas canvas(m_owner.active_backend, frame, nullptr, ui::Layer::Background);
    m_projected.clear();
    for (const auto& r : m_windows)
    {
        m_projected.push_back(projection.Map(r));
    }
    const std::span<const Rect> covers{m_projected};
    for (const auto& run : m_runs)
    {
        run.Draw(canvas, projection, covers.subspan(run.first_window));
    }
}
} // namespace ui
