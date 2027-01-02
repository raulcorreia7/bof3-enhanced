#include "game/text/text_inventory.h"

#include "game/emi.h"
#include "game/text/text_codec.h"
#include "game/text/text_table.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{

constexpr std::array<FixedFieldLayout, 6> kSlus00422NameTables{{
    {"items", 0x33964U, 92U, 0x12U, kGameNameBytes},
    {"vital-items", 0x33fdcU, 16U, 0x10U, kGameNameBytes},
    {"weapons", 0x340dcU, 83U, 0x18U, kGameNameBytes},
    {"armor", 0x348a4U, 68U, 0x16U, kGameNameBytes},
    {"accessories", 0x34e7cU, 52U, 0x14U, kGameNameBytes},
    {"abilities", 0x3570cU, 228U, 0x14U, kGameNameBytes},
}};

constexpr RegionTextLayout kSlus00422Layout{
    .serial = "SLUS-00422",
    .key_prefix = "slus-00422",
    .game_archive = "BIN/ETC/GAME.EMI",
    .game_name_tables = kSlus00422NameTables,
    .start_archive = "BIN/ETC/START.EMI",
    .start_character_entry = 8U,
    .status_archive = "BIN/ETC/STATUS.EMI",
    .characters = {"characters", 0x1a914U, 8U, 0xa4U, 5U},
    .enemies = {"enemies", 0x48U, 8U, 0x88U, 8U},
    .shop_archive = "BIN/ETC/SHOP.EMI",
    .save_title = {"save-title", 0x98U, 1U, 0x41U, 0x41U},
    .credits =
        {
            .archive_path = "BIN/SCENARIO/SCENA17.EMI",
            .entry = 0U,
            .start_offset = 4U,
            .end_offset = 0xb13U,
        },
    .area_load_arg = 0x80010000U,
    .shared_load_arg = 0x8001a000U,
    .encounter_load_arg = 0x800e4000U,
};

constexpr std::array<const RegionTextLayout*, 1> kRegionLayouts{{
    &kSlus00422Layout,
}};

char NormalizeSerialChar(char ch) noexcept
{
    if (ch == '_')
    {
        return '-';
    }
    if (ch >= 'a' && ch <= 'z')
    {
        return static_cast<char>(ch - 'a' + 'A');
    }
    return ch;
}

bool SerialMatches(std::string_view input, std::string_view canonical) noexcept
{
    if (input.size() != canonical.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < input.size(); ++i)
    {
        if (NormalizeSerialChar(input[i]) != canonical[i])
        {
            return false;
        }
    }
    return true;
}

struct Entry
{
    const RegionTextLayout& layout;
    std::string_view path;
    std::size_t index;
    const EmiTocEntry& toc;
    std::span<const std::uint8_t> bytes;
    std::vector<DiscTextTable>& tables;

    void Add(std::string_view family, TextForm form, TextTable slots) const
    {
        std::string id =
            std::format("{}{}.{}", TextArchivePrefix(path, layout.serial), index, family);
        for (auto& slot : slots)
        {
            slot.offset += toc.data_offset;
        }
        tables.push_back({std::move(id), index, form, std::move(slots)});
    }

    [[nodiscard]] bool Fixed(FixedFieldLayout fields, TextForm form = TextForm::Name) const
    {
        TextTable slots;
        for (std::size_t i = 0U; i < fields.count; ++i)
        {
            const auto offset = fields.offset + (i * fields.stride);
            if (offset + fields.width > bytes.size())
            {
                return false;
            }
            const auto field = bytes.subspan(offset, fields.width);
            const bool empty = std::ranges::all_of(field, [](auto c) { return c == 0U; });
            slots.push_back({offset, empty ? 0U : fields.width, i});
        }
        Add(fields.id, form, std::move(slots));
        return true;
    }

    [[nodiscard]] bool Credits() const
    {
        const std::size_t start_offset = layout.credits.start_offset;
        const std::size_t end_offset = layout.credits.end_offset;
        if (bytes.size() < end_offset || start_offset > end_offset)
        {
            return false;
        }
        TextTable slots;
        std::size_t start = start_offset;
        for (std::size_t i = start; i < end_offset; ++i)
        {
            if (bytes[i] == 0U)
            {
                slots.push_back({start, i == start ? 0U : i - start + 1U, slots.size()});
                start = i + 1U;
            }
        }
        if (start != end_offset)
        {
            return false;
        }
        Add("credits", TextForm::Credits, std::move(slots));
        return true;
    }

    [[nodiscard]] bool Messages() const
    {
        if (toc.load_arg == layout.area_load_arg)
        {
            auto slots = IndexMessages(bytes);
            if (!slots)
            {
                return false;
            }
            Add("dialogue", TextForm::Dialogue, std::move(*slots));
        }
        if (toc.load_arg == layout.shared_load_arg)
        {
            auto groups = IndexResources(bytes);
            if (!groups)
            {
                return false;
            }
            for (std::size_t i = 0U; i < groups->size(); ++i)
            {
                Add(std::format("shared.{}", i), TextForm::Resource, std::move((*groups)[i]));
            }
        }
        return true;
    }

    [[nodiscard]] bool Collect() const
    {
        if (toc.load_arg == layout.encounter_load_arg)
        {
            return Fixed(layout.enemies);
        }
        if (index == layout.start_character_entry && path == layout.start_archive)
        {
            return Fixed(layout.characters);
        }
        if (index != 0U)
        {
            return Messages();
        }
        return FirstEntry();
    }

    [[nodiscard]] bool FirstEntry() const
    {
        if (path == layout.status_archive)
        {
            return Fixed(layout.characters);
        }
        if (path == layout.shop_archive)
        {
            return Fixed(layout.save_title, TextForm::SaveTitle);
        }
        if (path == layout.credits.archive_path && index == layout.credits.entry)
        {
            return Credits();
        }
        if (path == layout.game_archive)
        {
            for (auto fields : layout.game_name_tables)
            {
                if (fields.offset < toc.data_offset)
                {
                    return false;
                }
                fields.offset -= toc.data_offset;
                if (!Fixed(fields))
                {
                    return false;
                }
            }
            return true;
        }
        return Messages();
    }
};

} // namespace

const RegionTextLayout* FindRegionTextLayout(std::string_view serial) noexcept
{
    if (serial.empty())
    {
        return nullptr;
    }
    for (const RegionTextLayout* layout : kRegionLayouts)
    {
        if (SerialMatches(serial, layout->serial))
        {
            return layout;
        }
    }
    return nullptr;
}

std::string TextArchivePrefix(std::string_view path, std::string_view serial)
{
    const RegionTextLayout* layout = FindRegionTextLayout(serial);
    const std::string_view prefix = layout != nullptr ? layout->key_prefix : serial;
    std::string id = std::format("{}.{}.", prefix, path);
    for (auto& c : id)
    {
        if (c == '/')
        {
            c = '.';
        }
        else if (c == '_')
        {
            c = '-';
        }
        else if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return id;
}

bool ReadTextArchive(std::string_view path, std::span<const std::uint8_t> bytes,
                     std::vector<DiscTextTable>& tables, std::string_view serial)
{
    tables.clear();
    const RegionTextLayout* layout = FindRegionTextLayout(serial);
    if (layout == nullptr)
    {
        return false;
    }
    std::vector<EmiTocEntry> toc;
    if (!ParseEmiToc(bytes, toc))
    {
        return false;
    }
    for (std::size_t i = 0U; i < toc.size(); ++i)
    {
        const auto& row = toc[i];
        const Entry entry{*layout, path, i, row, bytes.subspan(row.data_offset, row.size), tables};
        if (!entry.Collect())
        {
            tables.clear();
            return false;
        }
    }
    return true;
}

} // namespace bof3
