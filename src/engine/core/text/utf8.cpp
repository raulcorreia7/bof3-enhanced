#include "engine/core/text/utf8.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace core::string
{
namespace
{
constexpr std::uint8_t kAsciiLimit = 0x80U;
constexpr std::uint8_t kContinuationMask = 0xC0U;
constexpr std::uint8_t kContinuationTag = 0x80U;
constexpr std::uint8_t kLead2Mask = 0xE0U;
constexpr std::uint8_t kLead2Tag = 0xC0U;
constexpr std::uint8_t kLead3Mask = 0xF0U;
constexpr std::uint8_t kLead3Tag = 0xE0U;
constexpr std::uint8_t kLead4Mask = 0xF8U;
constexpr std::uint8_t kLead4Tag = 0xF0U;
constexpr std::uint8_t kPayloadMask2 = 0x1FU;
constexpr std::uint8_t kPayloadMask3 = 0x0FU;
constexpr std::uint8_t kPayloadMask4 = 0x07U;
constexpr std::uint8_t kContinuationPayloadMask = 0x3FU;
constexpr std::size_t kTwoByteLen = 2U;
constexpr std::size_t kThreeByteLen = 3U;
constexpr std::size_t kFourByteLen = 4U;
constexpr std::size_t kMaxContinuationWalk = 3U;
constexpr unsigned kShift1 = 6U;
constexpr unsigned kShift2 = 12U;
constexpr unsigned kShift3 = 18U;
constexpr char32_t kTwoByteMin = 0x80U;
constexpr char32_t kThreeByteMin = 0x800U;
constexpr char32_t kSurrogateMin = 0xD800U;
constexpr char32_t kSurrogateMax = 0xDFFFU;
constexpr char32_t kFourByteMin = 0x10000U;
constexpr char32_t kMaxCodepoint = 0x10FFFFU;

[[nodiscard]] bool IsContinuation(std::uint8_t byte) noexcept
{
    return (byte & kContinuationMask) == kContinuationTag;
}

[[nodiscard]] bool DecodeTwoByte(std::string_view text, std::size_t pos, char32_t& out) noexcept
{
    const auto b0 = static_cast<std::uint8_t>(text[pos]);
    const auto b1 = static_cast<std::uint8_t>(text[pos + 1U]);
    if (!IsContinuation(b1))
    {
        return false;
    }
    const char32_t cp = (static_cast<char32_t>(b0 & kPayloadMask2) << kShift1) |
                        static_cast<char32_t>(b1 & kContinuationPayloadMask);
    if (cp < kTwoByteMin)
    {
        return false;
    }
    out = cp;
    return true;
}

[[nodiscard]] bool DecodeThreeByte(std::string_view text, std::size_t pos, char32_t& out) noexcept
{
    const auto b0 = static_cast<std::uint8_t>(text[pos]);
    const auto b1 = static_cast<std::uint8_t>(text[pos + 1U]);
    const auto b2 = static_cast<std::uint8_t>(text[pos + 2U]);
    if (!IsContinuation(b1) || !IsContinuation(b2))
    {
        return false;
    }
    const char32_t cp = (static_cast<char32_t>(b0 & kPayloadMask3) << kShift2) |
                        (static_cast<char32_t>(b1 & kContinuationPayloadMask) << kShift1) |
                        static_cast<char32_t>(b2 & kContinuationPayloadMask);
    if (cp < kThreeByteMin || (cp >= kSurrogateMin && cp <= kSurrogateMax))
    {
        return false;
    }
    out = cp;
    return true;
}

[[nodiscard]] bool DecodeFourByte(std::string_view text, std::size_t pos, char32_t& out) noexcept
{
    const auto b0 = static_cast<std::uint8_t>(text[pos]);
    const auto b1 = static_cast<std::uint8_t>(text[pos + 1U]);
    const auto b2 = static_cast<std::uint8_t>(text[pos + 2U]);
    const auto b3 = static_cast<std::uint8_t>(text[pos + 3U]);
    if (!IsContinuation(b1) || !IsContinuation(b2) || !IsContinuation(b3))
    {
        return false;
    }
    const char32_t cp = (static_cast<char32_t>(b0 & kPayloadMask4) << kShift3) |
                        (static_cast<char32_t>(b1 & kContinuationPayloadMask) << kShift2) |
                        (static_cast<char32_t>(b2 & kContinuationPayloadMask) << kShift1) |
                        static_cast<char32_t>(b3 & kContinuationPayloadMask);
    if (cp < kFourByteMin || cp > kMaxCodepoint)
    {
        return false;
    }
    out = cp;
    return true;
}
} // namespace

char32_t NextUTF8Codepoint(std::string_view text, std::size_t& pos) noexcept
{
    if (pos >= text.size())
    {
        return U'\0';
    }
    const auto b0 = static_cast<std::uint8_t>(text[pos]);
    if (b0 < kAsciiLimit)
    {
        ++pos;
        return static_cast<char32_t>(b0);
    }
    const std::size_t avail = text.size() - pos;
    char32_t cp = kReplacementCodepoint;
    if ((b0 & kLead2Mask) == kLead2Tag && avail >= kTwoByteLen && DecodeTwoByte(text, pos, cp))
    {
        pos += kTwoByteLen;
        return cp;
    }
    if ((b0 & kLead3Mask) == kLead3Tag && avail >= kThreeByteLen && DecodeThreeByte(text, pos, cp))
    {
        pos += kThreeByteLen;
        return cp;
    }
    if ((b0 & kLead4Mask) == kLead4Tag && avail >= kFourByteLen && DecodeFourByte(text, pos, cp))
    {
        pos += kFourByteLen;
        return cp;
    }
    ++pos;
    return kReplacementCodepoint;
}

void RemoveLastUTF8Codepoint(std::string_view& text) noexcept
{
    if (text.empty())
    {
        return;
    }
    std::size_t idx = text.size() - 1U;
    std::size_t walked = 0U;
    while (idx > 0U && walked < kMaxContinuationWalk &&
           IsContinuation(static_cast<std::uint8_t>(text[idx])))
    {
        --idx;
        ++walked;
    }
    text.remove_suffix(text.size() - idx);
}

} // namespace core::string
