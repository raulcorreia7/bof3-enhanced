#include "features/mods/mod_store.h"

#include "base/fs.h"
#include "features/mods/v1/manifest.h"
#include "platform/net/http_client.h"
#include "runtime/pack_archive.h"

#include <picosha2.h>
#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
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
constexpr std::size_t kMaxPackIdLength = 64UZ;
constexpr std::size_t kSha256HexLength = 64UZ;
constexpr std::size_t kMaxManifestBytes = 256UZ * 1024UZ;

[[nodiscard]] bool IsLowerHex64(std::string_view text) noexcept
{
    if (text.size() != kSha256HexLength)
    {
        return false;
    }
    return std::ranges::all_of(text,
                               [](char ch) noexcept
                               {
                                   return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                               });
}

[[nodiscard]] std::string NormalizeLower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char ch) noexcept
                           { return static_cast<char>(std::tolower(ch)); });
    return out;
}

[[nodiscard]] std::string Sha256Hex(std::span<const std::byte> data)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(data.data());
    return picosha2::hash256_hex_string(begin, begin + data.size());
}

[[nodiscard]] bool ValidatePackArchiveFile(const std::filesystem::path& path,
                                           std::string_view expected_id)
{
    const auto archive = PackArchive::Open(path);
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
    const auto parsed = modding::v1::ParseCatalogManifest(text);
    if (!parsed)
    {
        return false;
    }
    if (const auto* pack = std::get_if<modding::v1::PackManifest>(&*parsed))
    {
        return pack->id == expected_id;
    }
    const auto* bundle = std::get_if<modding::v1::BundleManifest>(&*parsed);
    return bundle != nullptr && bundle->id == expected_id;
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
    const std::string sha_lower = NormalizeLower(*sha);
    if (!IsValidStorePackId(*id) || name->empty() || !platform::net::IsAllowedModStoreUrl(*url) ||
        !IsLowerHex64(sha_lower) || *bytes <= 0 ||
        std::cmp_greater(*bytes, kMaxModPackBytes))
    {
        return false;
    }
    out.id = std::string(*id);
    out.name = std::string(*name);
    out.description = std::string(tbl["description"].value<std::string_view>().value_or(""));
    out.url = std::string(*url);
    out.sha256 = sha_lower;
    out.bytes = static_cast<std::uint64_t>(*bytes);
    return true;
}
}

bool IsValidStorePackId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > kMaxPackIdLength || id.front() == '-' || id.back() == '-')
    {
        return false;
    }
    return std::ranges::all_of(id,
                               [](char ch) noexcept
                               {
                                   return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                                          ch == '-';
                               });
}

StoreCatalogResult ParseModCatalog(std::string_view toml_text)
{
    StoreCatalogResult result{};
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
    for (const toml::node& node : *packs)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        StorePackEntry entry{};
        if (ParseSingleEntry(*tbl, entry))
        {
            result.entries.push_back(std::move(entry));
        }
    }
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

StoreActionResult InstallModFromBytes(const StorePackEntry& entry,
                                      std::span<const std::byte> data,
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
    std::filesystem::rename(tmp_path, dst_path, ec);
    if (ec)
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
