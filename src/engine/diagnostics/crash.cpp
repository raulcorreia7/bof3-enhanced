#include "engine/diagnostics/crash.h"

#include "compat/psx/pad/pad_bits.h"
#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/raii.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/input/keybindings.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace runtime
{
namespace
{

constexpr int kHangExitStatus = 2;
constexpr int kWatchdogPollMs = 100;
constexpr int kPollsPerSecond = 10;
constexpr int kNeutralLevelingSpeedPercent = 100;
constexpr std::size_t kHexPtrWidth = sizeof(std::uintptr_t) * 2U;
constexpr unsigned kHexShiftBits = 4U;
constexpr std::uint16_t kHexNibbleMask = 0xFU;
constexpr std::string_view kHexDigits = "0123456789abcdef";
constexpr std::size_t kSpanLineBufSize = 192U;
// A script prefix stays replayable when recording stops, unlike dropping the oldest spans.
constexpr std::size_t kMaxRecordedSpans = 1U << 20;
constexpr std::size_t kDecBufSize = 32U;
constexpr std::size_t kJoinPathExtraBytes = 256U;
constexpr std::size_t kJoinPathBufSize = CrashReporter::kPathBufSize + kJoinPathExtraBytes;
constexpr std::size_t kBacktraceHeaderBufSize = 8192U;

std::atomic<CrashReporter*> s_active_recorder{nullptr};

void CopyTruncated(std::span<char> dst, std::string_view src) noexcept
{
    if (dst.empty())
    {
        return;
    }
    const std::size_t count = std::min(src.size(), dst.size() - 1U);
    if (count > 0U)
    {
        std::memcpy(dst.data(), src.data(), count);
    }
    dst[count] = '\0';
}

struct FixedWriter
{
    char* data = nullptr;
    std::size_t cap = 0U;
    std::size_t len = 0U;

    void Put(std::string_view text) noexcept
    {
        if (cap == 0U || len + 1U >= cap)
        {
            return;
        }
        const std::size_t avail = cap - 1U - len;
        const std::size_t count = std::min(text.size(), avail);
        if (count > 0U)
        {
            std::memcpy(data + len, text.data(), count);
            len += count;
        }
        data[len] = '\0';
    }

    template <typename T> void PutNum(T value) noexcept
    {
        std::array<char, kDecBufSize> buf{};
        const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
        if (ec == std::errc{})
        {
            const std::string_view digits(buf.data(), buf.size());
            Put(digits.substr(0, static_cast<std::size_t>(end - buf.data())));
        }
    }

    void PutPress(const RoutePress& press) noexcept
    {
        Put("at ");
        PutNum(press.from);
        if (press.mask == 0U)
        {
            Put(" card_save\n");
            return;
        }
        Put(" hold");
        for (std::size_t i = 0; i < kPadButtonCount; ++i)
        {
            const auto bit = psx::detail::FromPsyqMask(static_cast<std::uint16_t>(1U << i));
            if ((press.mask & bit) != 0U)
            {
                Put(" ");
                Put(PadButtonName(static_cast<PadButton>(i)));
            }
        }
        Put(" for ");
        PutNum(press.until - press.from);
        Put("\n");
    }

    void PutHexPtr(std::uintptr_t value) noexcept
    {
        Put("0x");
        std::array<char, kHexPtrWidth> hex{};
        for (std::size_t i = 0; i < kHexPtrWidth; ++i)
        {
            const unsigned shift = static_cast<unsigned>(kHexPtrWidth - 1U - i) * kHexShiftBits;
            hex[i] = kHexDigits[(value >> shift) & kHexNibbleMask];
        }
        Put(std::string_view(hex.data(), hex.size()));
    }

    void PutBool(bool value) noexcept { Put(value ? "true" : "false"); }

    void PutField(std::string_view prefix, std::string_view value) noexcept
    {
        Put(prefix);
        Put(value);
    }

    template <typename T> void PutNumField(std::string_view prefix, T value) noexcept
    {
        Put(prefix);
        PutNum(value);
    }

    [[nodiscard]] std::string_view View() const noexcept { return {data, len}; }
};

void WritePressLineRaw(int fd, const RoutePress& press) noexcept
{
    std::array<char, kSpanLineBufSize> buf{};
    FixedWriter out{.data = buf.data(), .cap = buf.size(), .len = 0U};
    out.PutPress(press);
    core::os::WriteTextRaw(fd, out.View());
}

void JoinPathRaw(std::span<char> out, std::string_view dir, std::string_view file) noexcept
{
    FixedWriter w{.data = out.data(), .cap = out.size(), .len = 0U};
    w.Put(dir);
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
    {
        w.Put("/");
    }
    w.Put(file);
}

void FormatBundleDirRaw(std::span<char> out, std::string_view root, std::string_view reason,
                        std::int64_t frame, std::uint64_t vsync) noexcept
{
    FixedWriter w{.data = out.data(), .cap = out.size(), .len = 0U};
    if (!root.empty())
    {
        w.Put(root);
        if (root.back() != '/' && root.back() != '\\')
        {
            w.Put("/");
        }
    }
    w.PutField("crash-", reason.empty() ? "fault" : reason);
    w.PutNumField("-f", frame);
    w.PutNumField("-v", vsync);
}

void AppendSpeedValue(FixedWriter& w, bool unthrottled, bool ff_active, bool ff_uncapped,
                      std::uint32_t ff_speed) noexcept
{
    if (unthrottled)
    {
        w.Put("unthrottled");
        return;
    }
    if (ff_active)
    {
        if (ff_uncapped || ff_speed == 0U)
        {
            w.Put("ff max");
            return;
        }
        w.PutNumField("ff ", ff_speed);
        w.Put("x");
        return;
    }
    w.Put("1x (ff=");
    if (ff_speed == 0U)
    {
        w.Put("max)");
        return;
    }
    w.PutNum(ff_speed);
    w.Put("x)");
}

void AppendCheatsValue(FixedWriter& w, bool vanilla, bool no_enc, bool fast_run, int leveling_speed,
                       int zenny_mult, int drop_mult, int item_mult) noexcept
{
    if (vanilla)
    {
        w.Put("disabled (vanilla)");
        return;
    }
    if (!no_enc && !fast_run && leveling_speed == kNeutralLevelingSpeedPercent && zenny_mult == 1 &&
        drop_mult == 1 && item_mult == 1)
    {
        w.Put("none");
        return;
    }
    w.Put("no_encounters=");
    w.PutBool(no_enc);
    if (fast_run)
    {
        w.Put(", fast_run=true");
    }
    w.PutNumField(", leveling=", leveling_speed);
    w.PutNumField("%, zenny=", zenny_mult);
    w.PutNumField("x, drop=", drop_mult);
    w.PutNumField("x, item=", item_mult);
    w.Put("x");
}

// The recorded mode must round-trip through the replay command line, so the
// names match the gameplay.rng_mode choice names exactly.
std::string_view RngModeName(int mode) noexcept
{
    constexpr int kRngModern = 1;
    constexpr int kRngLucky = 2;
    constexpr int kRngRawModern = 3;
    switch (mode)
    {
    case kRngModern:
        return "modern";
    case kRngLucky:
        return "lucky";
    case kRngRawModern:
        return "raw_modern";
    default:
        return "original";
    }
}

template <typename Fn>
void VisitRecordedSpans(std::span<const RoutePress> ring, std::size_t total,
                        std::span<const RoutePress, 2> open_bufs, int open_slot, Fn&& fn) noexcept
{
    const std::size_t count = std::min(total, ring.size());
    const std::size_t start = total - count;
    for (std::size_t i = 0; i < count; ++i)
    {
        fn(ring[(start + i) % ring.size()]);
    }
    if (open_slot == 0 || open_slot == 1)
    {
        fn(open_bufs[static_cast<std::size_t>(open_slot)]);
    }
}

}

struct CrashReporter::Impl
{
    std::array<char, kPathBufSize> m_crash_root{};
    std::array<char, kPathBufSize> m_executable{};
    std::array<char, kPathBufSize> m_binary_path{};
    std::array<char, kBuildIDBufSize> m_build_id{};
    std::array<char, kBuildIDBufSize> m_image_id_hex{};
    std::array<char, kBuildIDBufSize> m_source_kind{};
    std::array<char, kBuildIDBufSize> m_asset_fingerprint{};
    std::array<char, kPathBufSize> m_disc{};
    std::array<char, kPathBufSize> m_backup_state{};
    std::array<char, kPathBufSize> m_bundle_dir{};
    std::array<char, kReplayBufSize> m_replay_cmd{};
    std::array<char, kLogBufSize> m_log_scratch{};
    std::filesystem::path m_record_input_out;
    std::string m_replay_header;
    std::vector<RoutePress> m_recording;
    bool m_recording_truncated = false;
    std::atomic<std::uintptr_t> m_module_base{0U};

    std::atomic<std::uint32_t> m_internal_res{1U};
    std::atomic<bool> m_fast_cd_load{false};
    std::atomic<bool> m_vanilla{false};
    std::atomic<bool> m_unthrottled{false};
    std::atomic<bool> m_ff_active{false};
    std::atomic<bool> m_ff_uncapped{false};
    std::atomic<std::uint32_t> m_ff_speed{kDefaultCrashFfSpeed};
    std::atomic<bool> m_cheat_no_encounters{false};
    std::atomic<bool> m_cheat_fast_run{false};
    std::atomic<int> m_cheat_leveling_speed{150};
    std::atomic<int> m_cheat_zenny_mult{1};
    std::atomic<int> m_cheat_drop_mult{1};
    std::atomic<int> m_cheat_item_mult{1};
    std::atomic<int> m_rng_mode{0};

    std::array<RoutePress, kSpanRingCapacity> m_spans{};
    std::atomic<std::size_t> m_span_write_index{0};
    bool m_has_open_span = false;
    RoutePress m_open_span{};
    std::array<RoutePress, 2> m_open_span_bufs{};
    std::atomic<int> m_open_span_slot{-1};

    std::array<std::vector<std::uint8_t>, 2> m_snap_bufs;
    std::array<std::uint64_t, 2> m_snap_vsyncs{};
    std::array<std::int64_t, 2> m_snap_frames{};
    std::atomic<int> m_snap_active{-1};
    core::memory::ScratchLease m_scratch_lease;

    std::array<std::array<char, kImagesBufSize>, 2> m_images_bufs{};
    std::atomic<int> m_images_active{0};

    std::atomic<std::uint64_t> m_last_vsync{0};
    std::atomic<std::int64_t> m_last_frame{0};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_timeline_restored{false};
    std::atomic<bool> m_dumped{false};
    std::atomic<bool> m_stop_watchdog{false};
    std::atomic<ReplayState> m_state{ReplayState::Idle};

    int m_hang_timeout_seconds = 0;
    int m_hang_poll_ms = 0;
    bool m_handlers_installed = false;
    bool m_capture_snapshots = false;
    void (*m_on_hang_exit)(int status, const char* reason, void* user) = nullptr;
    void* m_on_hang_exit_user = nullptr;
    std::mutex m_watchdog_mutex;
    std::condition_variable m_watchdog_cv;
    std::thread m_watchdog;
};

CrashReporter::CrashReporter() : m_impl(std::make_unique<Impl>()) {}

bool CrashReporter::CapturesSnapshots() const noexcept
{
    return m_impl->m_capture_snapshots;
}

ReplayState CrashReporter::State() const noexcept
{
    return m_impl->m_state.load(std::memory_order_acquire);
}

CrashReporter::~CrashReporter()
{
    Stop();
}

void CrashReporter::HandleCrashSignal(const char* reason, std::span<const std::uintptr_t> stack)
{
    if (CrashReporter* active = s_active_recorder.load(std::memory_order_acquire))
    {
        (void)active->DumpFault(reason, stack);
    }
}

namespace
{
void ProcessPendingCrashBundles(const CrashReporterConfig& config, std::string_view build_id,
                                std::string_view binary_path)
{
    if (config.crash_root.empty())
    {
        return;
    }
    if (!build_id.empty())
    {
        (void)SymbolizePendingCrashBundles(config.crash_root, build_id,
                                           std::filesystem::path(binary_path));
    }
    const CrashSharePaths share_paths{
        .home_dir = {},
        .user_name = {},
        .data_dir = config.data_dir.string(),
        .exe_dir = std::filesystem::path(binary_path).parent_path().string(),
        .disc_path = config.disc.string(),
        .crash_root = config.crash_root.string(),
    };
    const std::filesystem::path shared =
        ShareLatestPendingCrashBundle(config.crash_root, share_paths);
    if (!shared.empty())
    {
        core::Log::Info("crash", R"(wrote shareable crash report "{}")", shared.string());
    }
}

void InitShareIdentity(std::array<char, CrashReporter::kBuildIDBufSize>& image_id_hex,
                       std::array<char, CrashReporter::kBuildIDBufSize>& source_kind,
                       std::array<char, CrashReporter::kBuildIDBufSize>& asset_fingerprint,
                       const CrashReporterConfig& config) noexcept
{
    if (config.image_id != 0U)
    {
        FixedWriter img{.data = image_id_hex.data(), .cap = image_id_hex.size(), .len = 0U};
        img.PutHexPtr(static_cast<std::uintptr_t>(config.image_id));
    }
    else
    {
        CopyTruncated(image_id_hex, "0");
    }
    CopyTruncated(source_kind, config.source_kind.empty() ? std::string_view("unknown")
                                                          : std::string_view(config.source_kind));
    CopyTruncated(asset_fingerprint, config.asset_fingerprint.empty()
                                         ? std::string_view("unknown")
                                         : std::string_view(config.asset_fingerprint));
}
}

void CrashReporter::ResetState() noexcept
{
    m_impl->m_dumped.store(false, std::memory_order_relaxed);
    m_impl->m_stop_watchdog.store(false, std::memory_order_relaxed);
    m_impl->m_paused.store(false, std::memory_order_relaxed);
    m_impl->m_timeline_restored.store(false, std::memory_order_relaxed);
    m_impl->m_image_id_hex[0] = '\0';
    m_impl->m_source_kind[0] = '\0';
    m_impl->m_asset_fingerprint[0] = '\0';
    m_impl->m_last_vsync.store(0U, std::memory_order_relaxed);
    m_impl->m_last_frame.store(0, std::memory_order_relaxed);
    m_impl->m_snap_active.store(-1, std::memory_order_relaxed);
    for (auto& buf : m_impl->m_snap_bufs)
    {
        std::vector<std::uint8_t>().swap(buf);
    }
    m_impl->m_images_active.store(0, std::memory_order_relaxed);
    m_impl->m_images_bufs[0][0] = '\0';
    m_impl->m_images_bufs[1][0] = '\0';
    m_impl->m_bundle_dir[0] = '\0';
    m_impl->m_span_write_index.store(0U, std::memory_order_relaxed);
    m_impl->m_has_open_span = false;
    m_impl->m_open_span_slot.store(-1, std::memory_order_relaxed);
}

void CrashReporter::InitBinaryIdentity() noexcept
{
    const core::os::ProcessBinaryInfo bin = core::os::ReadProcessBinaryInfo();
    CopyTruncated(m_impl->m_build_id, bin.build_id);
    CopyTruncated(m_impl->m_binary_path, bin.executable_path.empty()
                                             ? std::string_view(m_impl->m_executable.data())
                                             : std::string_view(bin.executable_path));
    m_impl->m_module_base.store(bin.module_base, std::memory_order_release);
}

void CrashReporter::Start(const CrashReporterConfig& config)
{
    Stop();
    ResetState();
    if (!config.crash_root.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(config.crash_root, ec);
    }
    CopyTruncated(m_impl->m_crash_root, config.crash_root.string());
    CopyTruncated(m_impl->m_executable, config.executable.empty()
                                            ? std::string(core::kEnhancedCommand)
                                            : config.executable.string());
    CopyTruncated(m_impl->m_disc, config.disc.string());
    CopyTruncated(m_impl->m_backup_state, config.backup_state_path.string());
    InitShareIdentity(m_impl->m_image_id_hex, m_impl->m_source_kind, m_impl->m_asset_fingerprint,
                      config);
    m_impl->m_record_input_out = config.record_input_out;
    m_impl->m_recording.clear();
    m_impl->m_recording_truncated = false;
    m_impl->m_replay_header =
        config.replay_rules.empty() ? "" : "# bof3-replay-v1 " + config.replay_rules + "\n";
    m_impl->m_hang_timeout_seconds = config.hang_timeout_seconds;
    m_impl->m_hang_poll_ms = config.hang_poll_ms > 0 ? config.hang_poll_ms : kWatchdogPollMs;
    m_impl->m_capture_snapshots = config.capture_snapshots;
    m_impl->m_on_hang_exit = config.on_hang_exit;
    m_impl->m_on_hang_exit_user = config.on_hang_exit_user;
    SetRuntimeSettings(config.settings);
    InitBinaryIdentity();
    ProcessPendingCrashBundles(config, m_impl->m_build_id.data(), m_impl->m_binary_path.data());
    s_active_recorder.store(this, std::memory_order_release);
    core::os::RecordObservedThread();
    if (config.install_handlers)
    {
        core::os::InstallCrashHandlers(&CrashReporter::HandleCrashSignal);
        m_impl->m_handlers_installed = true;
    }
    if constexpr (!core::kPlatformWasm)
    {
        if (m_impl->m_hang_timeout_seconds > 0)
        {
            m_impl->m_watchdog = std::thread(&CrashReporter::WatchdogLoop, this);
        }
    }
    (void)TransitionTo(ReplayState::Recording);
}

void CrashReporter::Stop()
{
    {
        const std::scoped_lock lock(m_impl->m_watchdog_mutex);
        m_impl->m_stop_watchdog.store(true, std::memory_order_release);
    }
    m_impl->m_watchdog_cv.notify_all();
    if (m_impl->m_watchdog.joinable())
    {
        if (m_impl->m_watchdog.get_id() == std::this_thread::get_id())
        {
            m_impl->m_watchdog.detach();
        }
        else
        {
            m_impl->m_watchdog.join();
        }
    }
    if (m_impl->m_handlers_installed)
    {
        core::os::UninstallCrashHandlers();
        m_impl->m_handlers_installed = false;
    }
    CrashReporter* expected = this;
    s_active_recorder.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    if (!m_impl->m_record_input_out.empty() && !m_impl->m_dumped.load(std::memory_order_acquire))
    {
        (void)WriteInputScript(m_impl->m_record_input_out);
        m_impl->m_record_input_out.clear();
    }
    m_impl->m_capture_snapshots = false;
    m_impl->m_snap_active.store(-1, std::memory_order_release);
    for (auto& buf : m_impl->m_snap_bufs)
    {
        std::vector<std::uint8_t>().swap(buf);
    }
    m_impl->m_scratch_lease.Release();
    (void)TransitionTo(ReplayState::Idle);
}

void CrashReporter::PushSpan(const RoutePress& span)
{
    if (!m_impl->m_record_input_out.empty())
    {
        if (m_impl->m_recording.size() < kMaxRecordedSpans)
        {
            m_impl->m_recording.push_back(span);
        }
        else if (!m_impl->m_recording_truncated)
        {
            m_impl->m_recording_truncated = true;
            core::Log::Warn("crash",
                            "input recording reached {} spans; further input is not recorded",
                            kMaxRecordedSpans);
        }
    }
    const std::size_t write_idx = m_impl->m_span_write_index.load(std::memory_order_relaxed);
    m_impl->m_spans[write_idx % kSpanRingCapacity] = span;
    m_impl->m_span_write_index.store(write_idx + 1U, std::memory_order_release);
}

void CrashReporter::PublishOpenSpan(const RoutePress& span) noexcept
{
    const int cur = m_impl->m_open_span_slot.load(std::memory_order_relaxed);
    const int next = (cur == 0) ? 1 : 0;
    m_impl->m_open_span_bufs[static_cast<std::size_t>(next)] = span;
    m_impl->m_open_span_slot.store(next, std::memory_order_release);
}

void CrashReporter::TrimFutureInput(std::int64_t tick)
{
    if (m_impl->m_has_open_span)
    {
        PushSpan(m_impl->m_open_span);
        m_impl->m_has_open_span = false;
        m_impl->m_open_span_slot.store(-1, std::memory_order_release);
    }
    const auto total = m_impl->m_span_write_index.exchange(0U, std::memory_order_acq_rel);
    const auto start = total - std::min(total, m_impl->m_spans.size());
    std::ranges::rotate(m_impl->m_spans,
                        m_impl->m_spans.begin() +
                            static_cast<std::ptrdiff_t>(start % m_impl->m_spans.size()));
    std::size_t kept = 0;
    while (kept < total - start && m_impl->m_spans[kept].from < tick)
    {
        m_impl->m_spans[kept].until = std::min(m_impl->m_spans[kept].until, tick);
        ++kept;
    }
    m_impl->m_span_write_index.store(kept, std::memory_order_release);
    while (!m_impl->m_recording.empty() && m_impl->m_recording.back().from >= tick)
    {
        m_impl->m_recording.pop_back();
    }
    if (!m_impl->m_recording.empty())
    {
        m_impl->m_recording.back().until = std::min(m_impl->m_recording.back().until, tick);
    }
    m_impl->m_snap_active.store(-1, std::memory_order_release);
}

void CrashReporter::RecordCardSave(std::uint64_t vsync)
{
    RecordVBlank(vsync, 0U);
    const auto tick = static_cast<std::int64_t>(vsync);
    PushSpan({.from = tick, .until = tick});
    m_impl->m_last_vsync.store(vsync, std::memory_order_release);
}

void CrashReporter::RecordVBlank(std::uint64_t vsync, std::uint16_t port1)
{
    if (vsync < m_impl->m_last_vsync.load(std::memory_order_relaxed))
    {
        TrimFutureInput(static_cast<std::int64_t>(vsync));
    }
    m_impl->m_last_vsync.store(vsync + 1U, std::memory_order_release);
    const auto tick = static_cast<std::int64_t>(vsync);
    if (port1 == 0U)
    {
        if (m_impl->m_has_open_span)
        {
            PushSpan(m_impl->m_open_span);
            m_impl->m_has_open_span = false;
            m_impl->m_open_span_slot.store(-1, std::memory_order_release);
        }
        return;
    }
    if (m_impl->m_has_open_span && m_impl->m_open_span.mask == port1 &&
        m_impl->m_open_span.until == tick)
    {
        m_impl->m_open_span.until = tick + 1;
        PublishOpenSpan(m_impl->m_open_span);
        return;
    }
    if (m_impl->m_has_open_span)
    {
        PushSpan(m_impl->m_open_span);
    }
    m_impl->m_open_span = RoutePress{.mask = port1, .from = tick, .until = tick + 1};
    m_impl->m_has_open_span = true;
    PublishOpenSpan(m_impl->m_open_span);
}

void CrashReporter::NoteFrame(std::int64_t frame) noexcept
{
    m_impl->m_last_frame.store(frame, std::memory_order_release);
}

void CrashReporter::SetPaused(bool paused) noexcept
{
    m_impl->m_paused.store(paused, std::memory_order_release);
}

void CrashReporter::SetLoadedImages(std::string_view summary) noexcept
{
    const int next = 1 - m_impl->m_images_active.load(std::memory_order_relaxed);
    CopyTruncated(m_impl->m_images_bufs[static_cast<std::size_t>(next)], summary);
    m_impl->m_images_active.store(next, std::memory_order_release);
}

void CrashReporter::MarkRestoredTimeline() noexcept
{
    m_impl->m_timeline_restored.store(true, std::memory_order_release);
}

void CrashReporter::SetRuntimeSettings(const CrashRuntimeSettings& settings) noexcept
{
    m_impl->m_internal_res.store(settings.internal_res, std::memory_order_relaxed);
    m_impl->m_fast_cd_load.store(settings.fast_cd_load, std::memory_order_relaxed);
    m_impl->m_vanilla.store(settings.vanilla, std::memory_order_relaxed);
    m_impl->m_unthrottled.store(settings.unthrottled, std::memory_order_relaxed);
    m_impl->m_ff_active.store(settings.fast_forward_active, std::memory_order_relaxed);
    m_impl->m_ff_uncapped.store(settings.fast_forward_uncapped, std::memory_order_relaxed);
    m_impl->m_ff_speed.store(settings.fast_forward_speed, std::memory_order_relaxed);
    m_impl->m_cheat_no_encounters.store(settings.cheat_no_encounters, std::memory_order_relaxed);
    m_impl->m_cheat_fast_run.store(settings.cheat_fast_run, std::memory_order_relaxed);
    m_impl->m_cheat_leveling_speed.store(settings.cheat_leveling_speed, std::memory_order_relaxed);
    m_impl->m_cheat_zenny_mult.store(settings.cheat_zenny_mult, std::memory_order_relaxed);
    m_impl->m_cheat_drop_mult.store(settings.cheat_drop_mult, std::memory_order_relaxed);
    m_impl->m_cheat_item_mult.store(settings.cheat_item_mult, std::memory_order_release);
    constexpr int kMaxRngMode = 3;
    m_impl->m_rng_mode.store(std::clamp(settings.rng_mode, 0, kMaxRngMode),
                             std::memory_order_release);
}

std::vector<std::uint8_t>& CrashReporter::NextSnapshotBuffer() noexcept
{
    m_impl->m_scratch_lease.Acquire();
    const int active = m_impl->m_snap_active.load(std::memory_order_relaxed);
    const std::size_t next = (active == 0) ? 1U : 0U;
    return m_impl->m_snap_bufs[next];
}

void CrashReporter::PublishSnapshot(std::uint64_t vsync, std::int64_t frame) noexcept
{
    const int active = m_impl->m_snap_active.load(std::memory_order_relaxed);
    const int next = (active == 0) ? 1 : 0;
    m_impl->m_snap_vsyncs[static_cast<std::size_t>(next)] = vsync;
    m_impl->m_snap_frames[static_cast<std::size_t>(next)] = frame;
    m_impl->m_snap_active.store(next, std::memory_order_release);
}

std::string CrashReporter::FormatInputScript() const
{
    std::string out = m_impl->m_replay_header;
    std::array<char, kSpanLineBufSize> buf{};
    const bool full = !m_impl->m_record_input_out.empty();
    const auto spans = full ? std::span<const RoutePress>(m_impl->m_recording)
                            : std::span<const RoutePress>(m_impl->m_spans);
    VisitRecordedSpans(
        spans, full ? spans.size() : m_impl->m_span_write_index.load(std::memory_order_acquire),
        m_impl->m_open_span_bufs, m_impl->m_open_span_slot.load(std::memory_order_acquire),
        [&](const RoutePress& press)
        {
            FixedWriter w{.data = buf.data(), .cap = buf.size(), .len = 0U};
            w.PutPress(press);
            out.append(w.View());
        });
    return out;
}

bool CrashReporter::WriteInputScript(const std::filesystem::path& path) const
{
    if (!core::fs::EnsureParentDir(path))
    {
        return false;
    }
    const core::memory::UniqueFile out = core::fs::OpenFile(path, "wb");
    if (!out)
    {
        return false;
    }
    const std::string text = FormatInputScript();
    return text.empty() || std::fwrite(text.data(), 1U, text.size(), out.get()) == text.size();
}

void CrashReporter::WatchdogLoop()
{
    std::uint64_t seen = m_impl->m_last_vsync.load(std::memory_order_acquire);
    int still_polls = 0;
    const int limit_polls = m_impl->m_hang_timeout_seconds * kPollsPerSecond;
    std::unique_lock lock(m_impl->m_watchdog_mutex);
    while (!m_impl->m_stop_watchdog.load(std::memory_order_acquire))
    {
        if (m_impl->m_watchdog_cv.wait_for(
                lock, std::chrono::milliseconds(m_impl->m_hang_poll_ms),
                [this] { return m_impl->m_stop_watchdog.load(std::memory_order_acquire); }))
        {
            return;
        }
        lock.unlock();
        if (m_impl->m_paused.load(std::memory_order_acquire))
        {
            still_polls = 0;
            seen = m_impl->m_last_vsync.load(std::memory_order_acquire);
            lock.lock();
            continue;
        }
        const std::uint64_t now = m_impl->m_last_vsync.load(std::memory_order_acquire);
        still_polls = (now == seen) ? still_polls + 1 : 0;
        seen = now;
        if (still_polls >= limit_polls)
        {
            const auto stack = core::os::SampleObservedThreadStack();
            (void)DumpFault("hang", stack);
            if (m_impl->m_on_hang_exit != nullptr)
            {
                m_impl->m_on_hang_exit(kHangExitStatus, "hang: no VBlank progress",
                                       m_impl->m_on_hang_exit_user);
                return;
            }
            std::_Exit(kHangExitStatus);
        }
        lock.lock();
    }
}

namespace
{
template <typename Fn> void WithRawFile(const char* dir, const char* name, Fn&& write) noexcept
{
    std::array<char, kJoinPathBufSize> path{};
    JoinPathRaw(path, dir, name);
    const int fd = core::os::OpenWriteFileRaw(path.data());
    if (fd >= 0)
    {
        write(fd);
        core::os::CloseFileRaw(fd);
    }
}
} // namespace

void CrashReporter::WriteInputFileRaw(const char* dir) const noexcept
{
    WithRawFile(dir, "input.txt",
                [this](int fd)
                {
                    core::os::WriteTextRaw(fd, m_impl->m_replay_header);
                    VisitRecordedSpans(
                        m_impl->m_spans, m_impl->m_span_write_index.load(std::memory_order_acquire),
                        m_impl->m_open_span_bufs,
                        m_impl->m_open_span_slot.load(std::memory_order_acquire),
                        [fd](const RoutePress& press) noexcept { WritePressLineRaw(fd, press); });
                });
}

void CrashReporter::WriteSnapshotFileRaw(const char* dir) const noexcept
{
    const int slot = m_impl->m_snap_active.load(std::memory_order_acquire);
    if (slot < 0 || slot > 1)
    {
        return;
    }
    const auto& buf = m_impl->m_snap_bufs[static_cast<std::size_t>(slot)];
    if (buf.empty())
    {
        return;
    }
    WithRawFile(
        dir, "snapshot.bin",
        [&buf](int fd)
        {
            core::os::WriteBytesRaw(
                fd, std::span<const char>(reinterpret_cast<const char*>(buf.data()), buf.size()));
        });
}

void CrashReporter::WriteLogFileRaw(const char* dir) noexcept
{
    WithRawFile(dir, "log.txt",
                [this](int fd)
                {
                    const std::size_t bytes = core::Log::CopyTailUnsafe(m_impl->m_log_scratch);
                    core::os::WriteBytesRaw(
                        fd, std::span<const char>(m_impl->m_log_scratch.data(), bytes));
                });
}

namespace
{
void AppendBuildFields(FixedWriter& w, const core::BuildInfo& build, std::string_view build_id,
                       std::string_view image_id_hex, std::string_view source_kind,
                       std::string_view asset_fingerprint) noexcept
{
    w.PutField("\ncommit: ", build.git_commit);
    w.PutField("\nbuild_type: ", build.build_type);
    w.PutField("\ncompiler: ", build.compiler);
    w.PutField("\nbuild_id: ", build_id);
    w.PutField("\nimage_id: ", image_id_hex);
    w.PutField("\nsource_kind: ", source_kind);
    w.PutField("\nasset_fingerprint: ", asset_fingerprint);
}
} // namespace

void CrashReporter::FormatBacktraceHeaderRaw(char* buf, std::size_t cap, const char* reason,
                                             std::size_t& out_len) const noexcept
{
    FixedWriter w{.data = buf, .cap = cap, .len = 0U};
    const core::BuildInfo& build = core::GetBuildInfo();
    w.PutField("reason: ", reason != nullptr ? reason : "fault");
    w.PutNumField("\nframe: ", m_impl->m_last_frame.load(std::memory_order_acquire));
    w.PutNumField("\nvsync: ", m_impl->m_last_vsync.load(std::memory_order_acquire));
    if (const int snap_slot = m_impl->m_snap_active.load(std::memory_order_acquire);
        snap_slot == 0 || snap_slot == 1)
    {
        w.PutNumField("\nsnapshot_frame: ",
                      m_impl->m_snap_frames[static_cast<std::size_t>(snap_slot)]);
        w.PutNumField("\nsnapshot_vsync: ",
                      m_impl->m_snap_vsyncs[static_cast<std::size_t>(snap_slot)]);
    }
    AppendBuildFields(w, build, std::string_view(m_impl->m_build_id.data()),
                      std::string_view(m_impl->m_image_id_hex.data()),
                      std::string_view(m_impl->m_source_kind.data()),
                      std::string_view(m_impl->m_asset_fingerprint.data()));
    w.PutField("\nhistory: ",
               m_impl->m_span_write_index.load(std::memory_order_acquire) > kSpanRingCapacity
                   ? std::string_view("truncated")
                   : std::string_view("complete"));
    w.PutField("\nstart: ", m_impl->m_timeline_restored.load(std::memory_order_acquire)
                                ? std::string_view("restored")
                                : std::string_view("boot"));
    w.Put("\nmodule_base: ");
    w.PutHexPtr(m_impl->m_module_base.load(std::memory_order_acquire));
    w.PutField("\nexecutable: ", std::string_view(m_impl->m_binary_path.data()));
    w.PutNumField("\ninternal_res: ", m_impl->m_internal_res.load(std::memory_order_relaxed));
    w.Put("x\nfast_cd_load: ");
    w.PutBool(m_impl->m_fast_cd_load.load(std::memory_order_relaxed));
    w.Put("\nspeed: ");
    AppendSpeedValue(w, m_impl->m_unthrottled.load(std::memory_order_relaxed),
                     m_impl->m_ff_active.load(std::memory_order_relaxed),
                     m_impl->m_ff_uncapped.load(std::memory_order_relaxed),
                     m_impl->m_ff_speed.load(std::memory_order_relaxed));
    w.Put("\ncheats: ");
    AppendCheatsValue(w, m_impl->m_vanilla.load(std::memory_order_relaxed),
                      m_impl->m_cheat_no_encounters.load(std::memory_order_relaxed),
                      m_impl->m_cheat_fast_run.load(std::memory_order_relaxed),
                      m_impl->m_cheat_leveling_speed.load(std::memory_order_relaxed),
                      m_impl->m_cheat_zenny_mult.load(std::memory_order_relaxed),
                      m_impl->m_cheat_drop_mult.load(std::memory_order_relaxed),
                      m_impl->m_cheat_item_mult.load(std::memory_order_relaxed));
    w.Put("\nvanilla: ");
    w.PutBool(m_impl->m_vanilla.load(std::memory_order_relaxed));
    w.PutField("\nrng_mode: ", RngModeName(m_impl->m_rng_mode.load(std::memory_order_relaxed)));
    w.Put("\nimages: ");
    out_len = w.len;
}

void CrashReporter::WriteBacktraceFileRaw(const char* dir, const char* reason,
                                          std::span<const std::uintptr_t> stack) const noexcept
{
    WithRawFile(
        dir, "backtrace.txt",
        [this, reason, stack](int fd)
        {
            std::array<char, kBacktraceHeaderBufSize> hdr{};
            std::size_t hdr_len = 0U;
            FormatBacktraceHeaderRaw(hdr.data(), hdr.size(), reason, hdr_len);
            core::os::WriteTextRaw(fd, std::string_view(hdr.data(), hdr_len));
            const auto& imgs =
                m_impl->m_images_bufs[static_cast<std::size_t>(m_impl->m_images_active.load())];
            core::os::WriteTextRaw(fd, std::string_view(imgs.data()));
            core::os::WriteTextRaw(fd, "\n\nStack:\n");
            core::os::WriteStackTraceRaw(fd, stack);
        });
}

std::string_view CrashReporter::FormatReplayCommandRaw(const char* dir) noexcept
{
    FixedWriter cmd{
        .data = m_impl->m_replay_cmd.data(), .cap = m_impl->m_replay_cmd.size(), .len = 0U};
    cmd.Put(std::string_view(m_impl->m_executable.data()));
    if (m_impl->m_disc[0] != '\0')
    {
        cmd.PutField(" --disc \"", std::string_view(m_impl->m_disc.data()));
        cmd.Put("\"");
    }
    cmd.PutField(" --headless --input \"", dir);
    cmd.PutNumField("/input.txt\" --frames ",
                    m_impl->m_last_vsync.load(std::memory_order_acquire) + kReplayTrailingFrames);
    if (m_impl->m_vanilla.load(std::memory_order_relaxed))
    {
        cmd.Put(" --vanilla");
    }
    if (m_impl->m_fast_cd_load.load(std::memory_order_relaxed))
    {
        cmd.Put(" --fast-cd-load");
    }
    cmd.PutField(" --rng-mode ", RngModeName(m_impl->m_rng_mode.load(std::memory_order_relaxed)));
    return cmd.View();
}

void CrashReporter::WriteReplayFileRaw(const char* dir, std::string_view cmd) const noexcept
{
    WithRawFile(dir, "replay.txt",
                [this, cmd](int fd)
                {
                    core::os::WriteTextRaw(fd, cmd);
                    core::os::WriteTextRaw(fd, "\n");
                    if (m_impl->m_backup_state[0] != '\0')
                    {
                        core::os::WriteTextRaw(fd, "backup_state: ");
                        core::os::WriteTextRaw(fd, std::string_view(m_impl->m_backup_state.data()));
                        core::os::WriteTextRaw(fd, "\n");
                    }
                });
}

void CrashReporter::AnnounceFaultRaw(const char* reason, std::string_view dir,
                                     std::string_view cmd) const noexcept
{
    std::array<char, kReplayBufSize> msg{};
    FixedWriter w{.data = msg.data(), .cap = msg.size(), .len = 0U};
    w.PutField("\n[flight-recorder] fault (", reason != nullptr ? reason : "fault");
    w.PutNumField(") at frame ", m_impl->m_last_frame.load(std::memory_order_acquire));
    w.PutNumField(" (vsync ", m_impl->m_last_vsync.load(std::memory_order_acquire));
    w.PutField(")\n[flight-recorder] bundle: ", dir);
    w.PutField("\n[flight-recorder] replay: ", cmd);
    w.Put("\n");
    core::os::WriteStderrRaw(w.View());
}

std::string_view CrashReporter::DumpFault(const char* reason,
                                          std::span<const std::uintptr_t> stack) noexcept
{
    if (m_impl->m_dumped.exchange(true, std::memory_order_acq_rel))
    {
        return LastBundleDir();
    }
    const std::string_view root(m_impl->m_crash_root.data());
    const std::string_view why = reason != nullptr ? std::string_view(reason) : "fault";
    FormatBundleDirRaw(m_impl->m_bundle_dir, root, why,
                       m_impl->m_last_frame.load(std::memory_order_acquire),
                       m_impl->m_last_vsync.load(std::memory_order_acquire));
    (void)core::os::MakeDirectoryRaw(m_impl->m_bundle_dir.data());
    WriteInputFileRaw(m_impl->m_bundle_dir.data());
    WriteSnapshotFileRaw(m_impl->m_bundle_dir.data());
    WriteLogFileRaw(m_impl->m_bundle_dir.data());
    WriteBacktraceFileRaw(m_impl->m_bundle_dir.data(), reason, stack);
    const std::string_view cmd = FormatReplayCommandRaw(m_impl->m_bundle_dir.data());
    WriteReplayFileRaw(m_impl->m_bundle_dir.data(), cmd);
    AnnounceFaultRaw(reason, LastBundleDir(), cmd);
    return LastBundleDir();
}

bool CrashReporter::TransitionTo(ReplayState next) noexcept
{
    ReplayState current = m_impl->m_state.load(std::memory_order_acquire);
    while (CanTransitionReplayState(current, next))
    {
        if (m_impl->m_state.compare_exchange_weak(current, next, std::memory_order_acq_rel,
                                                  std::memory_order_acquire))
        {
            return true;
        }
    }
    return false;
}

std::string_view CrashReporter::LastBundleDir() const noexcept
{
    return {m_impl->m_bundle_dir.data()};
}

std::size_t CrashReporter::RecordedSpanCount() const noexcept
{
    const std::size_t total = m_impl->m_span_write_index.load(std::memory_order_acquire);
    const std::size_t closed = std::min(total, kSpanRingCapacity);
    const int open_slot = m_impl->m_open_span_slot.load(std::memory_order_acquire);
    return closed + ((open_slot == 0 || open_slot == 1) ? 1U : 0U);
}

}
