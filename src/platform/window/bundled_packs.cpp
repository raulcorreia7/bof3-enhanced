#include "platform/window/bundled_packs.h"

#include "base/fs.h"
#include "base/log.h"
#ifdef __ANDROID__
  #include "base/raii.h"
  #include <SDL3/SDL_iostream.h>
  #include <SDL3/SDL_stdinc.h>
#endif

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace frontend
{
namespace
{
constexpr std::size_t kMaxStampBytes = 4096UZ;

std::string_view TrimAscii(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' ||
                             text.front() == '\n'))
    {
        text.remove_prefix(1U);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' ||
                             text.back() == '\n'))
    {
        text.remove_suffix(1U);
    }
    return text;
}

bool NeedsExtraction(const std::filesystem::path& stamp_file, std::string_view expected_stamp)
{
    if (expected_stamp.empty())
    {
        return true;
    }
    const auto existing = core::ReadFileBytes(stamp_file, nullptr, kMaxStampBytes);
    if (!existing)
    {
        return true;
    }
    const std::string_view current(reinterpret_cast<const char*>(existing->data()),
                                   existing->size());
    return TrimAscii(current) != TrimAscii(expected_stamp);
}

bool WriteStamp(const std::filesystem::path& stamp_file, std::string_view stamp)
{
    if (stamp.empty())
    {
        return true;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(stamp.data());
    return core::EnsureParentDir(stamp_file) &&
           core::WriteFileAtomic(stamp_file, std::span<const std::uint8_t>(bytes, stamp.size()));
}

std::set<std::string> CollectBundledNames(std::string_view asset_prefix,
                                          const std::function<bool(std::string_view)>& is_pack,
                                          const std::vector<std::string>& manifest_entries)
{
    std::set<std::string> bundled;
    for (const std::string& entry : manifest_entries)
    {
        const std::string_view trimmed = TrimAscii(entry);
        if (!trimmed.starts_with(asset_prefix))
        {
            continue;
        }
        const std::string_view name = trimmed.substr(asset_prefix.size());
        if (!name.empty() && !name.contains('/') && !name.contains('\\') && is_pack(name))
        {
            bundled.emplace(name);
        }
    }
    return bundled;
}

void PruneRemovedPacks(const std::filesystem::path& directory,
                       const std::function<bool(std::string_view)>& is_pack,
                       const std::set<std::string>& bundled)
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
        if (is_pack(filename) && !bundled.contains(filename))
        {
            std::filesystem::remove(it->path(), ec);
        }
    }
}

void SyncPackDirectory(const std::filesystem::path& files_dir, std::string_view asset_prefix,
                       std::string_view local_dir_name,
                       const std::function<bool(std::string_view)>& is_pack,
                       const std::vector<std::string>& manifest_entries,
                       const BundledPackSource& source)
{
    const std::set<std::string> bundled =
        CollectBundledNames(asset_prefix, is_pack, manifest_entries);
    const std::filesystem::path directory = files_dir / local_dir_name;
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec))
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
        if (!bytes || !core::WriteFileAtomic(directory / name, *bytes))
        {
            core::Log::Warn("platform", "failed to sync bundled pack {}", asset_path);
        }
    }
    PruneRemovedPacks(directory, is_pack, bundled);
}

#ifdef __ANDROID__
constexpr std::size_t kMaxPackAssetBytes = 128UZ * 1024UZ * 1024UZ;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

std::optional<std::vector<std::uint8_t>> ReadSdlAsset(std::string_view asset_path,
                                                      std::size_t max_bytes)
{
    const std::string path_str(asset_path);
    std::size_t size = 0U;
    void* raw = SDL_LoadFile(path_str.c_str(), &size);
    if (raw == nullptr)
    {
        return std::nullopt;
    }
    const core::UniqueHandle<void, SDLFreeDeleter> guard(raw);
    if (size > max_bytes)
    {
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(raw);
    return std::vector<std::uint8_t>(bytes, bytes + size);
}

std::vector<std::string> SplitLines(std::span<const std::uint8_t> bytes)
{
    std::vector<std::string> lines;
    std::string_view rest(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    while (!rest.empty())
    {
        const std::size_t nl = rest.find('\n');
        const std::string_view line = nl == std::string_view::npos ? rest : rest.substr(0U, nl);
        const std::string_view trimmed = TrimAscii(line);
        if (!trimmed.empty())
        {
            lines.emplace_back(trimmed);
        }
        if (nl == std::string_view::npos)
        {
            break;
        }
        rest.remove_prefix(nl + 1U);
    }
    return lines;
}
#endif
} // namespace

bool IsLanguagePackName(std::string_view name) noexcept
{
    return name == "languages.pk4";
}

bool IsModPackName(std::string_view name) noexcept
{
    return name.ends_with(".pk4") && !IsLanguagePackName(name);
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

void SyncAndroidBundledPacks([[maybe_unused]] const std::filesystem::path& files_dir)
{
#ifdef __ANDROID__
    if (files_dir.empty())
    {
        return;
    }
    const BundledPackSource source{
        .read_stamp = []() -> std::string
        {
            const auto bytes = ReadSdlAsset("SOURCE", kMaxStampBytes);
            if (!bytes)
            {
                return {};
            }
            return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        },
        .list_packs = []() -> std::vector<std::string>
        {
            const auto bytes = ReadSdlAsset("PACKS", kMaxStampBytes);
            return bytes ? SplitLines(*bytes) : std::vector<std::string>{};
        },
        .read_pack = [](std::string_view asset_path)
        { return ReadSdlAsset(asset_path, kMaxPackAssetBytes); },
    };
    (void)SyncBundledPacks(files_dir, source);
#endif
}

} // namespace frontend
