#include "engine/media/image_decode.h"

#include "engine/core/math/endian.h"
#include "engine/core/memory/raii.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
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

constexpr std::array<std::uint8_t, 12> kKtx2Magic{0xAB, 'K',  'T',  'X',  ' ',  '2',
                                                  '0',  0xBB, 0x0D, 0x0A, 0x1A, 0x0A};

// Read the full resolution level of a 2D RGBA8 KTX2. Compressed formats
// require a transcoder and must never be treated as raw texels.
std::optional<DecodedImage> DecodeKtx2(std::span<const std::uint8_t> data,
                                       const ImageDecodeLimits& limits)
{
    constexpr std::size_t header = 80;
    constexpr std::size_t entry = 24;
    if (data.size() < header + entry)
    {
        return std::nullopt;
    }
    const auto u32 = [&](std::size_t pos) { return core::endian::ReadLe32(data.data() + pos); };
    constexpr unsigned rgba8 = 37;
    constexpr unsigned srgb8 = 43;
    const auto w = u32(20);
    const auto h = u32(24);
    if ((u32(12) != rgba8 && u32(12) != srgb8) || u32(16) != 1 ||
        !DimensionsAllowed(w, h, limits) || u32(28) != 0 || u32(32) != 0 || u32(36) != 1 ||
        u32(44) != 0)
    {
        return std::nullopt;
    }
    const auto levels = std::max(1U, u32(40));
    const auto offset = core::endian::ReadLe64(data.data() + header);
    const auto size = static_cast<std::size_t>(w) * h * kRgbaChannels;
    if (levels > (data.size() - header) / entry || offset < header + levels * entry ||
        offset > data.size() || size > data.size() - offset ||
        core::endian::ReadLe64(data.data() + header + 8) != size ||
        core::endian::ReadLe64(data.data() + header + 16) != size)
    {
        return std::nullopt;
    }
    const auto pixels = data.subspan(static_cast<std::size_t>(offset), size);
    return DecodedImage{static_cast<int>(w), static_cast<int>(h), {pixels.begin(), pixels.end()}};
}

#ifdef ENGINE_HAS_WUFFS
constexpr std::size_t kMaxRetainedWuffsWorkbufBytes = 4UZ * 1024UZ * 1024UZ;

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

// Calling concrete decoders avoids the Wuffs C vtable's incompatible function pointer casts.
template <class Decoder>
std::optional<DecodedImage>
DecodeWuffsFrame(Decoder& decoder, std::span<const std::uint8_t> encoded,
                 const ImageDecodeLimits& limits, std::vector<std::uint8_t>& workbuf)
{
    auto* raw_ptr = const_cast<std::uint8_t*>(encoded.data());
    wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader(raw_ptr, encoded.size(), true);
    wuffs_base__image_config imgcfg{};
    wuffs_base__status status = decoder.decode_image_config(&imgcfg, &src);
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

    const wuffs_base__range_ii_u64 wb_range = decoder.workbuf_len();
    if (wuffs_base__range_ii_u64__is_empty(&wb_range) ||
        wb_range.max_incl > limits.max_workbuf_bytes ||
        wb_range.max_incl > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
    {
        return std::nullopt;
    }
    const auto cap_guard = core::memory::MakeScopeExit(
        [&buf = workbuf]()
        {
            if (buf.capacity() > kMaxRetainedWuffsWorkbufBytes)
            {
                std::vector<std::uint8_t>{}.swap(buf);
            }
        });
    workbuf.resize(static_cast<std::size_t>(wb_range.max_incl));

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
    status = decoder.decode_frame_config(&frame_cfg, &src);
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    status =
        decoder.decode_frame(&pixbuf, &src, WUFFS_BASE__PIXEL_BLEND__SRC,
                             wuffs_base__make_slice_u8(workbuf.data(), workbuf.size()), nullptr);
    if (!wuffs_base__status__is_ok(&status))
    {
        return std::nullopt;
    }

    return out;
}

std::optional<DecodedImage> TryDecodeWuffs(std::span<const std::uint8_t> encoded,
                                           const ImageDecodeLimits& limits)
{
    thread_local ThreadWuffsScratch tls{};
    auto decode = [&](auto& slot, auto alloc,
                      std::size_t decoder_size) -> std::optional<DecodedImage>
    {
        if (!slot)
        {
            slot.reset(alloc());
            if (!slot)
            {
                return std::nullopt;
            }
        }
        else if (!slot->initialize(decoder_size, WUFFS_VERSION, 0U).is_ok())
        {
            return std::nullopt;
        }
        return DecodeWuffsFrame(*slot, encoded, limits, tls.workbuf);
    };

    auto* raw_ptr = const_cast<std::uint8_t*>(encoded.data());
    const auto fourcc = wuffs_base__magic_number_guess_fourcc(
        wuffs_base__make_slice_u8(raw_ptr, encoded.size()), true);
    switch (fourcc)
    {
    case WUFFS_BASE__FOURCC__PNG:
        return decode(tls.png, wuffs_png__decoder__alloc, sizeof__wuffs_png__decoder());
    case WUFFS_BASE__FOURCC__JPEG:
        return decode(tls.jpeg, wuffs_jpeg__decoder__alloc, sizeof__wuffs_jpeg__decoder());
    case WUFFS_BASE__FOURCC__BMP:
        return decode(tls.bmp, wuffs_bmp__decoder__alloc, sizeof__wuffs_bmp__decoder());
    case WUFFS_BASE__FOURCC__GIF:
        return decode(tls.gif, wuffs_gif__decoder__alloc, sizeof__wuffs_gif__decoder());
    case WUFFS_BASE__FOURCC__TGA:
        return decode(tls.tga, wuffs_targa__decoder__alloc, sizeof__wuffs_targa__decoder());
    case WUFFS_BASE__FOURCC__WEBP:
        return decode(tls.webp, wuffs_webp__decoder__alloc, sizeof__wuffs_webp__decoder());
    case WUFFS_BASE__FOURCC__QOI:
        return decode(tls.qoi, wuffs_qoi__decoder__alloc, sizeof__wuffs_qoi__decoder());
    default:
        return std::nullopt;
    }
}
#endif

} // namespace

ImageDecoderBackend ActiveImageDecoderBackend() noexcept
{
#ifdef ENGINE_HAS_WUFFS
    return ImageDecoderBackend::Wuffs;
#else
    return ImageDecoderBackend::None;
#endif
}

std::optional<DecodedImage> DecodeRgba(std::span<const std::uint8_t> encoded,
                                       const ImageDecodeLimits& limits)
{
    if (encoded.size() >= kKtx2Magic.size() &&
        std::ranges::equal(encoded.first(kKtx2Magic.size()), kKtx2Magic))
    {
        return DecodeKtx2(encoded, limits);
    }
    if (encoded.empty())
    {
        return std::nullopt;
    }
#ifdef ENGINE_HAS_WUFFS
    return TryDecodeWuffs(encoded, limits);
#else
    (void)limits;
    return std::nullopt;
#endif
}

} // namespace platform::media
