#include "games/bof3/text/text_export.h"

#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/fs/fs.h"
#include "games/bof3/text/text_aliases.h"
#include "games/bof3/text/text_codec.h"
#include "games/bof3/text/text_inventory.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
bool AllowedDirectory(const std::filesystem::path& requested)
{
    std::error_code ec;
    auto parent = std::filesystem::canonical(
        requested.parent_path().empty() ? "." : requested.parent_path(), ec);
    if (ec || requested.filename().empty() || requested.extension() == ".pk4" ||
        requested.extension() == ".zip")
    {
        return false;
    }
    while (true)
    {
        for (const auto* name : {".git", "mod.toml", "languages.pk4", "languages.zip"})
        {
            if (std::filesystem::exists(parent / name, ec) || ec)
            {
                return false;
            }
        }
        if (parent == parent.root_path())
        {
            break;
        }
        parent = parent.parent_path();
    }
    return std::filesystem::create_directory(requested, ec);
}

bool WriteNew(const std::filesystem::path& path, std::string_view contents)
{
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            return false;
        }
    }
    auto file = core::fs::OpenFile(path, "wbx");
    return file &&
           std::fwrite(contents.data(), 1, contents.size(), file.get()) == contents.size() &&
           std::fflush(file.get()) == 0;
}

std::string Quote(std::string_view value)
{
    std::string text;
    text.reserve(value.size());
    for (const char raw : value)
    {
        const auto ch = static_cast<unsigned char>(raw);
        switch (raw)
        {
        case '"':
            text += "\\\"";
            break;
        case '\\':
            text += "\\\\";
            break;
        case '\n':
            text += "\\n";
            break;
        case '\r':
            text += "\\r";
            break;
        case '\t':
            text += "\\t";
            break;
        default:
            constexpr unsigned char kFirstPrintable = 0x20U;
            if (ch < kFirstPrintable)
            {
                text += std::format("\\u{:04x}", static_cast<unsigned>(ch));
            }
            else
            {
                text += raw;
            }
            break;
        }
    }
    return text;
}

std::string CommentText(std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (const char ch : value)
    {
        out += (ch == '\n' || ch == '\r') ? ' ' : ch;
    }
    return out;
}

std::string ModularFileForTable(std::string_view table_id)
{
    if (table_id.ends_with(".items") || table_id.ends_with(".vital-items"))
    {
        return "items.toml";
    }
    if (table_id.ends_with(".weapons") || table_id.ends_with(".armor") ||
        table_id.ends_with(".accessories"))
    {
        return "equipment.toml";
    }
    if (table_id.ends_with(".abilities"))
    {
        return "abilities.toml";
    }
    if (table_id.ends_with(".characters"))
    {
        return "characters.toml";
    }
    if (table_id.ends_with(".enemies"))
    {
        return "enemies.toml";
    }
    if (table_id.ends_with(".save-title"))
    {
        return "save_title.toml";
    }
    if (table_id.ends_with(".credits"))
    {
        return "credits.toml";
    }
    if (table_id.find(".shared.") != std::string_view::npos)
    {
        return "battle_messages.toml";
    }
    if (table_id.ends_with(".dialogue"))
    {
        const std::string stem = ArchiveStemFromTableID(table_id);
        return std::format("dialogue/{}.toml", stem.empty() ? "unknown" : stem);
    }
    return {};
}

std::string ModularSectionForTable(std::string_view table_id)
{
    const auto aliases = SemanticTableAliases(table_id);
    if (!aliases.empty())
    {
        return aliases.front();
    }
    return "strings";
}

void AppendStarterTemplates(const std::filesystem::path& directory,
                            const std::set<std::string>& areas, bool& ok)
{
    if (!core::fs::Exists(directory / "ui.toml"))
    {
        constexpr std::string_view kUITemplate =
            "version = 1\n\n"
            "# Overlay UI strings live under [strings].\n"
            "# Generate the English key reference with:\n"
            "#   python3 tools/l10n_tool.py extract-overlay --repo . --out ui.toml\n\n"
            "[strings]\n";
        ok = ok && WriteNew(directory / "ui.toml", kUITemplate);
    }
    if (!core::fs::Exists(directory / "masters.toml"))
    {
        constexpr std::string_view kMastersTemplate =
            "version = 1\n\n"
            "# Translate master display names under [master] using numeric master IDs.\n\n"
            "[master]\n";
        ok = ok && WriteNew(directory / "masters.toml", kMastersTemplate);
    }
    if (!core::fs::Exists(directory / "areas.toml"))
    {
        std::string text = "version = 1\n\n"
                           "# Translate area display names under [area] using numeric area IDs.\n"
                           "# Discovered dialogue archive stems:\n";
        for (const auto& area : areas)
        {
            text += std::format("#   {}\n", area);
        }
        text += "\n[area]\n";
        ok = ok && WriteNew(directory / "areas.toml", text);
    }
}

struct Exporter
{
    const std::filesystem::path& directory;
    std::string_view serial;
    std::string coverage = "table\tslots\trecords\taliases\tempty\twith_raw_tokens\n";
    using Slots = std::map<std::size_t, std::string>;
    std::map<std::string, std::map<std::string, Slots>> modular{};
    std::set<std::string> areas{};
    std::size_t records = 0;
    std::size_t unknown = 0;
    std::size_t invalid_controls = 0;

    bool RecordModularEntry(std::string_view table_id, std::size_t slot, std::string_view decoded)
    {
        const std::string file = ModularFileForTable(table_id);
        if (file.empty())
        {
            return true;
        }
        if (file.starts_with("dialogue/"))
        {
            const std::string stem = ArchiveStemFromTableID(table_id);
            if (!stem.empty())
            {
                areas.insert(stem);
            }
        }
        const std::string section = ModularSectionForTable(table_id);
        std::string entry = std::format("# source: {}\n", CommentText(decoded));
        const std::string controls = FormatControlMarkers(decoded);
        if (!controls.empty())
        {
            entry += std::format("# controls: {}\n", controls);
        }
        entry += std::format("\"{}\" = \"{}\"\n", slot, Quote(decoded));
        // The start and status archives share character slots. A semantic key may
        // represent both copies only when their text and controls agree.
        auto& slots = modular[file][section];
        const auto [it, inserted] = slots.try_emplace(slot, std::move(entry));
        return inserted || it->second == entry;
    }

    [[nodiscard]] bool FlushModular() const
    {
        for (const auto& [rel_path, sections] : modular)
        {
            std::string out =
                "version = 1\n"
                "# Preserve all {WAIT}, {PAUSE}, {NL}, {COLOR:xx}, {NAME}, {PAGE}, and {END}\n"
                "# control codes in exact order when translating.\n";
            for (const auto& [section, lines] : sections)
            {
                out += std::format("\n[{}]\n", section);
                for (const auto& [slot, line] : lines)
                {
                    out += line;
                }
            }
            if (!WriteNew(directory / rel_path, out))
            {
                return false;
            }
        }
        bool ok = true;
        AppendStarterTemplates(directory, areas, ok);
        return ok;
    }

    bool ExportSlot(const DiscTextTable& table, std::span<const std::uint8_t> bytes, std::size_t i,
                    std::string& text, std::size_t& aliases, std::size_t& empty, std::size_t& raw)
    {
        const auto& slot = table.slots[i];
        if (slot.length == 0)
        {
            ++empty;
            return true;
        }
        if (slot.first_slot != i)
        {
            ++aliases;
            text += std::format("# {} aliases {}\n", i, slot.first_slot);
            return true;
        }
        const auto decoded = DecodeText(table.form, bytes.subspan(slot.offset, slot.length));
        if (!decoded)
        {
            return false;
        }
        invalid_controls += HasBalancedControls(*decoded) ? 0U : 1U;
        raw += decoded->contains("{RAW:") ? 1U : 0U;
        text += std::format("\"{}.{}\" = \"{}\"\n", table.id, i, Quote(*decoded));
        return RecordModularEntry(table.id, i, *decoded);
    }

    bool Table(const DiscTextTable& table, std::span<const std::uint8_t> bytes)
    {
        std::string text = "version = 1\n\n[strings]\n";
        for (const auto& alias : SemanticTableAliases(table.id))
        {
            text += std::format("# semantic alias prefix: {}.<slot>\n", alias);
        }
        std::size_t aliases = 0;
        std::size_t empty = 0;
        std::size_t raw = 0;
        for (std::size_t i = 0; i < table.slots.size(); ++i)
        {
            if (!ExportSlot(table, bytes, i, text, aliases, empty, raw))
            {
                return false;
            }
        }
        const auto count = table.slots.size() - empty - aliases;
        records += count;
        unknown += raw;
        coverage += std::format("{}\t{}\t{}\t{}\t{}\t{}\n", table.id, table.slots.size(), count,
                                aliases, empty, raw);
        return count == 0 || WriteNew(directory / (table.id + ".toml"), text);
    }

    bool Archive(psx::IDiscSource& disc, std::string_view path)
    {
        const auto bytes = disc.ReadFile(path);
        std::vector<DiscTextTable> tables;
        if (!bytes || !ReadTextArchive(path, *bytes, tables, serial))
        {
            return false;
        }
        return std::ranges::all_of(tables, [&](const DiscTextTable& table)
                                   { return Table(table, *bytes); });
    }
};
} // namespace

bool ExportText(psx::IDiscSource& disc, psx::DiscCatalog catalog,
                const std::filesystem::path& directory, std::string& report)
{
    if (FindRegionTextLayout(catalog.serial) == nullptr || catalog.files.empty())
    {
        report = "Unsupported text catalog";
        return false;
    }
    if (!AllowedDirectory(directory))
    {
        report = "Choose a new directory outside any repository or mod pack, with an existing "
                 "parent directory";
        return false;
    }
    Exporter exporter{directory, catalog.serial};
    for (const auto& file : catalog.files)
    {
        if (file.path.ends_with(".EMI") && !exporter.Archive(disc, file.path))
        {
            report = std::format("Incomplete export while reading or writing {}", file.path);
            return false;
        }
    }
    if (!exporter.FlushModular())
    {
        report = "Could not write modular translator TOML files";
        return false;
    }
    if (!WriteNew(directory / "coverage.tsv", exporter.coverage))
    {
        report = "Could not write the text coverage report";
        return false;
    }
    report =
        std::format("Exported {} records ({} with raw markers, {} unbalanced control markers). "
                    "Inline scans and artwork are not included.",
                    exporter.records, exporter.unknown, exporter.invalid_controls);
    return exporter.records != 0;
}

bool ExportTextAbi(psx::IDiscSource* disc, const psx::DiscCatalog* catalog,
                   const char* output_dir_utf8, runtime::AbiBufferSink report_out) noexcept
{
    if (disc == nullptr || catalog == nullptr || output_dir_utf8 == nullptr ||
        output_dir_utf8[0] == '\0')
    {
        (void)report_out.WriteString("Invalid text export arguments");
        return false;
    }
    std::string report;
    const std::u8string_view utf8_dir(reinterpret_cast<const char8_t*>(output_dir_utf8),
                                      std::char_traits<char>::length(output_dir_utf8));
    const bool ok = ExportText(*disc, *catalog, std::filesystem::path(utf8_dir), report);
    (void)report_out.WriteString(report);
    return ok;
}
} // namespace bof3
