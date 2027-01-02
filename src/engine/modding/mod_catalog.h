#pragma once

#include "engine/assets/pack_archive.h"
#include "engine/modding/script/manifest.h"
#include "sdk/runtime/mod_ui.h"
#include "sdk/runtime/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{
struct UiAssets
{
    runtime::OutlineFontSet fonts;
    runtime::SkinImages images;
    std::string digest;

    [[nodiscard]] bool Empty() const noexcept { return fonts.Empty() && images.empty(); }

    void Overlay(const UiAssets& layer);
};

struct ModPack
{
    std::string id;
    std::string name;
    std::string description;
    std::string theme;
    std::string profile;
    std::filesystem::path filename;
    std::string localization;
    std::vector<std::string> localization_tables;
    std::string font_hex;
    UiAssets ui;
    std::string ui_layout;
    std::string scaling_rules;
    std::string brightmaps;
    std::map<std::string, std::string> brightmap_rules;
    std::string mapping;
    std::string version;
    std::string category;
    std::string min_engine_version;
    bool default_enabled = false;
    bool textures = false;
    bool movie = false;
    bool media = false;
    bool image_digest_pending = false;
    std::string texture_digest;
    ModOrder order;
    std::optional<modding::Manifest> mod;
    std::optional<modding::NativePluginSpec> native;
    std::filesystem::path source_path;
    bool from_archive = false;
    bool session_media = false;
    std::map<std::string, std::string> scripts;
    std::string manifest_text;

    [[nodiscard]] bool HasPayload() const noexcept;
    // Asset-only packs defer image fingerprints until selection.
    [[nodiscard]] bool FinalizeTextureDigest();
};

[[nodiscard]] bool IsSafeAssetPath(std::string_view rel_path) noexcept;
[[nodiscard]] std::optional<std::uint64_t> PackAssetSize(const ModPack& pack,
                                                         std::string_view path);
[[nodiscard]] std::optional<std::size_t> ReadPackAssetAt(const ModPack& pack, std::string_view path,
                                                         std::uint64_t offset,
                                                         std::span<std::byte> out);
[[nodiscard]] std::optional<std::string>
ReadPackAsset(const ModPack& pack, std::string_view rel_path,
              std::size_t max_bytes = std::string{}.max_size());
[[nodiscard]] std::vector<std::string> ListPackAssets(const ModPack& pack,
                                                      std::string_view prefix = {});

[[nodiscard]] bool ValidModID(std::string_view id) noexcept;
[[nodiscard]] bool ValidModLabel(std::string_view name) noexcept;
[[nodiscard]] std::optional<ModPack> ReadModFile(const std::filesystem::path& path);

// Reads a bundle archive whose manifest carries a [[languages]] or [[themes]]
// array. Each entry becomes one ModPack whose ID and payload match the
// equivalent single pack, so saved selections keep their meaning. Archives
// that are not valid bundles return no packs.
[[nodiscard]] std::vector<ModPack> ReadBundleFile(const std::filesystem::path& path);
[[nodiscard]] bool CanAddMod(const std::filesystem::path& directory, std::string_view id);

// Reads each mod and its declared and implicit assets without executing scripts or applying
// settings. Duplicate IDs are omitted so a filename cannot decide which mod is enabled.
[[nodiscard]] std::vector<ModPack> DiscoverMods(const std::filesystem::path& directory,
                                                bool development = false);
} // namespace modding
