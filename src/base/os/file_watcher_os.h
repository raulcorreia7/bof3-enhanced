#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core
{

struct RawFileSignature
{
    std::string rel_path;
    std::uint64_t size = 0U;
    std::uint64_t mtime = 0U;
};

struct NativeScanResult
{
    std::vector<RawFileSignature> files;
    bool missing = true;
};

[[nodiscard]] bool MatchesWatchExtensions(std::string_view name,
                                          std::span<const std::string> extensions) noexcept;

class NativeFileWatch
{
public:
    NativeFileWatch() = default;
    ~NativeFileWatch();

    NativeFileWatch(const NativeFileWatch&) = delete;
    NativeFileWatch& operator=(const NativeFileWatch&) = delete;
    NativeFileWatch(NativeFileWatch&& other) noexcept;
    NativeFileWatch& operator=(NativeFileWatch&& other) noexcept;

    [[nodiscard]] NativeScanResult AttachAndScanFile(const std::filesystem::path& path);
    [[nodiscard]] NativeScanResult AttachAndScanDirectory(const std::filesystem::path& dir,
                                                          std::span<const std::string> extensions,
                                                          bool recursive);

    [[nodiscard]] NativeScanResult ScanFile(const std::filesystem::path& path) const;
    [[nodiscard]] NativeScanResult ScanDirectory(const std::filesystem::path& dir,
                                                 std::span<const std::string> extensions,
                                                 bool recursive) const;

    [[nodiscard]] bool CheckDirty(const std::filesystem::path& path,
                                  std::span<const std::string> extensions, bool is_directory,
                                  bool recursive, bool& needs_rewatch);

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace core
