#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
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
};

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
