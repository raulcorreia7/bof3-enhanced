#include "engine/media/image_decode.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>

#ifdef ENGINE_HAS_STB_IMAGE
extern "C"
{
    int EngineStbiInfoFromMemory(const unsigned char* buffer, int len, int* x, int* y, int* comp);
    unsigned char* EngineStbiLoadFromMemory(const unsigned char* buffer, int len, int* x, int* y,
                                            int* comp, int req_comp);
    void EngineStbiImageFree(void* retval_from_stbi_load);
}
#endif

namespace platform::media
{
namespace
{
constexpr std::size_t kRgbaChannels = 4U;

bool DimensionsAllowed(int width, int height, const ImageDecodeLimits& limits) noexcept
{
    if (width <= 0 || height <= 0 || width > limits.max_width || height > limits.max_height)
    {
        return false;
    }
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (w > limits.max_pixels / h)
    {
        return false;
    }
    const std::size_t pixels = w * h;
    return pixels <= std::numeric_limits<std::size_t>::max() / kRgbaChannels;
}

#ifdef ENGINE_HAS_STB_IMAGE
struct StbImageFreer
{
    void operator()(unsigned char* pixels) const noexcept
    {
        if (pixels != nullptr)
        {
            EngineStbiImageFree(pixels);
        }
    }
};

std::optional<DecodedImage> TryDecodeStb(std::span<const std::uint8_t> encoded,
                                         const ImageDecodeLimits& limits)
{
    if (encoded.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        return std::nullopt;
    }
    const auto len = static_cast<int>(encoded.size());
    int info_w = 0;
    int info_h = 0;
    int info_comp = 0;
    if (EngineStbiInfoFromMemory(encoded.data(), len, &info_w, &info_h, &info_comp) == 0 ||
        !DimensionsAllowed(info_w, info_h, limits))
    {
        return std::nullopt;
    }

    int decoded_w = 0;
    int decoded_h = 0;
    int decoded_comp = 0;
    const std::unique_ptr<unsigned char, StbImageFreer> pixels(
        EngineStbiLoadFromMemory(encoded.data(), len, &decoded_w, &decoded_h, &decoded_comp,
                                 static_cast<int>(kRgbaChannels)));
    if (!pixels || !DimensionsAllowed(decoded_w, decoded_h, limits))
    {
        return std::nullopt;
    }

    const std::size_t byte_count =
        static_cast<std::size_t>(decoded_w) * static_cast<std::size_t>(decoded_h) * kRgbaChannels;
    DecodedImage out;
    out.width = decoded_w;
    out.height = decoded_h;
    out.rgba.resize(byte_count);
    std::memcpy(out.rgba.data(), pixels.get(), byte_count);
    return out;
}
#endif

} // namespace

ImageDecoderBackend ActiveImageDecoderBackend() noexcept
{
#ifdef ENGINE_HAS_STB_IMAGE
    return ImageDecoderBackend::StbImage;
#else
    return ImageDecoderBackend::None;
#endif
}

std::optional<DecodedImage> DecodeRgba(std::span<const std::uint8_t> encoded,
                                       const ImageDecodeLimits& limits)
{
    if (encoded.empty())
    {
        return std::nullopt;
    }
#ifdef ENGINE_HAS_STB_IMAGE
    return TryDecodeStb(encoded, limits);
#else
    (void)limits;
    return std::nullopt;
#endif
}

} // namespace platform::media
