#include "engine/platform/window/bundled_packs.h"

#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <utility>

namespace platform
{

bool IsLanguagePackName(std::string_view name) noexcept
{
    constexpr std::string_view kStem = "languages";
    return (name.starts_with(kStem) && core::fs::IsPackExtension(name.substr(kStem.size()))) ||
           (name.starts_with("bof3-locale-") && core::fs::HasPackSuffix(name));
}

bool IsModPackName(std::string_view name) noexcept
{
    return core::fs::HasPackSuffix(name) && !IsLanguagePackName(name);
}

namespace
{
using InstallPlan = std::map<std::string, std::filesystem::path, std::less<>>;

std::optional<std::filesystem::path> Destination(const std::filesystem::path& root,
                                                 std::string_view entry)
{
    const auto slash = entry.find('/');
    if (slash == entry.npos)
    {
        return std::nullopt;
    }
    const auto group = entry.substr(0, slash);
    const auto name = entry.substr(slash + 1U);
    if (name.find_first_of("/\\:") != name.npos)
    {
        return std::nullopt;
    }
    if (group == "languages" && IsLanguagePackName(name))
    {
        return root / "languages" / name;
    }
    if (group == "mods" && IsModPackName(name))
    {
        return root / "bundled-mods" / name;
    }
    return std::nullopt;
}

bool InstallPacks(const InstallPlan& plan, const BundledPackSource& source)
{
    for (const auto& [asset, path] : plan)
    {
        const auto bytes = source.read_pack(asset);
        if (!bytes || bytes->empty() || !core::fs::EnsureParentDir(path) ||
            !core::fs::WriteFileAtomic(path, *bytes))
        {
            core::Log::Warn("platform", "failed to sync bundled pack {}", asset);
            return false;
        }
    }
    return true;
}

bool PruneRemovedPacks(const std::filesystem::path& root, std::string_view previous,
                       const InstallPlan& current)
{
    // Only the previous APK's inventory authorizes removal in the shared languages directory.
    for (const auto entry : core::string::SplitTrimmed(previous, '\n'))
    {
        if (current.contains(entry))
        {
            continue;
        }
        if (const auto path = Destination(root, entry))
        {
            std::error_code ec;
            std::filesystem::remove(*path, ec);
            if (ec)
            {
                core::Log::Warn("platform", "failed to retire bundled pack {}", entry);
                return false;
            }
        }
    }
    return true;
}
} // namespace

bool SyncBundledPacks(const std::filesystem::path& files_dir, const BundledPackSource& source)
{
    if (files_dir.empty() || !source.read_stamp || !source.list_packs || !source.read_pack)
    {
        return false;
    }
    const auto entries = source.list_packs();
    std::string stamp = source.read_stamp();
    if (!entries || stamp.empty())
    {
        return false;
    }
    InstallPlan plan;
    for (const auto& entry : *entries)
    {
        const auto asset = core::string::TrimAscii(entry);
        if (auto path = Destination(files_dir, asset))
        {
            plan.emplace(asset, std::move(*path));
        }
    }
    for (const auto& [asset, path] : plan)
    {
        stamp += '\n';
        stamp += asset;
    }
    const auto stamp_file = files_dir / kBundledPacksStampFile;
    const auto previous = core::fs::ReadTextFile(stamp_file).value_or("");
    if (previous == stamp && std::ranges::all_of(plan, [](const auto& item)
                                                 { return core::fs::IsRegularFile(item.second); }))
    {
        return false;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(stamp.data());
    return InstallPacks(plan, source) && PruneRemovedPacks(files_dir, previous, plan) &&
           core::fs::EnsureParentDir(stamp_file) &&
           core::fs::WriteFileAtomic(stamp_file,
                                     std::span<const std::uint8_t>(bytes, stamp.size()));
}

} // namespace platform
