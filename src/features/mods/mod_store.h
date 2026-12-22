#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace platform::net
{
class ITransport;
} // namespace platform::net

namespace runtime
{

class CatalogProvider;

inline constexpr std::string_view kDefaultModCatalogURL =
    "https://github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml";
inline constexpr std::size_t kMaxModCatalogBytes = 256UZ * 1024UZ;
inline constexpr std::size_t kMaxModPackBytes = 256UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxStoreCatalogEntries = 512UZ;

struct StorePackEntry
{
    std::string id;
    std::string name;
    std::string description;
    std::string url;
    std::string sha256;
    std::uint64_t bytes = 0U;
    std::string version{};
    std::int64_t api_version = 1;
    std::string min_engine_version{};
    std::string category{};
    bool restart_required = false;
    bool default_enabled = false;
    bool custom_source = false;
};

struct SemVer
{
    std::uint32_t major = 0U;
    std::uint32_t minor = 0U;
    std::uint32_t patch = 0U;
    std::string prerelease{};
};

enum class ModUpdateState : std::uint8_t
{
    NotInstalled,
    UpToDate,
    UpdateAvailable,
    Incompatible,
};

struct ModUpdateStatus
{
    ModUpdateState state = ModUpdateState::NotInstalled;
    std::string badge{};
    std::string reason{};
};

[[nodiscard]] std::optional<SemVer> ParseSemVer(std::string_view text);
[[nodiscard]] int CompareSemVer(const SemVer& lhs, const SemVer& rhs) noexcept;
[[nodiscard]] ModUpdateStatus
CheckModUpdateStatus(const StorePackEntry& entry, std::string_view installed_version,
                     bool installed, std::string_view installed_sha256,
                     std::int64_t host_api_version, std::string_view engine_version);

struct StoreCatalogResult
{
    bool ok = false;
    std::vector<StorePackEntry> entries;
    std::string error;
};

struct StoreActionResult
{
    bool ok = false;
    std::string message;
};

[[nodiscard]] bool IsValidStorePackID(std::string_view id) noexcept;
[[nodiscard]] StoreCatalogResult ParseModCatalog(std::string_view toml_text,
                                                 bool custom_source = false,
                                                 std::string_view base_uri = {});
[[nodiscard]] StoreCatalogResult
FetchModCatalog(std::string_view url = kDefaultModCatalogURL, bool custom_source = false,
                const platform::net::ITransport* transport = nullptr);
[[nodiscard]] StoreActionResult InstallModFromBytes(const StorePackEntry& entry,
                                                    std::span<const std::byte> data,
                                                    const std::filesystem::path& mods_dir);
[[nodiscard]] StoreActionResult
DownloadAndInstallMod(const StorePackEntry& entry, const std::filesystem::path& mods_dir,
                      const platform::net::ITransport* transport = nullptr);
[[nodiscard]] StoreActionResult RemoveInstalledMod(std::string_view id,
                                                   const std::filesystem::path& mods_dir);

enum class ModStoreTask : std::uint8_t
{
    RefreshCatalog,
    InstallPack,
};

enum class CatalogSyncState : std::uint8_t
{
    Idle,
    Refreshing,
    Ready,
    Error,
};

enum class ModInstallState : std::uint8_t
{
    NotInstalled,
    Installing,
    Installed,
    Updating,
    Reinstalling,
    Removing,
    Failed,
};

[[nodiscard]] constexpr bool IsModInstallBusy(ModInstallState state) noexcept
{
    return state == ModInstallState::Installing || state == ModInstallState::Updating ||
           state == ModInstallState::Reinstalling || state == ModInstallState::Removing;
}

[[nodiscard]] inline std::string_view CatalogSyncStateName(CatalogSyncState state) noexcept
{
    switch (state)
    {
    case CatalogSyncState::Idle:
        return "Idle";
    case CatalogSyncState::Refreshing:
        return "Refreshing";
    case CatalogSyncState::Ready:
        return "Ready";
    case CatalogSyncState::Error:
        return "Error";
    }
    return "Idle";
}

[[nodiscard]] inline std::string_view ModInstallStateName(ModInstallState state) noexcept
{
    switch (state)
    {
    case ModInstallState::NotInstalled:
        return "Not Installed";
    case ModInstallState::Installing:
        return "Installing...";
    case ModInstallState::Installed:
        return "Installed";
    case ModInstallState::Updating:
        return "Updating...";
    case ModInstallState::Reinstalling:
        return "Reinstalling...";
    case ModInstallState::Removing:
        return "Removing...";
    case ModInstallState::Failed:
        return "Error";
    }
    return "Not Installed";
}

/// Explicit state machine tracking catalog synchronization and revisioning.
class CatalogSyncFSM
{
public:
    [[nodiscard]] static constexpr bool CanTransition(CatalogSyncState from,
                                                      CatalogSyncState to) noexcept
    {
        return !(from == CatalogSyncState::Refreshing && to == CatalogSyncState::Refreshing);
    }

    [[nodiscard]] bool TransitionTo(CatalogSyncState next, std::string error = {})
    {
        if (!CanTransition(m_state, next))
        {
            return false;
        }
        m_state = next;
        if (next == CatalogSyncState::Error)
        {
            m_error = error.empty() ? std::string("Catalog refresh failed") : std::move(error);
        }
        else
        {
            m_error.clear();
        }
        ++m_revision;
        return true;
    }

    [[nodiscard]] CatalogSyncState State() const noexcept { return m_state; }

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

    [[nodiscard]] const std::string& Error() const noexcept { return m_error; }

    [[nodiscard]] bool Busy() const noexcept { return m_state == CatalogSyncState::Refreshing; }

private:
    CatalogSyncState m_state = CatalogSyncState::Idle;
    std::uint64_t m_revision = 0U;
    std::string m_error{};
};

/// Explicit per-pack lifecycle FSM blocking duplicate jobs and preserving prior stable state.
class ModPackLifecycle
{
public:
    [[nodiscard]] static constexpr bool CanTransition(ModInstallState from, ModInstallState to,
                                                      ModInstallState prior_stable) noexcept
    {
        if (IsModInstallBusy(from))
        {
            if (to == ModInstallState::Failed)
            {
                return true;
            }
            return from == ModInstallState::Removing ? (to == ModInstallState::NotInstalled)
                                                     : (to == ModInstallState::Installed);
        }
        switch (from)
        {
        case ModInstallState::NotInstalled:
            return to == ModInstallState::Installing || to == ModInstallState::Installed ||
                   to == ModInstallState::NotInstalled;
        case ModInstallState::Installed:
            return to == ModInstallState::Updating || to == ModInstallState::Reinstalling ||
                   to == ModInstallState::Removing || to == ModInstallState::NotInstalled ||
                   to == ModInstallState::Installed;
        case ModInstallState::Failed:
            if (to == ModInstallState::NotInstalled || to == ModInstallState::Installed)
            {
                return true;
            }
            return prior_stable == ModInstallState::Installed
                       ? (to == ModInstallState::Updating || to == ModInstallState::Reinstalling ||
                          to == ModInstallState::Removing)
                       : (to == ModInstallState::Installing);
        default:
            return false;
        }
    }

    [[nodiscard]] bool TransitionTo(ModInstallState next, std::string error = {})
    {
        if (!CanTransition(m_state, next, m_prior_stable))
        {
            return false;
        }
        if (m_state == ModInstallState::NotInstalled || m_state == ModInstallState::Installed)
        {
            m_prior_stable = m_state;
        }
        m_state = next;
        if (next == ModInstallState::Installed || next == ModInstallState::NotInstalled)
        {
            m_prior_stable = next;
            m_last_error.clear();
        }
        else if (next == ModInstallState::Failed)
        {
            m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
        }
        ++m_revision;
        return true;
    }

    [[nodiscard]] bool BeginInstall() { return TransitionTo(ModInstallState::Installing); }

    [[nodiscard]] bool BeginUpdate() { return TransitionTo(ModInstallState::Updating); }

    [[nodiscard]] bool BeginReinstall() { return TransitionTo(ModInstallState::Reinstalling); }

    [[nodiscard]] bool BeginRemove() { return TransitionTo(ModInstallState::Removing); }

    [[nodiscard]] bool CompleteSuccess()
    {
        if (!IsBusy())
        {
            return false;
        }
        return TransitionTo(m_state == ModInstallState::Removing ? ModInstallState::NotInstalled
                                                                 : ModInstallState::Installed);
    }

    [[nodiscard]] bool CompleteFailure(std::string error)
    {
        return IsBusy() && TransitionTo(ModInstallState::Failed, std::move(error));
    }

    [[nodiscard]] bool RestorePriorState()
    {
        if (m_state != ModInstallState::Failed)
        {
            return false;
        }
        m_state = m_prior_stable;
        ++m_revision;
        return true;
    }

    [[nodiscard]] bool RollbackToFailed(ModInstallState prior_stable, std::string error)
    {
        if (prior_stable != ModInstallState::NotInstalled &&
            prior_stable != ModInstallState::Installed)
        {
            return false;
        }
        m_prior_stable = prior_stable;
        m_state = ModInstallState::Failed;
        m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
        ++m_revision;
        return true;
    }

    void SyncObservedInstalled(bool installed)
    {
        if (IsBusy())
        {
            return;
        }
        const ModInstallState target =
            installed ? ModInstallState::Installed : ModInstallState::NotInstalled;
        if (m_state == ModInstallState::Failed)
        {
            m_prior_stable = target;
            return;
        }
        if (m_state != target)
        {
            (void)TransitionTo(target);
        }
    }

    [[nodiscard]] ModInstallState State() const noexcept { return m_state; }

    [[nodiscard]] ModInstallState PriorStableState() const noexcept { return m_prior_stable; }

    [[nodiscard]] bool IsBusy() const noexcept { return IsModInstallBusy(m_state); }

    [[nodiscard]] bool EffectiveInstalled() const noexcept
    {
        return m_state == ModInstallState::Installed ||
               ((IsBusy() || m_state == ModInstallState::Failed) &&
                m_prior_stable == ModInstallState::Installed);
    }

    [[nodiscard]] const std::string& LastError() const noexcept { return m_last_error; }

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

private:
    ModInstallState m_state = ModInstallState::NotInstalled;
    ModInstallState m_prior_stable = ModInstallState::NotInstalled;
    std::string m_last_error{};
    std::uint64_t m_revision = 0U;
};

struct ModStoreResult
{
    ModStoreTask task = ModStoreTask::RefreshCatalog;
    bool ok = false;
    bool default_enabled = false;
    CatalogSyncState catalog_state = CatalogSyncState::Idle;
    ModInstallState install_state = ModInstallState::NotInstalled;
    ModInstallState prior_state = ModInstallState::NotInstalled;
    std::uint64_t revision = 0U;
    std::string id;
    std::string message;
    std::vector<StorePackEntry> catalog;
};

struct CatalogProviders
{
    std::vector<std::shared_ptr<const CatalogProvider>> items;

    explicit CatalogProviders(std::vector<std::shared_ptr<const CatalogProvider>> list)
        : items(std::move(list))
    {
    }
};

/// Runs catalog downloads and pack installs on a background thread; callers enqueue jobs and poll
/// completed results on the main thread.
class ModStoreWorker
{
public:
    ModStoreWorker(std::filesystem::path mods_dir,
                   const std::vector<std::string>& extra_catalog_urls);
    ModStoreWorker(std::filesystem::path mods_dir, CatalogProviders providers);
    ~ModStoreWorker();

    ModStoreWorker(const ModStoreWorker&) = delete;
    ModStoreWorker& operator=(const ModStoreWorker&) = delete;
    ModStoreWorker(ModStoreWorker&&) = delete;
    ModStoreWorker& operator=(ModStoreWorker&&) = delete;

    [[nodiscard]] bool RequestRefresh();
    [[nodiscard]] bool RequestInstall(std::string_view id,
                                      ModInstallState intent = ModInstallState::Installing);
    [[nodiscard]] std::vector<ModStoreResult> Poll();

    void SyncInstalledPacks(std::span<const std::string> installed_ids);
    void ReportInstallReloadFailure(std::string_view id, std::string error,
                                    ModInstallState prior_state);
    void ReportRemoved(std::string_view id);

    [[nodiscard]] CatalogSyncState SyncState() const noexcept;
    [[nodiscard]] std::uint64_t Revision() const noexcept;
    [[nodiscard]] ModPackLifecycle PackState(std::string_view id) const;
    [[nodiscard]] std::vector<StorePackEntry> CachedCatalog() const;

    [[nodiscard]] bool Busy() const noexcept
    {
        return m_pending.load(std::memory_order_acquire) > 0U;
    }

    [[nodiscard]] std::size_t Pending() const noexcept
    {
        return m_pending.load(std::memory_order_acquire);
    }

private:
    struct Job
    {
        ModStoreTask task = ModStoreTask::RefreshCatalog;
        ModInstallState intent = ModInstallState::Installing;
        StorePackEntry entry{};
    };

    void Run();
    [[nodiscard]] ModStoreResult RunRefresh();
    [[nodiscard]] ModStoreResult RunInstall(const StorePackEntry& entry, ModInstallState intent);

    std::filesystem::path m_mods_dir;
    std::vector<std::shared_ptr<const CatalogProvider>> m_providers;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::vector<ModStoreResult> m_results;
    std::vector<StorePackEntry> m_catalog;
    std::map<std::string, std::shared_ptr<const CatalogProvider>> m_entry_providers;
    CatalogSyncFSM m_catalog_fsm;
    std::map<std::string, ModPackLifecycle> m_pack_states;
    std::uint64_t m_revision = 0U;
    bool m_stop = false;
    std::atomic<std::size_t> m_pending{0U};
    std::thread m_thread;
};

}
