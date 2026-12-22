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

struct ModStoreResult
{
    ModStoreTask task = ModStoreTask::RefreshCatalog;
    bool ok = false;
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
    [[nodiscard]] bool RequestInstall(std::string_view id);
    [[nodiscard]] std::vector<ModStoreResult> Poll();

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
        StorePackEntry entry{};
    };

    void Run();
    [[nodiscard]] ModStoreResult RunRefresh();
    [[nodiscard]] ModStoreResult RunInstall(const StorePackEntry& entry);

    std::filesystem::path m_mods_dir;
    std::vector<std::shared_ptr<const CatalogProvider>> m_providers;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::vector<ModStoreResult> m_results;
    std::vector<StorePackEntry> m_catalog;
    std::map<std::string, std::shared_ptr<const CatalogProvider>> m_entry_providers;
    bool m_stop = false;
    std::atomic<std::size_t> m_pending{0U};
    std::thread m_thread;
};

}
