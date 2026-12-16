#include "engine/media/texture_file.h"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace
{
bool Dimension(const char* text, int& pixels)
{
    const auto* end = text + std::strlen(text);
    const auto result = std::from_chars(text, end, pixels);
    return result.ec == std::errc{} && result.ptr == end && pixels > 0;
}
}

int main(int argc, char** argv)
{
    constexpr int kPaths = 3;
    constexpr int kCellWidth = kPaths;
    constexpr int kCellHeight = kCellWidth + 1;
    constexpr int kGrid = kCellHeight + 1;
    engine::media::CellSize cell{};
    if (argc != kPaths && (argc != kGrid || !Dimension(argv[kCellWidth], cell.width) ||
                           !Dimension(argv[kCellHeight], cell.height)))
    {
        std::fputs("Usage: texture_upscale INPUT.png NEW_OUTPUT.png [CELL_WIDTH CELL_HEIGHT]\n",
                   stderr);
        return 1;
    }
    std::error_code error;
    if (std::filesystem::exists(argv[2], error) || error ||
        !engine::media::UpscalePng(argv[1], argv[2], cell))
    {
        std::fputs("Expected a readable PNG, valid cell dimensions and a new output file.\n",
                   stderr);
        return 1;
    }
    return 0;
}
