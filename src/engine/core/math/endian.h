#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace core::endian
{

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr T ReadInt(const std::uint8_t* bytes) noexcept
{
    if !consteval
    {
        T value = 0;
        std::memcpy(&value, bytes, sizeof(T));
        if constexpr ((std::endian::native == std::endian::little) == BigEndian)
        {
            value = std::byteswap(value);
        }
        return value;
    }
    constexpr unsigned kEndianBitsPerByte = 8U;
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
    {
        const unsigned shift =
            static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * kEndianBitsPerByte);
        value = static_cast<T>(value | (static_cast<T>(bytes[i]) << shift));
    }
    return value;
}

template <std::unsigned_integral T, bool BigEndian>
constexpr void WriteInt(std::uint8_t* out, T value) noexcept
{
    if !consteval
    {
        if constexpr ((std::endian::native == std::endian::little) == BigEndian)
        {
            value = std::byteswap(value);
        }
        std::memcpy(out, &value, sizeof(T));
        return;
    }
    constexpr unsigned kEndianBitsPerByte = 8U;
    constexpr T kEndianByteMask = 0xFFU;
    for (std::size_t i = 0; i < sizeof(T); ++i)
    {
        const unsigned shift =
            static_cast<unsigned>((BigEndian ? (sizeof(T) - 1 - i) : i) * kEndianBitsPerByte);
        out[i] = static_cast<std::uint8_t>((value >> shift) & kEndianByteMask);
    }
}

template <std::unsigned_integral T, bool BigEndian>
[[nodiscard]] constexpr std::optional<T> TryReadInt(std::span<const std::uint8_t> bytes,
                                                    std::size_t offset = 0) noexcept
{
    if (offset > bytes.size() || (bytes.size() - offset) < sizeof(T))
    {
        return std::nullopt;
    }
    return ReadInt<T, BigEndian>(bytes.data() + offset);
}

[[nodiscard]] constexpr std::uint16_t ReadLe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadLe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint64_t ReadLe64(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint64_t, false>(bytes);
}

[[nodiscard]] constexpr std::uint16_t ReadBe16(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint16_t, true>(bytes);
}

[[nodiscard]] constexpr std::uint32_t ReadBe24(const std::uint8_t* bytes) noexcept
{
    constexpr unsigned kShiftHi = 16U;
    constexpr unsigned kShiftMid = 8U;
    return (static_cast<std::uint32_t>(bytes[0]) << kShiftHi) |
           (static_cast<std::uint32_t>(bytes[1]) << kShiftMid) |
           static_cast<std::uint32_t>(bytes[2]);
}

[[nodiscard]] constexpr std::uint32_t ReadBe32(const std::uint8_t* bytes) noexcept
{
    return ReadInt<std::uint32_t, true>(bytes);
}

[[nodiscard]] constexpr std::optional<std::uint32_t>
TryReadLe32(std::span<const std::uint8_t> bytes, std::size_t offset = 0) noexcept
{
    return TryReadInt<std::uint32_t, false>(bytes, offset);
}

template <std::integral T>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
[[nodiscard]] constexpr T ReadLe(const std::uint8_t* bytes) noexcept
{
    using U = std::make_unsigned_t<T>;
    return std::bit_cast<T>(ReadInt<U, false>(bytes));
}

template <std::integral T>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
[[nodiscard]] constexpr std::optional<T> TryReadLe(std::span<const std::uint8_t> bytes,
                                                   std::size_t offset = 0) noexcept
{
    using U = std::make_unsigned_t<T>;
    const auto raw = TryReadInt<U, false>(bytes, offset);
    if (!raw)
    {
        return std::nullopt;
    }
    return std::bit_cast<T>(*raw);
}

constexpr void WriteLe16(std::uint8_t* out, std::uint16_t value) noexcept
{
    WriteInt<std::uint16_t, false>(out, value);
}

constexpr void WriteLe32(std::uint8_t* out, std::uint32_t value) noexcept
{
    WriteInt<std::uint32_t, false>(out, value);
}

constexpr void WriteLe64(std::uint8_t* out, std::uint64_t value) noexcept
{
    WriteInt<std::uint64_t, false>(out, value);
}

template <std::integral T>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
constexpr void WriteLe(std::uint8_t* out, T value) noexcept
{
    using U = std::make_unsigned_t<T>;
    WriteInt<U, false>(out, std::bit_cast<U>(value));
}

template <typename Byte>
concept ByteLike = std::same_as<std::remove_cv_t<Byte>, std::uint8_t> ||
                   std::same_as<std::remove_cv_t<Byte>, std::byte>;

template <std::integral T, ByteLike Byte = std::uint8_t>
    requires(!std::same_as<std::remove_cv_t<T>, bool>)
void AppendLe(std::vector<Byte>& out, T value)
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    WriteLe<T>(bytes.data(), value);
    if constexpr (std::same_as<Byte, std::uint8_t>)
    {
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    else
    {
        const auto* raw = reinterpret_cast<const std::byte*>(bytes.data());
        out.insert(out.end(), raw, raw + sizeof(T));
    }
}

class ByteReader
{
public:
    constexpr explicit ByteReader(std::span<const std::uint8_t> data) noexcept : m_data(data) {}

    explicit ByteReader(std::span<const std::byte> data) noexcept
        : m_data(reinterpret_cast<const std::uint8_t*>(data.data()), data.size())
    {
    }

    constexpr ByteReader(const std::uint8_t* data, std::size_t size) noexcept : m_data(data, size)
    {
    }

    [[nodiscard]] constexpr std::size_t Size() const noexcept { return m_data.size(); }

    [[nodiscard]] constexpr std::size_t Position() const noexcept { return m_pos; }

    [[nodiscard]] constexpr std::size_t Remaining() const noexcept { return m_data.size() - m_pos; }

    [[nodiscard]] constexpr bool Empty() const noexcept { return m_pos >= m_data.size(); }

    [[nodiscard]] constexpr bool Skip(std::size_t count) noexcept
    {
        if (Remaining() < count)
        {
            return false;
        }
        m_pos += count;
        return true;
    }

    template <std::integral T>
        requires(!std::same_as<std::remove_cv_t<T>, bool>)
    [[nodiscard]] constexpr bool ReadLe(T& out) noexcept
    {
        if (Remaining() < sizeof(T))
        {
            return false;
        }
        out = core::endian::ReadLe<T>(m_data.data() + m_pos);
        m_pos += sizeof(T);
        return true;
    }

    template <std::integral T>
        requires(!std::same_as<std::remove_cv_t<T>, bool>)
    [[nodiscard]] constexpr std::optional<T> ReadLe() noexcept
    {
        T value{};
        if (!ReadLe(value))
        {
            return std::nullopt;
        }
        return value;
    }

    [[nodiscard]] constexpr bool ReadF32Le(float& out) noexcept
    {
        std::uint32_t bits = 0U;
        if (!ReadLe(bits))
        {
            return false;
        }
        out = std::bit_cast<float>(bits);
        return true;
    }

    [[nodiscard]] constexpr bool ReadF64Le(double& out) noexcept
    {
        std::uint64_t bits = 0ULL;
        if (!ReadLe(bits))
        {
            return false;
        }
        out = std::bit_cast<double>(bits);
        return true;
    }

    [[nodiscard]] bool ReadBytes(void* dst, std::size_t count) noexcept
    {
        if (Remaining() < count)
        {
            return false;
        }
        if (count > 0U)
        {
            std::memcpy(dst, m_data.data() + m_pos, count);
        }
        m_pos += count;
        return true;
    }

    [[nodiscard]] constexpr std::optional<std::span<const std::uint8_t>>
    Take(std::size_t count) noexcept
    {
        if (Remaining() < count)
        {
            return std::nullopt;
        }
        const std::span<const std::uint8_t> slice = m_data.subspan(m_pos, count);
        m_pos += count;
        return slice;
    }

    [[nodiscard]] bool
    ReadStringLe32(std::string& out,
                   std::size_t max_bytes = std::numeric_limits<std::size_t>::max())
    {
        std::uint32_t len = 0U;
        if (!ReadLe(len) || static_cast<std::size_t>(len) > max_bytes)
        {
            return false;
        }
        const auto slice = Take(len);
        if (!slice)
        {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(slice->data()), slice->size());
        return true;
    }

private:
    std::span<const std::uint8_t> m_data{};
    std::size_t m_pos = 0U;
};

inline void CopyLe16ToNative(std::span<const std::uint8_t> src_le,
                             std::span<std::uint16_t> dst) noexcept
{
    const std::size_t src_count = src_le.size() / sizeof(std::uint16_t);
    const std::size_t count = src_count < dst.size() ? src_count : dst.size();
    if constexpr (std::endian::native == std::endian::little)
    {
        if (count > 0U)
        {
            std::memcpy(dst.data(), src_le.data(), count * sizeof(std::uint16_t));
        }
    }
    else
    {
        for (std::size_t i = 0U; i < count; ++i)
        {
            dst[i] = ReadLe16(src_le.data() + (i * sizeof(std::uint16_t)));
        }
    }
}

} // namespace core::endian

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using endian::AppendLe;
using endian::ByteReader;
using endian::CopyLe16ToNative;
using endian::ReadBe16;
using endian::ReadBe24;
using endian::ReadBe32;
using endian::ReadLe;
using endian::ReadLe16;
using endian::ReadLe32;
using endian::ReadLe64;
using endian::TryReadLe;
using endian::TryReadLe32;
using endian::WriteLe;
using endian::WriteLe16;
using endian::WriteLe32;
using endian::WriteLe64;
} // namespace core
