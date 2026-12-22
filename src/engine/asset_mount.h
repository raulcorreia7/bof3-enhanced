#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace runtime
{
struct Game;
}

namespace runtime
{

struct AssetReplacement
{
    std::string archive;
    std::size_t entry = 0;
    std::string sha256;
    std::vector<std::uint8_t> bytes;
};

[[nodiscard]] bool ReadAssets(const std::filesystem::path& path,
                              std::vector<AssetReplacement>& entries);
[[nodiscard]] bool ValidateAssetReplacement(const runtime::Game& game, psx::IDiscSource& disc,
                                            const AssetReplacement& entry, std::string& error);
[[nodiscard]] bool MountAssets(const runtime::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
                               std::span<const AssetReplacement> entries, std::string& fingerprint,
                               std::string& error);
[[nodiscard]] bool MountAssets(const runtime::Game& game, std::unique_ptr<psx::IDiscSource>& disc,
                               std::vector<AssetReplacement>&& entries, std::string& fingerprint,
                               std::string& error);
}
