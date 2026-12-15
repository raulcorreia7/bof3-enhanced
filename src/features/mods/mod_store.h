#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine
{

inline constexpr std::string_view kDefaultModCatalogUrl =
    "https://github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml";
inline constexpr std::size_t kMaxModCatalogBytes = 256UZ * 1024UZ;
inline constexpr std::size_t kMaxModPackBytes = 64UZ * 1024UZ * 1024UZ;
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

[[nodiscard]] bool IsValidStorePackId(std::string_view id) noexcept;
[[nodiscard]] StoreCatalogResult ParseModCatalog(std::string_view toml_text);
[[nodiscard]] StoreCatalogResult FetchModCatalog(std::string_view url = kDefaultModCatalogUrl);
[[nodiscard]] StoreActionResult InstallModFromBytes(const StorePackEntry& entry,
                                                    std::span<const std::byte> data,
                                                    const std::filesystem::path& mods_dir);
[[nodiscard]] StoreActionResult DownloadAndInstallMod(const StorePackEntry& entry,
                                                      const std::filesystem::path& mods_dir);
[[nodiscard]] StoreActionResult RemoveInstalledMod(std::string_view id,
                                                   const std::filesystem::path& mods_dir);

}
