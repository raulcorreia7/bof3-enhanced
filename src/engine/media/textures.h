#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
inline constexpr std::array<std::string_view, 4> kBrightmapSuffixes = {
    "",
    "_e",
    "_brightmap",
    "_emissive",
};

enum class PresentationAsset : std::uint8_t
{
    None,
    Material,
    Lighting,
    Spell,
    Texture,
    Sprite,
    Channel,
};

inline constexpr std::array<std::string_view, 4> kPresentationImageExtensions = {".ktx2", ".png",
                                                                                 ".webp", ".rgba"};

[[nodiscard]] constexpr bool IsPresentationImage(PresentationAsset kind) noexcept
{
    constexpr std::array image_kinds{PresentationAsset::Texture, PresentationAsset::Sprite,
                                     PresentationAsset::Channel};
    return std::ranges::contains(image_kinds, kind);
}

// PackArchive supplies normalized, lowercase paths for both loose and zipped packs.
[[nodiscard]] constexpr PresentationAsset ClassifyPresentationAsset(std::string_view path) noexcept
{
    if (!path.starts_with("assets/"))
    {
        return PresentationAsset::None;
    }
    const auto name = path.substr(path.rfind('/') + 1U);
    const auto named = [name](std::string_view suffix)
    { return name.size() > suffix.size() && name.ends_with(suffix); };
    if (path.starts_with("assets/lighting/") && named(".toml"))
    {
        return PresentationAsset::Lighting;
    }
    if (path.starts_with("assets/spells/") && named(".vfx.toml"))
    {
        return PresentationAsset::Spell;
    }
    const bool material = path.starts_with("assets/materials/");
    if (material && named(".mat.toml"))
    {
        return PresentationAsset::Material;
    }
    if (!std::ranges::any_of(kPresentationImageExtensions, named))
    {
        return PresentationAsset::None;
    }
    if (material)
    {
        return PresentationAsset::Channel;
    }
    if (path.starts_with("assets/textures/"))
    {
        return PresentationAsset::Texture;
    }
    return path.starts_with("assets/sprites/") ? PresentationAsset::Sprite
                                               : PresentationAsset::None;
}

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
