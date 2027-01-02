#pragma once

#include "game/text_presentation.h"

#include "psx/cdrom/disc.h"
#include "sdk/runtime/game.h"

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bof3
{
[[nodiscard]] TextNameRows NativeTextNames(std::string_view table);

[[nodiscard]] bool HasText(const runtime::TextOutputApi* output) noexcept;
using TextFrameDecoder = void (*)(psx::IDiscSource&, TextWindowFrames&);
void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog,
                 const runtime::TextOutputApi* output, TextFrameDecoder frames = nullptr) noexcept;
void RefreshTextRevision(std::uint64_t content_revision,
                         const runtime::TextOutputApi* output) noexcept;
[[nodiscard]] std::uint64_t ActiveTextContentRevision() noexcept;
void TextTransfer(std::uint32_t base, std::uint32_t size, std::size_t file, std::size_t entry,
                  TextNameSource names = nullptr);
[[nodiscard]] bool TryDispatchTextValue(TextPresentation* presentation, int id,
                                        std::int64_t fallback, std::va_list args,
                                        std::int64_t& out);
[[nodiscard]] bool TryDispatchTextEvent(TextPresentation* presentation, int id, std::va_list args,
                                        int& out);
} // namespace bof3
