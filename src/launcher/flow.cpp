#include "launcher/flow.h"

#include "base/build_info.h"
#include "base/fs.h"
#include "base/os.h"
#include "platform/window/update_process.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <thread>
#include <utility>

namespace launcher
{
namespace
{

constexpr float kCheckProgress = 0.08F;
constexpr float kDownloadProgress = 0.30F;
constexpr float kVerifyProgress = 0.55F;
constexpr float kExtractProgress = 0.75F;
constexpr float kPrepareProgress = 0.88F;
constexpr float kApplyProgress = 0.96F;

std::int64_t NowUnix()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

Phase PhaseForCore(engine::UpdatePhase phase) noexcept
{
    switch (phase)
    {
    case engine::UpdatePhase::Checking:
        return Phase::Checking;
    case engine::UpdatePhase::Downloading:
        return Phase::Downloading;
    case engine::UpdatePhase::Verifying:
        return Phase::Verifying;
    case engine::UpdatePhase::Extracting:
        return Phase::Extracting;
    case engine::UpdatePhase::Applying:
        return Phase::Preparing;
    case engine::UpdatePhase::Ready:
        return Phase::Preparing;
    case engine::UpdatePhase::Failed:
        return Phase::Failed;
    case engine::UpdatePhase::Idle:
        break;
    }
    return Phase::Downloading;
}

float FractionForCore(engine::UpdatePhase phase) noexcept
{
    switch (phase)
    {
    case engine::UpdatePhase::Checking:
        return kCheckProgress;
    case engine::UpdatePhase::Downloading:
        return kDownloadProgress;
    case engine::UpdatePhase::Verifying:
        return kVerifyProgress;
    case engine::UpdatePhase::Extracting:
        return kExtractProgress;
    case engine::UpdatePhase::Applying:
        return kPrepareProgress;
    case engine::UpdatePhase::Ready:
        return kApplyProgress;
    case engine::UpdatePhase::Failed:
    case engine::UpdatePhase::Idle:
        break;
    }
    return kDownloadProgress;
}

std::string PlainFailure(std::string_view detail, bool verify_like, bool extract_like)
{
    if (verify_like)
    {
        return "The downloaded update did not pass verification and was discarded. Try again.";
    }
    if (extract_like)
    {
        return "The update archive could not be prepared. Try again.";
    }
    if (detail.empty())
    {
        return "The update did not finish. You can keep playing and try again later.";
    }
    return "The update could not be completed. Check your connection and try again.";
}

bool LooksLikeVerificationFailure(std::string_view detail) noexcept
{
    return detail.find("SHA-256") != std::string_view::npos ||
           detail.find("checksum") != std::string_view::npos ||
           detail.find("digest") != std::string_view::npos ||
           detail.find("size mismatch") != std::string_view::npos ||
           detail.find("outside the") != std::string_view::npos;
}

bool LooksLikeExtractionFailure(std::string_view detail) noexcept
{
    return detail.find("archive") != std::string_view::npos ||
           detail.find("extract") != std::string_view::npos;
}

} // namespace

struct UpdateSession::Shared
{
    mutable std::mutex mutex;
    SessionSnapshot snapshot;
    bool check_busy = false;
    bool update_busy = false;
    engine::ContentPlan content_plan;
    engine::ResolvedContentSource content_source;
};

UpdateSession::UpdateSession(Invocation invocation)
    : m_invocation(std::move(invocation)), m_shared(std::make_shared<Shared>())
{
}

UpdateSession::~UpdateSession() = default;

void UpdateSession::StartCheck()
{
    {
        const std::scoped_lock lock(m_shared->mutex);
        if (m_shared->check_busy)
        {
            return;
        }
        m_shared->check_busy = true;
        m_shared->snapshot = {};
        m_shared->snapshot.phase = Phase::Checking;
        m_shared->snapshot.progress = kCheckProgress;
        m_shared->snapshot.indeterminate = true;
        m_shared->content_plan = {};
        m_shared->content_source = {};
    }
    SpawnCheck();
}

void UpdateSession::SpawnCheck()
{
    const auto shared = m_shared;
    const Settings settings = m_invocation.settings;
    const std::filesystem::path install_dir = m_invocation.install_dir;
    const std::filesystem::path data_root = m_invocation.settings_file.parent_path();
    std::thread(
        [shared, settings, install_dir, data_root]()
        {
            const auto fail = [shared](std::string plain, std::string detail)
            {
                const std::scoped_lock lock(shared->mutex);
                shared->check_busy = false;
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                shared->snapshot.phase = Phase::Failed;
                shared->snapshot.error = std::move(plain);
                shared->snapshot.technical_detail = std::move(detail);
            };
            const std::int64_t now_unix = NowUnix();
            if (!AutomaticCheckDue(data_root, settings.check_frequency_hours, now_unix))
            {
                const std::scoped_lock lock(shared->mutex);
                shared->check_busy = false;
                shared->snapshot.phase = Phase::UpToDate;
                shared->snapshot.technical_detail = "automatic update check skipped by frequency";
                return;
            }

            const engine::UpdateSourceConfig source_config = settings.SourceConfig();
            engine::ResolvedUpdateSource resolved;
            std::string source_error;
            if (!engine::ResolveUpdateSource(source_config, resolved, source_error))
            {
                fail("The update source settings are not valid. Check bof3.toml or play without "
                     "updating.",
                     std::move(source_error));
                return;
            }
            const engine::UpdateFetchFn self_fetch = engine::MakeUpdateFetcher(resolved.custom);
            engine::UpdateCheck check = engine::CheckForUpdateWithSourceAndFetcher(
                source_config, self_fetch, engine::GetBuildInfo().version);

            engine::ResolvedContentSource content_source;
            std::string content_error;
            if (!engine::ResolveContentSource(settings.ContentConfig(), install_dir, data_root,
                                              content_source, content_error))
            {
                fail("The registered content settings are not valid. Check bof3.toml or play "
                     "without updating.",
                     std::move(content_error));
                return;
            }
            engine::ContentPlan plan;
            plan.ok = true;
            bool content_loaded = false;
            if (content_source.enabled)
            {
                engine::ContentRegistry registry;
                const engine::UpdateFetchFn content_fetch =
                    engine::MakeUpdateFetcher(content_source.custom);
                if (!engine::LoadContentRegistry(content_source, content_fetch, registry,
                                                 content_error))
                {
                    if (content_source.local_file || check.ok)
                    {
                        fail("The registered content manifest could not be loaded. You can keep "
                             "playing and update later.",
                             std::move(content_error));
                        return;
                    }
                }
                else
                {
                    engine::ContentState state;
                    if (!engine::LoadContentState(data_root / engine::kContentStateFileName, state,
                                                  content_error))
                    {
                        fail("The registered content state could not be read. You can keep playing "
                             "or update with the installer.",
                             std::move(content_error));
                        return;
                    }
                    plan = engine::PlanContentUpdates(registry, state, install_dir, data_root,
                                                      settings.channel, content_source.custom);
                    if (!plan.ok)
                    {
                        fail("Registered content updates could not be prepared for this launcher.",
                             std::move(plan.error));
                        return;
                    }
                    content_loaded = true;
                }
            }
            const bool skipped = !settings.skip_version.empty() && check.ok &&
                                 settings.skip_version == check.latest_version;
            const bool self_available = check.ok && check.update_available && !skipped;
            const bool content_available = content_loaded && !plan.Empty();
            {
                const std::scoped_lock lock(shared->mutex);
                shared->check_busy = false;
                shared->snapshot.check = check;
                shared->snapshot.content_summary = engine::ContentPlanSummary(plan);
                shared->snapshot.content_update_count = plan.updates.size() + plan.removals.size();
                shared->snapshot.self_update_available = self_available;
                shared->snapshot.content_update_available = content_available;
                shared->content_plan = plan;
                shared->content_source = content_source;
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                if (!self_available && !content_available)
                {
                    shared->snapshot.phase = Phase::UpToDate;
                    shared->snapshot.technical_detail =
                        check.ok ? std::string{} : std::string(check.error);
                    if (check.ok)
                    {
                        RecordAutomaticCheck(data_root, now_unix);
                    }
                    return;
                }
                shared->snapshot.technical_detail.clear();
                shared->snapshot.phase = Phase::UpdateAvailable;
                if (check.ok)
                {
                    RecordAutomaticCheck(data_root, now_unix);
                }
            }
        })
        .detach();
}

void UpdateSession::StartUpdate()
{
    engine::UpdateCheck check;
    engine::ContentPlan plan;
    engine::ResolvedContentSource content_source;
    bool self_update = false;
    {
        const std::scoped_lock lock(m_shared->mutex);
        if (m_shared->update_busy)
        {
            return;
        }
        if (!m_shared->snapshot.self_update_available &&
            !m_shared->snapshot.content_update_available)
        {
            return;
        }
        check = m_shared->snapshot.check;
        self_update = m_shared->snapshot.self_update_available;
        plan = m_shared->content_plan;
        content_source = m_shared->content_source;
        if (!EnterPhase(m_shared->snapshot.phase, Phase::Downloading))
        {
            return;
        }
        m_shared->update_busy = true;
        m_shared->snapshot.error.clear();
        m_shared->snapshot.technical_detail.clear();
        m_shared->snapshot.progress = kDownloadProgress;
        m_shared->snapshot.indeterminate = false;
    }
    SpawnUpdate(std::move(check), self_update, std::move(plan), std::move(content_source));
}

void UpdateSession::SpawnUpdate(engine::UpdateCheck check, bool self_update,
                                engine::ContentPlan content_plan,
                                engine::ResolvedContentSource content_source)
{
    const auto shared = m_shared;
    const Invocation invocation = m_invocation;
    const std::filesystem::path data_root = invocation.settings_file.parent_path();
    std::thread(
        [shared, invocation, data_root, check = std::move(check), self_update,
         content_plan = std::move(content_plan),
         content_source = std::move(content_source)]() mutable
        {
            const auto fail = [shared](std::string plain, std::string detail)
            {
                const std::scoped_lock lock(shared->mutex);
                shared->update_busy = false;
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                (void)EnterPhase(shared->snapshot.phase, Phase::Failed);
                shared->snapshot.error = std::move(plain);
                shared->snapshot.technical_detail = std::move(detail);
            };
            frontend::CleanupStaleUpdateTemps(data_root);
            std::string temp_error;
            const std::filesystem::path temp_root =
                frontend::ResolveWritableUpdateTempRoot(data_root, &temp_error);
            if (temp_root.empty())
            {
                fail("No writable folder is available for the update. You can keep playing and "
                     "update with the installer.",
                     std::move(temp_error));
                return;
            }
            const bool content_requested = content_plan.ok && !content_plan.Empty();
            engine::UpdateStaged staged_self;
            engine::ContentStaged staged_content;
            engine::UpdateFetchFn self_fetch;
            if (self_update)
            {
                engine::ResolvedUpdateSource resolved;
                std::string source_error;
                if (!engine::ResolveUpdateSource(invocation.settings.SourceConfig(), resolved,
                                                 source_error))
                {
                    fail("The update source settings are not valid.", std::move(source_error));
                    return;
                }
                self_fetch = engine::MakeUpdateFetcher(resolved.custom);
            }
            const auto cleanup_work = [&]()
            {
                if (!staged_content.work_dir.empty())
                {
                    core::RemoveDirectoryQuietly(staged_content.work_dir);
                    staged_content.work_dir.clear();
                }
                if (!staged_self.work_dir.empty())
                {
                    core::RemoveDirectoryQuietly(staged_self.work_dir);
                    staged_self.work_dir.clear();
                }
            };
            const engine::UpdateProgressFn progress = [shared](engine::UpdatePhase phase)
            {
                const Phase next = PhaseForCore(phase);
                if (next == Phase::Failed)
                {
                    return;
                }
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                if (!EnterPhase(shared->snapshot.phase, next))
                {
                    return;
                }
                shared->snapshot.progress = FractionForCore(phase);
                shared->snapshot.indeterminate = phase == engine::UpdatePhase::Checking;
            };
            if (content_requested)
            {
                const engine::UpdateFetchFn content_fetch =
                    engine::MakeUpdateFetcher(content_source.custom);
                staged_content =
                    engine::StageContentUpdates(content_plan, temp_root, content_fetch, progress);
                if (!staged_content.ok)
                {
                    const std::string detail = staged_content.error;
                    cleanup_work();
                    fail(PlainFailure(detail, LooksLikeVerificationFailure(detail),
                                      LooksLikeExtractionFailure(detail)),
                         detail);
                    return;
                }
            }
            if (self_update)
            {
                staged_self = engine::StageUpdate(check, temp_root, self_fetch, progress);
                if (!staged_self.ok)
                {
                    const std::string detail = staged_self.message;
                    cleanup_work();
                    fail(PlainFailure(detail, LooksLikeVerificationFailure(detail),
                                      LooksLikeExtractionFailure(detail)),
                         detail);
                    return;
                }
            }
            {
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    cleanup_work();
                    shared->update_busy = false;
                    return;
                }
                if (EnterPhase(shared->snapshot.phase, Phase::Preparing))
                {
                    shared->snapshot.progress = kPrepareProgress;
                    shared->snapshot.indeterminate = false;
                }
            }
            const engine::UpdateDirectories layout =
                engine::ResolveUpdateDirectories(invocation.install_dir);
            engine::ContentTransaction transaction;
            bool transaction_applied = false;
            const std::filesystem::path state_file = data_root / engine::kContentStateFileName;
            const std::filesystem::path backup_dir = staged_content.work_dir.empty()
                                                         ? std::filesystem::path{}
                                                         : staged_content.work_dir / "backup";
            const auto finish_content_transaction = [&]()
            {
                if (transaction_applied)
                {
                    transaction.Finalize();
                    transaction_applied = false;
                }
            };
            const auto rollback_content = [&]()
            {
                if (transaction_applied)
                {
                    std::string rollback_error;
                    (void)transaction.Rollback(rollback_error);
                    transaction_applied = false;
                }
            };

            if (!self_update)
            {
                {
                    const std::scoped_lock lock(shared->mutex);
                    if (shared->snapshot.phase == Phase::Launching)
                    {
                        cleanup_work();
                        shared->update_busy = false;
                        return;
                    }
                    if (EnterPhase(shared->snapshot.phase, Phase::Applying))
                    {
                        shared->snapshot.progress = kApplyProgress;
                        shared->snapshot.indeterminate = false;
                    }
                }
                if (content_requested)
                {
                    std::string tx_error;
                    if (!transaction.Apply(staged_content, invocation.install_dir, data_root,
                                           state_file, backup_dir, tx_error))
                    {
                        const std::string detail = tx_error;
                        cleanup_work();
                        fail("The registered content update could not be installed. Existing files "
                             "were restored.",
                             detail);
                        return;
                    }
                    transaction_applied = staged_content.HasChanges();
                }
                finish_content_transaction();
                cleanup_work();
                frontend::CleanupStaleUpdateTemps(data_root);
                {
                    const std::scoped_lock lock(shared->mutex);
                    shared->update_busy = false;
                    if (shared->snapshot.phase != Phase::Launching)
                    {
                        (void)EnterPhase(shared->snapshot.phase, Phase::Launching);
                    }
                    shared->snapshot.progress = 1.0F;
                }
                return;
            }

            if (content_requested)
            {
                {
                    const std::scoped_lock lock(shared->mutex);
                    if (shared->snapshot.phase == Phase::Launching)
                    {
                        cleanup_work();
                        shared->update_busy = false;
                        return;
                    }
                }
                std::string tx_error;
                if (!transaction.Apply(staged_content, invocation.install_dir, data_root,
                                       state_file, backup_dir, tx_error))
                {
                    const std::string detail = tx_error;
                    cleanup_work();
                    fail(
                        "The registered content update could not be installed. Existing files were "
                        "restored.",
                        detail);
                    return;
                }
                transaction_applied = staged_content.HasChanges();
                {
                    const std::scoped_lock lock(shared->mutex);
                    if (shared->snapshot.phase == Phase::Launching)
                    {
                        finish_content_transaction();
                        cleanup_work();
                        shared->update_busy = false;
                        return;
                    }
                }
            }
            const engine::UpdateApplyResult prepared = engine::PrepareStagedUpdate(
                layout.install_dir, staged_self.payload_dir, layout.staging_dir, layout.backup_dir);
            if (!staged_self.work_dir.empty())
            {
                core::RemoveDirectoryQuietly(staged_self.work_dir);
                staged_self.work_dir.clear();
            }
            if (!prepared.ok)
            {
                rollback_content();
                const std::string detail = prepared.message;
                cleanup_work();
                fail("The prepared update is incomplete. Your current install was not changed.",
                     detail);
                return;
            }
            {
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    core::RemoveDirectoryQuietly(layout.staging_dir);
                    rollback_content();
                    cleanup_work();
                    shared->update_busy = false;
                    return;
                }
                if (EnterPhase(shared->snapshot.phase, Phase::Applying))
                {
                    shared->snapshot.progress = kApplyProgress;
                    shared->snapshot.indeterminate = false;
                }
            }
#if CORE_PLATFORM_WINDOWS
            std::string schedule_error;
            if (!frontend::ScheduleSelfUpdate(layout.install_dir, layout.staging_dir,
                                              layout.backup_dir, invocation.game_executable,
                                              invocation.launcher_executable, {}, data_root,
                                              invocation.game_args, &schedule_error))
            {
                core::RemoveDirectoryQuietly(layout.staging_dir);
                rollback_content();
                const std::string detail = schedule_error;
                cleanup_work();
                fail("The update could not be installed. Your current install is still usable.",
                     detail);
                return;
            }
            finish_content_transaction();
            cleanup_work();
            {
                const std::scoped_lock lock(shared->mutex);
                shared->snapshot.helper_started = true;
                shared->update_busy = false;
                (void)EnterPhase(shared->snapshot.phase, Phase::Launching);
            }
#else
            const engine::UpdateApplyResult applied = engine::CommitPreparedUpdate(
                layout.install_dir, layout.staging_dir, layout.backup_dir);
            if (!applied.ok)
            {
                core::RemoveDirectoryQuietly(layout.staging_dir);
                rollback_content();
                const std::string detail = applied.message;
                cleanup_work();
                fail("The update could not be installed. Your previous install was restored.",
                     detail);
                return;
            }
            finish_content_transaction();
            cleanup_work();
            frontend::CleanupStaleUpdateTemps(data_root);
            {
                const std::scoped_lock lock(shared->mutex);
                shared->update_busy = false;
                (void)EnterPhase(shared->snapshot.phase, Phase::Launching);
                shared->snapshot.progress = 1.0F;
            }
#endif
        })
        .detach();
}

void UpdateSession::Retry()
{
    SessionSnapshot snapshot;
    engine::ContentPlan plan;
    engine::ResolvedContentSource content_source;
    {
        const std::scoped_lock lock(m_shared->mutex);
        snapshot = m_shared->snapshot;
        plan = m_shared->content_plan;
        content_source = m_shared->content_source;
        if (snapshot.phase != Phase::Failed)
        {
            return;
        }
        if (!snapshot.self_update_available && !snapshot.content_update_available)
        {
            // Re-check below.
        }
        else
        {
            if (!EnterPhase(m_shared->snapshot.phase, Phase::Downloading))
            {
                return;
            }
            m_shared->snapshot.error.clear();
            m_shared->snapshot.technical_detail.clear();
            m_shared->snapshot.progress = kDownloadProgress;
            m_shared->update_busy = true;
        }
    }
    if (snapshot.self_update_available || snapshot.content_update_available)
    {
        SpawnUpdate(snapshot.check, snapshot.self_update_available, std::move(plan),
                    std::move(content_source));
        return;
    }
    StartCheck();
}

void UpdateSession::Later()
{
    const std::scoped_lock lock(m_shared->mutex);
    if (m_shared->snapshot.phase != Phase::Launching)
    {
        (void)EnterPhase(m_shared->snapshot.phase, Phase::Launching);
    }
}

SessionSnapshot UpdateSession::Snapshot() const
{
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->snapshot;
}

bool UpdateSession::Busy() const
{
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->check_busy || m_shared->update_busy;
}

} // namespace launcher
