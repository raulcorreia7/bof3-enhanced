#pragma once

#include "base/os/file_watcher_os.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace core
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
    struct InternalEntry
    {
        WatchEntry entry;
        NativeFileWatch native;
        std::uint64_t pending_since_ms = 0U;
        bool is_directory = false;
        bool forced = false;
    };

    std::vector<InternalEntry> m_entries;
    std::uint64_t m_next_id = 1U;
};

} // namespace core
