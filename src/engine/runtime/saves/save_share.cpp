#include "engine/runtime/saves/save_share.h"

#include "engine/core/math/endian.h"
#include "psx/memcard/memcard.h"

#include <algorithm>
#include <array>
#include <zlib.h>
#include <zstd.h>

namespace runtime
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
constexpr std::string_view kPrefix = "BOF3S1:";
constexpr std::string_view kAlphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr std::size_t kHeader = 16;
constexpr int kCompressionLevel = 19;
constexpr std::array<std::uint8_t, 5> kSignature = {'B', '3', 'S', 'V', 1};

constexpr std::size_t kBundleHeader = 4;
constexpr std::size_t kCardHeader = 8;
constexpr std::size_t kCardRecord = kCardHeader + psx::kMemCardSize;

std::optional<SaveParts> SplitBundle(View bytes)
{
    if (bytes.size() < kBundleHeader)
    {
        return std::nullopt;
    }
    // Reading the three reserved zero bytes with each value rejects nonzero padding.
    const auto count = core::endian::ReadLe32(bytes.data());
    if (count == 0 || count > kMaxShareCards || bytes.size() != kBundleHeader + count * kCardRecord)
    {
        return std::nullopt;
    }
    bytes = bytes.subspan(kBundleHeader);
    SaveParts parts{};
    while (!bytes.empty())
    {
        const auto index = core::endian::ReadLe32(bytes.data());
        const auto card = bytes.subspan(kCardHeader, psx::kMemCardSize);
        if (index >= parts.size() || !parts[index].empty() ||
            core::endian::ReadLe32(bytes.data() + 4) != card.size() || !psx::IsMemCardImage(card))
        {
            return std::nullopt;
        }
        parts[index] = card;
        bytes = bytes.subspan(kCardRecord);
    }
    return parts;
}
}

ShareText EncodeCardBundle(std::span<const Bytes> cards)
{
    if (cards.empty() || cards.size() > kMaxShareCards)
    {
        return std::unexpected("Select one to eight cards");
    }
    Bytes bundle(kBundleHeader);
    bundle.reserve(kBundleHeader + cards.size() * kCardRecord);
    bundle.front() = static_cast<std::uint8_t>(cards.size());
    for (std::size_t i = 0; i < cards.size(); ++i)
    {
        const auto& card = cards[i];
        if (!psx::IsMemCardImage(card))
        {
            return std::unexpected("Invalid memory card");
        }
        const auto offset = bundle.size();
        bundle.resize(offset + kCardHeader);
        bundle[offset] = static_cast<std::uint8_t>(i);
        core::endian::WriteLe32(bundle.data() + offset + 4, psx::kMemCardSize);
        bundle.append_range(card);
    }
    return EncodeSaveString(SaveShareKind::Bundle, bundle);
}

std::optional<SaveParts> SplitSavePayload(SaveShareKind kind, View raw)
{
    if (raw.empty() || raw.size() > kMaxShareBytes - kHeader)
    {
        return std::nullopt;
    }
    switch (kind)
    {
    case SaveShareKind::Card:
        if (!psx::IsMemCardImage(raw))
        {
            return std::nullopt;
        }
        break;
    case SaveShareKind::Slot:
        if (raw.size() != psx::kMemCardBlockSize &&
            raw.size() != psx::kMemCardBlockSize + psx::kMemCardFrameSize)
        {
            return std::nullopt;
        }
        break;
    case SaveShareKind::State:
        break;
    case SaveShareKind::Bundle:
        return SplitBundle(raw);
    default:
        return std::nullopt;
    }
    return SaveParts{raw};
}

namespace
{
std::string EncodeText(View bytes)
{
    std::string text(kPrefix);
    text.reserve(text.size() + (bytes.size() * 8 + 5) / 6);
    unsigned bits = 0, pending = 0;
    for (auto byte : bytes)
    {
        bits = (bits << 8) | byte;
        pending += 8;
        while (pending >= 6)
        {
            pending -= 6;
            text.push_back(kAlphabet[(bits >> pending) & 63U]);
        }
    }
    if (pending != 0)
    {
        text.push_back(kAlphabet[(bits << (6 - pending)) & 63U]);
    }
    return text;
}

std::expected<Bytes, std::string> DecodeText(std::string_view text)
{
    if (text.size() > kMaxShareText)
    {
        return std::unexpected("Save text too large");
    }
    Bytes bytes;
    bytes.reserve(text.size() * 3 / 4);
    unsigned bits = 0, pending = 0;
    auto prefix = kPrefix;
    for (char ch : text)
    {
        if (ch == ' ' || (ch >= '\t' && ch <= '\r'))
        {
            continue;
        }
        if (!prefix.empty())
        {
            if (ch != prefix.front())
            {
                return std::unexpected("Expected BOF3S1: save string");
            }
            prefix.remove_prefix(1);
            continue;
        }
        const auto digit = kAlphabet.find(ch);
        if (digit == std::string_view::npos)
        {
            return std::unexpected("Invalid base64url character");
        }
        bits = (bits << 6) | static_cast<unsigned>(digit);
        pending += 6;
        if (pending >= 8)
        {
            pending -= 8;
            bytes.push_back(static_cast<std::uint8_t>(bits >> pending));
        }
    }
    if (bytes.empty() || pending == 6 || (bits & ((1U << pending) - 1U)) != 0)
    {
        return std::unexpected("Incomplete base64url save");
    }
    return bytes;
}
}

ShareText EncodeSaveString(SaveShareKind kind, View raw)
{
    if (!SplitSavePayload(kind, raw))
    {
        return std::unexpected("Invalid save type or size");
    }
    Bytes frame(kHeader + raw.size());
    std::ranges::copy(kSignature, frame.begin());
    frame[5] = static_cast<std::uint8_t>(kind);
    core::endian::WriteLe32(frame.data() + 8, static_cast<std::uint32_t>(raw.size()));
    core::endian::WriteLe32(frame.data() + 12,
                            static_cast<std::uint32_t>(crc32_z(0, raw.data(), raw.size())));
    std::ranges::copy(raw, frame.begin() + kHeader);
    Bytes compressed(ZSTD_compressBound(frame.size()));
    const auto size = ZSTD_compress(compressed.data(), compressed.size(), frame.data(),
                                    frame.size(), kCompressionLevel);
    if (ZSTD_isError(size))
    {
        return std::unexpected("Save compression failed");
    }
    return EncodeText(View(compressed).first(size));
}

ShareData DecodeSaveString(std::string_view input)
{
    auto packed = DecodeText(input);
    if (!packed)
    {
        return std::unexpected(packed.error());
    }
    const auto size = ZSTD_getFrameContentSize(packed->data(), packed->size());
    if (size < kHeader || size > kMaxShareBytes ||
        ZSTD_findFrameCompressedSize(packed->data(), packed->size()) != packed->size())
    {
        return std::unexpected("Invalid or oversized save frame");
    }
    Bytes frame(static_cast<std::size_t>(size));
    if (ZSTD_decompress(frame.data(), frame.size(), packed->data(), packed->size()) != size)
    {
        return std::unexpected("Corrupt save frame");
    }
    if (!std::ranges::starts_with(frame, kSignature) || frame[6] != 0 || frame[7] != 0)
    {
        return std::unexpected("Unsupported save header");
    }
    const auto kind = static_cast<SaveShareKind>(frame[5]);
    auto raw = View(frame).subspan(kHeader);
    if (core::endian::ReadLe32(frame.data() + 8) != raw.size() || !SplitSavePayload(kind, raw))
    {
        return std::unexpected("Invalid save type or size");
    }
    if (core::endian::ReadLe32(frame.data() + 12) != crc32_z(0, raw.data(), raw.size()))
    {
        return std::unexpected("Save checksum mismatch");
    }
    frame.erase(frame.begin(), frame.begin() + kHeader);
    return DecodedSaveShare{kind, std::move(frame)};
}
}
