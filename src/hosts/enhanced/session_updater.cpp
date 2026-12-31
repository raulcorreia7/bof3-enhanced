#include "hosts/enhanced/session_updater.h"

#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/state_machine.h"
#include "engine/platform/os/os.h"
#include "engine/platform/window/update_process.h"
#include "engine/ui/screens/overlay.h"
#include "engine/updater/update.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace runtime
{

namespace
{
constexpr std::string_view kLauncherExeName =
    core::kPlatformWindows ? "bof3-launcher.exe" : "bof3-launcher";
} // namespace

std::filesystem::path SelectUpdateHelperExecutable(const std::filesystem::path& install_dir,
                                                   const std::filesystem::path& fallback_exe)
{
    if (!install_dir.empty())
    {
        const std::filesystem::path launcher = install_dir / kLauncherExeName;
        if (core::fs::IsRegularFile(launcher))
        {
            return launcher;
        }
    }
    return fallback_exe;
}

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

[[nodiscard]] std::string DisplayVersion(std::string_view version)
{
    const std::string formatted = core::FormatDisplayVersion(version);
    return formatted.empty() ? std::string(version) : formatted;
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
    std::string status = "Ready to check for updates";
    std::string progress_version;
    std::string last_error;
    std::size_t downloaded_bytes = 0U;
    std::size_t total_bytes = 0U;
    float progress_fraction = 0.0F;
    core::StateMachine<UpdateLifecyclePhase, CanTransitionUpdateLifecycle> phase{
        UpdateLifecyclePhase::Idle};
    std::optional<UpdateCheck> cached_check;
    std::optional<ui::UpdatePromptInfo> pending_prompt;
    std::atomic<bool> has_pending_prompt{false};
    std::atomic<bool> cancel_requested{false};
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
        if constexpr (!core::kSupportsBackgroundThreads)
        {
            return;
        }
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

    void SetProgress(std::size_t downloaded, std::size_t total, float fraction,
                     std::string version = {})
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        downloaded_bytes = downloaded;
        total_bytes = total;
        progress_fraction = fraction;
        if (!version.empty())
        {
            progress_version = std::move(version);
        }
    }

    void ClearProgress()
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        downloaded_bytes = 0U;
        total_bytes = 0U;
        progress_fraction = 0.0F;
        last_error.clear();
    }

    void Fail(std::string next_status)
    {
        std::function<void(UpdateLifecyclePhase)> observer;
        bool transitioned = false;
        {
            const std::lock_guard<std::mutex> lock(state_mutex);
            status = std::move(next_status);
            last_error = status;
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

    void CancelActive()
    {
        cancel_requested.store(true, std::memory_order_release);
        const UpdateLifecyclePhase current = LifecyclePhaseLocked();
        if (current == UpdateLifecyclePhase::Checking ||
            current == UpdateLifecyclePhase::Downloading ||
            current == UpdateLifecyclePhase::Verifying ||
            current == UpdateLifecyclePhase::Extracting || current == UpdateLifecyclePhase::Staging)
        {
            SetPhase(UpdateLifecyclePhase::Idle);
            SetStatus("Update canceled");
            ClearProgress();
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
            core::os::RemoveDirectoryQuietly(pending.staging_dir);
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
        if (snap.fetch_fn)
        {
            return snap.fetch_fn;
        }
        ResolvedUpdateSource resolved;
        std::string source_error;
        const bool custom =
            ResolveUpdateSource(snap.source, resolved, source_error) && resolved.custom;
        return MakeUpdateFetcher(custom);
    }

    [[nodiscard]] static std::string ResolveCurrentVersion(const SessionUpdaterConfig& snap)
    {
        return snap.current_version.empty() ? std::string(core::GetBuildInfo().version)
                                            : snap.current_version;
    }

    [[nodiscard]] std::optional<UpdateCheck> GetCachedCheck(std::string_view current) const
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        if (cached_check && cached_check->ok &&
            SameReleaseVersion(cached_check->current_version, current))
        {
            return cached_check;
        }
        return std::nullopt;
    }

    void StoreCachedCheck(const UpdateCheck& check)
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        cached_check = check;
    }

    void InvalidateCachedCheck()
    {
        const std::lock_guard<std::mutex> lock(state_mutex);
        cached_check.reset();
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
        if (!pending.forced && CompareVersions(pending.version, current) <= 0)
        {
            if (!pending.staging_dir.empty())
            {
                core::os::RemoveDirectoryQuietly(pending.staging_dir);
            }
            (void)ClearPendingUpdate(snap.data_dir);
            return false;
        }
        SetStatus(std::format("Ready to restart: {}", DisplayVersion(pending.version)));
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = pending.version,
            .title = "Update Ready for Next Launch",
            .summary = "A verified update is staged and will apply automatically on restart.",
            .release_notes = {},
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
            core::os::RemoveDirectoryQuietly(layout.staging_dir);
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
            SetStatus(std::format("Up to date ({})", DisplayVersion(check.current_version)));
            SetPhase(UpdateLifecyclePhase::Idle);
            return false;
        }
        const std::filesystem::path temp_root =
            platform::ResolveWritableUpdateTempRoot(snap.data_dir);
        const std::string ver_label = DisplayVersion(check.latest_version);
        ClearProgress();
        SetProgress(0U, check.asset_size, 0.1F, ver_label);
        const UpdateFetchFn cancellable_fetch =
            [this, &fetch, &check, ver_label](std::string_view url,
                                              std::size_t max_bytes) -> UpdateFetchResult
        {
            if (cancel_requested.load(std::memory_order_acquire))
            {
                return {.ok = false, .body = {}, .error = "Update canceled"};
            }
            UpdateFetchResult res = fetch(url, max_bytes);
            if (res.ok && url == check.asset_url)
            {
                SetProgress(res.body.size(), std::max(check.asset_size, res.body.size()), 0.55F,
                            ver_label);
            }
            return res;
        };
        const UpdateProgressFn progress = [this, ver_label, total = check.asset_size](UpdatePhase p)
        {
            switch (p)
            {
            case UpdatePhase::Downloading:
                SetPhase(UpdateLifecyclePhase::Downloading);
                SetProgress(0U, total, 0.25F, ver_label);
                SetStatus(std::format("Downloading update {}...", ver_label));
                break;
            case UpdatePhase::Verifying:
                SetPhase(UpdateLifecyclePhase::Verifying);
                SetProgress(total, total, 0.65F, ver_label);
                SetStatus(std::format("Verifying SHA-256 for {}...", ver_label));
                break;
            case UpdatePhase::Extracting:
                SetPhase(UpdateLifecyclePhase::Extracting);
                SetProgress(total, total, 0.80F, ver_label);
                SetStatus(std::format("Extracting update {}...", ver_label));
                break;
            case UpdatePhase::Ready:
                SetPhase(UpdateLifecyclePhase::Staging);
                SetProgress(total, total, 0.92F, ver_label);
                SetStatus(std::format("Staging update {}...", ver_label));
                break;
            case UpdatePhase::Idle:
            case UpdatePhase::Checking:
            case UpdatePhase::Applying:
            case UpdatePhase::Failed:
                break;
            }
        };
        const UpdateStaged staged =
            StageUpdate(check, temp_root, cancellable_fetch, progress, force);
        if (cancel_requested.load(std::memory_order_acquire))
        {
            if (!staged.work_dir.empty())
            {
                core::os::RemoveDirectoryQuietly(staged.work_dir);
            }
            ClearProgress();
            SetStatus("Update canceled");
            SetPhase(UpdateLifecyclePhase::Idle);
            return false;
        }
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
            core::os::RemoveDirectoryQuietly(staged.work_dir);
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
        SetStatus(std::format("Ready to restart: {}", DisplayVersion(staged.version)));
        SetProgress(check.asset_size, check.asset_size, 1.0F, DisplayVersion(staged.version));
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = staged.version,
            .title = "Update Ready for Next Launch",
            .summary = MakePromptSummary(check.release_notes,
                                         "A verified update will apply on next launch."),
            .release_notes = check.release_notes,
            .asset_size = check.asset_size,
            .forced = false,
            .pending_ready = true,
        });
    }

    void PresentAvailableUpdate(const SessionUpdaterConfig& snap, const UpdateCheck& check,
                                const std::string& current, bool startup)
    {
        SetStatus(std::format("Update available: {}", DisplayVersion(check.latest_version)));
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
                .release_notes = check.release_notes,
                .asset_size = check.asset_size,
                .forced = false,
                .pending_ready = false,
                .user_initiated = !startup,
            },
            !startup);
    }

    void RunCheckJob(bool startup, bool ignore_skip)
    {
        cancel_requested.store(false, std::memory_order_release);
        ClearProgress();
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        if (startup && TrySurfacePendingManifest(snap, current))
        {
            return;
        }
        InvalidateCachedCheck();
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus("Checking for updates...");
        const UpdateFetchFn fetch = MakeFetcher(snap);
        const UpdateCheck check = CheckForUpdateWithSourceAndFetcher(snap.source, fetch, current);
        if (!check.ok)
        {
            Fail("Update check failed: " + check.error);
            return;
        }
        StoreCachedCheck(check);
        if (!check.update_available)
        {
            SetStatus(std::format("Up to date ({})", DisplayVersion(current)));
            SetPhase(UpdateLifecyclePhase::Idle);
            return;
        }
        if (!ignore_skip && !snap.skip_version.empty() &&
            SameReleaseVersion(check.latest_version, snap.skip_version))
        {
            SetStatus(std::format("Update {} skipped", DisplayVersion(check.latest_version)));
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

    [[nodiscard]] UpdateCheck ResolveOrFetchCheck(const SessionUpdaterConfig& snap,
                                                  const UpdateFetchFn& fetch,
                                                  const std::string& current)
    {
        if (auto cached = GetCachedCheck(current))
        {
            return std::move(*cached);
        }
        UpdateCheck check = CheckForUpdateWithSourceAndFetcher(snap.source, fetch, current);
        if (check.ok)
        {
            StoreCachedCheck(check);
        }
        return check;
    }

    void RunStageJob(bool force)
    {
        cancel_requested.store(false, std::memory_order_release);
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus(force ? "Re-verifying and staging update..." : "Checking update to stage...");
        const UpdateFetchFn fetch = MakeFetcher(snap);
        const UpdateCheck check = ResolveOrFetchCheck(snap, fetch, current);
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
        SetStatus(std::format("Ready to restart: {}", DisplayVersion(staged.version)));
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        PushPrompt(ui::UpdatePromptInfo{
            .current_version = current,
            .latest_version = staged.version,
            .title = "Update Ready for Next Launch",
            .summary = "A verified update is staged and will apply on next launch.",
            .release_notes = {},
            .asset_size = check.asset_size,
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
        cancel_requested.store(false, std::memory_order_release);
        const SessionUpdaterConfig snap = SnapshotConfig();
        const std::string current = ResolveCurrentVersion(snap);
        const UpdateFetchFn fetch = MakeFetcher(snap);
        SetPhase(UpdateLifecyclePhase::Checking);
        SetStatus("Checking for updates...");
        const UpdateCheck check = ResolveOrFetchCheck(snap, fetch, current);
        PendingUpdateManifest manifest{};
        if (!check.ok)
        {
            if (force || !TryLoadValidPending(snap, manifest))
            {
                Fail("Update check failed: " + check.error);
                return;
            }
            core::Log::Info("updater",
                            "Update check failed ({}); applying verified staged update {}",
                            check.error, DisplayVersion(manifest.version));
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
        SetStatus(
            std::format("Applying update {} and restarting...", DisplayVersion(manifest.version)));
        std::string sched_err;
        if (!InvokeSchedule(snap, manifest, sched_err))
        {
            Fail("Update relaunch failed: " + sched_err);
            core::Log::Warn("updater", "Failed to schedule update: {}", sched_err);
            return;
        }
        // The helper now owns the staging directory. A second launch must not schedule it again.
        if (!ClearPendingUpdate(snap.data_dir, &sched_err))
        {
            core::Log::Warn("updater", "Failed to clear scheduled update marker: {}", sched_err);
        }
        SetPhase(UpdateLifecyclePhase::ReadyToRestart);
        quit_requested.store(true, std::memory_order_release);
    }

    void RunVerifyJob()
    {
        SetPhase(UpdateLifecyclePhase::Verifying);
        const SessionUpdaterConfig snap = SnapshotConfig();
        if (snap.executable.empty() || !core::fs::IsRegularFile(snap.executable))
        {
            Fail("Verify failed: executable missing");
            return;
        }
        if (!snap.module_path.empty() && snap.module_path != "static" &&
            !core::fs::IsRegularFile(snap.module_path))
        {
            Fail("Verify failed: game module missing");
            return;
        }
        const std::filesystem::path pending_path = PendingUpdatePath(snap.data_dir);
        if (core::fs::Exists(pending_path))
        {
            PendingUpdateManifest pending{};
            std::string err;
            if (!ReadPendingUpdate(snap.data_dir, pending, err) ||
                !ValidatePendingUpdate(pending, snap.install_dir, err))
            {
                Fail("Verify failed: pending update corrupted (" + err + ")");
                return;
            }
            SetStatus(std::format("Verified install and staged update {}",
                                  DisplayVersion(pending.version)));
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
    m_impl->cached_check.reset();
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

void SessionUpdater::Cancel()
{
    m_impl->CancelActive();
}

void SessionUpdater::SkipVersion(std::string_view version)
{
    std::function<void(std::string_view)> persist_cb;
    std::filesystem::path data_dir;
    {
        const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
        m_impl->cfg.skip_version.assign(version);
        data_dir = m_impl->cfg.data_dir;
        if (m_impl->pending_prompt &&
            SameReleaseVersion(m_impl->pending_prompt->latest_version, version))
        {
            m_impl->pending_prompt.reset();
            m_impl->has_pending_prompt.store(false, std::memory_order_release);
        }
        m_impl->status = std::format("Skipped update {}", DisplayVersion(version));
        persist_cb = m_impl->cfg.on_skip_version;
    }
    m_impl->CancelStagedVersion(data_dir, version);
    if (persist_cb)
    {
        persist_cb(version);
    }
}

void SessionUpdater::ClearSkippedVersion()
{
    std::function<void(std::string_view)> persist_cb;
    {
        const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
        m_impl->cfg.skip_version.clear();
        m_impl->status = "Cleared skipped update version";
        persist_cb = m_impl->cfg.on_skip_version;
    }
    if (persist_cb)
    {
        persist_cb("");
    }
}

void SessionUpdater::SetChannel(std::string_view channel)
{
    if (!IsValidUpdateChannel(channel))
    {
        return;
    }
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    m_impl->cfg.source.channel.assign(channel);
    m_impl->cached_check.reset();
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

ui::UpdateProgressInfo SessionUpdater::Progress() const
{
    const std::lock_guard<std::mutex> lock(m_impl->state_mutex);
    const UpdateLifecyclePhase current = m_impl->phase.Current();
    ui::UpdateProgressInfo out;
    out.version = m_impl->progress_version;
    out.downloaded_bytes = m_impl->downloaded_bytes;
    out.total_bytes = m_impl->total_bytes;
    out.fraction = m_impl->progress_fraction;
    out.error = m_impl->last_error;
    switch (current)
    {
    case UpdateLifecyclePhase::Checking:
        out.phase = "Checking";
        out.active = true;
        out.indeterminate = true;
        break;
    case UpdateLifecyclePhase::Downloading:
        out.phase = "Downloading";
        out.active = true;
        out.indeterminate = out.total_bytes == 0U && out.fraction <= 0.0F;
        break;
    case UpdateLifecyclePhase::Verifying:
        out.phase = "Verifying SHA-256";
        out.active = true;
        break;
    case UpdateLifecyclePhase::Extracting:
        out.phase = "Extracting";
        out.active = true;
        break;
    case UpdateLifecyclePhase::Staging:
        out.phase = "Staging";
        out.active = true;
        break;
    case UpdateLifecyclePhase::Applying:
        out.phase = "Applying";
        out.active = true;
        break;
    case UpdateLifecyclePhase::ReadyToRestart:
        out.phase = "Ready to Restart";
        out.fraction = 1.0F;
        out.ready_to_restart = true;
        break;
    case UpdateLifecyclePhase::Failed:
        out.phase = "Failed";
        out.failed = true;
        break;
    case UpdateLifecyclePhase::Idle:
    case UpdateLifecyclePhase::Stopping:
        out.phase = "Idle";
        break;
    }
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

} // namespace runtime
