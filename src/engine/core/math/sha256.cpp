#include "engine/core/math/sha256.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wunused-function"
  #pragma GCC diagnostic ignored "-Wmissing-field-initializers"
  #pragma GCC diagnostic ignored "-Wunused-parameter"
  #if !defined(__clang__)
    #pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
  #endif
#endif

// NOLINTBEGIN(bugprone-reserved-identifier)
#ifndef __clang_analyzer__
  #define WUFFS_IMPLEMENTATION
#endif
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__BASE
#define WUFFS_CONFIG__MODULE__SHA256
#include <wuffs-v0.4.c> // NOLINT(bugprone-suspicious-include)
// NOLINTEND(bugprone-reserved-identifier)

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif

namespace core::hash
{
namespace
{

constexpr std::array<char, 512U> kHexPairs = []
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    constexpr std::size_t kByteCount = 256U;
    constexpr unsigned kHighNibbleShift = 4U;
    constexpr std::size_t kLowNibbleMask = 0x0FU;
    std::array<char, 512U> table{};
    for (std::size_t i = 0U; i < kByteCount; ++i)
    {
        table[i * 2U] = kDigits[i >> kHighNibbleShift];
        table[(i * 2U) + 1U] = kDigits[i & kLowNibbleMask];
    }
    return table;
}();

[[nodiscard]] std::span<const std::uint8_t> AsU8(std::span<const std::byte> data) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()};
}

[[nodiscard]] std::span<const std::uint8_t> AsU8(std::string_view text) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

[[nodiscard]] bool InitHasher(wuffs_sha256__hasher& hasher) noexcept
{
    const wuffs_base__status status = wuffs_sha256__hasher__initialize(
        &hasher, sizeof(hasher), WUFFS_VERSION, WUFFS_INITIALIZE__DEFAULT_OPTIONS);
    if (!wuffs_base__status__is_ok(&status))
    {
        return false;
    }
    // Wuffs lazily seeds the initial SHA-256 state on the first update call.
    (void)wuffs_sha256__hasher__update(&hasher, wuffs_base__make_slice_u8(nullptr, 0U));
    return true;
}

void ExtractDigest(const wuffs_base__bitvec256& bv, Sha256Digest& digest) noexcept
{
    constexpr std::size_t kWords = 4U;
    constexpr std::size_t kBytesPerWord = 8U;
    constexpr unsigned kBitsPerByte = 8U;
    // Wuffs bitvec256 stores the 256-bit digest in little-endian u64 word order.
    for (std::size_t i = 0U; i < kWords; ++i)
    {
        const std::uint64_t word = bv.elements_u64[(kWords - 1U) - i];
        for (std::size_t b = 0U; b < kBytesPerWord; ++b)
        {
            const auto shift = static_cast<unsigned>(((kBytesPerWord - 1U) - b) * kBitsPerByte);
            digest[(i * kBytesPerWord) + b] = static_cast<std::uint8_t>(word >> shift);
        }
    }
}

} // namespace

struct Sha256::Impl
{
    wuffs_sha256__hasher hasher{};
};

Sha256::Sha256() noexcept : m_impl(new (std::nothrow) Impl())
{
    if (!m_impl)
    {
        return;
    }
    m_ok = InitHasher(m_impl->hasher);
}

Sha256::~Sha256() noexcept = default;
Sha256::Sha256(Sha256&&) noexcept = default;
Sha256& Sha256::operator=(Sha256&&) noexcept = default;

void Sha256::Update(std::span<const std::uint8_t> data) noexcept
{
    if (!m_ok || m_finalized || !m_impl || data.empty())
    {
        return;
    }
    (void)wuffs_sha256__hasher__update(
        &m_impl->hasher,
        wuffs_base__make_slice_u8(const_cast<std::uint8_t*>(data.data()), data.size()));
}

void Sha256::Update(std::span<const std::byte> data) noexcept
{
    Update(AsU8(data));
}

void Sha256::Update(std::string_view text) noexcept
{
    Update(AsU8(text));
}

std::optional<Sha256Digest> Sha256::Finalize() noexcept
{
    if (!m_ok || m_finalized || !m_impl)
    {
        return std::nullopt;
    }
    m_finalized = true;
    Sha256Digest digest{};
    const wuffs_base__bitvec256 bv = wuffs_sha256__hasher__checksum_bitvec256(&m_impl->hasher);
    ExtractDigest(bv, digest);
    return digest;
}

std::string Sha256::FinalizeHex()
{
    const auto digest = Finalize();
    return digest ? FormatHex(*digest) : std::string{};
}

std::optional<Sha256Digest> Sha256::Digest(std::span<const std::uint8_t> data) noexcept
{
    wuffs_sha256__hasher hasher{};
    if (!InitHasher(hasher))
    {
        return std::nullopt;
    }
    if (!data.empty())
    {
        (void)wuffs_sha256__hasher__update(
            &hasher,
            wuffs_base__make_slice_u8(const_cast<std::uint8_t*>(data.data()), data.size()));
    }
    Sha256Digest digest{};
    const wuffs_base__bitvec256 bv = wuffs_sha256__hasher__checksum_bitvec256(&hasher);
    ExtractDigest(bv, digest);
    return digest;
}

std::optional<Sha256Digest> Sha256::Digest(std::span<const std::byte> data) noexcept
{
    return Digest(AsU8(data));
}

std::optional<Sha256Digest> Sha256::Digest(std::string_view text) noexcept
{
    return Digest(AsU8(text));
}

std::string Sha256::Hex(std::span<const std::uint8_t> data)
{
    const auto digest = Digest(data);
    return digest ? FormatHex(*digest) : std::string{};
}

std::string Sha256::Hex(std::span<const std::byte> data)
{
    return Hex(AsU8(data));
}

std::string Sha256::Hex(std::string_view text)
{
    return Hex(AsU8(text));
}

std::string Sha256::FormatHex(const Sha256Digest& digest)
{
    std::string out(kSha256HexChars, '\0');
    char* dst = out.data();
    for (const std::uint8_t byte : digest)
    {
        const std::size_t idx = static_cast<std::size_t>(byte) * 2U;
        dst[0] = kHexPairs[idx];
        dst[1] = kHexPairs[idx + 1U];
        dst += 2U;
    }
    return out;
}

std::string_view Sha256::BackendName() noexcept
{
    return "wuffs";
}

} // namespace core::hash
