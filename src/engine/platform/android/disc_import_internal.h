#pragma once

#include "engine/platform/android/disc_import_abi.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform
{

struct RedumpTrackSpec
{
    std::string_view name;
    std::uint64_t size;
    std::string_view sha1_hex;
};

[[nodiscard]] std::span<const RedumpTrackSpec> DefaultRedumpTracks() noexcept;

class ScopedRedumpTracksForTest
{
public:
    explicit ScopedRedumpTracksForTest(std::span<const RedumpTrackSpec> tracks) noexcept;
    ~ScopedRedumpTracksForTest() noexcept;

    ScopedRedumpTracksForTest(const ScopedRedumpTracksForTest&) = delete;
    ScopedRedumpTracksForTest& operator=(const ScopedRedumpTracksForTest&) = delete;
    ScopedRedumpTracksForTest(ScopedRedumpTracksForTest&&) = delete;
    ScopedRedumpTracksForTest& operator=(ScopedRedumpTracksForTest&&) = delete;

private:
    std::span<const RedumpTrackSpec> m_previous;
};

namespace detail
{

inline constexpr std::size_t kCopyBufferBytes = 128UZ * 1024UZ;
inline constexpr std::uint64_t kProgressStepBytes = 512ULL * 1024ULL;

struct ProgressCtx
{
    AndroidDiscProgressFn on_progress = nullptr;
    AndroidDiscCancelFn is_cancelled = nullptr;
    void* user = nullptr;

    [[nodiscard]] bool Cancelled() const noexcept
    {
        return is_cancelled != nullptr && is_cancelled(user) != 0;
    }

    void Report(int32_t track_idx, int32_t track_count, const std::string& label,
                std::uint64_t done, std::uint64_t total) const noexcept
    {
        if (on_progress == nullptr)
        {
            return;
        }
        on_progress(track_idx, track_count, label.c_str(), static_cast<int64_t>(done),
                    static_cast<int64_t>(total), user);
    }
};

struct ErrorOut
{
    int32_t code = ANDROID_DISC_OK;
    std::string message;

    void Fail(std::string msg, int32_t err_code = ANDROID_DISC_ERR)
    {
        code = err_code;
        message = std::move(msg);
    }
};

class FdGuard
{
public:
    FdGuard() noexcept = default;

    FdGuard(int fd, bool owns) noexcept : m_fd(fd), m_owns(owns && fd >= 0) {}

    ~FdGuard() noexcept { Reset(); }

    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;

    FdGuard(FdGuard&& other) noexcept : m_fd(other.m_fd), m_owns(other.m_owns)
    {
        other.m_fd = -1;
        other.m_owns = false;
    }

    FdGuard& operator=(FdGuard&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_fd = other.m_fd;
            m_owns = other.m_owns;
            other.m_fd = -1;
            other.m_owns = false;
        }
        return *this;
    }

    [[nodiscard]] int Get() const noexcept { return m_fd; }

    void Reset() noexcept;

private:
    int m_fd = -1;
    bool m_owns = false;
};

struct OwnedEntry
{
    std::string name;
    std::string parent_id;
    int32_t depth = 0;
    FdGuard fd;
};

struct RedumpScan
{
    int32_t present = 0;
    int32_t exact = 0;
    std::uint64_t bytes = 0ULL;
};

[[nodiscard]] std::span<const RedumpTrackSpec> ActiveRedumpTracks() noexcept;
[[nodiscard]] std::uint64_t ExpectedRedumpBytes() noexcept;
[[nodiscard]] bool CheckCancelled(const ProgressCtx& progress, ErrorOut& err);
[[nodiscard]] bool WriteAllBytes(std::ofstream& out, const char* data, std::size_t count);
[[nodiscard]] bool IsCueFile(std::string_view name) noexcept;
[[nodiscard]] bool IsZipFile(std::string_view name) noexcept;
[[nodiscard]] bool HasDrivePrefix(std::string_view normalized) noexcept;
[[nodiscard]] std::string ReplaceBackslashes(std::string_view raw);
[[nodiscard]] std::optional<std::filesystem::path>
FindPrimaryDiscFile(const std::filesystem::path& dir);
[[nodiscard]] RedumpScan ScanRedumpTracks(const std::filesystem::path& dir);
[[nodiscard]] bool CollectCustomCueFiles(const std::filesystem::path& dir,
                                         const std::filesystem::path& cue_path,
                                         std::vector<std::filesystem::path>& files,
                                         std::uint64_t& total, ErrorOut& err);

[[nodiscard]] bool VerifyFdAgainstTrack(const RedumpTrackSpec& track, int fd, std::ofstream* output,
                                        int32_t track_idx, int32_t track_count,
                                        std::uint64_t base_done, std::uint64_t total_bytes,
                                        const ProgressCtx& progress, ErrorOut& err);

[[nodiscard]] bool ExtractZipArchiveToDir(int zip_fd, const std::filesystem::path& extract_canon,
                                          std::vector<OwnedEntry>& extracted,
                                          const ProgressCtx& progress, ErrorOut& err);

[[nodiscard]] bool VerifyInstalledDir(const std::filesystem::path& dir, const ProgressCtx& progress,
                                      ErrorOut& err);

} // namespace detail

} // namespace platform
