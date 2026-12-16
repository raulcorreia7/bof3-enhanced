#pragma once

#include <filesystem>

namespace engine::media
{
struct CellSize
{
    int width;
    int height;
};

[[nodiscard]] bool UpscalePng(const std::filesystem::path& input,
                              const std::filesystem::path& output, CellSize cell);
}
