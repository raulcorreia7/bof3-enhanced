#include "engine/media/image_decode.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#ifdef ENGINE_ENABLE_WUFFS
  #define WUFFS_IMPLEMENTATION
  #define WUFFS_CONFIG__STATIC_FUNCTIONS
  #define WUFFS_CONFIG__MODULES
  #define WUFFS_CONFIG__MODULE__ADLER32
  #define WUFFS_CONFIG__MODULE__BASE
  #define WUFFS_CONFIG__MODULE__CRC32
  #define WUFFS_CONFIG__MODULE__DEFLATE
  #define WUFFS_CONFIG__MODULE__PNG
  #define WUFFS_CONFIG__MODULE__ZLIB
  #include <wuffs-v0.4.c>
#endif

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

#ifdef ENGINE_ENABLE_WUFFS
std::optional<DecodedImage> TryDecodeWuffs(std::span<const std::uint8_t> encoded,
                                           const ImageDecodeLimits& limits)
{
    auto decoder = std::make_unique<wuffs_png__decoder>();
    if (!wuffs_base__status__is_ok(wuffs_png__decoder__initialize(
            decoder.get(), sizeof(*decoder), WUFFS_VERSION, WUFFS_INITIALIZE__DEFAULT_OPTIONS)))
    {
        return std::nullopt;
    }

    wuffs_base__io_buffer src =
        wuffs_base__ptr_u8__reader(const_cast<std::uint8_t*>(encoded.data()), encoded.size(), true);
    wuffs_base__image_config imgcfg{};
    if (!wuffs_base__status__is_ok(
            wuffs_png__decoder__decode_image_config(decoder.get(), &imgcfg, &src)))
    {
        return std::nullopt;
    }

    const std::uint32_t w = wuffs_base__pixel_config__width(&imgcfg.pixcfg);
    const std::uint32_t h = wuffs_base__pixel_config__height(&imgcfg.pixcfg);
    if (w > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        h > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        !DimensionsAllowed(static_cast<int>(w), static_cast<int>(h), limits))
    {
        return std::nullopt;
    }

    wuffs_base__pixel_config__set(&imgcfg.pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL,
                                  WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, w, h);

    const std::size_t byte_count =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * kRgbaChannels;
    std::vector<std::uint8_t> rgba(byte_count);
    wuffs_base__pixel_buffer pixbuf{};
    if (!wuffs_base__status__is_ok(wuffs_base__pixel_buffer__set_from_slice(
            &pixbuf, &imgcfg.pixcfg, wuffs_base__make_slice_u8(rgba.data(), rgba.size()))))
    {
        return std::nullopt;
    }

    const std::uint64_t workbuf_len = wuffs_png__decoder__workbuf_len(decoder.get()).max_incl;
    constexpr std::uint64_t kMaxWorkbuf = 64ULL * 1024ULL * 1024ULL;
    if (workbuf_len > kMaxWorkbuf)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> workbuf(static_cast<std::size_t>(workbuf_len));
    if (!wuffs_base__status__is_ok(wuffs_png__decoder__decode_frame(
            decoder.get(), &pixbuf, &src, WUFFS_BASE__PIXEL_BLEND__SRC,
            wuffs_base__make_slice_u8(workbuf.data(), workbuf.size()), nullptr)))
    {
        return std::nullopt;
    }

    return DecodedImage{
        .width = static_cast<int>(w),
        .height = static_cast<int>(h),
        .rgba = std::move(rgba),
    };
}
#endif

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
#ifdef ENGINE_ENABLE_WUFFS
    return ImageDecoderBackend::Wuffs;
#elifdef ENGINE_HAS_STB_IMAGE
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
#ifdef ENGINE_ENABLE_WUFFS
    if (auto decoded = TryDecodeWuffs(encoded, limits))
    {
        return decoded;
    }
#endif
#ifdef ENGINE_HAS_STB_IMAGE
    return TryDecodeStb(encoded, limits);
#else
    (void)limits;
    return std::nullopt;
#endif
}

} // namespace platform::media
