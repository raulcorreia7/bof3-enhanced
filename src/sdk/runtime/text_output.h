#pragma once

#include <cstddef>
#include <string_view>

namespace runtime
{
struct TextCluster
{
    std::size_t bytes;
    int advance;
    bool break_before;
};

class TextOutput
{
public:
    virtual ~TextOutput() = default;
    [[nodiscard]] virtual bool Contains(std::string_view prefix) const = 0;
    [[nodiscard]] virtual std::string_view Lookup(std::string_view key) const = 0;
    [[nodiscard]] virtual TextCluster MeasureNext(std::string_view text) const = 0;
    virtual bool Draw(std::string_view text, int x, int y, int width, int height,
                      int palette = 0) = 0;
};
}
