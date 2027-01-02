#pragma once

#include "engine/core/memory/arena.h"
#include "sdk/runtime/text_output.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ui
{
struct OverlayState;

class TextLayer final : public runtime::TextOutput
{
public:
    explicit TextLayer(OverlayState& owner) : m_owner(owner) {}

    [[nodiscard]] bool HasOutline() const override { return m_outline; }

    [[nodiscard]] bool Contains(std::string_view prefix) const override;
    [[nodiscard]] std::string_view Lookup(std::string_view key) const override;
    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override;
    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override;
    void Render();

    [[nodiscard]] bool HasRuns() const noexcept { return !m_runs.empty(); }

    [[nodiscard]] runtime::TextOutputApi Api() noexcept;

private:
    struct Run
    {
        std::string_view text;
        int x;
        int y;
        int width;
        int height;
        int palette = 0;
    };

    static constexpr std::size_t kTextArenaReserveBytes = 256UZ * 1024UZ;

    OverlayState& m_owner;
    bool m_outline = false;
    std::int64_t m_frame = -1;
    core::memory::VirtualArena m_text_arena{kTextArenaReserveBytes};
    std::vector<Run> m_runs;
};
} // namespace ui
