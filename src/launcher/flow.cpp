#include "launcher/flow.h"

#include "base/build_info.h"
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

} // namespace

struct UpdateSession::Shared
{
    mutable std::mutex mutex;
    SessionSnapshot snapshot;
    bool check_busy = false;
    bool update_busy = false;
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
    }
    SpawnCheck();
}

void UpdateSession::SpawnCheck()
{
    const auto shared = m_shared;
    const Settings settings = m_invocation.settings;
    std::thread(
        [shared, settings]()
        {
            const engine::UpdateSourceConfig source_config = settings.SourceConfig();
            engine::ResolvedUpdateSource resolved;
            std::string source_error;
            if (!engine::ResolveUpdateSource(source_config, resolved, source_error))
            {
                const std::scoped_lock lock(shared->mutex);
                shared->check_busy = false;
                shared->snapshot.phase = Phase::Failed;
                shared->snapshot.error =
                    "The update source settings are not valid. Check bof3.toml or play without "
                    "updating.";
                shared->snapshot.technical_detail = std::move(source_error);
                return;
            }
            const engine::UpdateFetchFn fetch = engine::MakeUpdateFetcher(resolved.custom);
            engine::UpdateCheck check = engine::CheckForUpdateWithSourceAndFetcher(
                source_config, fetch, engine::GetBuildInfo().version);
            if (!check.ok)
            {
                const std::scoped_lock lock(shared->mutex);
                shared->check_busy = false;
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                // Offline or a failed automatic check never blocks play; fail only visibly when
                // the update source itself was rejected.
                shared->snapshot.phase = Phase::UpToDate;
                shared->snapshot.technical_detail = std::move(check.error);
                return;
            }
            const std::scoped_lock lock(shared->mutex);
            shared->check_busy = false;
            shared->snapshot.check = check;
            shared->snapshot.technical_detail.clear();
            if (shared->snapshot.phase == Phase::Launching)
            {
                return;
            }
            const bool skipped =
                !settings.skip_version.empty() && settings.skip_version == check.latest_version;
            shared->snapshot.phase =
                check.update_available && !skipped ? Phase::UpdateAvailable : Phase::UpToDate;
        })
        .detach();
}

void UpdateSession::StartUpdate()
{
    engine::UpdateCheck check;
    {
        const std::scoped_lock lock(m_shared->mutex);
        if (m_shared->update_busy)
        {
            return;
        }
        if (!m_shared->snapshot.check.ok || !m_shared->snapshot.check.update_available)
        {
            return;
        }
        check = m_shared->snapshot.check;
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
    SpawnUpdate(std::move(check));
}

void UpdateSession::SpawnUpdate(engine::UpdateCheck check)
{
    const auto shared = m_shared;
    const Invocation invocation = m_invocation;
    std::thread(
        [shared, invocation, check = std::move(check)]() mutable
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
            const std::filesystem::path data_root = invocation.settings_file.parent_path();
            frontend::CleanupStaleUpdateTemps(data_root);
            std::string temp_error;
            const std::filesystem::path temp_root =
                frontend::ResolveWritableUpdateTempRoot(data_root, &temp_error);
            if (temp_root.empty())
            {
                fail("No writable folder is available for the update. You can keep playing and "
                     "update with the installer.",
                     temp_error);
                return;
            }
            engine::ResolvedUpdateSource resolved;
            std::string source_error;
            const engine::UpdateSourceConfig config = invocation.settings.SourceConfig();
            if (!engine::ResolveUpdateSource(config, resolved, source_error))
            {
                fail("The update source settings are not valid.", source_error);
                return;
            }
            const engine::UpdateFetchFn fetch = engine::MakeUpdateFetcher(resolved.custom);
            const engine::UpdateProgressFn progress = [shared](engine::UpdatePhase phase)
            {
                const Phase next = PhaseForCore(phase);
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    return;
                }
                if (next == Phase::Failed || !EnterPhase(shared->snapshot.phase, next))
                {
                    return;
                }
                shared->snapshot.progress = FractionForCore(phase);
                shared->snapshot.indeterminate = phase == engine::UpdatePhase::Checking;
            };
            const engine::UpdateStaged staged =
                engine::StageUpdate(check, temp_root, fetch, progress);
            if (!staged.ok)
            {
                const std::string detail = staged.message;
                const bool verify_like = detail.find("SHA-256") != std::string::npos ||
                                         detail.find("checksum") != std::string::npos ||
                                         detail.find("digest") != std::string::npos;
                const bool extract_like = detail.find("archive") != std::string::npos ||
                                          detail.find("extract") != std::string::npos;
                fail(PlainFailure(detail, verify_like, extract_like), detail);
                return;
            }
            {
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    core::RemoveDirectoryQuietly(staged.work_dir);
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
            const engine::UpdateApplyResult prepared = engine::PrepareStagedUpdate(
                layout.install_dir, staged.payload_dir, layout.staging_dir, layout.backup_dir);
            core::RemoveDirectoryQuietly(staged.work_dir);
            if (!prepared.ok)
            {
                fail("The prepared update is incomplete. Your current install was not changed.",
                     prepared.message);
                return;
            }
            {
                const std::scoped_lock lock(shared->mutex);
                if (shared->snapshot.phase == Phase::Launching)
                {
                    core::RemoveDirectoryQuietly(layout.staging_dir);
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
            if (!frontend::ScheduleSelfUpdate(
                    layout.install_dir, layout.staging_dir, layout.backup_dir,
                    invocation.game_executable, invocation.launcher_executable, {},
                    invocation.settings_file.parent_path(), invocation.game_args, &schedule_error))
            {
                core::RemoveDirectoryQuietly(layout.staging_dir);
                fail("The update could not be installed. Your current install is still usable.",
                     schedule_error);
                return;
            }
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
                fail("The update could not be installed. Your previous install was restored.",
                     applied.message);
                return;
            }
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
    {
        const std::scoped_lock lock(m_shared->mutex);
        snapshot = m_shared->snapshot;
        if (snapshot.phase != Phase::Failed)
        {
            return;
        }
    }
    if (snapshot.check.ok && snapshot.check.update_available)
    {
        {
            const std::scoped_lock lock(m_shared->mutex);
            if (!EnterPhase(m_shared->snapshot.phase, Phase::Downloading))
            {
                return;
            }
            m_shared->snapshot.error.clear();
            m_shared->snapshot.technical_detail.clear();
            m_shared->snapshot.progress = kDownloadProgress;
            m_shared->update_busy = true;
        }
        SpawnUpdate(snapshot.check);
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
