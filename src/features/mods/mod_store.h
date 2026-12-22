#pragma once

#include "base/state_machine.h"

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

enum class CatalogStatus : std::uint8_t
{
    Idle,
    Refreshing,
    Ready,
    Error,
};

enum class PackStatus : std::uint8_t
{
    NotInstalled,
    Installing,
    Installed,
    Updating,
    Reinstalling,
    Removing,
    Failed,
};

[[nodiscard]] constexpr bool IsBusy(PackStatus state) noexcept
{
    return state == PackStatus::Installing || state == PackStatus::Updating ||
           state == PackStatus::Reinstalling || state == PackStatus::Removing;
}

[[nodiscard]] inline std::string_view ToString(CatalogStatus state) noexcept
{
    switch (state)
    {
    case CatalogStatus::Idle:
        return "Idle";
    case CatalogStatus::Refreshing:
        return "Refreshing";
    case CatalogStatus::Ready:
        return "Ready";
    case CatalogStatus::Error:
        return "Error";
    }
    return "Idle";
}

[[nodiscard]] inline std::string_view ToString(PackStatus state) noexcept
{
    switch (state)
    {
    case PackStatus::NotInstalled:
        return "Not Installed";
    case PackStatus::Installing:
        return "Installing...";
    case PackStatus::Installed:
        return "Installed";
    case PackStatus::Updating:
        return "Updating...";
    case PackStatus::Reinstalling:
        return "Reinstalling...";
    case PackStatus::Removing:
        return "Removing...";
    case PackStatus::Failed:
        return "Error";
    }
    return "Not Installed";
}

[[nodiscard]] constexpr bool CanTransitionCatalog(CatalogStatus from, CatalogStatus to) noexcept
{
    return !(from == CatalogStatus::Refreshing && to == CatalogStatus::Refreshing);
}

/// Tracks catalog refresh status, error message, and revision count.
class CatalogState
{
public:
    [[nodiscard]] static constexpr bool CanTransition(CatalogStatus from, CatalogStatus to) noexcept
    {
        return CanTransitionCatalog(from, to);
    }

    [[nodiscard]] bool Transition(CatalogStatus next, std::string error = {})
    {
        std::string_view message;
        if (next == CatalogStatus::Error)
        {
            message = error.empty() ? std::string_view("Catalog refresh failed")
                                    : std::string_view(error);
        }
        return m_machine.Transition(next, message);
    }

    [[nodiscard]] CatalogStatus Status() const noexcept { return m_machine.Current(); }

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_machine.Revision(); }

    [[nodiscard]] const std::string& Error() const noexcept { return m_machine.Error(); }

    [[nodiscard]] bool IsBusy() const noexcept
    {
        return m_machine.Current() == CatalogStatus::Refreshing;
    }

private:
    core::StateMachine<CatalogStatus, CanTransitionCatalog> m_machine{CatalogStatus::Idle};
};

/// Tracks a pack's install status, blocking duplicate jobs and preserving the last stable state.
class PackState
{
public:
    [[nodiscard]] static constexpr bool CanTransition(PackStatus from, PackStatus to,
                                                      PackStatus prior_stable) noexcept
    {
        if (runtime::IsBusy(from))
        {
            if (to == PackStatus::Failed)
            {
                return true;
            }
            return from == PackStatus::Removing ? (to == PackStatus::NotInstalled)
                                                : (to == PackStatus::Installed);
        }
        switch (from)
        {
        case PackStatus::NotInstalled:
            return to == PackStatus::Installing || to == PackStatus::Installed ||
                   to == PackStatus::NotInstalled;
        case PackStatus::Installed:
            return to == PackStatus::Updating || to == PackStatus::Reinstalling ||
                   to == PackStatus::Removing || to == PackStatus::NotInstalled ||
                   to == PackStatus::Installed;
        case PackStatus::Failed:
            if (to == PackStatus::NotInstalled || to == PackStatus::Installed)
            {
                return true;
            }
            return prior_stable == PackStatus::Installed
                       ? (to == PackStatus::Updating || to == PackStatus::Reinstalling ||
                          to == PackStatus::Removing)
                       : (to == PackStatus::Installing);
        default:
            return false;
        }
    }

    [[nodiscard]] bool Transition(PackStatus next, std::string error = {})
    {
        if (!CanTransition(m_state, next, m_prior_stable))
        {
            return false;
        }
        if (m_state == PackStatus::NotInstalled || m_state == PackStatus::Installed)
        {
            m_prior_stable = m_state;
        }
        m_state = next;
        if (next == PackStatus::Installed || next == PackStatus::NotInstalled)
        {
            m_prior_stable = next;
            m_last_error.clear();
        }
        else if (next == PackStatus::Failed)
        {
            m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
        }
        ++m_revision;
        return true;
    }

    [[nodiscard]] bool StartInstall() { return Transition(PackStatus::Installing); }

    [[nodiscard]] bool StartUpdate() { return Transition(PackStatus::Updating); }

    [[nodiscard]] bool StartReinstall() { return Transition(PackStatus::Reinstalling); }

    [[nodiscard]] bool StartRemove() { return Transition(PackStatus::Removing); }

    [[nodiscard]] bool Finish()
    {
        if (!IsBusy())
        {
            return false;
        }
        return Transition(m_state == PackStatus::Removing ? PackStatus::NotInstalled
                                                          : PackStatus::Installed);
    }

    [[nodiscard]] bool Fail(std::string error)
    {
        return IsBusy() && Transition(PackStatus::Failed, std::move(error));
    }

    [[nodiscard]] bool Revert()
    {
        if (m_state != PackStatus::Failed)
        {
            return false;
        }
        m_state = m_prior_stable;
        ++m_revision;
        return true;
    }

    [[nodiscard]] bool SetFailed(PackStatus prior_stable, std::string error)
    {
        if (prior_stable != PackStatus::NotInstalled && prior_stable != PackStatus::Installed)
        {
            return false;
        }
        m_prior_stable = prior_stable;
        m_state = PackStatus::Failed;
        m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
        ++m_revision;
        return true;
    }

    void SyncInstalled(bool installed)
    {
        if (IsBusy())
        {
            return;
        }
        const PackStatus target = installed ? PackStatus::Installed : PackStatus::NotInstalled;
        if (m_state == PackStatus::Failed)
        {
            m_prior_stable = target;
            return;
        }
        if (m_state != target)
        {
            (void)Transition(target);
        }
    }

    [[nodiscard]] PackStatus Status() const noexcept { return m_state; }

    [[nodiscard]] PackStatus LastStable() const noexcept { return m_prior_stable; }

    [[nodiscard]] bool IsBusy() const noexcept { return runtime::IsBusy(m_state); }

    [[nodiscard]] bool IsInstalled() const noexcept
    {
        return m_state == PackStatus::Installed || ((IsBusy() || m_state == PackStatus::Failed) &&
                                                    m_prior_stable == PackStatus::Installed);
    }

    [[nodiscard]] const std::string& Error() const noexcept { return m_last_error; }

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

private:
    PackStatus m_state = PackStatus::NotInstalled;
    PackStatus m_prior_stable = PackStatus::NotInstalled;
    std::string m_last_error{};
    std::uint64_t m_revision = 0U;
};

struct ModStoreResult
{
    ModStoreTask task = ModStoreTask::RefreshCatalog;
    bool ok = false;
    bool default_enabled = false;
    CatalogStatus catalog_status = CatalogStatus::Idle;
    PackStatus pack_status = PackStatus::NotInstalled;
    PackStatus previous_status = PackStatus::NotInstalled;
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
                                      PackStatus intent = PackStatus::Installing);
    [[nodiscard]] std::vector<ModStoreResult> Poll();

    void SetInstalled(std::span<const std::string> installed_ids);
    void FailInstall(std::string_view id, std::string error, PackStatus previous_status);
    void MarkRemoved(std::string_view id);

    [[nodiscard]] CatalogStatus Status() const noexcept;
    [[nodiscard]] std::uint64_t Revision() const noexcept;
    [[nodiscard]] PackState Pack(std::string_view id) const;
    [[nodiscard]] std::vector<StorePackEntry> Entries() const;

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
        PackStatus intent = PackStatus::Installing;
        StorePackEntry entry{};
    };

    void Run();
    [[nodiscard]] ModStoreResult RunRefresh();
    [[nodiscard]] ModStoreResult RunInstall(const StorePackEntry& entry, PackStatus intent);

    std::filesystem::path m_mods_dir;
    std::vector<std::shared_ptr<const CatalogProvider>> m_providers;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::vector<ModStoreResult> m_results;
    std::vector<StorePackEntry> m_catalog;
    std::map<std::string, std::shared_ptr<const CatalogProvider>> m_entry_providers;
    CatalogState m_catalog_state;
    std::map<std::string, PackState> m_packs;
    std::uint64_t m_revision = 0U;
    bool m_stop = false;
    std::atomic<std::size_t> m_pending{0U};
    std::thread m_thread;
};

}
