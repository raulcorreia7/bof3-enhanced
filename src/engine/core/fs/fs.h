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

} // namespace core::fs

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using fs::EnsureParentDir;
using fs::Exists;
using fs::IsDirectory;
using fs::IsRegularFile;
using fs::IsSafeRelativePath;
using fs::MappedFile;
using fs::OpenFile;
using fs::PathUTF8;
using fs::ReadFileBytes;
using fs::ReadTextFile;
using fs::SeekFile;
using fs::WriteFileAtomic;
using fs::WriteFilePrivateAtomic;
} // namespace core
