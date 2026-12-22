#pragma once

#include "console/cdrom/disc.h"

#include "runtime/game.h"

#include <cstdarg>
#include <cstddef>
#include <cstdint>

namespace game
{
class TextPresentation;

[[nodiscard]] bool HasText(const machine::TextOutput& output);
void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog, machine::TextOutput* output);
void TextTransfer(std::uint32_t base, std::uint32_t size, std::size_t file, std::size_t entry);
[[nodiscard]] bool TryDispatchTextValue(TextPresentation* presentation, int id,
                                        std::int64_t fallback, std::va_list args,
                                        std::int64_t& out);
[[nodiscard]] bool TryDispatchTextEvent(TextPresentation* presentation, int id, std::va_list args,
                                        int& out);
}
