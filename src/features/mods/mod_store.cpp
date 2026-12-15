#include "features/mods/mod_store.h"

#include "base/fs.h"
#include "base/os.h"
#include "engine/pack_archive.h"
#include "features/mods/mod_catalog.h"
#include "features/mods/v1/manifest.h"
#include "platform/net/http_client.h"
#include <picosha2.h>
#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace engine
{
namespace
{
constexpr std::size_t kSha256HexLength = 64UZ;
constexpr std::size_t kMaxManifestBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxStoreArchiveEntries = 1024UZ;
constexpr std::size_t kMaxStoreDescriptionBytes = 512UZ;

[[nodiscard]] bool IsLowerHex64(std::string_view text) noexcept
{
    if (text.size() != kSha256HexLength)
    {
        return false;
    }
    return std::ranges::all_of(text, [](char ch) noexcept
                               { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); });
}

[[nodiscard]] std::string NormalizeLower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char ch) noexcept
                           { return static_cast<char>(std::tolower(ch)); });
    return out;
}

[[nodiscard]] std::string Sha256Hex(std::span<const std::byte> data)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(data.data());
    return picosha2::hash256_hex_string(begin, begin + data.size());
}

[[nodiscard]] bool ValidStoreDescription(std::string_view text) noexcept
{
    constexpr unsigned char kDelete = 0x7FU;
    return text.size() <= kMaxStoreDescriptionBytes &&
           std::ranges::none_of(text,
                                [](char c) noexcept
                                {
                                    return static_cast<unsigned char>(c) < ' ' ||
                                           static_cast<unsigned char>(c) == kDelete;
                                });
}

[[nodiscard]] bool ValidatePackArchiveFile(const std::filesystem::path& path,
                                           std::string_view expected_id)
{
    constexpr PackLimits kLimits{.max_entries = kMaxStoreArchiveEntries,
                                 .max_total_size = kArchiveLimit};
    const auto archive = PackArchive::Open(path, kLimits);
    if (!archive)
    {
        return false;
    }
    const auto manifest_bytes = archive->ReadAll("mod.toml", kMaxManifestBytes);
    if (!manifest_bytes || manifest_bytes->empty())
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(manifest_bytes->data()),
                                manifest_bytes->size());
    if (text.contains('\0'))
    {
        return false;
    }
    const auto parsed = modding::v1::ParseCatalogManifest(text);
    if (!parsed)
    {
        return false;
    }
    if (const auto* pack = std::get_if<modding::v1::PackManifest>(&*parsed))
    {
        if (pack->id != expected_id)
        {
            return false;
        }
        const auto loaded = ReadModFile(path);
        return loaded && loaded->id == expected_id;
    }
    const auto* bundle = std::get_if<modding::v1::BundleManifest>(&*parsed);
    return bundle != nullptr && bundle->id == expected_id && !ReadBundleFile(path).empty();
}

[[nodiscard]] bool ParseSingleEntry(const toml::table& tbl, StorePackEntry& out)
{
    const auto id = tbl["id"].value<std::string_view>();
    const auto name = tbl["name"].value<std::string_view>();
    const auto url = tbl["url"].value<std::string_view>();
    const auto sha = tbl["sha256"].value<std::string_view>();
    const auto bytes = tbl["bytes"].value<std::int64_t>();
    if (!id || !name || !url || !sha || !bytes)
    {
        return false;
    }
    const std::string_view desc = tbl["description"].value<std::string_view>().value_or("");
    const std::string sha_lower = NormalizeLower(*sha);
    if (!IsValidStorePackId(*id) || !ValidModLabel(*name) || !ValidStoreDescription(desc) ||
        !platform::net::IsAllowedModStoreUrl(*url) || !IsLowerHex64(sha_lower) || *bytes <= 0 ||
        std::cmp_greater(*bytes, kMaxModPackBytes))
    {
        return false;
    }
    out.id = std::string(*id);
    out.name = std::string(*name);
    out.description = std::string(desc);
    out.url = std::string(*url);
    out.sha256 = sha_lower;
    out.bytes = static_cast<std::uint64_t>(*bytes);
    return true;
}

std::vector<StorePackEntry> ParseCatalogEntries(const toml::array& packs)
{
    std::vector<StorePackEntry> entries;
    std::set<std::string> seen_ids;
    for (const toml::node& node : packs)
    {
        const auto* tbl = node.as_table();
        StorePackEntry entry{};
        if (tbl != nullptr && ParseSingleEntry(*tbl, entry) && seen_ids.insert(entry.id).second)
        {
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}
}

bool IsValidStorePackId(std::string_view id) noexcept
{
    return ValidModId(id);
}

StoreCatalogResult ParseModCatalog(std::string_view toml_text)
{
    StoreCatalogResult result{};
    if (toml_text.size() > kMaxModCatalogBytes || toml_text.contains('\0'))
    {
        result.error = "Invalid catalog TOML";
        return result;
    }
    const toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        result.error = "Invalid catalog TOML";
        return result;
    }
    const toml::table& root = parsed.table();
    const auto version = root["version"].value<std::int64_t>();
    if (!version || *version != 1)
    {
        result.error = "Unsupported catalog version";
        return result;
    }
    const auto* packs = root["packs"].as_array();
    if (packs == nullptr)
    {
        result.error = "Catalog contains no packs";
        return result;
    }
    if (packs->size() > kMaxStoreCatalogEntries)
    {
        result.error = "Catalog exceeds maximum entry limit";
        return result;
    }
    result.entries = ParseCatalogEntries(*packs);
    result.ok = true;
    return result;
}

StoreCatalogResult FetchModCatalog(std::string_view url)
{
    const auto response = platform::net::HttpGet(url, kMaxModCatalogBytes);
    if (!response.ok)
    {
        return StoreCatalogResult{.ok = false, .entries = {}, .error = response.error};
    }
    const std::string_view text(reinterpret_cast<const char*>(response.body.data()),
                                response.body.size());
    return ParseModCatalog(text);
}

StoreActionResult InstallModFromBytes(const StorePackEntry& entry, std::span<const std::byte> data,
                                      const std::filesystem::path& mods_dir)
{
    if (!IsValidStorePackId(entry.id) || mods_dir.empty())
    {
        return {.ok = false, .message = "Invalid mod ID or mods directory"};
    }
    if (data.size() != entry.bytes || entry.bytes == 0U || entry.bytes > kMaxModPackBytes)
    {
        return {.ok = false, .message = "Downloaded size does not match catalog"};
    }
    if (Sha256Hex(data) != NormalizeLower(entry.sha256))
    {
        return {.ok = false, .message = "SHA-256 verification failed"};
    }
    std::error_code ec;
    std::filesystem::create_directories(mods_dir, ec);
    if (ec)
    {
        return {.ok = false, .message = "Failed to create mods directory"};
    }
    const std::filesystem::path tmp_path = mods_dir / std::format(".{}.pk4.tmp", entry.id);
    const std::filesystem::path dst_path = mods_dir / std::format("{}.pk4", entry.id);
    const std::span<const std::uint8_t> raw_bytes(
        reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    if (!core::WriteFileAtomic(tmp_path, raw_bytes))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Failed to write temporary pack file"};
    }
    if (!ValidatePackArchiveFile(tmp_path, entry.id))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Downloaded archive failed PK4 manifest validation"};
    }
    std::string replace_err;
    if (!core::ReplaceFileAtomicPlatform(tmp_path, dst_path, &replace_err))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Failed to install pack into mods directory"};
    }
    return {.ok = true, .message = std::format("Installed {}", entry.name)};
}

StoreActionResult DownloadAndInstallMod(const StorePackEntry& entry,
                                        const std::filesystem::path& mods_dir)
{
    if (!platform::net::IsAllowedModStoreUrl(entry.url))
    {
        return {.ok = false, .message = "Pack URL is not in the GitHub allowlist"};
    }
    const auto response = platform::net::HttpGet(entry.url, kMaxModPackBytes);
    if (!response.ok)
    {
        return {.ok = false, .message = response.error};
    }
    return InstallModFromBytes(entry, response.body, mods_dir);
}

StoreActionResult RemoveInstalledMod(std::string_view id, const std::filesystem::path& mods_dir)
{
    if (!IsValidStorePackId(id) || mods_dir.empty())
    {
        return {.ok = false, .message = "Invalid mod ID or mods directory"};
    }
    const std::filesystem::path dst_path = mods_dir / std::format("{}.pk4", id);
    std::error_code ec;
    if (!std::filesystem::exists(dst_path, ec))
    {
        return {.ok = false, .message = "Pack is not installed"};
    }
    if (!std::filesystem::remove(dst_path, ec) || ec)
    {
        return {.ok = false, .message = "Failed to remove installed pack"};
    }
    return {.ok = true, .message = std::format("Removed {}.pk4", id)};
}

}
