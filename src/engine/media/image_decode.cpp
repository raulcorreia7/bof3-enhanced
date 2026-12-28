#include "engine/media/image_decode.h"

#include "engine/core/memory/raii.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#ifdef ENGINE_HAS_WUFFS
  #if defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wconversion"
    #pragma GCC diagnostic ignored "-Wsign-conversion"
    #pragma GCC diagnostic ignored "-Wunused-function"
    #pragma GCC diagnostic ignored "-Wmissing-field-initializers"
    #pragma GCC diagnostic ignored "-Wunused-parameter"
    #if !defined(__clang__)
      #pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
    #endif
  #endif

// NOLINTBEGIN(bugprone-reserved-identifier)
  #ifndef __clang_analyzer__
    #define WUFFS_IMPLEMENTATION
  #endif
  #define WUFFS_CONFIG__MODULES
  // WUFFS_CONFIG__MODULE__BASE is defined once in core (src/engine/core/math/sha256.cpp).
  #define WUFFS_CONFIG__MODULE__ADLER32
  #define WUFFS_CONFIG__MODULE__CRC32
  #define WUFFS_CONFIG__MODULE__DEFLATE
  #define WUFFS_CONFIG__MODULE__ZLIB
  #define WUFFS_CONFIG__MODULE__LZW
  #define WUFFS_CONFIG__MODULE__VP8
  #define WUFFS_CONFIG__MODULE__PNG
  #define WUFFS_CONFIG__MODULE__JPEG
  #define WUFFS_CONFIG__MODULE__BMP
  #define WUFFS_CONFIG__MODULE__GIF
  #define WUFFS_CONFIG__MODULE__TARGA
  #define WUFFS_CONFIG__MODULE__WEBP
  #define WUFFS_CONFIG__MODULE__QOI
  #include <wuffs-v0.4.c> // NOLINT(bugprone-suspicious-include)
// NOLINTEND(bugprone-reserved-identifier)

  #if defined(__GNUC__) || defined(__clang__)
    #pragma GCC diagnostic pop
  #endif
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

bool DimensionsAllowed(std::uint64_t width, std::uint64_t height,
                       const ImageDecodeLimits& limits) noexcept
{
    if (width == 0U || height == 0U || limits.max_width <= 0 || limits.max_height <= 0 ||
        width > static_cast<std::uint64_t>(limits.max_width) ||
        height > static_cast<std::uint64_t>(limits.max_height))
    {
        return false;
    }
    if (width > static_cast<std::uint64_t>(limits.max_pixels) / height)
    {
        return false;
    }
    const std::uint64_t pixels = width * height;
    return pixels <=
           static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) / kRgbaChannels;
}

#ifdef ENGINE_HAS_WUFFS
constexpr std::size_t kMaxRetainedWuffsWorkbufBytes = 4UZ * 1024UZ * 1024UZ;

bool HasPngSignature(std::span<const std::uint8_t> raw) noexcept
{
    constexpr std::array<std::uint8_t, 8> kPngSig{0x89U, 0x50U, 0x4EU, 0x47U,
                                                  0x0DU, 0x0AU, 0x1AU, 0x0AU};
    return raw.size() >= kPngSig.size() &&
           std::memcmp(raw.data(), kPngSig.data(), kPngSig.size()) == 0;
}

struct ThreadWuffsScratch
{
    core::memory::UniqueMalloc<wuffs_png__decoder> png;
    core::memory::UniqueMalloc<wuffs_jpeg__decoder> jpeg;
    core::memory::UniqueMalloc<wuffs_bmp__decoder> bmp;
    core::memory::UniqueMalloc<wuffs_gif__decoder> gif;
    core::memory::UniqueMalloc<wuffs_targa__decoder> tga;
    core::memory::UniqueMalloc<wuffs_webp__decoder> webp;
    core::memory::UniqueMalloc<wuffs_qoi__decoder> qoi;
    std::vector<std::uint8_t> workbuf;
};

template <class Decoder, class AllocFn, class InitFn, class UpcastFn>
wuffs_base__image_decoder*
EnsureWuffsDecoder(core::memory::UniqueMalloc<Decoder>& slot, std::size_t decoder_size,
                   AllocFn alloc_fn, InitFn init_fn, UpcastFn upcast_fn, bool& recognized_by_wuffs)
{
    recognized_by_wuffs = true;
    if (!slot)
    {
        slot.reset(alloc_fn());
    }
    if (!slot)
    {
        return nullptr;
    }
    const wuffs_base__status status = init_fn(slot.get(), decoder_size, WUFFS_VERSION, 0U);
    return wuffs_base__status__is_ok(&status) ? upcast_fn(slot.get()) : nullptr;
}

wuffs_base__image_decoder* InitWuffsDecoderForFourcc(ThreadWuffsScratch& tls, std::int32_t fourcc,
                                                     bool& recognized_by_wuffs)
{
    switch (fourcc)
    {
    case WUFFS_BASE__FOURCC__PNG:
        return EnsureWuffsDecoder(tls.png, sizeof__wuffs_png__decoder(), wuffs_png__decoder__alloc,
                                  wuffs_png__decoder__initialize,
                                  wuffs_png__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__JPEG:
        return EnsureWuffsDecoder(tls.jpeg, sizeof__wuffs_jpeg__decoder(),
                                  wuffs_jpeg__decoder__alloc, wuffs_jpeg__decoder__initialize,
                                  wuffs_jpeg__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__BMP:
        return EnsureWuffsDecoder(tls.bmp, sizeof__wuffs_bmp__decoder(), wuffs_bmp__decoder__alloc,
                                  wuffs_bmp__decoder__initialize,
                                  wuffs_bmp__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__GIF:
        return EnsureWuffsDecoder(tls.gif, sizeof__wuffs_gif__decoder(), wuffs_gif__decoder__alloc,
                                  wuffs_gif__decoder__initialize,
                                  wuffs_gif__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__TGA:
        return EnsureWuffsDecoder(tls.tga, sizeof__wuffs_targa__decoder(),
                                  wuffs_targa__decoder__alloc, wuffs_targa__decoder__initialize,
                                  wuffs_targa__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__WEBP:
        return EnsureWuffsDecoder(tls.webp, sizeof__wuffs_webp__decoder(),
                                  wuffs_webp__decoder__alloc, wuffs_webp__decoder__initialize,
                                  wuffs_webp__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    case WUFFS_BASE__FOURCC__QOI:
        return EnsureWuffsDecoder(tls.qoi, sizeof__wuffs_qoi__decoder(), wuffs_qoi__decoder__alloc,
                                  wuffs_qoi__decoder__initialize,
                                  wuffs_qoi__decoder__upcast_as__wuffs_base__image_decoder,
                                  recognized_by_wuffs);
    default:
        recognized_by_wuffs = false;
        return nullptr;
    }
}

std::optional<DecodedImage> TryDecodeWuffs(std::span<const std::uint8_t> encoded,
                                           const ImageDecodeLimits& limits,
                                           bool& recognized_by_wuffs)
{
    recognized_by_wuffs = false;
    auto* raw_ptr = const_cast<std::uint8_t*>(encoded.data());
    const std::int32_t fourcc = wuffs_base__magic_number_guess_fourcc(
        wuffs_base__make_slice_u8(raw_ptr, encoded.size()), true);

    thread_local ThreadWuffsScratch tls{};
    wuffs_base__image_decoder* dec = InitWuffsDecoderForFourcc(tls, fourcc, recognized_by_wuffs);
    if (dec == nullptr)
    {
        return std::nullopt;
    }

    wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader(raw_ptr, encoded.size(), true);
    wuffs_base__image_config imgcfg{};
    wuffs_base__status status = wuffs_base__image_decoder__decode_image_config(dec, &imgcfg, &src);
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    const std::uint32_t w = wuffs_base__pixel_config__width(&imgcfg.pixcfg);
    const std::uint32_t h = wuffs_base__pixel_config__height(&imgcfg.pixcfg);
    if (!DimensionsAllowed(w, h, limits))
    {
        return std::nullopt;
    }

    wuffs_base__pixel_config dst_pixcfg{};
    wuffs_base__pixel_config__set(&dst_pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL,
                                  WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, w, h);

    const wuffs_base__range_ii_u64 wb_range = wuffs_base__image_decoder__workbuf_len(dec);
    if (wuffs_base__range_ii_u64__is_empty(&wb_range) ||
        wb_range.max_incl > limits.max_workbuf_bytes ||
        wb_range.max_incl > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        return std::nullopt;
    }
    const auto cap_guard = core::memory::MakeScopeExit(
        [&buf = tls.workbuf]()
        {
            if (buf.capacity() > kMaxRetainedWuffsWorkbufBytes)
            {
                std::vector<std::uint8_t>{}.swap(buf);
            }
        });
    tls.workbuf.resize(static_cast<std::size_t>(wb_range.max_incl));

    DecodedImage out;
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * kRgbaChannels, 0U);

    wuffs_base__pixel_buffer pixbuf{};
    status = wuffs_base__pixel_buffer__set_from_slice(
        &pixbuf, &dst_pixcfg, wuffs_base__make_slice_u8(out.rgba.data(), out.rgba.size()));
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    wuffs_base__frame_config frame_cfg{};
    status = wuffs_base__image_decoder__decode_frame_config(dec, &frame_cfg, &src);
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    status = wuffs_base__image_decoder__decode_frame(
        dec, &pixbuf, &src, WUFFS_BASE__PIXEL_BLEND__SRC,
        wuffs_base__make_slice_u8(tls.workbuf.data(), tls.workbuf.size()), nullptr);
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    return out;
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
        info_w <= 0 || info_h <= 0 ||
        !DimensionsAllowed(static_cast<std::uint64_t>(info_w), static_cast<std::uint64_t>(info_h),
                           limits))
    {
        return std::nullopt;
    }

    int decoded_w = 0;
    int decoded_h = 0;
    int decoded_comp = 0;
    const std::unique_ptr<unsigned char, StbImageFreer> pixels(
        EngineStbiLoadFromMemory(encoded.data(), len, &decoded_w, &decoded_h, &decoded_comp,
                                 static_cast<int>(kRgbaChannels)));
    if (!pixels || decoded_w <= 0 || decoded_h <= 0 ||
        !DimensionsAllowed(static_cast<std::uint64_t>(decoded_w),
                           static_cast<std::uint64_t>(decoded_h), limits))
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
#ifdef ENGINE_HAS_WUFFS
    return ImageDecoderBackend::Wuffs;
#elif defined(ENGINE_HAS_STB_IMAGE)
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
#ifdef ENGINE_HAS_WUFFS
    bool recognized_by_wuffs = false;
    if (auto decoded = TryDecodeWuffs(encoded, limits, recognized_by_wuffs))
    {
        return decoded;
    }
    if (recognized_by_wuffs || HasPngSignature(encoded))
    {
        return std::nullopt;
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
