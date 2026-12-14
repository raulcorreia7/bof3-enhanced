#pragma once

#include "console/cdrom/disc.h"

#include "runtime/game.h"

#include <cstddef>
#include <cstdint>

namespace game
{
[[nodiscard]] bool HasText(const machine::TextOutput& output);
void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog, machine::TextOutput* output);
void TextTransfer(std::uint32_t base, std::uint32_t size, std::size_t file, std::size_t entry);
}
