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
[[nodiscard]] std::string TextArchivePrefix(std::string_view path);

struct DiscTextTable
{
    std::string id;
    std::size_t entry;
    TextForm form;
    TextTable slots;
};

[[nodiscard]] bool ReadTextArchive(std::string_view path, std::span<const std::uint8_t> bytes,
                                   std::vector<DiscTextTable>& tables);
}
