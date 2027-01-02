#pragma once
#include "engine/runtime/saves/save_share.h"

#include <filesystem>

namespace runtime
{
struct SaveShareTarget
{
    SaveShareKind kind = SaveShareKind::Card;
    std::vector<std::filesystem::path> paths;
    int slot = 0;
    std::string fallback_name;
    bool operator==(const SaveShareTarget&) const = default;
};

[[nodiscard]] ShareText ExportSaveShare(const SaveShareTarget& target);
[[nodiscard]] ShareText ImportSaveShare(const SaveShareTarget& target,
                                        const DecodedSaveShare& data);
}
