#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::media
{

struct DecodedImage
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

struct ImageDecodeLimits
{
    int max_width = 8192;
    int max_height = 8192;
    std::size_t max_pixels = 16UZ * 1024UZ * 1024UZ;
};

enum class ImageDecoderBackend : std::uint8_t
{
    Wuffs,
    StbImage,
    None,
};

[[nodiscard]] ImageDecoderBackend ActiveImageDecoderBackend() noexcept;

// Decodes an encoded image (PNG, BMP, JPEG, GIF, etc.) into tightly packed RGBA8888 pixels.
// Uses Wuffs first when BOF3_ENABLE_WUFFS is enabled, with automatic stb_image fallback.
[[nodiscard]] std::optional<DecodedImage> DecodeRgba(std::span<const std::uint8_t> encoded,
                                                     const ImageDecodeLimits& limits = {});

} // namespace engine::media
