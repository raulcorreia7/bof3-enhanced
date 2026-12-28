#pragma once

#include <cstddef>
#include <cstdint>

namespace psx
{

inline constexpr std::uint32_t kDecimalBase = 10;
inline constexpr unsigned kBcdHighShift = 4U;
inline constexpr std::uint32_t kBcdLowMask = 0x0FU;

// Canonical CD-ROM Mode-2 / XA sector layout constants shared across console/cdrom.
inline constexpr std::uint32_t kFramesPerSecond = 75U;
inline constexpr std::uint32_t kSecondsPerMinute = 60U;
inline constexpr std::uint8_t kMode2 = 2U;
inline constexpr std::size_t kXaFileOffset = 16U;
inline constexpr std::size_t kXaChannelOffset = 17U;
inline constexpr std::size_t kXaSubmodeOffset = 18U;
inline constexpr std::size_t kXaUserOffset = 24U;
inline constexpr std::uint8_t kXaSubmodeAudio = 0x04U;

[[nodiscard]] inline constexpr std::uint8_t ToBcd(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value / kDecimalBase) << kBcdHighShift) |
                                     (value % kDecimalBase));
}

[[nodiscard]] inline constexpr std::uint32_t FromBcd(std::uint8_t bcd) noexcept
{
    return (static_cast<std::uint32_t>(bcd >> kBcdHighShift) * kDecimalBase) +
           static_cast<std::uint32_t>(bcd & kBcdLowMask);
}

}
