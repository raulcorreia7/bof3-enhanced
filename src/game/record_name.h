#pragma once

#include <cstddef>
#include <cstdint>

namespace game
{

// Decodes a fixed-width PSX record name: 0xFF is a space, printable ASCII passes
// through, and trailing spaces are trimmed.
inline void DecodeRecordName(const std::uint8_t* src, std::size_t max_in, char* dst,
                             std::size_t dst_cap)
{
    constexpr std::uint8_t kSpaceByte = 0xFFU;
    constexpr std::uint8_t kPrintableMin = 0x20U;
    constexpr std::uint8_t kPrintableMax = 0x7EU;
    if (dst_cap == 0)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    std::size_t out_len = 0;
    for (std::size_t i = 0; i < max_in && out_len + 1 < dst_cap; ++i)
    {
        const std::uint8_t ch = src[i];
        if (ch == 0)
        {
            break;
        }
        if (ch == kSpaceByte)
        {
            dst[out_len++] = ' ';
        }
        else if (ch >= kPrintableMin && ch <= kPrintableMax)
        {
            dst[out_len++] = static_cast<char>(ch);
        }
    }
    while (out_len > 0 && dst[out_len - 1] == ' ')
    {
        --out_len;
    }
    dst[out_len] = '\0';
}

} // namespace game
