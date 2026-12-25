#include "base/math/sha256.h"

#include "base/memory/raii.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#if defined(BOF3_HAS_OPENSSL)
#include <openssl/evp.h>
#else
#include <picosha2.h>
#endif

namespace core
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

#if defined(BOF3_HAS_OPENSSL)
struct EvpMdCtxDeleter
{
    void operator()(EVP_MD_CTX* ctx) const noexcept
    {
        if (ctx != nullptr)
        {
            EVP_MD_CTX_free(ctx);
        }
    }
};

using UniqueEvpMdCtx = core::memory::UniqueHandle<EVP_MD_CTX, EvpMdCtxDeleter>;
#endif

} // namespace

struct Sha256::Impl
{
#if defined(BOF3_HAS_OPENSSL)
    UniqueEvpMdCtx ctx;
#else
    picosha2::hash256_one_by_one hasher;
#endif
};

Sha256::Sha256() noexcept : m_impl(new (std::nothrow) Impl())
{
    if (!m_impl)
    {
        return;
    }
#if defined(BOF3_HAS_OPENSSL)
    m_impl->ctx.reset(EVP_MD_CTX_new());
    if (!m_impl->ctx)
    {
        return;
    }
    m_ok = EVP_DigestInit_ex(m_impl->ctx.get(), EVP_sha256(), nullptr) == 1;
#else
    m_ok = true;
#endif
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
#if defined(BOF3_HAS_OPENSSL)
    if (EVP_DigestUpdate(m_impl->ctx.get(), data.data(), data.size()) != 1)
    {
        m_ok = false;
    }
#else
    m_impl->hasher.process(data.data(), data.data() + data.size());
#endif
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
#if defined(BOF3_HAS_OPENSSL)
    unsigned int out_len = 0U;
    if (EVP_DigestFinal_ex(m_impl->ctx.get(), digest.data(), &out_len) != 1 ||
        out_len != kSha256DigestBytes)
    {
        m_ok = false;
        return std::nullopt;
    }
#else
    m_impl->hasher.finish();
    m_impl->hasher.get_hash_bytes(digest.begin(), digest.end());
#endif
    return digest;
}

std::string Sha256::FinalizeHex()
{
    const auto digest = Finalize();
    return digest ? FormatHex(*digest) : std::string{};
}

std::optional<Sha256Digest> Sha256::Digest(std::span<const std::uint8_t> data) noexcept
{
    Sha256Digest digest{};
#if defined(BOF3_HAS_OPENSSL)
    static constexpr std::uint8_t kEmptyByte = 0U;
    const void* ptr = data.empty() ? static_cast<const void*>(&kEmptyByte)
                                   : static_cast<const void*>(data.data());
    unsigned int out_len = 0U;
    if (EVP_Digest(ptr, data.size(), digest.data(), &out_len, EVP_sha256(), nullptr) != 1 ||
        out_len != kSha256DigestBytes)
    {
        return std::nullopt;
    }
#else
    picosha2::hash256(data.data(), data.data() + data.size(), digest.begin(), digest.end());
#endif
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
#if defined(BOF3_HAS_OPENSSL)
    return "openssl";
#else
    return "picosha2";
#endif
}

} // namespace core
