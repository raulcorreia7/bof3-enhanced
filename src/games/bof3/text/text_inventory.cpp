#include "games/bof3/text/text_inventory.h"

#include "games/bof3/emi.h"
#include "games/bof3/text/text_codec.h"
#include "games/bof3/text/text_table.h"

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
struct Fields
{
    std::string_view id;
    std::size_t offset;
    std::size_t count;
    std::size_t stride;
    std::size_t width;
};

constexpr std::array<Fields, 6> kNames{{{"items", 0x33964, 92, 0x12, 12},
                                        {"vital-items", 0x33fdc, 16, 0x10, 12},
                                        {"weapons", 0x340dc, 83, 0x18, 12},
                                        {"armor", 0x348a4, 68, 0x16, 12},
                                        {"accessories", 0x34e7c, 52, 0x14, 12},
                                        {"abilities", 0x3570c, 228, 0x14, 12}}};
constexpr Fields kCharacters{"characters", 0x1a914, 8, 0xa4, 5};
constexpr Fields kEnemies{"enemies", 0x48, 8, 0x88, 8};
constexpr Fields kSaveTitle{"save-title", 0x98, 1, 0x41, 0x41};
constexpr std::uint32_t kArea = 0x80010000;
constexpr std::uint32_t kShared = 0x8001a000;
constexpr std::uint32_t kEncounter = 0x800e4000;

struct Entry
{
    std::string_view path;
    std::size_t index;
    const EmiTocEntry& toc;
    std::span<const std::uint8_t> bytes;
    std::vector<DiscTextTable>& tables;

    void Add(std::string_view family, TextForm form, TextTable slots) const
    {
        std::string id = std::format("{}{}.{}", TextArchivePrefix(path), index, family);
        for (auto& slot : slots)
        {
            slot.offset += toc.data_offset;
        }
        tables.push_back({std::move(id), index, form, std::move(slots)});
    }

    [[nodiscard]] bool Fixed(Fields fields, TextForm form = TextForm::Name) const
    {
        TextTable slots;
        for (std::size_t i = 0; i < fields.count; ++i)
        {
            const auto offset = fields.offset + (i * fields.stride);
            if (offset + fields.width > bytes.size())
            {
                return false;
            }
            const auto field = bytes.subspan(offset, fields.width);
            const bool empty = std::ranges::all_of(field, [](auto c) { return c == 0; });
            slots.push_back({offset, empty ? 0 : fields.width, i});
        }
        Add(fields.id, form, std::move(slots));
        return true;
    }

    [[nodiscard]] bool Credits() const
    {
        constexpr std::size_t kCreditsEnd = 0xb13;
        constexpr std::size_t kStart = 4;
        if (bytes.size() < kCreditsEnd)
        {
            return false;
        }
        TextTable slots;
        auto start = kStart;
        for (auto i = start; i < kCreditsEnd; ++i)
        {
            if (bytes[i] == 0)
            {
                slots.push_back({start, i == start ? 0 : i - start + 1, slots.size()});
                start = i + 1;
            }
        }
        if (start != kCreditsEnd)
        {
            return false;
        }
        Add("credits", TextForm::Credits, std::move(slots));
        return true;
    }

    [[nodiscard]] bool Messages() const
    {
        if (toc.load_arg == kArea)
        {
            auto slots = IndexMessages(bytes);
            if (!slots)
            {
                return false;
            }
            Add("dialogue", TextForm::Dialogue, std::move(*slots));
        }
        if (toc.load_arg == kShared)
        {
            auto groups = IndexResources(bytes);
            if (!groups)
            {
                return false;
            }
            for (std::size_t i = 0; i < groups->size(); ++i)
            {
                Add(std::format("shared.{}", i), TextForm::Resource, std::move((*groups)[i]));
            }
        }
        return true;
    }

    [[nodiscard]] bool Collect() const
    {
        constexpr std::size_t kCharacterEntry = 8;
        if (toc.load_arg == kEncounter)
        {
            return Fixed(kEnemies);
        }
        if (index == kCharacterEntry && path == "BIN/ETC/START.EMI")
        {
            return Fixed(kCharacters);
        }
        if (index != 0)
        {
            return Messages();
        }
        return FirstEntry();
    }

    [[nodiscard]] bool FirstEntry() const
    {
        if (path == "BIN/ETC/STATUS.EMI")
        {
            return Fixed(kCharacters);
        }
        if (path == "BIN/ETC/SHOP.EMI")
        {
            return Fixed(kSaveTitle, TextForm::SaveTitle);
        }
        if (path == "BIN/SCENARIO/SCENA17.EMI")
        {
            return Credits();
        }
        if (path == "BIN/ETC/GAME.EMI")
        {
            for (auto fields : kNames)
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
}

std::string TextArchivePrefix(std::string_view path)
{
    std::string id = std::format("slus-00422.{}.", path);
    for (auto& c : id)
    {
        if (c == '/')
        {
            c = '.';
        }
        else if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return id;
}

bool ReadTextArchive(std::string_view path, std::span<const std::uint8_t> bytes,
                     std::vector<DiscTextTable>& tables)
{
    tables.clear();
    std::vector<EmiTocEntry> toc;
    if (!ParseEmiToc(bytes, toc))
    {
        return false;
    }
    for (std::size_t i = 0; i < toc.size(); ++i)
    {
        const auto& row = toc[i];
        const Entry entry{path, i, row, bytes.subspan(row.data_offset, row.size), tables};
        if (!entry.Collect())
        {
            tables.clear();
            return false;
        }
    }
    return true;
}
}
