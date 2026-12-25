#pragma once

#include "runtime/text_output.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{
struct OverlayState;

class TextLayer final : public runtime::TextOutput
{
public:
    explicit TextLayer(OverlayState& owner) : m_owner(owner) {}

    [[nodiscard]] bool Contains(std::string_view prefix) const override;
    [[nodiscard]] std::string_view Lookup(std::string_view key) const override;
    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override;
    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override;
    void Render();

private:
    struct Run
    {
        std::string text;
        int x;
        int y;
        int width;
        int height;
        int palette = 0;
    };

    OverlayState& m_owner;
    std::int64_t m_frame = -1;
    std::vector<Run> m_runs;
};
} // namespace ui
