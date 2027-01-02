#pragma once

#include "compat/psx/gpu/video.h"
#include "sdk/runtime/module_abi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace runtime
{

inline constexpr std::size_t kSkinPsButtonCount = 4U;
inline constexpr std::size_t kSkinAsciiStart = 0x20U;
inline constexpr std::size_t kSkinAsciiCount = 96U;
inline constexpr std::size_t kSkinSymbolCount = 8U;
inline constexpr std::size_t kSkinWindowStyleCount = 4U;
inline constexpr std::size_t kSkinIcon8Count = 23U;
inline constexpr std::size_t kSkinIcon16Count = 21U;
inline constexpr std::size_t kSkinSfxCount = 7U;
inline constexpr std::uint32_t kSkinSfxSampleRate = 44100U;
inline constexpr std::size_t kSkinRgbaBytesPerPixel = 4U;
inline constexpr std::uint32_t kUISkinProviderABIVersion = 1U;

[[nodiscard]] constexpr std::optional<std::size_t> CheckedSkinRgbaBytes(int width,
                                                                        int height) noexcept
{
    if (width <= 0 || height <= 0)
    {
        return std::nullopt;
    }
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (w > std::numeric_limits<std::size_t>::max() / h)
    {
        return std::nullopt;
    }
    const std::size_t pixels = w * h;
    if (pixels > std::numeric_limits<std::size_t>::max() / kSkinRgbaBytesPerPixel)
    {
        return std::nullopt;
    }
    return pixels * kSkinRgbaBytesPerPixel;
}

[[nodiscard]] inline bool IsUnitUvRange(float start, float end) noexcept
{
    return std::isfinite(start) && std::isfinite(end) && start >= 0.0F && end <= 1.0F &&
           end > start;
}

enum class SkinPart : std::uint8_t
{
    FontPage,
    Cursor,
    Icon8,
    Icon16,
    Button,
    Letter,
    Symbol,
    Panel,
};

using SkinRegion = psx::TextureRegion;
using SkinRegionLookup = SkinRegion (*)(SkinPart, std::size_t) noexcept;

struct SkinImage
{
    SkinPart part{};
    std::size_t index = 0;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;

    [[nodiscard]] int Scale(const SkinRegion& region) const noexcept
    {
        for (const int scale : {1, 2, 4})
        {
            if (width == region.width * scale && height == region.height * scale &&
                CheckedSkinRgbaBytes(width, height) == rgba.size())
            {
                return scale;
            }
        }
        return 0;
    }
};

using SkinImages = std::vector<std::shared_ptr<const SkinImage>>;

// Resolve once when the active selection changes. Within a pack, individual
// icons follow the page. Later packs take precedence over either kind.
[[nodiscard]] inline std::vector<psx::TextureOverride> BindSkinImages(const SkinImages& images,
                                                                      SkinRegionLookup lookup)
{
    std::vector<psx::TextureOverride> bindings;
    if (!lookup)
    {
        return bindings;
    }
    for (auto it = images.rbegin(); it != images.rend(); ++it)
    {
        const auto& image = *it;
        if (!image)
        {
            continue;
        }
        const auto region = lookup(image->part, image->index);
        const int scale = image->Scale(region);
        if (scale > 0 && !std::ranges::any_of(bindings, [&](const auto& layer)
                                              { return layer.Contains(region); }))
        {
            bindings.push_back({region, {image, &image->rgba}, scale});
        }
    }
    return bindings;
}

enum class SkinSfxID : std::uint8_t
{
    Move = 0,
    Toggle = 1,
    Open = 2,
    Confirm = 3,
    Decide = 4,
    Cancel = 5,
    Error = 6,
    Count = 7,
};

struct SkinUvRect
{
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool Valid() const noexcept
    {
        return width > 0 && height > 0 && IsUnitUvRange(u0, u1) && IsUnitUvRange(v0, v1);
    }
};

struct SkinGlyph
{
    SkinUvRect uv{};
    std::int8_t bearing_x = 0;
    std::uint8_t advance = 8U;
    std::uint8_t ink_w = 0U;

    [[nodiscard]] bool Valid() const noexcept { return uv.Valid(); }
};

struct SkinNineSlice
{
    float u0 = 0.0F;
    float v0 = 0.0F;
    float u1 = 0.0F;
    float v1 = 0.0F;
    float inner_u0 = 0.0F;
    float inner_v0 = 0.0F;
    float inner_u1 = 0.0F;
    float inner_v1 = 0.0F;
    float border_l = 0.0F;
    float border_t = 0.0F;
    float border_r = 0.0F;
    float border_b = 0.0F;

    [[nodiscard]] bool Valid() const noexcept
    {
        return IsUnitUvRange(u0, u1) && IsUnitUvRange(v0, v1) && std::isfinite(inner_u0) &&
               std::isfinite(inner_v0) && std::isfinite(inner_u1) && std::isfinite(inner_v1) &&
               inner_u0 >= u0 && inner_u0 <= inner_u1 && inner_u1 <= u1 && inner_v0 >= v0 &&
               inner_v0 <= inner_v1 && inner_v1 <= v1 && std::isfinite(border_l) &&
               std::isfinite(border_t) && std::isfinite(border_r) && std::isfinite(border_b) &&
               border_l >= 0.0F && border_t >= 0.0F && border_r >= 0.0F && border_b >= 0.0F;
    }
};

struct SkinWindowFrame
{
    SkinUvRect tl{};
    SkinUvRect t{};
    SkinUvRect tr{};
    SkinUvRect l{};
    SkinUvRect fill{};
    SkinUvRect r{};
    SkinUvRect bl{};
    SkinUvRect b{};
    SkinUvRect br{};

    [[nodiscard]] bool Valid() const noexcept
    {
        return tl.Valid() && t.Valid() && tr.Valid() && l.Valid() && r.Valid() && bl.Valid() &&
               b.Valid() && br.Valid();
    }
};

struct SkinSfxClip
{
    std::uint32_t sample_rate = kSkinSfxSampleRate;
    std::vector<std::int16_t> pcm;

    [[nodiscard]] bool Valid() const noexcept { return sample_rate > 0U && !pcm.empty(); }
};

struct BakedUISkin
{
    int pixel_scale = 1;
    int width = 0;
    int height = 0;
    std::uint64_t source_hash = 0U;
    std::vector<std::uint8_t> rgba;
    SkinUvRect panel_tile{};
    std::array<SkinUvRect, kSkinWindowStyleCount> panel_tiles{};
    std::array<std::uint32_t, kSkinWindowStyleCount> panel_border_rgba{};
    SkinNineSlice frame{};
    SkinWindowFrame window_frame{};
    SkinUvRect scrollbar_thumb{};
    SkinUvRect cursor{};
    SkinUvRect cursor_alt{};
    std::array<SkinUvRect, kSkinPsButtonCount> ps_buttons{};
    std::array<SkinGlyph, kSkinAsciiCount> font_ascii{};
    std::array<SkinUvRect, kSkinSymbolCount> font_symbols{};
    std::array<SkinUvRect, kSkinIcon8Count> icons8{};
    std::array<SkinUvRect, kSkinIcon16Count> icons16{};
    std::array<SkinSfxClip, kSkinSfxCount> sfx{};

    [[nodiscard]] bool Valid() const noexcept
    {
        const auto expected = CheckedSkinRgbaBytes(width, height);
        return expected.has_value() && rgba.size() == *expected && frame.Valid();
    }

    [[nodiscard]] std::size_t SfxBytes() const noexcept
    {
        std::size_t total = 0U;
        for (const SkinSfxClip& clip : sfx)
        {
            total += clip.pcm.size() * sizeof(std::int16_t);
        }
        return total;
    }
};

/// Pure C/POD skin layout metadata safe to copy across DSO boundaries without STL containers.
struct BakedUISkinMetadata
{
    std::uint32_t struct_size = sizeof(BakedUISkinMetadata);
    int width = 0;
    int height = 0;
    std::uint64_t source_hash = 0U;
    SkinUvRect panel_tile{};
    SkinUvRect panel_tiles[kSkinWindowStyleCount]{};
    std::uint32_t panel_border_rgba[kSkinWindowStyleCount]{};
    SkinNineSlice frame{};
    SkinWindowFrame window_frame{};
    SkinUvRect scrollbar_thumb{};
    SkinUvRect cursor{};
    SkinUvRect cursor_alt{};
    SkinUvRect ps_buttons[kSkinPsButtonCount]{};
    SkinGlyph font_ascii[kSkinAsciiCount]{};
    SkinUvRect font_symbols[kSkinSymbolCount]{};
    SkinUvRect icons8[kSkinIcon8Count]{};
    SkinUvRect icons16[kSkinIcon16Count]{};
};

/// Pure C/POD callback for reading disc files into a callee-owned byte sink.
struct AbiDiscReader
{
    void* user = nullptr;
    bool (*read_file)(void* user, const char* path, std::size_t path_len,
                      AbiBufferSink out_bytes) noexcept = nullptr;

    [[nodiscard]] bool ReadFileInto(std::string_view path,
                                    std::vector<std::uint8_t>& out) const noexcept
    {
        out.clear();
        return read_file != nullptr &&
               read_file(user, path.data(), path.size(), MakeByteVectorSink(out));
    }
};

/// Pure C/POD receiver callbacks for baked UI skin metadata, RGBA pixels, and SFX PCM clips.
struct AbiSkinSink
{
    void* user = nullptr;
    bool (*set_metadata)(void* user, const BakedUISkinMetadata* meta) noexcept = nullptr;
    AbiBufferSink rgba_sink{};
    bool (*set_sfx)(void* user, std::uint8_t sfx_id, std::uint32_t sample_rate,
                    const std::int16_t* pcm, std::size_t sample_count) noexcept = nullptr;
};

/// Pure C/POD UI skin provider vtable safe to cross DSO boundaries.
struct UISkinProviderApi
{
    std::uint32_t struct_size = sizeof(UISkinProviderApi);
    std::uint32_t abi_version = kUISkinProviderABIVersion;
    const void* ctx = nullptr;

    bool (*source_hash)(const void* ctx, AbiDiscReader disc,
                        std::uint64_t* out_hash) noexcept = nullptr;
    bool (*bake)(const void* ctx, AbiDiscReader disc, AbiSkinSink out_skin) noexcept = nullptr;
    SkinRegionLookup region = nullptr;

    [[nodiscard]] SkinRegionLookup Regions() const noexcept
    {
        return struct_size >= sizeof(UISkinProviderApi) ? region : nullptr;
    }
};

[[nodiscard]] inline BakedUISkinMetadata ExtractSkinMetadata(const BakedUISkin& skin) noexcept
{
    BakedUISkinMetadata meta{};
    meta.width = skin.width;
    meta.height = skin.height;
    meta.source_hash = skin.source_hash;
    meta.panel_tile = skin.panel_tile;
    std::ranges::copy(skin.panel_tiles, meta.panel_tiles);
    std::ranges::copy(skin.panel_border_rgba, meta.panel_border_rgba);
    meta.frame = skin.frame;
    meta.window_frame = skin.window_frame;
    meta.scrollbar_thumb = skin.scrollbar_thumb;
    meta.cursor = skin.cursor;
    meta.cursor_alt = skin.cursor_alt;
    std::ranges::copy(skin.ps_buttons, meta.ps_buttons);
    std::ranges::copy(skin.font_ascii, meta.font_ascii);
    std::ranges::copy(skin.font_symbols, meta.font_symbols);
    std::ranges::copy(skin.icons8, meta.icons8);
    std::ranges::copy(skin.icons16, meta.icons16);
    return meta;
}

inline void ApplySkinMetadata(const BakedUISkinMetadata& meta, BakedUISkin& skin) noexcept
{
    skin.width = meta.width;
    skin.height = meta.height;
    skin.source_hash = meta.source_hash;
    skin.panel_tile = meta.panel_tile;
    std::ranges::copy(meta.panel_tiles, skin.panel_tiles.begin());
    std::ranges::copy(meta.panel_border_rgba, skin.panel_border_rgba.begin());
    skin.frame = meta.frame;
    skin.window_frame = meta.window_frame;
    skin.scrollbar_thumb = meta.scrollbar_thumb;
    skin.cursor = meta.cursor;
    skin.cursor_alt = meta.cursor_alt;
    std::ranges::copy(meta.ps_buttons, skin.ps_buttons.begin());
    std::ranges::copy(meta.font_ascii, skin.font_ascii.begin());
    std::ranges::copy(meta.font_symbols, skin.font_symbols.begin());
    std::ranges::copy(meta.icons8, skin.icons8.begin());
    std::ranges::copy(meta.icons16, skin.icons16.begin());
}

[[nodiscard]] inline bool EmitBakedSkinToSink(const BakedUISkin& skin,
                                              const AbiSkinSink& sink) noexcept
{
    if (sink.set_metadata == nullptr || sink.rgba_sink.write == nullptr)
    {
        return false;
    }
    const BakedUISkinMetadata meta = ExtractSkinMetadata(skin);
    if (!sink.set_metadata(sink.user, &meta) ||
        !sink.rgba_sink.Write(skin.rgba.data(), skin.rgba.size()))
    {
        return false;
    }
    if (sink.set_sfx != nullptr)
    {
        for (std::size_t i = 0U; i < skin.sfx.size(); ++i)
        {
            const SkinSfxClip& clip = skin.sfx[i];
            if (!clip.Valid())
            {
                continue;
            }
            if (!sink.set_sfx(sink.user, static_cast<std::uint8_t>(i), clip.sample_rate,
                              clip.pcm.data(), clip.pcm.size()))
            {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] inline AbiSkinSink MakeBakedSkinSink(BakedUISkin& out) noexcept
{
    return AbiSkinSink{
        .user = &out,
        .set_metadata = [](void* user, const BakedUISkinMetadata* meta) noexcept -> bool
        {
            auto* dst = static_cast<BakedUISkin*>(user);
            if (dst == nullptr || meta == nullptr ||
                meta->struct_size < sizeof(BakedUISkinMetadata))
            {
                return false;
            }
            *dst = {};
            ApplySkinMetadata(*meta, *dst);
            return true;
        },
        .rgba_sink = MakeByteVectorSink(out.rgba),
        .set_sfx = [](void* user, std::uint8_t sfx_id, std::uint32_t sample_rate,
                      const std::int16_t* pcm, std::size_t sample_count) noexcept -> bool
        {
            auto* dst = static_cast<BakedUISkin*>(user);
            if (dst == nullptr || sfx_id >= dst->sfx.size() ||
                (sample_count > 0U && pcm == nullptr))
            {
                return false;
            }
            SkinSfxClip& clip = dst->sfx[sfx_id];
            clip.sample_rate = sample_rate;
            if (sample_count == 0U)
            {
                clip.pcm.clear();
            }
            else
            {
                clip.pcm.assign(pcm, pcm + sample_count);
            }
            return true;
        },
    };
}

static_assert(std::is_standard_layout_v<SkinUvRect> && std::is_trivially_copyable_v<SkinUvRect>);
static_assert(std::is_standard_layout_v<SkinGlyph> && std::is_trivially_copyable_v<SkinGlyph>);
static_assert(std::is_standard_layout_v<SkinNineSlice> &&
              std::is_trivially_copyable_v<SkinNineSlice>);
static_assert(std::is_standard_layout_v<SkinWindowFrame> &&
              std::is_trivially_copyable_v<SkinWindowFrame>);
static_assert(std::is_standard_layout_v<BakedUISkinMetadata> &&
              std::is_trivially_copyable_v<BakedUISkinMetadata>);
static_assert(std::is_standard_layout_v<AbiDiscReader> &&
              std::is_trivially_copyable_v<AbiDiscReader>);
static_assert(std::is_standard_layout_v<AbiSkinSink> && std::is_trivially_copyable_v<AbiSkinSink>);
static_assert(std::is_standard_layout_v<UISkinProviderApi> &&
              std::is_trivially_copyable_v<UISkinProviderApi>);

} // namespace runtime
