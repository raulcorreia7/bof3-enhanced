#pragma once

#include "sdk/runtime/save_codec.h"

#include <cstdint>
#include <span>

namespace bof3
{

inline constexpr std::uint32_t kPayloadOffset = 0x200U;
inline constexpr std::uint32_t kPayloadLength = 0x10B0U;
inline constexpr std::uint32_t kChecksumOffset = 0x270U;

[[nodiscard]] std::uint16_t ComputeSaveChecksum(std::span<const std::uint8_t> block);
[[nodiscard]] bool VerifySaveChecksum(std::span<const std::uint8_t> block);
void UpdateSaveChecksum(std::span<std::uint8_t> block);

[[nodiscard]] const runtime::SaveSlotCodecApi& SaveSlotCodec() noexcept;

}
