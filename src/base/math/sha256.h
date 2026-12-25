#pragma once

// Shared SHA-256 one-shot and streaming hashing API.
// Backend headers (Windows CNG, CommonCrypto, OpenSSL EVP, or picosha2 fallback)
// stay strictly inside sha256.cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace core
{

inline constexpr std::size_t kSha256DigestBytes = 32U;
inline constexpr std::size_t kSha256HexChars = 64U;
using Sha256Digest = std::array<std::uint8_t, kSha256DigestBytes>;

class Sha256
{
public:
    Sha256() noexcept;
    ~Sha256() noexcept;
    Sha256(Sha256&&) noexcept;
    Sha256& operator=(Sha256&&) noexcept;
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void Update(std::span<const std::uint8_t> data) noexcept;
    void Update(std::span<const std::byte> data) noexcept;
    void Update(std::string_view text) noexcept;

    [[nodiscard]] bool Ok() const noexcept { return m_ok; }

    [[nodiscard]] std::optional<Sha256Digest> Finalize() noexcept;
    [[nodiscard]] std::string FinalizeHex();

    [[nodiscard]] static std::optional<Sha256Digest>
    Digest(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] static std::optional<Sha256Digest>
    Digest(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static std::optional<Sha256Digest> Digest(std::string_view text) noexcept;

    [[nodiscard]] static std::string Hex(std::span<const std::uint8_t> data);
    [[nodiscard]] static std::string Hex(std::span<const std::byte> data);
    [[nodiscard]] static std::string Hex(std::string_view text);

    [[nodiscard]] static std::string FormatHex(const Sha256Digest& digest);
    [[nodiscard]] static std::string_view BackendName() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    bool m_ok = false;
    bool m_finalized = false;
};

} // namespace core
