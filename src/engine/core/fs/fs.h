#pragma once

#include "engine/core/memory/raii.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::fs
{

class MappedFile
{
public:
    MappedFile() noexcept = default;
    ~MappedFile() noexcept;

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    [[nodiscard]] static MappedFile Open(const std::filesystem::path& file_path,
                                         bool sequential = false) noexcept;

    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return m_data != nullptr; }

    [[nodiscard]] const std::uint8_t* Data() const noexcept { return m_data; }

    [[nodiscard]] std::size_t Size() const noexcept { return m_size; }

    [[nodiscard]] std::span<const std::uint8_t> Bytes() const noexcept { return {m_data, m_size}; }

private:
    const std::uint8_t* m_data = nullptr;
    std::size_t m_size = 0U;
    void* m_os_handle = nullptr;
};

[[nodiscard]] memory::UniqueFile OpenFile(const std::filesystem::path& file_path, const char* mode);
[[nodiscard]] bool SeekFile(std::FILE* file, std::int64_t offset);

[[nodiscard]] bool Exists(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool IsRegularFile(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool IsDirectory(const std::filesystem::path& path) noexcept;

[[nodiscard]] bool EnsureParentDir(const std::filesystem::path& file_path,
                                   std::string* error_out = nullptr);
[[nodiscard]] std::string PathUTF8(const std::filesystem::path& path);
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
ReadFileBytes(const std::filesystem::path& file_path, std::string* error_out = nullptr,
              std::size_t max_bytes = 0U);
[[nodiscard]] std::optional<std::string> ReadTextFile(const std::filesystem::path& file_path,
                                                      std::string* error_out = nullptr,
                                                      std::size_t max_bytes = 0U);
[[nodiscard]] bool WriteFileAtomic(const std::filesystem::path& file_path,
                                   std::span<const std::uint8_t> data,
                                   std::string* error_out = nullptr);
[[nodiscard]] bool WriteFilePrivateAtomic(const std::filesystem::path& file_path,
                                          std::span<const std::uint8_t> data,
                                          std::string* error_out = nullptr);
[[nodiscard]] bool IsSafeRelativePath(std::string_view path, std::size_t max_chars = 0U) noexcept;

inline constexpr std::string_view kPackExtension = ".zip";
inline constexpr std::string_view kLegacyPackExtension = ".pk4";

namespace detail
{
[[nodiscard]] constexpr char LowerPackAscii(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] constexpr bool EqualsPackAsciiIgnoreCase(std::string_view lhs,
                                                       std::string_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        if (LowerPackAscii(lhs[i]) != LowerPackAscii(rhs[i]))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool EndsWithPackAsciiIgnoreCase(std::string_view text,
                                                         std::string_view suffix) noexcept
{
    return text.size() >= suffix.size() &&
           EqualsPackAsciiIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}
} // namespace detail

[[nodiscard]] constexpr bool IsPrimaryPackExtension(std::string_view ext) noexcept
{
    return detail::EqualsPackAsciiIgnoreCase(ext, kPackExtension);
}

[[nodiscard]] constexpr bool IsPackExtension(std::string_view ext) noexcept
{
    return detail::EqualsPackAsciiIgnoreCase(ext, kPackExtension) ||
           detail::EqualsPackAsciiIgnoreCase(ext, kLegacyPackExtension);
}

[[nodiscard]] constexpr bool HasPackSuffix(std::string_view lower_name) noexcept
{
    return detail::EndsWithPackAsciiIgnoreCase(lower_name, kPackExtension) ||
           detail::EndsWithPackAsciiIgnoreCase(lower_name, kLegacyPackExtension);
}

[[nodiscard]] inline bool IsPackFilePath(const std::filesystem::path& path)
{
    return IsPackExtension(path.extension().string());
}

} // namespace core::fs

namespace core
{
// Compat forward for untouched t3x8-reserved TUs.
using fs::OpenFile;
} // namespace core
