#include "engine/media/texture_file.h"

#include "base/endian.h"
#include "base/fs.h"
#include "engine/media/image_decode.h"
#include "platform/video/tex_upscale.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace engine::media
{
namespace
{
constexpr std::size_t kBytesPerPixel = sizeof(std::uint32_t);
constexpr int kScale = 2;

std::optional<DecodedImage> ReadPng(const std::filesystem::path& input)
{
    constexpr std::size_t kMaxBytes = 32UZ * 1024 * 1024;
    // The largest complete animation grid is 3040 by 8060. Bound the 2x RGBA
    // canvas to 384 MiB and limit the filter's working set separately.
    constexpr std::size_t kMaxSheetPixels = 24UZ * 1024 * 1024;
    constexpr int kMaxSheetDim = 16384;

    const auto file = core::MappedFile::Open(input);
    if (file.Size() == 0 || file.Size() > kMaxBytes)
    {
        return std::nullopt;
    }
    return engine::media::DecodeRgba(
        std::span<const std::uint8_t>(file.Data(), file.Size()),
        engine::media::ImageDecodeLimits{
            .max_width = kMaxSheetDim, .max_height = kMaxSheetDim, .max_pixels = kMaxSheetPixels});
}

std::size_t PixelByteOffset(int x, int y, std::size_t pitch) noexcept
{
    return (static_cast<std::size_t>(y) * pitch) + (static_cast<std::size_t>(x) * kBytesPerPixel);
}

void ReadCellPixels(const engine::media::DecodedImage& image, int x, int y, int tile_width,
                    int tile_height, std::size_t src_pitch, std::span<std::uint32_t> src) noexcept
{
    for (int row = 0; row < tile_height; ++row)
    {
        const std::uint8_t* src_row = image.rgba.data() + PixelByteOffset(x, y + row, src_pitch);
        std::uint32_t* dst_row =
            src.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(tile_width));
        for (int col = 0; col < tile_width; ++col)
        {
            dst_row[col] =
                core::ReadLe32(src_row + (static_cast<std::size_t>(col) * kBytesPerPixel));
        }
    }
}

void WriteCellPixels(std::span<const std::uint32_t> dst, int x, int y, int scaled_width,
                     int scaled_height, std::size_t dst_pitch,
                     std::span<std::uint8_t> rgba) noexcept
{
    for (int row = 0; row < scaled_height; ++row)
    {
        const std::uint32_t* src_row =
            dst.data() + (static_cast<std::size_t>(row) * static_cast<std::size_t>(scaled_width));
        std::uint8_t* dst_row =
            rgba.data() + PixelByteOffset(x * kScale, (y * kScale) + row, dst_pitch);
        for (int col = 0; col < scaled_width; ++col)
        {
            core::WriteLe32(dst_row + (static_cast<std::size_t>(col) * kBytesPerPixel),
                            src_row[col]);
        }
    }
}

void ScaleCells(const engine::media::DecodedImage& image, CellSize cell,
                std::vector<std::uint8_t>& rgba, std::size_t dst_pitch)
{
    constexpr auto kAlgorithm = frontend::TextureScaleAlgo::Mmpx;
    const auto [w, h] = cell;
    const std::size_t src_pitch = static_cast<std::size_t>(image.width) * kBytesPerPixel;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    std::vector<std::uint32_t> dst(src.size() * kScale * kScale);
    std::vector<std::uint32_t> scratch(
        frontend::TextureUpscalerScratchPixels(kAlgorithm, w, h, kScale));
    // Clamp the filter footprint to each animation cell, including tightly packed poses.
    for (int y = 0; y < image.height; y += h)
    {
        for (int x = 0; x < image.width; x += w)
        {
            const int tile_width = std::min(w, image.width - x);
            const int tile_height = std::min(h, image.height - y);
            ReadCellPixels(image, x, y, tile_width, tile_height, src_pitch, src);
            frontend::UpscaleTextureRgba(src, tile_width, tile_height, kScale, {}, dst, kAlgorithm,
                                         scratch);
            WriteCellPixels(dst, x, y, tile_width * kScale, tile_height * kScale, dst_pitch, rgba);
        }
    }
}
} // namespace

bool UpscalePng(const std::filesystem::path& input, const std::filesystem::path& output,
                CellSize cell)
{
    constexpr std::size_t kMaxCellPixels = 4UZ * 1024 * 1024;
    auto image = ReadPng(input);
    if (!image)
    {
        return false;
    }
    if (cell.width == 0 && cell.height == 0)
    {
        cell = {image->width, image->height};
    }
    const auto [w, h] = cell;
    if (w <= 0 || h <= 0 || w > image->width || h > image->height ||
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) > kMaxCellPixels)
    {
        return false;
    }

    const int width = image->width * kScale;
    const int height = image->height * kScale;
    const std::size_t pitch = static_cast<std::size_t>(width) * kBytesPerPixel;
    std::vector<std::uint8_t> rgba(pitch * static_cast<std::size_t>(height));
    ScaleCells(*image, cell, rgba, pitch);
    image.reset();
    return frontend::SaveRgba32Png(output, rgba, width, height);
}
} // namespace engine::media
