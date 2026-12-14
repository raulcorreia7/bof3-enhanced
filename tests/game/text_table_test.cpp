#include "game/text/text_table.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <string_view>

namespace
{
void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::abort();
    }
}

void TestMessages()
{
    const std::array<std::uint8_t, 16> bytes{10, 0, 14, 0, 12, 0, 14, 0, 16, 0, 1, 2, 3, 4, 5, 6};
    const auto table = game::IndexMessages(bytes);
    if (!table)
    {
        std::abort();
    }
    Check(table->size() == 5);
    Check((*table)[2].offset == 12 && (*table)[2].length == 2);
    Check((*table)[3].first_slot == 1 && (*table)[3].length == 2);
    Check((*table)[4].length == 0);
    const auto provider = [](game::TextKey key) -> std::string_view
    {
        if (key.table == "fixture" && key.slot == 1)
        {
            return "shared";
        }
        return {};
    };
    Check(game::ResolveText(*table, {"fixture", 3}, provider) == "shared");
    Check(game::ResolveText(*table, {"other", 3}, provider).empty());
    Check(game::ResolveText(*table, {"fixture", 0}, provider).empty());
    const auto exact = [](game::TextKey key) -> std::string_view
    { return key.slot == 3 ? "specific" : "default"; };
    Check(game::ResolveText(*table, {"fixture", 3}, exact) == "specific");
    Check(game::ResolveText(*table, {"fixture", 4}, exact).empty());
    Check(game::ResolveText(*table, {"fixture", 5}, exact).empty());
    Check(!game::IndexMessages({}));
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{0, 3, 18})
    {
        auto malformed = bytes;
        malformed[0] = bad;
        Check(!game::IndexMessages(malformed));
        malformed = bytes;
        malformed[2] = bad;
        Check(!game::IndexMessages(malformed));
    }
}

void TestResources()
{
    std::array<std::uint8_t, 16> bytes{8, 0, 0, 0, 12, 0, 0, 0, 2, 0, 1, 2, 2, 0, 3, 4};
    const auto groups = game::IndexResources(bytes);
    if (!groups)
    {
        std::abort();
    }
    Check(groups->size() == 2);
    Check((*groups)[0][0].offset == 10 && (*groups)[1][0].offset == 14);
    Check(!game::IndexResources({}));
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{8, 11, 16})
    {
        bytes[4] = bad;
        Check(!game::IndexResources(bytes));
    }
    bytes[4] = 12;
    bytes[12] = 6;
    Check(!game::IndexResources(bytes));
}
}

int main()
{
    TestMessages();
    TestResources();
}
