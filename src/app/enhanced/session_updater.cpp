#include "app/enhanced/session_updater.h"

#include "base/build_info.h"
#include "base/log/log.h"
#include "base/os/os.h"
#include "base/state_machine.h"
#include "ui/screens/overlay.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifdef BOF3_HAS_UPDATER
  #include "platform/window/update_process.h"
  #include "updater/update.h"
#endif

namespace runtime
{

namespace
{
#if CORE_PLATFORM_WINDOWS
constexpr std::string_view kLauncherExeName = "bof3-launcher.exe";
#else
constexpr std::string_view kLauncherExeName = "bof3-launcher";
#endif
} // namespace

std::filesystem::path SelectUpdateHelperExecutable(const std::filesystem::path& install_dir,
                                                   const std::filesystem::path& fallback_exe)
{
    if (!install_dir.empty())
    {
        std::error_code ec;
        const std::filesystem::path launcher = install_dir / kLauncherExeName;
        if (std::filesystem::is_regular_file(launcher, ec) && !ec)
        {
            return launcher;
        }
    }
    return fallback_exe;
}

#ifdef BOF3_HAS_UPDATER

namespace
{
[[nodiscard]] bool SameReleaseVersion(std::string_view a, std::string_view b)
{
    const std::string lhs = StripVersionBuildMetadata(a);
    const std::string rhs = StripVersionBuildMetadata(b);
    return !lhs.empty() && lhs == rhs;
}

constexpr std::size_t kMaxPromptSummaryChars = 160U;

[[nodiscard]] std::string MakePromptSummary(std::string_view notes, std::string_view fallback)
{
    const std::string formatted = FormatPlayerChangelog(notes, kMaxPromptSummaryChars);
    return formatted.empty() ? std::string(fallback) : formatted;
}
} // namespace

struct SessionUpdater::Impl
{
    enum class WorkerState : std::uint8_t
    {
        Idle = 0,
        Running,
        Stopping,
    };

    mutable std::mutex state_mutex;
    std::mutex queue_mutex;
    std::condition_variable cv;
    std::condition_variable idle_cv;
    std::deque<std::function<void()>> queue;
    WorkerState worker_state = WorkerState::Idle;
    std::jthread worker;

    SessionUpdaterConfig cfg;
    std::string status = "Status: Ready";
    core::StateMachine<UpdateLifecyclePhase, CanTransitionUpdateLifecycle> phase{
        UpdateLifecyclePhase::Idle};
    std::optional<ui::UpdatePromptInfo> pending_prompt;
    std::atomic<bool> has_pending_prompt{false};
    std::uint64_t next_prompt_id = 1U;
    std::atomic<bool>& quit_requested;

    explicit Impl(std::atomic<bool>& quit_flag) : quit_requested(quit_flag) {}

    ~Impl() { Stop(); }

    void Stop()
    {
        {
            const std::lock_guard<std::mutex> lock(queue_mutex);
            worker_state = WorkerState::Stopping;
            queue.clear();
        }
        SetPhase(UpdateLifecyclePhase::Stopping);
        cv.notify_all();
        if (worker.joinable())
        {
            worker.join();
        }
    }

    void EnsureWorkerLocked()
    {
        if (worker.joinable())
        {
            return;
        }
        worker = std::jthread([this]() { WorkerLoop(); });
    }

    void WorkerLoop()
    {
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                cv.wait(lock, [this]()
                        { return worker_state == WorkerState::Stopping || !queue.empty(); });
                if (worker_state == WorkerState::Stopping && queue.empty())
                {
                    return;
                }
                job = std::move(queue.front());
                queue.pop_front();
                worker_state = WorkerState::Running;
            }
            if (job)
            {
                job();
            }
            {
                const std::lock_guard<std::mutex> lock(queue_mutex);
                if (worker_state != WorkerState::Stopping)
                {
                    worker_state = WorkerState::Idle;
                }
                if (queue.empty())
                {
                    idle_cv.notify_all();
                }
            }
        }
    }

    void Enqueue(std::function<void()> job)
    {
        {
            const std::lock_guard<std::mutex> lock(queue_mutex);
            if (worker_state == WorkerState::Stopping)
            {
                return;
            }
            EnsureWorkerLocked();
            queue.push_back(std::move(job));
        }
        cv.notify_one();
    }

    void SetPhase(UpdateLifecyclePhase next)
    {
        std::function<void(UpdateLifecyclePhase)> observer;
        bool transitioned = false;
        {
            const std::lock_guard<std::mutex> lock(state_mutex);
            transitioned = phase.Transition(next);
            if (transitioned)
            {
                observer = cfg.on_phase_change;
            }
        }
        if (transitioned && observer)
        {
            observer(next);
        }
    }

    void SetStatus(std::string next)
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        status = std::move(next);
    }

    void Fail(std::string next_status)
    {
        std::function<void(UpdateLifecyclePhase)> observer;
        bool transitioned = false;
        {
            const std::lock_guard<std::mutex> lock(state_mutex);
            status = std::move(next_status);
            transitioned = phase.Transition(UpdateLifecyclePhase::Failed, status);
            if (transitioned)
            {
                observer = cfg.on_phase_change;
            }
        }
        if (transitioned && observer)
        {
            observer(UpdateLifecyclePhase::Failed);
        }
    }

    void CancelStagedVersion(const std::filesystem::path& data_dir, std::string_view version)
    {
        if (data_dir.empty())
        {
            return;
        }
        PendingUpdateManifest pending{};
        std::string err;
        if (!ReadPendingUpdate(data_dir, pending, err) ||
            !SameReleaseVersion(pending.version, version))
        {
            return;
        }
        if (!pending.staging_dir.empty())
        {
            core::RemoveDirectoryQuietly(pending.staging_dir);
        }
        (void)ClearPendingUpdate(data_dir);
        if (LifecyclePhaseLocked() == UpdateLifecyclePhase::ReadyToRestart)
        {
            SetPhase(UpdateLifecyclePhase::Idle);
        }
    }

    [[nodiscard]] UpdateLifecyclePhase LifecyclePhaseLocked() const
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        return phase.Current();
    }

    void PushPrompt(ui::UpdatePromptInfo info, bool ignore_skip = false)
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        if (!ignore_skip && !cfg.skip_version.empty() &&
            SameReleaseVersion(info.latest_version, cfg.skip_version))
        {
            return;
        }
        if (info.prompt_id == 0U)
        {
            info.prompt_id = next_prompt_id++;
        }
        pending_prompt = std::move(info);
        has_pending_prompt.store(true, std::memory_order_release);
    }

    [[nodiscard]] static bool TryLoadValidPending(const SessionUpdaterConfig& snap,
                                                  PendingUpdateManifest& out_manifest)
    {
        if (snap.data_dir.empty() || snap.install_dir.empty())
        {
            return false;
        }
        std::string err;
        return ReadPendingUpdate(snap.data_dir, out_manifest, err) &&
               ValidatePendingUpdate(out_manifest, snap.install_dir, err);
    }

    [[nodiscard]] SessionUpdaterConfig SnapshotConfig() const
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        return cfg;
    }

    [[nodiscard]] static UpdateFetchFn MakeFetcher(const SessionUpdaterConfig& snap)
    {
        return snap.fetch_fn ? snap.fetch_fn : MakeUpdateFetcher(snap.source.allow_custom);
    }

    [[nodiscard]] static std::string ResolveCurrentVersion(const SessionUpdaterConfig& snap)
    {
        return snap.current_version.empty() ? std::string(core::GetBuildInfo().version)
                                            : snap.current_version;
    }

    [[nodiscard]] bool TrySurfacePendingManifest(const SessionUpdaterConfig& snap,
                                                 const std::string& current)
    {
        if (snap.data_dir.empty() || snap.install_dir.empty())
        {
            return false;
        }
        PendingUpdateManifest pending{};
        std::string err;
        if (!ReadPendingUpdate(snap.data_dir, pending, err) ||
            !ValidatePendingUpdate(pending, snap.install_dir, err))
        {
            return false;
        }
        SetStatus("Update ready for next launch: v" + pending.version);
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = pending.version,
            .title = "Update Ready for Next Launch",
            .summary = "A verified update is staged and will apply automatically on restart.",
            .forced = pending.forced,
            .pending_ready = true,
        });
        return true;
    }

    [[nodiscard]] static bool WriteStagedPending(const SessionUpdaterConfig& snap,
                                                 const UpdateCheck& check,
                                                 const UpdateDirectories& layout,
                                                 const std::string& sha256, bool force,
                                                 std::string& error_out)
    {
        const PendingUpdateManifest manifest{
            .version = check.latest_version,
            .tag = check.tag,
            .staging_dir = layout.staging_dir,
            .backup_dir = layout.backup_dir,
            .archive_sha256 = sha256,
            .apply_on_next_launch = true,
            .forced = force,
            .channel = snap.source.channel,
        };
        if (!WritePendingUpdate(snap.data_dir, manifest, error_out))
        {
            core::RemoveDirectoryQuietly(layout.staging_dir);
            return false;
        }
        return true;
    }

    [[nodiscard]] bool StageInternal(const SessionUpdaterConfig& snap, const UpdateCheck& check,
                                     const UpdateFetchFn& fetch, bool force,
                                     PendingUpdateManifest& out_manifest)
    {
        const bool allow_current =
            force && CompareVersions(check.latest_version, check.current_version) == 0;
        if (!check.update_available && !allow_current)
        {
            SetStatus("Already up to date (v" + check.current_version + ")");
            SetPhase(UpdateLifecyclePhase::Idle);
            return false;
        }
        const std::filesystem::path temp_root =
            platform::ResolveWritableUpdateTempRoot(snap.data_dir);
        const UpdateProgressFn progress = [this, version = check.latest_version](UpdatePhase p)
        {
            switch (p)
            {
            case UpdatePhase::Downloading:
                SetPhase(UpdateLifecyclePhase::Downloading);
                SetStatus("Downloading update v" + version + "...");
                break;
            case UpdatePhase::Verifying:
                SetPhase(UpdateLifecyclePhase::Verifying);
                SetStatus("Verifying update v" + version + "...");
                break;
            case UpdatePhase::Extracting:
                SetPhase(UpdateLifecyclePhase::Extracting);
                SetStatus("Extracting update v" + version + "...");
                break;
            case UpdatePhase::Ready:
                SetPhase(UpdateLifecyclePhase::Staging);
                SetStatus("Staging update v" + version + "...");
                break;
            case UpdatePhase::Idle:
            case UpdatePhase::Checking:
            case UpdatePhase::Applying:
            case UpdatePhase::Failed:
                break;
            }
        };
        const UpdateStaged staged = StageUpdate(check, temp_root, fetch, progress, force);
        if (!staged.ok)
        {
            Fail("Update stage failed: " + staged.message);
            return false;
        }
        const UpdateDirectories layout = ResolveUpdateDirectories(snap.install_dir);
        const UpdateApplyResult prepared = PrepareStagedUpdate(
            layout.install_dir, staged.payload_dir, layout.staging_dir, layout.backup_dir);
        if (!staged.work_dir.empty())
        {
            core::RemoveDirectoryQuietly(staged.work_dir);
        }
        if (!prepared.ok)
        {
            Fail("Update prepare failed: " + prepared.message);
            return false;
        }
        std::string write_err;
        if (!WriteStagedPending(snap, check, layout, staged.archive_sha256, force, write_err))
        {
            Fail("Update manifest failed: " + write_err);
            return false;
        }
        out_manifest = PendingUpdateManifest{
            .version = check.latest_version,
            .tag = check.tag,
            .staging_dir = layout.staging_dir,
            .backup_dir = layout.backup_dir,
            .archive_sha256 = staged.archive_sha256,
            .apply_on_next_launch = true,
            .forced = force,
            .channel = snap.source.channel,
        };
        return true;
    }

    void HandleAutoApply(const SessionUpdaterConfig& snap, const UpdateCheck& check,
                         const UpdateFetchFn& fetch, const std::string& current)
    {
        PendingUpdateManifest staged{};
        if (!StageInternal(snap, check, fetch, false, staged))
        {
            return;
        }
        SetStatus("Update ready for next launch: v" + staged.version);
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = staged.version,
            .title = "Update Ready for Next Launch",
            .summary = MakePromptSummary(check.release_notes,
                                         "A verified update will apply on next launch."),
            .forced = false,
            .pending_ready = true,
        });
    }

    void PresentAvailableUpdate(const SessionUpdaterConfig& snap, const UpdateCheck& check,
                                const std::string& current, bool startup)
    {
        SetStatus("Update available: v" + check.latest_version);
        SetPhase(UpdateLifecyclePhase::Idle);
        if (startup && !snap.prompt_enabled)
        {
            return;
        }
        const std::string title =
            check.release_title.empty() ? ("Release " + check.latest_version) : check.release_title;
        PushPrompt(
            ui::UpdatePromptInfo{
                .current_version = StripVersionBuildMetadata(current),
                .latest_version = StripVersionBuildMetadata(check.latest_version),
                .title = title,
                .summary = MakePromptSummary(check.release_notes,
                                             "A verified update is ready to download."),
                .forced = false,
                .pending_ready = false,
                .user_initiated = !startup,
            },
            !startup);
    }

    void RunCheckJob(bool startup, bool ignore_skip)
    {
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        if (startup && TrySurfacePendingManifest(snap, current))
        {
            return;
        }
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus("Checking for updates...");
        const UpdateFetchFn fetch = MakeFetcher(snap);
        const UpdateCheck check = CheckForUpdateWithSourceAndFetcher(snap.source, fetch, current);
        if (!check.ok)
        {
            Fail("Update check failed: " + check.error);
            return;
        }
        if (!check.update_available)
        {
            SetStatus("Up to date (v" + current + ")");
            SetPhase(UpdateLifecyclePhase::Idle);
            return;
        }
        if (!ignore_skip && !snap.skip_version.empty() &&
            SameReleaseVersion(check.latest_version, snap.skip_version))
        {
            SetStatus("Update v" + check.latest_version + " skipped");
            SetPhase(UpdateLifecyclePhase::Idle);
            return;
        }
        if (startup && snap.auto_apply)
        {
            HandleAutoApply(snap, check, fetch, current);
            return;
        }
        PresentAvailableUpdate(snap, check, current, startup);
    }

    void RunStageJob(bool force)
    {
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus(force ? "Re-verifying and staging update..." : "Checking update to stage...");
        const UpdateFetchFn fetch = MakeFetcher(snap);
        const UpdateCheck check = CheckForUpdateWithSourceAndFetcher(snap.source, fetch, current);
        if (!check.ok)
        {
            Fail("Update check failed: " + check.error);
            return;
        }
        PendingUpdateManifest staged{};
        if (!StageInternal(snap, check, fetch, force, staged))
        {
            return;
        }
        SetStatus("Update ready for next launch: v" + staged.version);
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = staged.version,
            .title = "Update Ready for Next Launch",
            .summary = "A verified update is staged and will apply on next launch.",
            .forced = force,
            .pending_ready = true,
        });
    }

    [[nodiscard]] static bool InvokeSchedule(const SessionUpdaterConfig& snap,
                                             const PendingUpdateManifest& manifest,
                                             std::string& error_out)
    {
        if (snap.schedule_fn)
        {
            return snap.schedule_fn(manifest, error_out);
        }
        const std::filesystem::path helper =
            SelectUpdateHelperExecutable(snap.install_dir, snap.executable);
        return platform::ScheduleSelfUpdate(snap.install_dir, manifest.staging_dir,
                                            manifest.backup_dir, snap.executable, helper, {},
                                            snap.data_dir, snap.launch_args, &error_out);
    }

    void RunApplyNowJob(bool force)
    {
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        const UpdateFetchFn fetch = MakeFetcher(snap);
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus("Checking for updates...");
        const UpdateCheck check = CheckForUpdateWithSourceAndFetcher(snap.source, fetch, current);
        PendingUpdateManifest manifest{};
        if (!check.ok)
        {
            if (force || !TryLoadValidPending(snap, manifest))
            {
                Fail("Update check failed: " + check.error);
                return;
            }
            core::Log::Info("updater",
                            "Update check failed ({}); applying verified staged update v{}",
                            check.error, manifest.version);
        }
        else
        {
            const bool reuse_pending = !force && TryLoadValidPending(snap, manifest) &&
                                       manifest.version == check.latest_version;
            if (!reuse_pending && !StageInternal(snap, check, fetch, force, manifest))
            {
                return;
            }
        }
        SetPhase(UpdateLifecyclePhase::Applying);
        SetStatus("Applying update v" + manifest.version + " and restarting...");
        std::string sched_err;
        if (!InvokeSchedule(snap, manifest, sched_err))
        {
            Fail("Update relaunch failed: " + sched_err);
            core::Log::Warn("updater", "Failed to schedule update: {}", sched_err);
            return;
        }
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        quit_requested.store(true, std::memory_order_release);
    }

    void RunVerifyJob()
    {
        SetPhase(UpdateLifecyclePhase::Verifying);
        const SessionUpdaterConfig snap = SnapshotConfig();
        std::error_code ec;
        if (snap.executable.empty() || !std::filesystem::is_regular_file(snap.executable, ec))
        {
            Fail("Verify failed: executable missing");
            return;
        }
        if (!snap.module_path.empty() && snap.module_path != "static" &&
            !std::filesystem::is_regular_file(snap.module_path, ec))
        {
            Fail("Verify failed: game module missing");
            return;
        }
        const std::filesystem::path pending_path = PendingUpdatePath(snap.data_dir);
        if (std::filesystem::exists(pending_path, ec))
        {
            PendingUpdateManifest pending{};
            std::string err;
            if (!ReadPendingUpdate(snap.data_dir, pending, err) ||
                !ValidatePendingUpdate(pending, snap.install_dir, err))
            {
                Fail("Verify failed: pending update corrupted (" + err + ")");
                return;
            }
            SetStatus("Verified install and staged update v" + pending.version);
            SetPhase(UpdateLifecyclePhase::ReadyToRestart);
            return;
        }
        SetStatus("Verified install files (no pending update)");
        SetPhase(UpdateLifecyclePhase::Idle);
    }
};

SessionUpdater::SessionUpdater() : m_impl(std::make_unique<Impl>(m_quit_requested)) {}

SessionUpdater::~SessionUpdater() = default;

void SessionUpdater::Configure(SessionUpdaterConfig config)
{
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    m_impl->cfg = std::move(config);
    m_quit_requested.store(false, std::memory_order_release);
}

void SessionUpdater::StartStartupCheck()
{
    m_impl->Enqueue([impl = m_impl.get()]() { impl->RunCheckJob(true, false); });
}

void SessionUpdater::CheckAsync()
{
    m_impl->Enqueue([impl = m_impl.get()]() { impl->RunCheckJob(false, true); });
}

void SessionUpdater::StageNextLaunchAsync(bool force)
{
    m_impl->Enqueue([impl = m_impl.get(), force]() { impl->RunStageJob(force); });
}

void SessionUpdater::ApplyNowAsync(bool force)
{
    m_impl->Enqueue([impl = m_impl.get(), force]() { impl->RunApplyNowJob(force); });
}

void SessionUpdater::ForceReinstallAsync()
{
    StageNextLaunchAsync(true);
}

void SessionUpdater::VerifyFilesAsync()
{
    m_impl->Enqueue([impl = m_impl.get()]() { impl->RunVerifyJob(); });
}

void SessionUpdater::SkipVersion(std::string_view version)
{
    std::function<void(std::string_view)> persist_cb;
    std::filesystem::path data_dir;
    {
        const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
        m_impl->cfg.skip_version.assign(version);
        data_dir = m_impl->cfg.data_dir;
        if (m_impl->pending_prompt && m_impl->pending_prompt->latest_version == version)
        {
            m_impl->pending_prompt.reset();
            m_impl->has_pending_prompt.store(false, std::memory_order_release);
        }
        m_impl->status = "Skipped update v" + std::string(version);
        persist_cb = m_impl->cfg.on_skip_version;
    }
    m_impl->CancelStagedVersion(data_dir, version);
    if (persist_cb)
    {
        persist_cb(version);
    }
}

void SessionUpdater::WaitIdle()
{
    std::unique_lock<std::mutex> lock(m_impl->queue_mutex);
    m_impl->idle_cv.wait(
        lock, [this]()
        { return m_impl->queue.empty() && m_impl->worker_state != Impl::WorkerState::Running; });
}

std::string SessionUpdater::StatusSummary() const
{
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    return m_impl->status;
}

std::optional<ui::UpdatePromptInfo> SessionUpdater::PollPrompt()
{
    if (!m_impl->has_pending_prompt.load(std::memory_order_acquire))
    {
        return std::nullopt;
    }
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    std::optional<ui::UpdatePromptInfo> out = std::move(m_impl->pending_prompt);
    m_impl->pending_prompt.reset();
    m_impl->has_pending_prompt.store(false, std::memory_order_release);
    return out;
}

UpdateLifecyclePhase SessionUpdater::LifecyclePhase() const noexcept
{
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    return m_impl->phase.Current();
}

bool SessionUpdater::QuitRequested() const noexcept
{
    return m_quit_requested.load(std::memory_order_acquire);
}

#else

struct SessionUpdater::Impl
{
};

SessionUpdater::SessionUpdater() = default;
SessionUpdater::~SessionUpdater() = default;

void SessionUpdater::Configure(SessionUpdaterConfig) {}

void SessionUpdater::StartStartupCheck() {}

void SessionUpdater::CheckAsync() {}

void SessionUpdater::StageNextLaunchAsync(bool) {}

void SessionUpdater::ApplyNowAsync(bool) {}

void SessionUpdater::ForceReinstallAsync() {}

void SessionUpdater::VerifyFilesAsync() {}

void SessionUpdater::SkipVersion(std::string_view) {}

void SessionUpdater::WaitIdle() {}

std::string SessionUpdater::StatusSummary() const
{
    return "Updates unavailable";
}

std::optional<ui::UpdatePromptInfo> SessionUpdater::PollPrompt()
{
    return std::nullopt;
}

UpdateLifecyclePhase SessionUpdater::LifecyclePhase() const noexcept
{
    return UpdateLifecyclePhase::Idle;
}

bool SessionUpdater::QuitRequested() const noexcept
{
    return false;
}

#endif

} // namespace runtime
