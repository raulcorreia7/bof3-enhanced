#pragma once

#include <array>
#include <cstddef>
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

inline constexpr std::string_view kRenderSettingsPath = "media/materials/render.toml";
inline constexpr std::size_t kMaxRenderTOMLBytes = 256UZ * 1024;
inline constexpr std::array<std::string_view, 4> kBrightmapSuffixes = {
    "",
    "_e",
    "_brightmap",
    "_emissive",
};

[[nodiscard]] inline std::string_view EmissionSuffix(std::string_view name) noexcept
{
    if (name.ends_with(".png"))
    {
        name.remove_suffix(std::string_view(".png").size());
        for (const auto suffix : kBrightmapSuffixes)
        {
            if (!suffix.empty() && name.ends_with(suffix))
            {
                return suffix;
            }
        }
    }
    return {};
}

[[nodiscard]] inline bool IsCompanionBrightmapFilename(std::string_view path) noexcept
{
    return !EmissionSuffix(path).empty();
}

[[nodiscard]] std::unique_ptr<platform::gfx::ITextureSource>
CreateTextureSource(const Options& options, bool use_decode_cache,
                    std::span<const std::filesystem::path> mod_packs = {});
bool InstallTextures(const Options& options, const Settings* settings = nullptr,
                     DiskWorker* worker = nullptr,
                     std::span<const std::filesystem::path> mod_packs = {});
}
