#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{

inline constexpr std::string_view kBundledPacksStampFile = ".packs-stamp";

struct BundledPackSource
{
    std::function<std::string()> read_stamp;
    // Only a readable, empty index means the APK no longer supplies packs.
    std::function<std::optional<std::vector<std::string>>()> list_packs;
    std::function<std::optional<std::vector<std::uint8_t>>(std::string_view asset_path)> read_pack;
};

[[nodiscard]] bool IsLanguagePackName(std::string_view name) noexcept;
[[nodiscard]] bool IsModPackName(std::string_view name) noexcept;
[[nodiscard]] bool SyncBundledPacks(const std::filesystem::path& files_dir,
                                    const BundledPackSource& source);
void SyncAndroidBundledPacks(const std::filesystem::path& files_dir);

} // namespace platform
