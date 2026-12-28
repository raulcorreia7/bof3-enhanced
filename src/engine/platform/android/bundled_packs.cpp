#include "engine/platform/window/bundled_packs.h"

#include "engine/core/memory/raii.h"
#include "engine/core/text/strings.h"
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{
namespace
{

constexpr std::size_t kMaxStampBytes = 4096UZ;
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
    const core::memory::UniqueHandle<void, SDLFreeDeleter> guard(raw);
    if (size > max_bytes)
    {
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(raw);
    return std::vector<std::uint8_t>(bytes, bytes + size);
}

} // namespace

void SyncAndroidBundledPacks(const std::filesystem::path& files_dir)
{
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
            if (!bytes)
            {
                return {};
            }
            const std::string_view text(reinterpret_cast<const char*>(bytes->data()),
                                        bytes->size());
            std::vector<std::string> lines;
            for (const std::string_view line : core::string::SplitTrimmed(text, '\n'))
            {
                lines.emplace_back(line);
            }
            return lines;
        },
        .read_pack = [](std::string_view asset_path)
        { return ReadSdlAsset(asset_path, kMaxPackAssetBytes); },
    };
    (void)SyncBundledPacks(files_dir, source);
}

} // namespace platform
