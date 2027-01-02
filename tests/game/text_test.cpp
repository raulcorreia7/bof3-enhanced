#include "game/text/text_aliases.h"
#include "game/text/text_codec.h"
#include "game/text/text_export.h"
#include "game/text/text_formats.h"
#include "game/text/text_inventory.h"
#include "game/text/text_layout.h"
#include "game/text/text_provider.h"
#include "game/text/text_service.h"
#include "game/text/text_table.h"

#include "engine/core/fs/fs.h"
#include "engine/core/math/endian.h"
#include "engine/core/text/utf8.h"
#include "engine/ui/toolkit/localization.h"
#include "psx/cdrom/disc.h"
#include "psx/cdrom/disc_catalog.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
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
        if (path != "BIN/TEMP.EMI" && path != "BIN/MIRROR/TEMP.EMI")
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
            core::endian::WriteLe32(bytes.data() + 20, 0x80010000);
        }
        else
        {
            std::ranges::copy(kPayload, bytes.begin());
        }
        psx::ComposeSector(lba, bytes, raw);
        return true;
    }
};

class Locale final : public runtime::TextOutput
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

    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override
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
    using bof3::TextForm;
    constexpr std::array<std::uint8_t, 5> kMessage{'Q', 0x0f, 0, 0xff, 0};
    CHECK(bof3::DecodeText(TextForm::Dialogue, kMessage) == "Q{STYLE0F:00} {END}");
    CHECK_FALSE(bof3::DecodeText(TextForm::Resource, std::span(kMessage).first(2)).has_value());
    CHECK_FALSE(bof3::DecodeText(TextForm::Resource, std::span(kMessage).first(3)).has_value());
    CHECK(bof3::SameTextControls("A{PAGE}B{END}", "X{PAGE}Y{END}"));
    CHECK(bof3::SameTextControls("{PAGE}{END}", "{PAGE}{END}"));
    CHECK_FALSE(bof3::SameTextControls("{PAGE}{END}", "{END}{PAGE}"));
    CHECK_FALSE(bof3::SameTextControls("{COLOR:05}", "{COLOR:04}"));
    CHECK_FALSE(bof3::SameTextControls("", "}"));
    CHECK_FALSE(bof3::SameTextControls("", "{"));
    CHECK(bof3::HasBalancedControls("Hello {WAIT}{COLOR:02}Ryu{END}"));
    CHECK_FALSE(bof3::HasBalancedControls("Hello {WAIT"));
    CHECK(bof3::FormatControlMarkers("A{WAIT}B{NL}{END}") == "{WAIT} {NL} {END}");
    constexpr std::array<std::uint8_t, 5> kTitle{0x82, 0x60, '%', 's', 0};
    CHECK(bof3::DecodeText(TextForm::SaveTitle, kTitle) == "A{ARG}{END}");
    constexpr std::array<std::uint8_t, 3> kName{0x5d, 0, 0};
    CHECK(bof3::DecodeText(TextForm::Name, kName) == "!{END}{END}");
    constexpr std::array<std::uint8_t, 3> kCredit{'!', 9, 0};
    CHECK(bof3::DecodeText(TextForm::Credits, kCredit) == "!{TAB}{END}");
}

TEST_CASE("text: export inventory and guards")
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("text-test-" + std::to_string(stamp));
    std::error_code ec;
    CHECK(fs::create_directory(root, ec));
    Fixture disc;
    constexpr std::array<psx::DiscCatalogEntry, 2> kFiles{
        {{"BIN/TEMP.EMI", 0, 4096, "", false}, {"BIN/MIRROR/TEMP.EMI", 0, 4096, "", false}}};
    const psx::DiscCatalog catalog{"SLUS-00422", kFiles};
    std::string report;
    const bool exported = bof3::ExportText(disc, catalog, root / "out", report);
    CHECK_MESSAGE(exported, report);
    const auto data = core::fs::ReadFileBytes(root / "out/slus-00422.bin.temp.emi.0.dialogue.toml");
    CHECK(data.has_value());
    if (!data)
    {
        fs::remove_all(root, ec);
        return;
    }
    const std::string content(data->begin(), data->end());
    CHECK(content.contains(R"("slus-00422.bin.temp.emi.0.dialogue.0" = "A{COLOR:00}{END}")"));
    CHECK(content.contains("# 1 aliases 0"));
    const auto modular = core::fs::ReadFileBytes(root / "out/dialogue/temp.toml");
    CHECK(modular.has_value());
    if (modular)
    {
        const std::string mod_text(modular->begin(), modular->end());
        CHECK(mod_text.contains("[game.dialogue.temp]"));
        CHECK(mod_text.find("# source:") == mod_text.rfind("# source:"));
        CHECK(mod_text.contains("# source: A{COLOR:00}{END}"));
        CHECK(mod_text.contains("# controls: {COLOR:00} {END}"));
    }
    CHECK(fs::exists(root / "out/ui.toml", ec));
    CHECK(fs::exists(root / "out/masters.toml", ec));
    CHECK(fs::exists(root / "out/areas.toml", ec));
    CHECK_FALSE(bof3::ExportText(disc, catalog, root / "out", report));
    CHECK_FALSE(bof3::ExportText(disc, catalog, root / "output.pk4", report));
    CHECK_FALSE(bof3::ExportText(disc, catalog, root / "output.zip", report));
    CHECK(fs::create_directory(root / ".git", ec));
    CHECK_FALSE(bof3::ExportText(disc, catalog, root / "new", report));
    CHECK_FALSE(fs::exists(root / "new", ec));
    fs::remove_all(root, ec);
    CHECK_FALSE(ec);
}

TEST_CASE("text: replacement runs and wrapping")
{
    constexpr std::array<std::uint8_t, 10> kBytes{0, 'X', 0xff, 'Y', 5, 0, 'Z', 0xab, 'K', 0};
    const bof3::DiscTextTable table{"sample", 0, bof3::TextForm::Dialogue, {{1, 9, 0}, {1, 9, 0}}};
    Locale locale;
    locale.first = "界{COLOR:00}AB{RAW:ab}Z{END}";
    auto result = bof3::TextReplacement::Prepare(table, 1, kBytes, locale);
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
    result = bof3::TextReplacement::Prepare(table, 1, kBytes, locale);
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
    CHECK_FALSE(bof3::TextReplacement::Prepare(table, 2, kBytes, locale).has_value());
    CHECK_FALSE(
        bof3::TextReplacement::Prepare(table, 0, std::span{kBytes}.first(9), locale).has_value());

    // Mid-cell break_before must not corrupt word_width or split continuation cells.
    class SpaceLocale final : public runtime::TextOutput
    {
    public:
        [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

        [[nodiscard]] std::string_view Lookup(std::string_view /*key*/) const override
        {
            return "AB CD{END}";
        }

        [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override
        {
            return {1, 6, !text.empty() && text.front() == ' '};
        }

        bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*w*/, int /*h*/,
                  int /*pal*/ = 0) override
        {
            return false;
        }
    };

    constexpr std::array<std::uint8_t, 3> kTwoBytes{'X', 'Y', 0};
    const bof3::DiscTextTable two_cell{"two", 0, bof3::TextForm::Dialogue, {{0, 3, 0}}};
    SpaceLocale space_locale;
    const auto packed = bof3::TextReplacement::Prepare(two_cell, 0, kTwoBytes, space_locale);
    CHECK(packed.has_value());
    if (packed.has_value())
    {
        CHECK(packed->At(0)->text == "AB ");
        CHECK(packed->At(0)->word_width == 18);
        CHECK(packed->At(1)->text == "CD");
        CHECK(packed->At(1)->word_width == 12);
    }
}

TEST_CASE("text: replacement rejects malformed strings")
{
    constexpr std::array<std::uint8_t, 5> kBytes{5, 0, 'X', 'Y', 0};
    const bof3::DiscTextTable table{"sample", 0, bof3::TextForm::Resource, {{0, 5, 0}}};
    Locale locale;
    for (const auto* invalid : {"", "A{END}", "{COLOR:01}A{END}", "A{COLOR:00}B{END}",
                                "{COLOR:00}A{END}B", "{COLOR:00}\xff{END}", "{END}{COLOR:00}"})
    {
        locale.first = invalid;
        CHECK_FALSE(bof3::TextReplacement::Prepare(table, 0, kBytes, locale).has_value());
    }
}

TEST_CASE("text: message table indexing and resolution")
{
    const std::array<std::uint8_t, 16> bytes{10, 0, 14, 0, 12, 0, 14, 0, 16, 0, 1, 2, 3, 4, 5, 6};
    const auto table = bof3::IndexMessages(bytes);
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
    const auto provider = [](bof3::TextKey key) -> std::string_view
    {
        if (key.table == "fixture" && key.slot == 1)
        {
            return "shared";
        }
        return {};
    };
    CHECK(bof3::ResolveText(*table, {"fixture", 3}, provider) == "shared");
    CHECK(bof3::ResolveText(*table, {"other", 3}, provider).empty());
    CHECK(bof3::ResolveText(*table, {"fixture", 0}, provider).empty());
    const auto exact = [](bof3::TextKey key) -> std::string_view
    { return key.slot == 3 ? "specific" : "default"; };
    CHECK(bof3::ResolveText(*table, {"fixture", 3}, exact) == "specific");
    CHECK(bof3::ResolveText(*table, {"fixture", 4}, exact).empty());
    CHECK(bof3::ResolveText(*table, {"fixture", 5}, exact).empty());
    CHECK_FALSE(bof3::IndexMessages({}).has_value());
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{0, 3, 18})
    {
        auto malformed = bytes;
        malformed[0] = bad;
        CHECK_FALSE(bof3::IndexMessages(malformed).has_value());
        malformed = bytes;
        malformed[2] = bad;
        CHECK_FALSE(bof3::IndexMessages(malformed).has_value());
    }
}

TEST_CASE("text: resource table indexing")
{
    std::array<std::uint8_t, 16> bytes{8, 0, 0, 0, 12, 0, 0, 0, 2, 0, 1, 2, 2, 0, 3, 4};
    const auto groups = bof3::IndexResources(bytes);
    CHECK(groups.has_value());
    if (!groups)
    {
        return;
    }
    CHECK(groups->size() == 2);
    CHECK((*groups)[0][0].offset == 10);
    CHECK((*groups)[1][0].offset == 14);
    CHECK_FALSE(bof3::IndexResources({}).has_value());
    for (const std::uint8_t bad : std::array<std::uint8_t, 3>{8, 11, 16})
    {
        bytes[4] = bad;
        CHECK_FALSE(bof3::IndexResources(bytes).has_value());
    }
    bytes[4] = 12;
    bytes[12] = 6;
    CHECK_FALSE(bof3::IndexResources(bytes).has_value());
}

TEST_CASE("text: semantic aliases and plain fixed names")
{
    const auto item_aliases = bof3::SemanticTableAliases("slus-00422.bin.etc.game.emi.0.items");
    CHECK(item_aliases.size() == 1U);
    CHECK(item_aliases[0] == "game.item");
    const auto dlg_aliases =
        bof3::SemanticTableAliases("slus-00422.bin.world00.area001.emi.2.dialogue");
    CHECK(dlg_aliases.size() == 1U);
    CHECK(dlg_aliases[0] == "game.dialogue.area001");
    const auto shared_aliases =
        bof3::SemanticTableAliases("slus-00422.bin.etc.game.emi.0.shared.1");
    CHECK(shared_aliases.size() == 2U);
    CHECK(shared_aliases[0] == "game.shared.game.1");
    CHECK(shared_aliases[1] == "game.shared.1");

    const auto prefixes = bof3::ArchiveSemanticPrefixes("BIN/ETC/GAME.EMI");
    CHECK(std::ranges::find(prefixes, "game.item.") != prefixes.end());
    CHECK(std::ranges::find(prefixes, "game.ability.") != prefixes.end());

    // Plain Name translations omit trailing {END} padding.
    constexpr std::array<std::uint8_t, 5> kNameBytes{'H', 'e', 'r', 'b', 0};
    CHECK_FALSE(bof3::TranslateRuns(bof3::TextForm::Name, kNameBytes, "Herb").has_value());
    CHECK_FALSE(bof3::TranslateRuns(bof3::TextForm::Name, kNameBytes, "Herb{END}").has_value());
    CHECK(bof3::TranslateRuns(bof3::TextForm::Name, kNameBytes, "Her").has_value());
    const auto plain_runs = bof3::TranslateRuns(bof3::TextForm::Name, kNameBytes, "Erva");
    CHECK(plain_runs.has_value());
    if (plain_runs.has_value())
    {
        CHECK(plain_runs->size() == 2U);
        CHECK((*plain_runs)[0].text == "Erva");
    }

    // Dialogue still rejects missing controls.
    CHECK_FALSE(bof3::TranslateRuns(bof3::TextForm::Dialogue, kNameBytes, "Erva").has_value());

    struct SemanticLocale final : runtime::TextOutput
    {
        [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

        [[nodiscard]] std::string_view Lookup(std::string_view key) const override
        {
            return key == "game.item.0" ? "Erva" : std::string_view{};
        }

        [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view /*text*/) const override
        {
            return {1, 6, false};
        }

        bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*width*/, int /*height*/,
                  int /*palette*/ = 0) override
        {
            return true;
        }
    } sem_locale;

    const bof3::DiscTextTable items_table{
        "slus-00422.bin.etc.game.emi.0.items", 0, bof3::TextForm::Name, {{0, 5, 0}}};
    const auto rep = bof3::TextReplacement::Prepare(items_table, 0, kNameBytes, sem_locale);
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

TEST_CASE("text: end-to-end localization pack with game_data.toml and UTF-8 names")
{
    constexpr std::string_view kBaseUI = "version = 1\n"
                                         "[strings]\n"
                                         "\"action.language.label\" = \"Idioma\"\n";
    constexpr std::string_view kGameData = "version = 1\n"
                                           "[game.item]\n"
                                           "\"0\" = \"Maçã Verde\"\n"
                                           "[game.vital_item]\n"
                                           "\"0\" = \"Chave Real\"\n"
                                           "[game.weapon]\n"
                                           "\"0\" = \"青りんご\"\n"
                                           "[game.armor]\n"
                                           "\"0\" = \"Armadura Solar\"\n"
                                           "[game.accessory]\n"
                                           "\"0\" = \"Anel Lunático\"\n"
                                           "[game.ability]\n"
                                           "\"0\" = \"Зелёное яблоко\"\n"
                                           "[game.character]\n"
                                           "\"0\" = \"초록 사과\"\n"
                                           "[master]\n"
                                           "\"0\" = \"Bunyan\"\n"
                                           "[area]\n"
                                           "\"1\" = \"Bosque\"\n";
    const std::array<std::string, 1> extra_tables{std::string(kGameData)};
    ui::Localization locale;
    CHECK(locale.ApplyLanguage(kBaseUI, {}, {}, extra_tables));
    CHECK(locale.Text("action.language.label", "") == "Idioma");
    CHECK(locale.ContainsPrefix("game."));
    CHECK(locale.ContainsPrefix("master."));
    CHECK(locale.ContainsPrefix("area."));
    CHECK(locale.Text("game.item.0", "") == "Maçã Verde");
    CHECK(locale.Text("game.vital_item.0", "") == "Chave Real");
    CHECK(locale.Text("game.weapon.0", "") == "青りんご");
    CHECK(locale.Text("game.armor.0", "") == "Armadura Solar");
    CHECK(locale.Text("game.accessory.0", "") == "Anel Lunático");
    CHECK(locale.Text("game.ability.0", "") == "Зелёное яблоко");
    CHECK(locale.Text("game.character.0", "") == "초록 사과");
    CHECK(locale.Text("master.0", "") == "Bunyan");
    CHECK(locale.Text("area.1", "") == "Bosque");

    // Adapt ui::Localization to runtime::TextOutput with UTF-8 cluster measurement.
    struct CatalogOutput final : runtime::TextOutput
    {
        const ui::Localization& loc;

        explicit CatalogOutput(const ui::Localization& l) : loc(l) {}

        [[nodiscard]] bool Contains(std::string_view prefix) const override
        {
            return loc.ContainsPrefix(prefix);
        }

        [[nodiscard]] std::string_view Lookup(std::string_view key) const override
        {
            return loc.Text(key, {});
        }

        [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override
        {
            std::size_t end = 0U;
            const char32_t cp = core::string::NextUTF8Codepoint(text, end);
            if (cp < U' ' || cp == core::string::kReplacementCodepoint)
            {
                return {};
            }
            constexpr int kWideAdvancePx = 12;
            constexpr int kNarrowAdvancePx = 6;
            const bool wide = cp >= U'\u2e80';
            return {end, wide ? kWideAdvancePx : kNarrowAdvancePx, cp == U' ' || wide};
        }

        bool Draw(std::string_view /*text*/, int /*x*/, int /*y*/, int /*width*/, int /*height*/,
                  int /*palette*/ = 0) override
        {
            return true;
        }
    } output(locale);

    const runtime::TextOutputApi output_api = runtime::MakeTextOutputApi(output);
    CHECK(bof3::HasText(&output_api));

    constexpr std::array<std::uint8_t, 5> kSlotBytes{'H', 'e', 'r', 'b', 0};
    constexpr std::array<std::string_view, 4> kTables{
        "slus-00422.bin.etc.game.emi.0.items",
        "slus-00422.bin.etc.game.emi.0.weapons",
        "slus-00422.bin.etc.game.emi.0.abilities",
        "slus-00422.bin.etc.game.emi.0.characters",
    };
    for (const std::string_view table_id : kTables)
    {
        const bof3::DiscTextTable table{
            std::string(table_id), 0, bof3::TextForm::Name, {{0, 5, 0}}};
        const auto rep = bof3::TextReplacement::Prepare(table, 0, kSlotBytes, output);
        CHECK_MESSAGE(rep.has_value(), table_id);
        if (rep.has_value())
        {
            CHECK(rep->At(0) != nullptr);
            CHECK(!rep->At(0)->text.empty());
        }
    }
}

TEST_CASE("text: box-aware TextBoxMetrics")
{
    bof3::TextBoxMetrics metrics;
    const auto dlg = metrics.BoundsFor(176, static_cast<int>(bof3::TextStyle::Normal),
                                       static_cast<int>(bof3::TextFamily::Dialogue));
    CHECK(dlg.RowWidth() == bof3::TextBoxMetrics::kDialogueRowWidth);
    CHECK(dlg.max_rows == bof3::TextBoxMetrics::kDialogueMaxRows);
    CHECK(dlg.right == dlg.left + 192);
    CHECK(metrics.FitsSingleRow(192, 176, static_cast<int>(bof3::TextStyle::Normal),
                                static_cast<int>(bof3::TextFamily::Dialogue)));
    CHECK_FALSE(metrics.FitsSingleRow(193, 176, static_cast<int>(bof3::TextStyle::Normal),
                                      static_cast<int>(bof3::TextFamily::Dialogue)));
    CHECK(metrics.FitsBox(192 * 3, 176, static_cast<int>(bof3::TextStyle::Normal),
                          static_cast<int>(bof3::TextFamily::Dialogue)));
    CHECK_FALSE(metrics.FitsBox(192 * 3 + 1, 176, static_cast<int>(bof3::TextStyle::Normal),
                                static_cast<int>(bof3::TextFamily::Dialogue)));

    // Style-aware bounds differ between dialogue, small UI, and numeric sheets.
    const auto small = metrics.BoundsFor(24, static_cast<int>(bof3::TextStyle::Small));
    const auto number = metrics.BoundsFor(24, static_cast<int>(bof3::TextStyle::Number));
    const auto panel = metrics.BoundsFor(24, static_cast<int>(bof3::TextStyle::Normal),
                                         static_cast<int>(bof3::TextFamily::Shared));
    CHECK(small.right > dlg.right);
    CHECK(small.line_height == bof3::TextBoxMetrics::kSmallLineHeight);
    CHECK(number.cell_width == bof3::TextBoxMetrics::kNumberCellWidth);
    CHECK(panel.right > dlg.right);

    // Explicit active box overrides defaults and clears cleanly.
    metrics.SetActiveBox(32, 160, 2);
    CHECK(metrics.HasActiveBox());
    CHECK(metrics.RightEdge(24, static_cast<int>(bof3::TextStyle::Normal)) == 192);
    metrics.ClearActiveBox();
    CHECK_FALSE(metrics.HasActiveBox());
    CHECK(metrics.RightEdge(176, static_cast<int>(bof3::TextStyle::Normal)) == dlg.right);

    // Narrow viewport clamps cleanly.
    bof3::TextBoxMetrics narrow(64);
    CHECK(narrow.RightEdge(176, static_cast<int>(bof3::TextStyle::Normal),
                           static_cast<int>(bof3::TextFamily::Dialogue)) == 64);
}

TEST_CASE("text: printf specifier extraction and codec parity")
{
    const auto specs = bof3::ExtractPrintfSpecifiers("HP %3d/%3d {COLOR:02}%-8s{NOCOLOR} 100%%");
    CHECK(specs.size() == 3U);
    if (specs.size() == 3U)
    {
        CHECK(specs[0].token == "%3d");
        CHECK(specs[1].token == "%3d");
        CHECK(specs[2].token == "%-8s");
    }
    CHECK(bof3::FormatPrintfSpecifiers("Lv %2d EXP %7d") == "%2d %7d");

    // Natural-language percentages must not be misparsed as printf specifiers.
    CHECK(bof3::ExtractPrintfSpecifiers("Restores 50% damage and 100% HP").empty());
    CHECK(bof3::SamePrintfSpecifiers("Restores 50% damage{END}", "Recupera 50% de dano{END}"));
    CHECK(bof3::SamePrintfSpecifiers("100%% safe %2d{END}", "100%% seguro %2d{END}"));

    // Mismatched count, order, width, or type must fail parity.
    CHECK_FALSE(bof3::SamePrintfSpecifiers("HP %3d/%3d", "HP %3d"));
    CHECK_FALSE(bof3::SamePrintfSpecifiers("%s: %2d", "%2d: %s"));
    CHECK_FALSE(bof3::SamePrintfSpecifiers("HP %3d", "HP %2d"));
    CHECK_FALSE(bof3::SamePrintfSpecifiers("HP %3d", "HP %3s"));
    CHECK_FALSE(bof3::SamePrintfSpecifiers("Plain text", "Plain %d"));

    // TranslateRuns integrates SamePrintfSpecifiers alongside SameTextControls.
    constexpr std::array<std::uint8_t, 7> kFmtCredit{'H', 'P', ' ', '%', '2', 'd', 0};
    const auto good_runs = bof3::TranslateRuns(bof3::TextForm::Credits, kFmtCredit, "PV %2d{END}");
    CHECK(good_runs.has_value());
    CHECK_FALSE(
        bof3::TranslateRuns(bof3::TextForm::Credits, kFmtCredit, "PV %2s{END}").has_value());
    CHECK_FALSE(bof3::TranslateRuns(bof3::TextForm::Credits, kFmtCredit, "PV{END}").has_value());
}

TEST_CASE("text: RegionTextLayout serial lookup and unconfigured rejection")
{
    const auto* us = bof3::FindRegionTextLayout("SLUS-00422");
    CHECK(us != nullptr);
    if (us != nullptr)
    {
        CHECK(us->serial == "SLUS-00422");
        CHECK(us->key_prefix == "slus-00422");
        CHECK(us->game_name_tables.size() == 6U);
    }
    CHECK(bof3::FindRegionTextLayout("slus-00422") == us);
    CHECK(bof3::FindRegionTextLayout("SLUS_00422") == us);

    // Unconfigured regions return nullptr and ReadTextArchive refuses cleanly without guessing.
    CHECK(bof3::FindRegionTextLayout("SLES-01305") == nullptr);
    CHECK(bof3::FindRegionTextLayout("SLPS-00990") == nullptr);
    CHECK(bof3::FindRegionTextLayout("") == nullptr);

    Fixture disc;
    const auto bytes = disc.ReadFile("BIN/TEMP.EMI");
    CHECK(bytes.has_value());
    if (bytes.has_value())
    {
        std::vector<bof3::DiscTextTable> tables;
        CHECK(bof3::ReadTextArchive("BIN/TEMP.EMI", *bytes, tables, "SLUS-00422"));
        CHECK_FALSE(tables.empty());
        CHECK_FALSE(bof3::ReadTextArchive("BIN/TEMP.EMI", *bytes, tables, "SLES-01305"));
        CHECK(tables.empty());
    }
}
}
