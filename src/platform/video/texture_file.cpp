#include "platform/video/texture_file.h"

#include "base/endian.h"
#include "base/fs.h"
#include "platform/video/tex_upscale.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

namespace frontend
{
namespace
{
constexpr int kBytesPerPixel = sizeof(std::uint32_t);
constexpr int kScale = 2;
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

Surface ReadPng(const std::filesystem::path& input)
{
    constexpr std::size_t kMaxBytes = 32UZ * 1024 * 1024;
    // The largest complete animation grid is 3040 by 8060. Bound the 2x RGBA
    // canvas to 384 MiB and limit the filter's working set separately.
    constexpr std::size_t kMaxSheetPixels = 24UZ * 1024 * 1024;

    constexpr std::size_t kWidthOffset = 16; // PNG signature, length and IHDR tag
    constexpr std::size_t kHeightOffset = kWidthOffset + sizeof(std::uint32_t);
    const auto file = core::MappedFile::Open(input);
    if (file.Size() < kHeightOffset + sizeof(std::uint32_t) || file.Size() > kMaxBytes)
    {
        return {nullptr, SDL_DestroySurface};
    }
    const auto width = core::ReadBe32(file.Data() + kWidthOffset);
    const auto height = core::ReadBe32(file.Data() + kHeightOffset);
    if (width == 0 || height == 0 || height > kMaxSheetPixels / width)
    {
        return {nullptr, SDL_DestroySurface};
    }

    Surface png(SDL_LoadPNG_IO(SDL_IOFromConstMem(file.Data(), file.Size()), true),
                SDL_DestroySurface);
    if (!png || !std::cmp_equal(png->w, width) || !std::cmp_equal(png->h, height))
    {
        return {nullptr, SDL_DestroySurface};
    }
    Surface pixels(SDL_ConvertSurface(png.get(), SDL_PIXELFORMAT_ABGR8888), SDL_DestroySurface);
    return pixels;
}

std::ptrdiff_t Offset(std::ptrdiff_t x, std::ptrdiff_t y, int pitch)
{
    return (y * pitch) + (x * kBytesPerPixel);
}

bool ScaleCells(const SDL_Surface& pixels, CellSize cell, std::vector<std::uint8_t>& rgba,
                int pitch)
{
    constexpr auto kAlgorithm = TextureScaleAlgo::Mmpx;
    const auto [w, h] = cell;
    std::vector<std::uint32_t> src(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    std::vector<std::uint32_t> dst(src.size() * kScale * kScale);
    std::vector<std::uint32_t> scratch(TextureUpscalerScratchPixels(kAlgorithm, w, h, kScale));
    // Clamp the filter footprint to each animation cell, including tightly packed poses.
    for (int y = 0; y < pixels.h; y += h)
    {
        for (int x = 0; x < pixels.w; x += w)
        {
            const int tile_width = std::min(w, pixels.w - x);
            const int tile_height = std::min(h, pixels.h - y);
            const auto* start =
                static_cast<const std::uint8_t*>(pixels.pixels) + Offset(x, y, pixels.pitch);
            if (!SDL_ConvertPixels(tile_width, tile_height, pixels.format, start, pixels.pitch,
                                   SDL_PIXELFORMAT_ABGR8888, src.data(),
                                   tile_width * kBytesPerPixel))
            {
                return false;
            }
            UpscaleTextureRgba(src, tile_width, tile_height, kScale, {}, dst, kAlgorithm, scratch);
            auto* target = rgba.data() + (kScale * Offset(x, y, pitch));
            if (!SDL_ConvertPixels(
                    tile_width * kScale, tile_height * kScale, SDL_PIXELFORMAT_ABGR8888, dst.data(),
                    tile_width * kScale * kBytesPerPixel, SDL_PIXELFORMAT_RGBA32, target, pitch))
            {
                return false;
            }
        }
    }
    return true;
}
}

bool UpscalePng(const std::filesystem::path& input, const std::filesystem::path& output,
                CellSize cell)
{
    constexpr std::size_t kMaxCellPixels = 4UZ * 1024 * 1024;
    auto pixels = ReadPng(input);
    if (!pixels)
    {
        return false;
    }
    if (cell.width == 0 && cell.height == 0)
    {
        cell = {pixels->w, pixels->h};
    }
    const auto [w, h] = cell;
    if (w <= 0 || h <= 0 || w > pixels->w || h > pixels->h ||
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) > kMaxCellPixels)
    {
        return false;
    }

    const int width = pixels->w * kScale;
    const int height = pixels->h * kScale;
    const int pitch = width * kBytesPerPixel;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(pitch) *
                                   static_cast<std::size_t>(height));
    if (!ScaleCells(*pixels, cell, rgba, pitch))
    {
        return false;
    }
    pixels.reset();
    return SaveRgba32Png(output, rgba, width, height);
}
}
