#pragma once

#include "engine/core/math/geometry.h"
#include "engine/core/memory/arena.h"
#include "psx/gpu/video.h"
#include "sdk/runtime/text_output.h"

#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace ui
{
class Canvas;
struct OverlayState;

class TextLayer final : public runtime::TextOutput
{
public:
    explicit TextLayer(OverlayState& owner);
    TextLayer(const TextLayer&) = delete;
    TextLayer& operator=(const TextLayer&) = delete;

    [[nodiscard]] bool HasOutline() const override { return m_outline; }

    [[nodiscard]] bool Contains(std::string_view prefix) const override;
    [[nodiscard]] std::string_view Lookup(std::string_view key) const override;
    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override;
    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override;
    void Composite(psx::DisplayPages::Id frame);

    [[nodiscard]] bool HasRuns() const noexcept;

    [[nodiscard]] runtime::TextOutputApi Api() noexcept;

private:
    struct Projection;

    struct Run
    {
        std::string_view text;
        runtime::TextRect bounds;
        int palette;
        std::size_t first_window;

        void Draw(const Canvas& canvas, const Projection& projection,
                  std::span<const core::math::Rect> covers) const;
    };

    struct Batch
    {
        static constexpr std::size_t kTextArenaReserveBytes = 256UZ * 1024UZ;
        core::memory::VirtualArena arena{kTextArenaReserveBytes};
        std::vector<Run> runs;
        std::vector<core::math::Rect> windows;

        psx::DisplayPages::Id id = 0;
        void Occlude(runtime::TextRect rect);
    };

    [[nodiscard]] Batch& PendingBatch() noexcept;

    OverlayState& m_owner;
    const psx::DisplayPages& m_pages;
    bool m_outline = false;
    // Both VRAM pages can still be visible while the next ordering table is under construction.
    std::array<Batch, psx::DisplayPages::kPageCount + 1> m_batches{};
    Batch* m_pending = nullptr;
    std::vector<core::math::Rect> m_projected;
};
} // namespace ui
