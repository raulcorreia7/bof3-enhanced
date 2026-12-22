#include "console/cdrom/disc.h"
#include "game/text/text_aliases.h"
#include "game/text/text_codec.h"
#include "game/text/text_export.h"
#include "game/text/text_inventory.h"
#include "game/text/text_provider.h"
#include "game/text/text_table.h"

#include "base/endian.h"
#include "base/fs.h"
#include "runtime/text_output.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace
{
class Fixture final : public psx::IDiscSource
{
public:
    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (path != "BIN/TEMP.EMI")
        {
            return std::nullopt;
        }
        return psx::DiscFile{0, 2 * psx::kSectorSize};
    }

    [[nodiscard]] std::string Describe() const override { return "fixture"; }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        std::array<std::uint8_t, psx::kSectorSize> bytes{};
        constexpr std::array<std::uint8_t, 10> kPayload{6, 0, 6, 0, 10, 0, 'A', 5, 0, 0};
        if (lba == 0)
        {
            bytes[0] = 1;
            std::ranges::copy(std::string_view("MATH_TBL"), bytes.begin() + 8);
            bytes[16] = static_cast<std::uint8_t>(kPayload.size());
            core::WriteLe32(bytes.data() + 20, 0x80010000);
        }
        else
        {
            std::ranges::copy(kPayload, bytes.begin());
        }
        psx::ComposeSector(lba, bytes, raw);
        return true;
    }
};

class Locale final : public machine::TextOutput
{
public:
    std::string_view first;
    std::string_view alias;

    [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        CHECK(key.starts_with("sample."));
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

    bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*width*/, int /*height*/,
              int /*palette*/ = 0) override
    {
        return false;
    }
};

TEST_CASE("text: decode codec and controls")
{
    using game::TextForm;
    constexpr std::array<std::uint8_t, 5> kMessage{'Q', 0x0f, 0, 0xff, 0};
    CHECK(game::DecodeText(TextForm::Dialogue, kMessage) == "Q{STYLE0F:00} {END}");
    CHECK_FALSE(game::DecodeText(TextForm::Resource, std::span(kMessage).first(2)).has_value());
    CHECK_FALSE(game::DecodeText(TextForm::Resource, std::span(kMessage).first(3)).has_value());
    CHECK(game::SameTextControls("A{PAGE}B{END}", "X{PAGE}Y{END}"));
    CHECK_FALSE(game::SameTextControls("{PAGE}{END}", "{END}{PAGE}"));
    CHECK_FALSE(game::SameTextControls("{COLOR:05}", "{COLOR:04}"));
    CHECK_FALSE(game::SameTextControls("", "}"));
    CHECK_FALSE(game::SameTextControls("", "{"));
    constexpr std::array<std::uint8_t, 5> kTitle{0x82, 0x60, '%', 's', 0};
    CHECK(game::DecodeText(TextForm::SaveTitle, kTitle) == "A{ARG}{END}");
    constexpr std::array<std::uint8_t, 3> kName{0x5d, 0, 0};
    CHECK(game::DecodeText(TextForm::Name, kName) == "!{END}{END}");
    constexpr std::array<std::uint8_t, 3> kCredit{'!', 9, 0};
    CHECK(game::DecodeText(TextForm::Credits, kCredit) == "!{TAB}{END}");
}

TEST_CASE("text: export inventory and guards")
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("text-test-" + std::to_string(stamp));
    std::error_code ec;
    CHECK(fs::create_directory(root, ec));
    Fixture disc;
    constexpr std::array<psx::DiscCatalogEntry, 1> kFiles{{{"BIN/TEMP.EMI", 0, 4096, "", false}}};
    const psx::DiscCatalog catalog{"SLUS-00422", kFiles};
    std::string report;
    const bool exported = game::ExportText(disc, catalog, root / "out", report);
    CHECK_MESSAGE(exported, report);
    const auto data = core::ReadFileBytes(root / "out/slus-00422.bin.temp.emi.0.dialogue.toml");
    CHECK(data.has_value());
    if (!data)
    {
        fs::remove_all(root, ec);
        return;
    }
    const std::string content(data->begin(), data->end());
    CHECK(content.contains(R"("slus-00422.bin.temp.emi.0.dialogue.0" = "A{COLOR:00}{END}")"));
    CHECK(content.contains("# 1 aliases 0"));
    CHECK_FALSE(game::ExportText(disc, catalog, root / "out", report));
    CHECK_FALSE(game::ExportText(disc, catalog, root / "output.pk4", report));
    CHECK(fs::create_directory(root / ".git", ec));
    CHECK_FALSE(game::ExportText(disc, catalog, root / "new", report));
    CHECK_FALSE(fs::exists(root / "new", ec));
    fs::remove_all(root, ec);
    CHECK_FALSE(ec);
}

TEST_CASE("text: replacement runs and wrapping")
{
    constexpr std::array<std::uint8_t, 10> kBytes{0, 'X', 0xff, 'Y', 5, 0, 'Z', 0xab, 'K', 0};
    const game::DiscTextTable table{"sample", 0, game::TextForm::Dialogue, {{1, 9, 0}, {1, 9, 0}}};
    Locale locale;
    locale.first = "界{COLOR:00}AB{RAW:ab}Z{END}";
    auto result = game::TextReplacement::Prepare(table, 1, kBytes, locale);
    CHECK(result.has_value());
    if (!result.has_value())
    {
        return;
    }
    const auto& first = result.value();
    CHECK(first.At(0)->text == "界");
    CHECK(first.At(0)->advance == 12);
    CHECK(first.At(1)->text.empty());
    CHECK(first.At(2)->advance == 0);
    CHECK(first.At(3) == nullptr);
    CHECK(first.At(4) == nullptr);
    CHECK(first.At(6) == nullptr);
    CHECK(first.At(8) == nullptr);
    CHECK(first.At(9) == nullptr);
    CHECK(first.At(5)->text == "AB");
    CHECK(first.At(5)->advance == 12);
    CHECK(first.At(7)->text == "Z");
    locale.alias = "ABC{COLOR:00}D{RAW:ab}E{END}";
    result = game::TextReplacement::Prepare(table, 1, kBytes, locale);
    CHECK(result.has_value());
    if (!result.has_value())
    {
        return;
    }
    const auto& aliased = result.value();
    CHECK(aliased.At(0)->text == "A");
    CHECK(aliased.At(1)->text == "B");
    CHECK(aliased.At(2)->text == "C");
    CHECK(aliased.At(0)->Wrap(8, 0, 24));
    CHECK_FALSE(aliased.At(0)->Wrap(6, 0, 24));
    CHECK_FALSE(aliased.At(0)->Wrap(0, 0, 8));
    CHECK_FALSE(aliased.At(1)->Wrap(18, 0, 24));
    CHECK_FALSE(game::TextReplacement::Prepare(table, 2, kBytes, locale).has_value());
    CHECK_FALSE(
        game::TextReplacement::Prepare(table, 0, std::span{kBytes}.first(9), locale).has_value());
}

TEST_CASE("text: replacement rejects malformed strings")
{
    constexpr std::array<std::uint8_t, 5> kBytes{5, 0, 'X', 'Y', 0};
    const game::DiscTextTable table{"sample", 0, game::TextForm::Resource, {{0, 5, 0}}};
    Locale locale;
    for (const auto* invalid : {"", "A{END}", "{COLOR:01}A{END}", "A{COLOR:00}B{END}",
                                "{COLOR:00}A{END}B", "{COLOR:00}\xff{END}", "{END}{COLOR:00}"})
    {
        locale.first = invalid;
        CHECK_FALSE(game::TextReplacement::Prepare(table, 0, kBytes, locale).has_value());
    }
}

TEST_CASE("text: message table indexing and resolution")
{
    const std::array<std::uint8_t, 16> bytes{10, 0, 14, 0, 12, 0, 14, 0, 16, 0, 1, 2, 3, 4, 5, 6};
    const auto table = game::IndexMessages(bytes);
    CHECK(table.has_value());
    if (!table)
    {
        return;
    }
    CHECK(table->size() == 5);
    CHECK((*table)[2].offset == 12);
    CHECK((*table)[2].length == 2);
    CHECK((*table)[3].first_slot == 1);
    CHECK((*table)[3].length == 2);
    CHECK((*table)[4].length == 0);
    const auto provider = [](game::TextKey key) -> std::string_view
    {
        if (key.table == "fixture" && key.slot == 1)
        {
            return "shared";
        }
        return {};
    };
    CHECK(game::ResolveText(*table, {"fixture", 3}, provider) == "shared");
    CHECK(game::ResolveText(*table, {"other", 3}, provider).empty());
    CHECK(game::ResolveText(*table, {"fixture", 0}, provider).empty());
    const auto exact = [](game::TextKey key) -> std::string_view
    { return key.slot == 3 ? "specific" : "default"; };
    CHECK(game::ResolveText(*table, {"fixture", 3}, exact) == "specific");
    CHECK(game::ResolveText(*table, {"fixture", 4}, exact).empty());
    CHECK(game::ResolveText(*table, {"fixture", 5}, exact).empty());
    CHECK_FALSE(game::IndexMessages({}).has_value());
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{0, 3, 18})
    {
        auto malformed = bytes;
        malformed[0] = bad;
        CHECK_FALSE(game::IndexMessages(malformed).has_value());
        malformed = bytes;
        malformed[2] = bad;
        CHECK_FALSE(game::IndexMessages(malformed).has_value());
    }
}

TEST_CASE("text: resource table indexing")
{
    std::array<std::uint8_t, 16> bytes{8, 0, 0, 0, 12, 0, 0, 0, 2, 0, 1, 2, 2, 0, 3, 4};
    const auto groups = game::IndexResources(bytes);
    CHECK(groups.has_value());
    if (!groups)
    {
        return;
    }
    CHECK(groups->size() == 2);
    CHECK((*groups)[0][0].offset == 10);
    CHECK((*groups)[1][0].offset == 14);
    CHECK_FALSE(game::IndexResources({}).has_value());
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{8, 11, 16})
    {
        bytes[4] = bad;
        CHECK_FALSE(game::IndexResources(bytes).has_value());
    }
    bytes[4] = 12;
    bytes[12] = 6;
    CHECK_FALSE(game::IndexResources(bytes).has_value());
}

TEST_CASE("text: semantic aliases and plain fixed names")
{
    const auto item_aliases = game::SemanticTableAliases("slus-00422.bin.etc.game.emi.0.items");
    CHECK(item_aliases.size() == 1U);
    CHECK(item_aliases[0] == "game.item");
    const auto dlg_aliases =
        game::SemanticTableAliases("slus-00422.bin.world00.area001.emi.2.dialogue");
    CHECK(dlg_aliases.size() == 1U);
    CHECK(dlg_aliases[0] == "game.dialogue.area001");
    const auto shared_aliases =
        game::SemanticTableAliases("slus-00422.bin.etc.game.emi.0.shared.1");
    CHECK(shared_aliases.size() == 2U);
    CHECK(shared_aliases[0] == "game.shared.game.1");
    CHECK(shared_aliases[1] == "game.shared.1");

    const auto prefixes = game::ArchiveSemanticPrefixes("BIN/ETC/GAME.EMI");
    CHECK(std::ranges::find(prefixes, "game.item.") != prefixes.end());
    CHECK(std::ranges::find(prefixes, "game.ability.") != prefixes.end());

    // Plain Name translations omit trailing {END} padding.
    constexpr std::array<std::uint8_t, 5> kNameBytes{'H', 'e', 'r', 'b', 0};
    const auto plain_runs = game::TranslateRuns(game::TextForm::Name, kNameBytes, "Erva");
    CHECK(plain_runs.has_value());
    if (plain_runs.has_value())
    {
        CHECK(plain_runs->size() == 2U);
        CHECK((*plain_runs)[0].text == "Erva");
    }

    // Dialogue still rejects missing controls.
    CHECK_FALSE(game::TranslateRuns(game::TextForm::Dialogue, kNameBytes, "Erva").has_value());

    struct SemanticLocale final : machine::TextOutput
    {
        [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

        [[nodiscard]] std::string_view Lookup(std::string_view key) const override
        {
            return key == "game.item.0" ? "Erva" : std::string_view{};
        }

        [[nodiscard]] machine::TextCluster MeasureNext(std::string_view /*text*/) const override
        {
            return {1, 6, false};
        }

        bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*width*/, int /*height*/,
                  int /*palette*/ = 0) override
        {
            return true;
        }
    } sem_locale;

    const game::DiscTextTable items_table{
        "slus-00422.bin.etc.game.emi.0.items", 0, game::TextForm::Name, {{0, 5, 0}}};
    const auto rep = game::TextReplacement::Prepare(items_table, 0, kNameBytes, sem_locale);
    CHECK(rep.has_value());
    if (rep.has_value())
    {
        const auto* cell = rep->At(0);
        CHECK(cell != nullptr);
        if (cell != nullptr)
        {
            CHECK(cell->text == "E");
        }
    }
}
}
