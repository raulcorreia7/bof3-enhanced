#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

enum class ReplayState : std::uint8_t
{
    Idle = 0,
    Recording = 1,
    Replaying = 2,
    Diverged = 3,
};

[[nodiscard]] constexpr std::string_view ReplayStateName(ReplayState state) noexcept
{
    switch (state)
    {
    case ReplayState::Idle:
        return "idle";
    case ReplayState::Recording:
        return "recording";
    case ReplayState::Replaying:
        return "replaying";
    case ReplayState::Diverged:
        return "diverged";
    }
    return "unknown";
}

[[nodiscard]] constexpr bool CanTransitionReplayState(ReplayState from, ReplayState to) noexcept
{
    switch (from)
    {
    case ReplayState::Idle:
        return to == ReplayState::Idle || to == ReplayState::Recording ||
               to == ReplayState::Replaying;
    case ReplayState::Recording:
        return to == ReplayState::Idle;
    case ReplayState::Replaying:
        return to == ReplayState::Idle || to == ReplayState::Diverged;
    case ReplayState::Diverged:
        return to == ReplayState::Idle;
    }
    return false;
}
struct RoutePress;

inline constexpr int kDefaultHangTimeoutSeconds = 20;
inline constexpr std::int64_t kDefaultSnapshotIntervalFrames = 300;
inline constexpr std::int64_t kReplayTrailingFrames = 60;
inline constexpr std::uint32_t kDefaultCrashFfSpeed = 4U;

struct CrashRuntimeSettings
{
    std::uint32_t internal_res = 1U;
    bool fast_cd_load = false;
    bool vanilla = false;
    bool unthrottled = false;
    bool fast_forward_active = false;
    bool fast_forward_uncapped = false;
    std::uint32_t fast_forward_speed = kDefaultCrashFfSpeed;
    bool cheat_no_encounters = false;
    bool cheat_fast_run = false;
    int cheat_leveling_speed = 150;
    int cheat_zenny_mult = 1;
    int cheat_drop_mult = 1;
    int cheat_item_mult = 1;
    int rng_mode = 0; // runtime::RngMode: 0=original, 1=modern, 2=lucky, 3=raw_modern
};

struct CrashReporterConfig
{
    std::filesystem::path crash_root{};
    std::filesystem::path executable{};
    std::filesystem::path disc{};
    std::filesystem::path data_dir{};
    std::filesystem::path record_input_out{};
    std::string replay_rules{};
    std::filesystem::path backup_state_path{};
    std::uint64_t image_id = 0U;
    std::string source_kind{};
    std::string asset_fingerprint{};
    int hang_timeout_seconds = kDefaultHangTimeoutSeconds;
    int hang_poll_ms = 0;
    bool install_handlers = true;
    bool capture_snapshots = true;
    void (*on_hang_exit)(int status, const char* reason, void* user) = nullptr;
    void* on_hang_exit_user = nullptr;
    CrashRuntimeSettings settings{};
};

[[nodiscard]] bool SymbolizeCrashBundle(const std::filesystem::path& bundle_or_backtrace,
                                        const std::filesystem::path& binary_override,
                                        std::string* status_out = nullptr);

[[nodiscard]] std::size_t SymbolizePendingCrashBundles(const std::filesystem::path& crash_root,
                                                       std::string_view expected_build_id,
                                                       const std::filesystem::path& binary_path);

struct CrashSharePaths
{
    std::string home_dir;
    std::string user_name;
    std::string data_dir;
    std::string exe_dir;
    std::string disc_path;
    std::string crash_root;
};

[[nodiscard]] bool BuildCrashShareZip(const std::filesystem::path& bundle_dir,
                                      const CrashSharePaths& paths,
                                      std::filesystem::path* out_zip = nullptr);

[[nodiscard]] std::filesystem::path
ShareLatestPendingCrashBundle(const std::filesystem::path& crash_root,
                              const CrashSharePaths& paths);

struct CrashBundleInputs
{
    std::filesystem::path config_path{};
    std::filesystem::path mods_enabled_path{};
    std::filesystem::path log_path{};
    std::filesystem::path backup_state_path{};
    std::string timestamp_override{};
};

struct PendingCrashInfo
{
    std::filesystem::path bundle_dir{};
    std::filesystem::path resume_state{};
    std::filesystem::path resume_zip{};
    std::string summary{};
    bool has_resume_state = false;
};

[[nodiscard]] bool BuildCrashResumeZip(const std::filesystem::path& crash_root,
                                       const std::filesystem::path& bundle_dir,
                                       const CrashBundleInputs& inputs,
                                       std::filesystem::path* out_zip = nullptr);

[[nodiscard]] std::optional<PendingCrashInfo>
FindLatestPendingCrash(const std::filesystem::path& crash_root,
                       const std::filesystem::path& backup_state_path = {});

[[nodiscard]] bool DismissPendingCrash(const std::filesystem::path& bundle_dir);

class CrashReporter
{
public:
    static constexpr std::size_t kPathBufSize = 4096U;
    static constexpr std::size_t kBuildIDBufSize = 128U;
    static constexpr std::size_t kImagesBufSize = 8192U;
    static constexpr std::size_t kLogBufSize = std::size_t{64U} * 1024U;
    static constexpr std::size_t kReplayBufSize = 16384U;
    static constexpr std::size_t kSpanRingCapacity = 16384U;

    CrashReporter();
    ~CrashReporter();

    CrashReporter(const CrashReporter&) = delete;
    CrashReporter& operator=(const CrashReporter&) = delete;

    void Start(const CrashReporterConfig& config);
    void Stop();

    void RecordVBlank(std::uint64_t vsync, std::uint16_t port1);
    void RecordCardSave(std::uint64_t vsync);
    void NoteFrame(std::int64_t frame) noexcept;
    void SetPaused(bool paused) noexcept;
    void SetLoadedImages(std::string_view summary) noexcept;
    void SetRuntimeSettings(const CrashRuntimeSettings& settings) noexcept;
    void MarkRestoredTimeline() noexcept;

    [[nodiscard]] bool CapturesSnapshots() const noexcept;

    [[nodiscard]] std::vector<std::uint8_t>& NextSnapshotBuffer() noexcept;
    void PublishSnapshot(std::uint64_t vsync, std::int64_t frame) noexcept;

    [[nodiscard]] std::string FormatInputScript() const;
    [[nodiscard]] bool WriteInputScript(const std::filesystem::path& path) const;

    std::string_view DumpFault(const char* reason, std::span<const std::uintptr_t> stack) noexcept;

    [[nodiscard]] ReplayState State() const noexcept;

    bool TransitionTo(ReplayState next) noexcept;

    [[nodiscard]] std::string_view LastBundleDir() const noexcept;
    [[nodiscard]] std::size_t RecordedSpanCount() const noexcept;

private:
    struct Impl;

    static void HandleCrashSignal(const char* reason, std::span<const std::uintptr_t> stack);
    void WatchdogLoop();

    void PushSpan(const RoutePress& span);
    void TrimFutureInput(std::int64_t tick);
    void PublishOpenSpan(const RoutePress& span) noexcept;

    void WriteInputFileRaw(const char* dir) const noexcept;
    void WriteSnapshotFileRaw(const char* dir) const noexcept;
    void WriteLogFileRaw(const char* dir) noexcept;
    void FormatBacktraceHeaderRaw(char* buf, std::size_t cap, const char* reason,
                                  std::size_t& out_len) const noexcept;
    void WriteBacktraceFileRaw(const char* dir, const char* reason,
                               std::span<const std::uintptr_t> stack) const noexcept;
    void ResetState() noexcept;
    void InitBinaryIdentity() noexcept;
    std::string_view FormatReplayCommandRaw(const char* dir) noexcept;
    void WriteReplayFileRaw(const char* dir, std::string_view cmd) const noexcept;
    void AnnounceFaultRaw(const char* reason, std::string_view dir,
                          std::string_view cmd) const noexcept;

    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
