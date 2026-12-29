#include "engine/platform/window/bundled_packs.h"

#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace platform
{
namespace
{
constexpr std::size_t kMaxStampBytes = 4096UZ;

bool NeedsExtraction(const std::filesystem::path& stamp_file, std::string_view expected_stamp)
{
    if (expected_stamp.empty())
    {
        return true;
    }
    const auto existing = core::fs::ReadFileBytes(stamp_file, nullptr, kMaxStampBytes);
    if (!existing)
    {
        return true;
    }
    const std::string_view current(reinterpret_cast<const char*>(existing->data()),
                                   existing->size());
    return core::string::TrimAscii(current) != core::string::TrimAscii(expected_stamp);
}

bool WriteStamp(const std::filesystem::path& stamp_file, std::string_view stamp)
{
    if (stamp.empty())
    {
        return true;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(stamp.data());
    return core::fs::EnsureParentDir(stamp_file) &&
           core::fs::WriteFileAtomic(stamp_file,
                                     std::span<const std::uint8_t>(bytes, stamp.size()));
}

using PackNamePredicate = bool (*)(std::string_view) noexcept;

std::vector<std::string> CollectBundledNames(std::string_view asset_prefix,
                                             PackNamePredicate is_pack,
                                             const std::vector<std::string>& manifest_entries)
{
    std::vector<std::string> bundled;
    for (const std::string& entry : manifest_entries)
    {
        const std::string_view trimmed = core::string::TrimAscii(entry);
        if (!trimmed.starts_with(asset_prefix))
        {
            continue;
        }
        const std::string_view name = trimmed.substr(asset_prefix.size());
        if (!name.empty() && !name.contains('/') && !name.contains('\\') && is_pack(name))
        {
            bundled.emplace_back(name);
        }
    }
    std::ranges::sort(bundled);
    const auto dup = std::ranges::unique(bundled);
    bundled.erase(dup.begin(), dup.end());
    return bundled;
}

void PruneRemovedPacks(const std::filesystem::path& directory, PackNamePredicate is_pack,
                       const std::vector<std::string>& bundled)
{
    std::error_code ec;
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end;
         it.increment(ec))
    {
        if (!it->is_regular_file(ec))
        {
            continue;
        }
        const std::string filename = it->path().filename().string();
        if (is_pack(filename) && !std::ranges::binary_search(bundled, filename))
        {
            std::filesystem::remove(it->path(), ec);
        }
    }
}

void SyncPackDirectory(const std::filesystem::path& files_dir, std::string_view asset_prefix,
                       std::string_view local_dir_name, PackNamePredicate is_pack,
                       const std::vector<std::string>& manifest_entries,
                       const BundledPackSource& source)
{
    const std::vector<std::string> bundled =
        CollectBundledNames(asset_prefix, is_pack, manifest_entries);
    const std::filesystem::path directory = files_dir / local_dir_name;
    std::error_code ec;
    if (!core::fs::IsDirectory(directory))
    {
        if (bundled.empty())
        {
            return;
        }
        std::filesystem::create_directories(directory, ec);
        if (ec)
        {
            core::Log::Warn("platform", "cannot create bundled pack directory {}",
                            directory.string());
            return;
        }
    }

    for (const std::string& name : bundled)
    {
        const std::string asset_path = std::string(asset_prefix) + name;
        const auto bytes = source.read_pack(asset_path);
        if (!bytes || !core::fs::WriteFileAtomic(directory / name, *bytes))
        {
            core::Log::Warn("platform", "failed to sync bundled pack {}", asset_path);
        }
    }
    PruneRemovedPacks(directory, is_pack, bundled);
}
} // namespace

bool IsLanguagePackName(std::string_view name) noexcept
{
    constexpr std::string_view kStem = "languages";
    return name.starts_with(kStem) && core::fs::IsPackExtension(name.substr(kStem.size()));
}

bool IsModPackName(std::string_view name) noexcept
{
    return core::fs::HasPackSuffix(name) && !IsLanguagePackName(name);
}

bool SyncBundledPacks(const std::filesystem::path& files_dir, const BundledPackSource& source)
{
    if (files_dir.empty() || !source.read_stamp || !source.list_packs || !source.read_pack)
    {
        return false;
    }
    const std::string stamp = source.read_stamp();
    const std::filesystem::path stamp_file = files_dir / kBundledPacksStampFile;
    if (!NeedsExtraction(stamp_file, stamp))
    {
        return false;
    }
    const std::vector<std::string> entries = source.list_packs();
    SyncPackDirectory(files_dir, "languages/", "languages", &IsLanguagePackName, entries, source);
    SyncPackDirectory(files_dir, "mods/", "bundled-mods", &IsModPackName, entries, source);
    (void)WriteStamp(stamp_file, stamp);
    return true;
}

} // namespace platform
