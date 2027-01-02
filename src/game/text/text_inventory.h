#pragma once

#include "game/text/text_codec.h"
#include "game/text/text_table.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bof3
{

inline constexpr std::string_view kDefaultTextRegionSerial = "SLUS-00422";
inline constexpr std::size_t kGameNameBytes = 12U;

struct FixedFieldLayout
{
    std::string_view id;
    std::size_t offset = 0U;
    std::size_t count = 0U;
    std::size_t stride = 0U;
    std::size_t width = 0U;
};

struct CreditsLayout
{
    std::string_view archive_path;
    std::size_t entry = 0U;
    std::size_t start_offset = 0U;
    std::size_t end_offset = 0U;
};

struct RegionTextLayout
{
    std::string_view serial;
    std::string_view key_prefix;
    std::string_view game_archive;
    std::span<const FixedFieldLayout> game_name_tables;
    std::string_view start_archive;
    std::size_t start_character_entry = 0U;
    std::string_view status_archive;
    FixedFieldLayout characters{};
    FixedFieldLayout enemies{};
    std::string_view shop_archive;
    FixedFieldLayout save_title{};
    CreditsLayout credits{};
    std::uint32_t area_load_arg = 0U;
    std::uint32_t shared_load_arg = 0U;
    std::uint32_t encounter_load_arg = 0U;
};

// Returns the verified text layout descriptor for `serial`, or nullptr for unconfigured regions.
[[nodiscard]] const RegionTextLayout* FindRegionTextLayout(std::string_view serial) noexcept;

[[nodiscard]] std::string TextArchivePrefix(std::string_view path,
                                            std::string_view serial = kDefaultTextRegionSerial);

struct DiscTextTable
{
    std::string id;
    std::size_t entry;
    TextForm form;
    TextTable slots;
};

[[nodiscard]] bool ReadTextArchive(std::string_view path, std::span<const std::uint8_t> bytes,
                                   std::vector<DiscTextTable>& tables,
                                   std::string_view serial = kDefaultTextRegionSerial);

} // namespace bof3
