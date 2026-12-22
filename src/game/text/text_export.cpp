#include "game/text/text_export.h"

#include "console/cdrom/disc.h"
#include "game/text/text_aliases.h"
#include "game/text/text_codec.h"
#include "game/text/text_inventory.h"

#include "base/fs.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
    if (ec || requested.filename().empty() || requested.extension() == ".pk4")
    {
        return false;
    }
    while (true)
    {
        for (const auto* name : {".git", "mod.toml", "languages.pk4"})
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
    auto file = core::OpenFile(path, "wbx");
    return file &&
           std::fwrite(contents.data(), 1, contents.size(), file.get()) == contents.size() &&
           std::fflush(file.get()) == 0;
}

std::string Quote(std::string_view value)
{
    std::string text;
    for (auto c : value)
    {
        if (c == '"' || c == '\\')
        {
            text += '\\';
        }
        text += c;
    }
    return text;
}

struct Exporter
{
    const std::filesystem::path& directory;
    std::string coverage = "table\tslots\trecords\taliases\tempty\twith_raw_tokens\n";
    std::size_t records = 0;
    std::size_t unknown = 0;

    bool Table(const DiscTextTable& table, std::span<const std::uint8_t> bytes)
    {
        std::string text = "version = 1\n\n[strings]\n";
        const auto aliases_for_table = SemanticTableAliases(table.id);
        for (const auto& alias : aliases_for_table)
        {
            text += std::format("# semantic alias prefix: {}.<slot>\n", alias);
        }
        std::size_t aliases = 0;
        std::size_t empty = 0;
        std::size_t raw = 0;
        for (std::size_t i = 0; i < table.slots.size(); ++i)
        {
            const auto& slot = table.slots[i];
            if (slot.length == 0)
            {
                ++empty;
                continue;
            }
            if (slot.first_slot != i)
            {
                ++aliases;
                text += std::format("# {} aliases {}\n", i, slot.first_slot);
                continue;
            }
            const auto decoded = DecodeText(table.form, bytes.subspan(slot.offset, slot.length));
            if (!decoded)
            {
                return false;
            }
            if (decoded->contains("{RAW:"))
            {
                ++raw;
            }
            text += std::format("\"{}.{}\" = \"{}\"\n", table.id, i, Quote(*decoded));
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
        if (!bytes || !ReadTextArchive(path, *bytes, tables))
        {
            return false;
        }
        return std::ranges::all_of(tables, [&](const DiscTextTable& table)
                                   { return Table(table, *bytes); });
    }
};
}

bool ExportText(psx::IDiscSource& disc, psx::DiscCatalog catalog,
                const std::filesystem::path& directory, std::string& report)
{
    if (catalog.serial != "SLUS-00422" || catalog.files.empty())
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
    Exporter exporter{directory};
    for (const auto& file : catalog.files)
    {
        if (file.path.ends_with(".EMI") && !exporter.Archive(disc, file.path))
        {
            report = std::format("Incomplete export while reading or writing {}", file.path);
            return false;
        }
    }
    if (!WriteNew(directory / "coverage.tsv", exporter.coverage))
    {
        report = "Could not write the text coverage report";
        return false;
    }
    report = std::format(
        "Exported {} records, {} contain raw markers. Inline scans and artwork are not included.",
        exporter.records, exporter.unknown);
    return exporter.records != 0;
}
}
