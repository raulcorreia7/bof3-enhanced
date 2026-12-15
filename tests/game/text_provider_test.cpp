#include "game/text/text_codec.h"
#include "game/text/text_inventory.h"
#include "game/text/text_provider.h"
#include "game/text/text_table.h"

#include "runtime/text_output.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <span>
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

class Locale final : public machine::TextOutput
{
public:
    std::string_view first;
    std::string_view alias;

    [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        Check(key.starts_with("sample."));
        return key == "sample.0" ? first : alias;
    }

    [[nodiscard]] machine::TextCluster MeasureNext(std::string_view text) const override
    {
        if (text.starts_with("界"))
        {
            return {3, 12, true};
        }
        if (text.empty() || text.front() < ' ' || text.front() > '~')
        {
            return {};
        }
        return {1, 6, false};
    }

    bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*width*/,
              int /*height*/) override
    {
        return false;
    }
};

void TestRuns()
{
    constexpr std::array<std::uint8_t, 10> kBytes{0, 'X', 0xff, 'Y', 5, 0, 'Z', 0xab, 'K', 0};
    const game::DiscTextTable table{"sample", 0, game::TextForm::Dialogue, {{1, 9, 0}, {1, 9, 0}}};
    Locale locale;
    locale.first = "界{COLOR:00}AB{RAW:ab}Z{END}";
    auto result = game::TextReplacement::Prepare(table, 1, kBytes, locale);
    if (!result.has_value())
    {
        Check(false);
        return;
    }
    const auto& first = result.value();
    Check(first.At(0)->text == "界" && first.At(0)->advance == 12);
    Check(first.At(1)->text.empty() && first.At(2)->advance == 0);
    Check(!first.At(3) && !first.At(4) && !first.At(6) && !first.At(8) && !first.At(9));
    Check(first.At(5)->text == "AB" && first.At(5)->advance == 12);
    Check(first.At(7)->text == "Z");
    locale.alias = "ABC{COLOR:00}D{RAW:ab}E{END}";
    result = game::TextReplacement::Prepare(table, 1, kBytes, locale);
    if (!result.has_value())
    {
        Check(false);
        return;
    }
    const auto& aliased = result.value();
    Check(aliased.At(0)->text == "A" && aliased.At(1)->text == "B" && aliased.At(2)->text == "C");
    Check(aliased.At(0)->Wrap(8, 0, 24));
    Check(!aliased.At(0)->Wrap(6, 0, 24));
    Check(!aliased.At(0)->Wrap(0, 0, 8));
    Check(!aliased.At(1)->Wrap(18, 0, 24));
    Check(!game::TextReplacement::Prepare(table, 2, kBytes, locale));
    Check(!game::TextReplacement::Prepare(table, 0, std::span{kBytes}.first(9), locale));
}

void TestFallback()
{
    constexpr std::array<std::uint8_t, 5> kBytes{5, 0, 'X', 'Y', 0};
    const game::DiscTextTable table{"sample", 0, game::TextForm::Resource, {{0, 5, 0}}};
    Locale locale;
    for (const auto* invalid : {"", "A{END}", "{COLOR:01}A{END}", "A{COLOR:00}B{END}",
                                "{COLOR:00}A{END}B", "{COLOR:00}\xff{END}", "{END}{COLOR:00}"})
    {
        locale.first = invalid;
        Check(!game::TextReplacement::Prepare(table, 0, kBytes, locale));
    }
}
}

int main()
{
    TestRuns();
    TestFallback();
}
