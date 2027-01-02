#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace platform::media
{

struct DecodedImage
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

struct ImageDecodeLimits
{
    static constexpr int kDefaultMaxImageDim = 8192;
    static constexpr std::size_t kMiB = 1024UZ * 1024UZ;
    static constexpr std::size_t kDefaultMaxImagePixels = 16UZ * kMiB;
    static constexpr std::size_t kDefaultMaxWorkbufBytes = 64UZ * kMiB;

    int max_width = kDefaultMaxImageDim;
    int max_height = kDefaultMaxImageDim;
    std::size_t max_pixels = kDefaultMaxImagePixels;
    std::size_t max_workbuf_bytes = kDefaultMaxWorkbufBytes;
};

enum class ImageDecoderBackend : std::uint8_t
{
    Wuffs,
    None,
};

[[nodiscard]] ImageDecoderBackend ActiveImageDecoderBackend() noexcept;

// Decodes an encoded image (PNG, JPEG, BMP, GIF, TGA, WebP, QOI, uncompressed RGBA8 KTX2) into
// tightly packed RGBA8888 pixels using memory-safe Wuffs when ENGINE_HAS_WUFFS is enabled.
[[nodiscard]] std::optional<DecodedImage> DecodeRgba(std::span<const std::uint8_t> encoded,
                                                     const ImageDecodeLimits& limits = {});

} // namespace platform::media
