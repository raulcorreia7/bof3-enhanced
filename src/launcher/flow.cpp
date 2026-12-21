#include "launcher/flow.h"

#include "base/build_info.h"
#include "base/os.h"
#include "launcher/config.h"
#include "launcher/state.h"
#include "platform/window/update_process.h"
#include "updater/content.h"
#include "updater/update.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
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

    void FailCheck(std::string plain, std::string detail)
    {
        const std::scoped_lock lock(mutex);
        check_busy = false;
        if (snapshot.phase == Phase::Launching)
        {
            return;
        }
        snapshot.phase = Phase::Failed;
        snapshot.error = std::move(plain);
        snapshot.technical_detail = std::move(detail);
    }

    void FailUpdate(std::string plain, std::string detail)
    {
        const std::scoped_lock lock(mutex);
        update_busy = false;
        if (snapshot.phase == Phase::Launching)
        {
            return;
        }
        (void)EnterPhase(snapshot.phase, Phase::Failed);
        snapshot.error = std::move(plain);
        snapshot.technical_detail = std::move(detail);
    }

    bool CheckForSelfUpdate(const Settings& settings, engine::UpdateCheck& check)
    {
        const engine::UpdateSourceConfig source_config = settings.SourceConfig();
        engine::ResolvedUpdateSource resolved;
        std::string source_error;
        if (!engine::ResolveUpdateSource(source_config, resolved, source_error))
        {
            FailCheck("The update source settings are not valid. Check bof3.toml or play "
                      "without updating.",
                      std::move(source_error));
            return false;
        }
        const engine::UpdateFetchFn self_fetch = engine::MakeUpdateFetcher(resolved.custom);
        check = engine::CheckForUpdateWithSourceAndFetcher(source_config, self_fetch,
                                                           engine::GetBuildInfo().version);
        return true;
    }

    bool ResolveContentForCheck(const Settings& settings, const std::filesystem::path& install_dir,
                                const std::filesystem::path& data_root,
                                engine::ResolvedContentSource& resolved_content)
    {
        std::string content_error;
        if (!engine::ResolveContentSource(settings.ContentConfig(), install_dir, data_root,
                                          resolved_content, content_error))
        {
            FailCheck("The registered content settings are not valid. Check bof3.toml or "
                      "play without updating.",
                      std::move(content_error));
            return false;
        }
        return true;
    }

    bool BuildContentPlan(const Settings& settings, const std::filesystem::path& install_dir,
                          const std::filesystem::path& data_root, const engine::UpdateCheck& check,
                          const engine::ResolvedContentSource& resolved_content,
                          engine::ContentPlan& plan, bool& content_loaded)
    {
        plan.ok = true;
        content_loaded = false;
        if (!resolved_content.enabled)
        {
            return true;
        }
        std::string content_error;
        engine::ContentRegistry registry;
        const engine::UpdateFetchFn content_fetch =
            engine::MakeUpdateFetcher(resolved_content.custom);
        if (!engine::LoadContentRegistry(resolved_content, content_fetch, registry, content_error))
        {
            if (resolved_content.local_file || check.ok)
            {
                FailCheck("The registered content manifest could not be loaded. You can keep "
                          "playing and update later.",
                          std::move(content_error));
                return false;
            }
            return true;
        }
        engine::ContentState state;
        if (!engine::LoadContentState(data_root / engine::kContentStateFileName, state,
                                      content_error))
        {
            FailCheck("The registered content state could not be read. You can keep playing "
                      "or update with the installer.",
                      std::move(content_error));
            return false;
        }
        plan = engine::PlanContentUpdates(registry, state, install_dir, data_root, settings.channel,
                                          resolved_content.custom);
        if (!plan.ok)
        {
            FailCheck("Registered content updates could not be prepared for this launcher.",
                      std::move(plan.error));
            return false;
        }
        content_loaded = true;
        return true;
    }

    void FinishCheck(const Settings& settings, std::int64_t now_unix,
                     const std::filesystem::path& data_root, const engine::UpdateCheck& check,
                     const engine::ContentPlan& plan,
                     engine::ResolvedContentSource resolved_content, bool content_loaded)
    {
        const bool skipped = !settings.skip_version.empty() && check.ok &&
                             settings.skip_version == check.latest_version;
        const bool self_available = check.ok && check.update_available && !skipped;
        const bool content_available = content_loaded && !plan.Empty();
        const std::scoped_lock lock(mutex);
        check_busy = false;
        snapshot.check = check;
        snapshot.content_summary = engine::ContentPlanSummary(plan);
        snapshot.content_update_count = plan.updates.size() + plan.removals.size();
        snapshot.self_update_available = self_available;
        snapshot.content_update_available = content_available;
        content_plan = plan;
        content_source = std::move(resolved_content);
        if (snapshot.phase == Phase::Launching)
        {
            return;
        }
        if (!self_available && !content_available)
        {
            snapshot.phase = Phase::UpToDate;
            snapshot.technical_detail = check.ok ? std::string{} : std::string(check.error);
            if (check.ok)
            {
                RecordAutomaticCheck(data_root, now_unix);
            }
            return;
        }
        snapshot.technical_detail.clear();
        snapshot.phase = Phase::UpdateAvailable;
        if (check.ok)
        {
            RecordAutomaticCheck(data_root, now_unix);
        }
    }

    void RunCheck(const Settings& settings, const std::filesystem::path& install_dir,
                  const std::filesystem::path& data_root)
    {
        const std::int64_t now_unix = NowUnix();
        if (!AutomaticCheckDue(data_root, settings.check_frequency_hours, now_unix))
        {
            const std::scoped_lock lock(mutex);
            check_busy = false;
            snapshot.phase = Phase::UpToDate;
            snapshot.technical_detail = "automatic update check skipped by frequency";
            return;
        }
        engine::UpdateCheck check;
        if (!CheckForSelfUpdate(settings, check))
        {
            return;
        }
        engine::ResolvedContentSource resolved_content;
        if (!ResolveContentForCheck(settings, install_dir, data_root, resolved_content))
        {
            return;
        }
        engine::ContentPlan plan;
        bool content_loaded = false;
        if (!BuildContentPlan(settings, install_dir, data_root, check, resolved_content, plan,
                              content_loaded))
        {
            return;
        }
        FinishCheck(settings, now_unix, data_root, check, plan, std::move(resolved_content),
                    content_loaded);
    }

    void OnUpdateProgress(engine::UpdatePhase phase)
    {
        const Phase next = PhaseForCore(phase);
        if (next == Phase::Failed)
        {
            return;
        }
        const std::scoped_lock lock(mutex);
        if (snapshot.phase == Phase::Launching)
        {
            return;
        }
        if (!EnterPhase(snapshot.phase, next))
        {
            return;
        }
        snapshot.progress = FractionForCore(phase);
        snapshot.indeterminate = phase == engine::UpdatePhase::Checking;
    }

    struct UpdateJob
    {
        Shared* shared = nullptr;
        Invocation invocation;
        std::filesystem::path data_root;
        engine::UpdateCheck check;
        bool self_update = false;
        engine::ContentPlan content_plan;
        engine::ResolvedContentSource content_source;
        bool content_requested = false;
        engine::ContentStaged staged_content;
        engine::UpdateStaged staged_self;
        engine::UpdateFetchFn self_fetch;
        engine::UpdateProgressFn progress;
        engine::ContentTransaction transaction;
        bool transaction_applied = false;
        std::filesystem::path state_file;
        std::filesystem::path backup_dir;
        engine::UpdateDirectories layout;

        void Fail(std::string plain, std::string detail) const
        {
            shared->FailUpdate(std::move(plain), std::move(detail));
        }

        void CleanupWork()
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
        }

        void FinishContentTransaction()
        {
            if (transaction_applied)
            {
                transaction.Finalize();
                transaction_applied = false;
            }
        }

        void RollbackContent()
        {
            if (transaction_applied)
            {
                std::string rollback_error;
                (void)transaction.Rollback(rollback_error);
                transaction_applied = false;
            }
        }

        bool PrepareFetch()
        {
            if (!self_update)
            {
                return true;
            }
            engine::ResolvedUpdateSource resolved;
            std::string source_error;
            if (!engine::ResolveUpdateSource(invocation.settings.SourceConfig(), resolved,
                                             source_error))
            {
                Fail("The update source settings are not valid.", std::move(source_error));
                return false;
            }
            self_fetch = engine::MakeUpdateFetcher(resolved.custom);
            return true;
        }

        bool StageContent(const std::filesystem::path& temp_root)
        {
            if (!content_requested)
            {
                return true;
            }
            const engine::UpdateFetchFn content_fetch =
                engine::MakeUpdateFetcher(content_source.custom);
            staged_content =
                engine::StageContentUpdates(content_plan, temp_root, content_fetch, progress);
            if (staged_content.ok)
            {
                return true;
            }
            const std::string detail = staged_content.error;
            CleanupWork();
            Fail(PlainFailure(detail, LooksLikeVerificationFailure(detail),
                              LooksLikeExtractionFailure(detail)),
                 detail);
            return false;
        }

        bool StageSelf(const std::filesystem::path& temp_root)
        {
            if (!self_update)
            {
                return true;
            }
            staged_self = engine::StageUpdate(check, temp_root, self_fetch, progress);
            if (staged_self.ok)
            {
                return true;
            }
            const std::string detail = staged_self.message;
            CleanupWork();
            Fail(PlainFailure(detail, LooksLikeVerificationFailure(detail),
                              LooksLikeExtractionFailure(detail)),
                 detail);
            return false;
        }

        bool ApplyContentTransaction()
        {
            std::string tx_error;
            if (!transaction.Apply(staged_content, invocation.install_dir, data_root, state_file,
                                   backup_dir, tx_error))
            {
                CleanupWork();
                Fail("The registered content update could not be installed. Existing files were "
                     "restored.",
                     std::move(tx_error));
                return false;
            }
            transaction_applied = staged_content.HasChanges();
            return true;
        }

        bool BeginPreparing()
        {
            const std::scoped_lock lock(shared->mutex);
            if (shared->snapshot.phase == Phase::Launching)
            {
                CleanupWork();
                shared->update_busy = false;
                return false;
            }
            if (EnterPhase(shared->snapshot.phase, Phase::Preparing))
            {
                shared->snapshot.progress = kPrepareProgress;
                shared->snapshot.indeterminate = false;
            }
            return true;
        }

        bool BeginContentOnlyApply()
        {
            const std::scoped_lock lock(shared->mutex);
            if (shared->snapshot.phase == Phase::Launching)
            {
                CleanupWork();
                shared->update_busy = false;
                return false;
            }
            if (EnterPhase(shared->snapshot.phase, Phase::Applying))
            {
                shared->snapshot.progress = kApplyProgress;
                shared->snapshot.indeterminate = false;
            }
            return true;
        }

        bool BeginSelfContentApply()
        {
            const std::scoped_lock lock(shared->mutex);
            if (shared->snapshot.phase == Phase::Launching)
            {
                CleanupWork();
                shared->update_busy = false;
                return false;
            }
            return true;
        }

        bool AfterSelfContentApply()
        {
            const std::scoped_lock lock(shared->mutex);
            if (shared->snapshot.phase == Phase::Launching)
            {
                FinishContentTransaction();
                CleanupWork();
                shared->update_busy = false;
                return false;
            }
            return true;
        }

        bool PrepareSelfPayload()
        {
            const engine::UpdateApplyResult prepared = engine::PrepareStagedUpdate(
                layout.install_dir, staged_self.payload_dir, layout.staging_dir, layout.backup_dir);
            if (!staged_self.work_dir.empty())
            {
                core::RemoveDirectoryQuietly(staged_self.work_dir);
                staged_self.work_dir.clear();
            }
            if (prepared.ok)
            {
                return true;
            }
            RollbackContent();
            const std::string detail = prepared.message;
            CleanupWork();
            Fail("The prepared update is incomplete. Your current install was not changed.",
                 detail);
            return false;
        }

        bool BeginSelfApply()
        {
            const std::scoped_lock lock(shared->mutex);
            if (shared->snapshot.phase == Phase::Launching)
            {
                core::RemoveDirectoryQuietly(layout.staging_dir);
                RollbackContent();
                CleanupWork();
                shared->update_busy = false;
                return false;
            }
            if (EnterPhase(shared->snapshot.phase, Phase::Applying))
            {
                shared->snapshot.progress = kApplyProgress;
                shared->snapshot.indeterminate = false;
            }
            return true;
        }

        void CommitSelfUpdate()
        {
#if CORE_PLATFORM_WINDOWS
            std::string schedule_error;
            if (!frontend::ScheduleSelfUpdate(layout.install_dir, layout.staging_dir,
                                              layout.backup_dir, invocation.game_executable,
                                              invocation.launcher_executable, {}, data_root,
                                              invocation.game_args, &schedule_error))
            {
                core::RemoveDirectoryQuietly(layout.staging_dir);
                RollbackContent();
                const std::string detail = schedule_error;
                CleanupWork();
                Fail("The update could not be installed. Your current install is still usable.",
                     detail);
                return;
            }
            FinishContentTransaction();
            CleanupWork();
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
                RollbackContent();
                const std::string detail = applied.message;
                CleanupWork();
                Fail("The update could not be installed. Your previous install was restored.",
                     detail);
                return;
            }
            FinishContentTransaction();
            CleanupWork();
            frontend::CleanupStaleUpdateTemps(data_root);
            {
                const std::scoped_lock lock(shared->mutex);
                shared->update_busy = false;
                (void)EnterPhase(shared->snapshot.phase, Phase::Launching);
                shared->snapshot.progress = 1.0F;
            }
#endif
        }

        void ApplyContentOnly()
        {
            if (!BeginContentOnlyApply())
            {
                return;
            }
            if (content_requested && !ApplyContentTransaction())
            {
                return;
            }
            FinishContentTransaction();
            CleanupWork();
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
        }

        void ApplySelfUpdate()
        {
            if (content_requested)
            {
                if (!BeginSelfContentApply() || !ApplyContentTransaction() ||
                    !AfterSelfContentApply())
                {
                    return;
                }
            }
            if (!PrepareSelfPayload() || !BeginSelfApply())
            {
                return;
            }
            CommitSelfUpdate();
        }

        void Apply()
        {
            if (!BeginPreparing())
            {
                return;
            }
            layout = engine::ResolveUpdateDirectories(invocation.install_dir);
            state_file = data_root / engine::kContentStateFileName;
            backup_dir = staged_content.work_dir.empty() ? std::filesystem::path{}
                                                         : staged_content.work_dir / "backup";
            if (self_update)
            {
                ApplySelfUpdate();
                return;
            }
            ApplyContentOnly();
        }

        void Run()
        {
            frontend::CleanupStaleUpdateTemps(data_root);
            std::string temp_error;
            const std::filesystem::path temp_root =
                frontend::ResolveWritableUpdateTempRoot(data_root, &temp_error);
            if (temp_root.empty())
            {
                Fail("No writable folder is available for the update. You can keep playing and "
                     "update with the installer.",
                     std::move(temp_error));
                return;
            }
            content_requested = content_plan.ok && !content_plan.Empty();
            if (!PrepareFetch())
            {
                return;
            }
            progress = [shared = shared](engine::UpdatePhase phase)
            { shared->OnUpdateProgress(phase); };
            if (!StageContent(temp_root) || !StageSelf(temp_root))
            {
                return;
            }
            Apply();
        }
    };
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
    std::thread([shared, settings, install_dir, data_root]()
                { shared->RunCheck(settings, install_dir, data_root); })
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
    Invocation invocation = m_invocation;
    const std::filesystem::path data_root = invocation.settings_file.parent_path();
    std::thread(
        [shared, invocation, data_root, check = std::move(check), self_update,
         content_plan = std::move(content_plan),
         content_source = std::move(content_source)]() mutable
        {
            Shared::UpdateJob job{};
            job.shared = shared.get();
            job.invocation = std::move(invocation);
            job.data_root = data_root;
            job.check = std::move(check);
            job.self_update = self_update;
            job.content_plan = std::move(content_plan);
            job.content_source = std::move(content_source);
            job.Run();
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
