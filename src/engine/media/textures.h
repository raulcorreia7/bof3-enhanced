#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>

namespace platform::gfx
{
class ITextureSource;
}

namespace runtime
{
class DiskWorker;
struct Options;
struct Settings;

inline constexpr std::array<std::string_view, 4> kBrightmapSuffixes = {
    "",
    "_e",
    "_brightmap",
    "_emissive",
};

[[nodiscard]] inline bool IsCompanionBrightmapFilename(std::string_view path) noexcept
{
    return path.ends_with("_e.png") || path.ends_with("_brightmap.png") ||
           path.ends_with("_emissive.png");
}

[[nodiscard]] std::unique_ptr<platform::gfx::ITextureSource>
CreateTextureSource(const Options& options, bool use_decode_cache,
                    std::span<const std::filesystem::path> mod_packs = {});
bool InstallTextures(const Options& options, const Settings* settings = nullptr,
                     DiskWorker* worker = nullptr,
                     std::span<const std::filesystem::path> mod_packs = {});
}
