#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace core::fs
{

inline constexpr std::uint32_t kDefaultWatchDebounceMs = 150U;

struct WatchEntry
{
    std::uint64_t id = 0U;
    std::string label;
    std::filesystem::path path;
    std::vector<std::string> extensions;
    bool recursive = false;
    std::uint32_t debounce_ms = kDefaultWatchDebounceMs;
    std::uint64_t fingerprint = 0U;
    std::uint64_t change_count = 0U;
    bool pending = false;
    bool missing = false;
};

class FileWatcher
{
public:
    FileWatcher();
    ~FileWatcher();

    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;
    FileWatcher(FileWatcher&&) noexcept;
    FileWatcher& operator=(FileWatcher&&) noexcept;

    std::uint64_t AddFile(std::string label, std::filesystem::path path,
                          std::uint32_t debounce_ms = kDefaultWatchDebounceMs);

    std::uint64_t AddDirectory(std::string label, std::filesystem::path dir,
                               const std::vector<std::string>& extensions = {},
                               bool recursive = true,
                               std::uint32_t debounce_ms = kDefaultWatchDebounceMs);

    bool Remove(std::uint64_t id);

    void Clear();

    bool ForceTrigger(std::uint64_t id);

    [[nodiscard]] std::vector<std::uint64_t> Poll(std::uint64_t now_ms);

    [[nodiscard]] std::vector<WatchEntry> Snapshot() const;

    [[nodiscard]] std::size_t Count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace core::fs

namespace core
{
// Compat forwards for untouched t3x8-reserved TUs.
using fs::FileWatcher;
using fs::kDefaultWatchDebounceMs;
using fs::WatchEntry;
} // namespace core
