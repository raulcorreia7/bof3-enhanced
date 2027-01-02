#include "engine/ui/toolkit/skin_atlas.h"

#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/platform/audio/audio_out.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/ui_skin.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ui
{
namespace
{
constexpr std::uint32_t kCacheMagic = 0x4B533342U;
constexpr std::uint32_t kCacheVersion = 6U;
constexpr std::uint32_t kMaxSfxSamplesPerClip = 262144U;

template <typename T> void AppendLe(std::vector<std::uint8_t>& buf, T v)
{
    const std::size_t off = buf.size();
    buf.resize(off + sizeof(T));
    core::endian::WriteInt<T, false>(buf.data() + off, v);
}

void AppendU32(std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    AppendLe(buf, v);
}

void AppendU64(std::vector<std::uint8_t>& buf, std::uint64_t v)
{
    AppendLe(buf, v);
}

void AppendF32(std::vector<std::uint8_t>& buf, float v)
{
    AppendU32(buf, std::bit_cast<std::uint32_t>(v));
}

void AppendUvRect(std::vector<std::uint8_t>& buf, const runtime::SkinUvRect& r)
{
    AppendF32(buf, r.u0);
    AppendF32(buf, r.v0);
    AppendF32(buf, r.u1);
    AppendF32(buf, r.v1);
    AppendU32(buf, static_cast<std::uint32_t>(r.width));
    AppendU32(buf, static_cast<std::uint32_t>(r.height));
}

void AppendGlyph(std::vector<std::uint8_t>& buf, const runtime::SkinGlyph& g)
{
    AppendUvRect(buf, g.uv);
    buf.push_back(static_cast<std::uint8_t>(g.bearing_x));
    buf.push_back(g.advance);
    buf.push_back(g.ink_w);
    buf.push_back(0U);
}

void AppendNineSlice(std::vector<std::uint8_t>& buf, const runtime::SkinNineSlice& ns)
{
    AppendF32(buf, ns.u0);
    AppendF32(buf, ns.v0);
    AppendF32(buf, ns.u1);
    AppendF32(buf, ns.v1);
    AppendF32(buf, ns.inner_u0);
    AppendF32(buf, ns.inner_v0);
    AppendF32(buf, ns.inner_u1);
    AppendF32(buf, ns.inner_v1);
    AppendF32(buf, ns.border_l);
    AppendF32(buf, ns.border_t);
    AppendF32(buf, ns.border_r);
    AppendF32(buf, ns.border_b);
}

void AppendWindowFrame(std::vector<std::uint8_t>& buf, const runtime::SkinWindowFrame& wf)
{
    AppendUvRect(buf, wf.tl);
    AppendUvRect(buf, wf.t);
    AppendUvRect(buf, wf.tr);
    AppendUvRect(buf, wf.l);
    AppendUvRect(buf, wf.fill);
    AppendUvRect(buf, wf.r);
    AppendUvRect(buf, wf.bl);
    AppendUvRect(buf, wf.b);
    AppendUvRect(buf, wf.br);
}

void AppendSfxClips(std::vector<std::uint8_t>& buf,
                    const std::array<runtime::SkinSfxClip, runtime::kSkinSfxCount>& clips)
{
    for (const runtime::SkinSfxClip& clip : clips)
    {
        AppendU32(buf, clip.sample_rate);
        AppendU32(buf, static_cast<std::uint32_t>(clip.pcm.size()));
        for (const std::int16_t s : clip.pcm)
        {
            AppendLe(buf, static_cast<std::uint16_t>(s));
        }
    }
}

struct Reader
{
    core::endian::ByteReader cursor;

    explicit Reader(std::span<const std::uint8_t> bytes) noexcept : cursor(bytes) {}

    bool ReadU32(std::uint32_t& out) noexcept { return cursor.ReadLe(out); }

    bool ReadU64(std::uint64_t& out) noexcept { return cursor.ReadLe(out); }

    bool ReadF32(float& out) noexcept { return cursor.ReadF32Le(out); }

    bool ReadUvRect(runtime::SkinUvRect& r) noexcept
    {
        std::uint32_t w = 0U;
        std::uint32_t h = 0U;
        const bool ok = ReadF32(r.u0) && ReadF32(r.v0) && ReadF32(r.u1) && ReadF32(r.v1) &&
                        ReadU32(w) && ReadU32(h);
        r.width = static_cast<int>(w);
        r.height = static_cast<int>(h);
        return ok;
    }

    bool ReadGlyph(runtime::SkinGlyph& g) noexcept
    {
        std::uint8_t bx = 0U;
        std::uint8_t pad = 0U;
        const bool ok = ReadUvRect(g.uv) && cursor.ReadLe(bx) && cursor.ReadLe(g.advance) &&
                        cursor.ReadLe(g.ink_w) && cursor.ReadLe(pad);
        g.bearing_x = static_cast<std::int8_t>(bx);
        return ok;
    }

    bool ReadNineSlice(runtime::SkinNineSlice& ns) noexcept
    {
        return ReadF32(ns.u0) && ReadF32(ns.v0) && ReadF32(ns.u1) && ReadF32(ns.v1) &&
               ReadF32(ns.inner_u0) && ReadF32(ns.inner_v0) && ReadF32(ns.inner_u1) &&
               ReadF32(ns.inner_v1) && ReadF32(ns.border_l) && ReadF32(ns.border_t) &&
               ReadF32(ns.border_r) && ReadF32(ns.border_b);
    }

    bool ReadWindowFrame(runtime::SkinWindowFrame& wf) noexcept
    {
        return ReadUvRect(wf.tl) && ReadUvRect(wf.t) && ReadUvRect(wf.tr) && ReadUvRect(wf.l) &&
               ReadUvRect(wf.fill) && ReadUvRect(wf.r) && ReadUvRect(wf.bl) && ReadUvRect(wf.b) &&
               ReadUvRect(wf.br);
    }

    bool ReadSfxClips(std::array<runtime::SkinSfxClip, runtime::kSkinSfxCount>& clips)
    {
        for (runtime::SkinSfxClip& clip : clips)
        {
            std::uint32_t count = 0U;
            if (!ReadU32(clip.sample_rate) || !ReadU32(count) || count > kMaxSfxSamplesPerClip)
            {
                return false;
            }
            clip.pcm.resize(count);
            for (std::uint32_t i = 0U; i < count; ++i)
            {
                std::int16_t sample = 0;
                if (!cursor.ReadLe(sample))
                {
                    return false;
                }
                clip.pcm[i] = sample;
            }
        }
        return true;
    }
};

}

std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                    std::uint64_t source_hash)
{
    return cache_dir / std::format("ui-atlas-{:016x}.raw", source_hash);
}

bool SaveSkinCache(const std::filesystem::path& path, const runtime::BakedUISkin& skin)
{
    if (!skin.Valid())
    {
        return false;
    }
    constexpr std::size_t kCacheHeaderReserve = 8192U;
    std::vector<std::uint8_t> buf;
    buf.reserve(skin.rgba.size() + skin.SfxBytes() + kCacheHeaderReserve);
    AppendU32(buf, kCacheMagic);
    AppendU32(buf, kCacheVersion);
    AppendU64(buf, skin.source_hash);
    AppendU32(buf, static_cast<std::uint32_t>(skin.width));
    AppendU32(buf, static_cast<std::uint32_t>(skin.height));
    AppendUvRect(buf, skin.panel_tile);
    for (const runtime::SkinUvRect& t : skin.panel_tiles)
    {
        AppendUvRect(buf, t);
    }
    for (const std::uint32_t col : skin.panel_border_rgba)
    {
        AppendU32(buf, col);
    }
    AppendNineSlice(buf, skin.frame);
    AppendWindowFrame(buf, skin.window_frame);
    AppendUvRect(buf, skin.scrollbar_thumb);
    AppendUvRect(buf, skin.cursor);
    AppendUvRect(buf, skin.cursor_alt);
    for (const runtime::SkinUvRect& b : skin.ps_buttons)
    {
        AppendUvRect(buf, b);
    }
    for (const runtime::SkinGlyph& g : skin.font_ascii)
    {
        AppendGlyph(buf, g);
    }
    for (const runtime::SkinUvRect& sym : skin.font_symbols)
    {
        AppendUvRect(buf, sym);
    }
    for (const runtime::SkinUvRect& ic : skin.icons8)
    {
        AppendUvRect(buf, ic);
    }
    for (const runtime::SkinUvRect& ic : skin.icons16)
    {
        AppendUvRect(buf, ic);
    }
    AppendSfxClips(buf, skin.sfx);
    buf.insert(buf.end(), skin.rgba.begin(), skin.rgba.end());
    return core::fs::WriteFileAtomic(path, buf);
}

template <std::size_t N>
bool ReadUvArray(Reader& rd, std::array<runtime::SkinUvRect, N>& arr) noexcept
{
    for (runtime::SkinUvRect& r : arr)
    {
        if (!rd.ReadUvRect(r))
        {
            return false;
        }
    }
    return true;
}

bool ReadSkinMetadata(Reader& rd, runtime::BakedUISkin& tmp)
{
    if (!rd.ReadUvRect(tmp.panel_tile) || !ReadUvArray(rd, tmp.panel_tiles))
    {
        return false;
    }
    for (std::uint32_t& col : tmp.panel_border_rgba)
    {
        if (!rd.ReadU32(col))
        {
            return false;
        }
    }
    if (!rd.ReadNineSlice(tmp.frame) || !rd.ReadWindowFrame(tmp.window_frame) ||
        !rd.ReadUvRect(tmp.scrollbar_thumb) || !rd.ReadUvRect(tmp.cursor) ||
        !rd.ReadUvRect(tmp.cursor_alt) || !ReadUvArray(rd, tmp.ps_buttons))
    {
        return false;
    }
    for (runtime::SkinGlyph& g : tmp.font_ascii)
    {
        if (!rd.ReadGlyph(g))
        {
            return false;
        }
    }
    return ReadUvArray(rd, tmp.font_symbols) && ReadUvArray(rd, tmp.icons8) &&
           ReadUvArray(rd, tmp.icons16) && rd.ReadSfxClips(tmp.sfx);
}

bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                   runtime::BakedUISkin& out)
{
    const auto bytes = core::fs::ReadFileBytes(path);
    if (!bytes)
    {
        return false;
    }
    Reader rd(*bytes);
    std::uint32_t magic = 0U;
    std::uint32_t version = 0U;
    std::uint64_t hash = 0U;
    std::uint32_t w = 0U;
    std::uint32_t h = 0U;
    if (!rd.ReadU32(magic) || !rd.ReadU32(version) || !rd.ReadU64(hash) || !rd.ReadU32(w) ||
        !rd.ReadU32(h) || magic != kCacheMagic || version != kCacheVersion ||
        (expected_hash != 0U && hash != expected_hash) || w == 0U || h == 0U ||
        !std::in_range<int>(w) || !std::in_range<int>(h))
    {
        return false;
    }
    runtime::BakedUISkin tmp;
    tmp.width = static_cast<int>(w);
    tmp.height = static_cast<int>(h);
    tmp.source_hash = hash;
    const auto pixel_bytes = runtime::CheckedSkinRgbaBytes(tmp.width, tmp.height);
    if (!pixel_bytes || !ReadSkinMetadata(rd, tmp) || *pixel_bytes != rd.cursor.Remaining())
    {
        return false;
    }
    const auto pixels = rd.cursor.Take(*pixel_bytes);
    if (!pixels)
    {
        return false;
    }
    tmp.rgba = std::vector<std::uint8_t>(pixels->begin(), pixels->end());
    if (!tmp.Valid())
    {
        return false;
    }
    out = std::move(tmp);
    return true;
}

namespace
{
void CopySkinRect(runtime::BakedUISkin& skin, const runtime::SkinUvRect& dst,
                  const runtime::SkinRegion& src, const psx::TextureOverride& layer)
{
    const int dx = static_cast<int>(std::lround(dst.u0 * static_cast<float>(skin.width)));
    const int dy = static_cast<int>(std::lround(dst.v0 * static_cast<float>(skin.height)));
    const int w = static_cast<int>(std::lround(dst.u1 * static_cast<float>(skin.width))) - dx;
    const int h = static_cast<int>(std::lround(dst.v1 * static_cast<float>(skin.height))) - dy;
    const int sx = (src.x - layer.region.x) * layer.scale;
    const int sy = (src.y - layer.region.y) * layer.scale;
    for (int y = 0; y < h; ++y)
    {
        const auto row = static_cast<std::size_t>(sy + y * src.height * layer.scale / h) *
                         static_cast<std::size_t>(layer.region.width * layer.scale);
        for (int x = 0; x < w; ++x)
        {
            const auto offset =
                row + static_cast<std::size_t>(sx + x * src.width * layer.scale / w);
            const auto target =
                static_cast<std::size_t>(dy + y) * static_cast<std::size_t>(skin.width) +
                static_cast<std::size_t>(dx + x);
            std::memcpy(skin.rgba.data() + target * 4U, layer.rgba->data() + offset * 4U, 4U);
        }
    }
}

void ExpandSkin(runtime::BakedUISkin& skin, int scale)
{
    const auto stride = static_cast<std::size_t>(skin.width);
    const auto factor = static_cast<std::size_t>(scale);
    auto original = std::move(skin.rgba);
    skin.pixel_scale = scale;
    skin.width *= scale;
    skin.height *= scale;
    skin.rgba.resize(original.size() * factor * factor);
    for (std::size_t i = 0; i < original.size() / 4U; ++i)
    {
        const auto first = (i / stride * stride * factor + i % stride) * factor;
        for (std::size_t y = 0; y < factor; ++y)
        {
            for (std::size_t x = 0; x < factor; ++x)
            {
                std::memcpy(skin.rgba.data() + (first + y * stride * factor + x) * 4U,
                            original.data() + i * 4U, 4U);
            }
        }
    }
}
} // namespace

void SkinAtlas::ApplyImages(runtime::BakedUISkin& skin, runtime::SkinRegionLookup lookup,
                            const runtime::SkinImages& images)
{
    const auto layers = runtime::BindSkinImages(images, lookup);
    if (layers.empty() || !skin.Valid())
    {
        return;
    }
    const int scale = std::ranges::max_element(layers, {}, &psx::TextureOverride::scale)->scale;
    if (scale > 1)
    {
        ExpandSkin(skin, scale);
    }
    const auto apply = [&](const runtime::SkinUvRect& dst, runtime::SkinPart part, std::size_t slot)
    {
        const auto src = lookup(part, slot);
        if (!dst.Valid() || src.width <= 0 || src.height <= 0)
        {
            return;
        }
        for (const auto& layer : layers)
        {
            if (layer.Contains(src))
            {
                CopySkinRect(skin, dst, src, layer);
                return;
            }
        }
    };
    using enum runtime::SkinPart;
    apply(skin.cursor, Cursor, 0);
    apply(skin.cursor_alt, Cursor, 0);
    for (const auto& tile : skin.panel_tiles)
    {
        apply(tile, Panel, 0);
    }
    for (std::size_t i = 0; i < skin.font_ascii.size(); ++i)
    {
        apply(skin.font_ascii[i].uv, Letter, i);
    }
    const auto apply_group = [&](const auto& group, runtime::SkinPart part)
    {
        for (std::size_t i = 0; i < group.size(); ++i)
        {
            apply(group[i], part, i);
        }
    };
    apply_group(skin.icons8, Icon8);
    apply_group(skin.icons16, Icon16);
    apply_group(skin.ps_buttons, Button);
    apply_group(skin.font_symbols, Symbol);
}

bool SkinAtlas::LoadFromBaked(Backend* backend, const runtime::BakedUISkin& baked)
{
    Release(backend);
    m_attempted = true;
    if (backend == nullptr || !baked.Valid())
    {
        return false;
    }
    // Keep retail pixels and CLUTs intact in the cache. Both overlay providers use
    // the same BT.601 luma mask, preserving the original coverage and pixel grid.
    auto pixels = baked.rgba;
    constexpr std::size_t kRgbaBytes = 4U;
    for (std::size_t i = 0; i + 3U < pixels.size(); i += kRgbaBytes)
    {
        const auto gray = static_cast<std::uint8_t>(
            (77U * pixels[i] + 150U * pixels[i + 1U] + 29U * pixels[i + 2U] + 128U) >> 8U);
        pixels[i] = pixels[i + 1U] = pixels[i + 2U] = gray;
    }
    m_texture = backend->CreateTextureRgba8(baked.width, baked.height, pixels,
                                            Backend::TexFilter::PixelArtAA);
    if (m_texture == kInvalidTexture)
    {
        return false;
    }
    auto tile = baked.panel_tile;
    tile.width *= baked.pixel_scale;
    tile.height *= baked.pixel_scale;
    if (tile.Valid() && tile.width > 0 && tile.height > 0)
    {
        const int tx = static_cast<int>(std::lround(tile.u0 * static_cast<float>(baked.width)));
        const int ty = static_cast<int>(std::lround(tile.v0 * static_cast<float>(baked.height)));
        if (tx >= 0 && ty >= 0 && tx + tile.width <= baked.width &&
            ty + tile.height <= baked.height)
        {
            const std::size_t row_bytes = static_cast<std::size_t>(tile.width) * kRgbaBytes;
            const std::size_t stride = static_cast<std::size_t>(baked.width) * kRgbaBytes;
            std::vector<std::uint8_t> tile_rgba(row_bytes * static_cast<std::size_t>(tile.height));
            for (int row = 0; row < tile.height; ++row)
            {
                const std::size_t src_off = (static_cast<std::size_t>(ty + row) * stride) +
                                            (static_cast<std::size_t>(tx) * kRgbaBytes);
                std::memcpy(tile_rgba.data() + (static_cast<std::size_t>(row) * row_bytes),
                            pixels.data() + src_off, row_bytes);
            }
            m_panel_tile_tex = backend->CreateTextureRgba8(tile.width, tile.height, tile_rgba,
                                                           Backend::TexFilter::PixelArtAA,
                                                           Backend::TexWrap::Repeat);
        }
    }
    m_atlas_bytes = baked.rgba.size();
    m_frame = baked.frame;
    m_window_frame = baked.window_frame;
    m_scrollbar_thumb = baked.scrollbar_thumb;
    m_panel_tile = baked.panel_tile;
    m_panel_tiles = baked.panel_tiles;
    m_panel_borders = baked.panel_border_rgba;
    m_cursor = baked.cursor;
    m_cursor_alt = baked.cursor_alt;
    m_ps_buttons = baked.ps_buttons;
    m_font_ascii = baked.font_ascii;
    m_font_symbols = baked.font_symbols;
    m_icons8 = baked.icons8;
    m_icons16 = baked.icons16;
    m_sfx = baked.sfx;
    m_sfx_bytes = baked.SfxBytes();
    // Retain atlas pixels + UV metadata for GameUiTextureBridge (omit duplicate SFX PCM).
    m_baked_skin = {};
    m_baked_skin.pixel_scale = baked.pixel_scale;
    m_baked_skin.width = baked.width;
    m_baked_skin.height = baked.height;
    m_baked_skin.source_hash = baked.source_hash;
    m_baked_skin.rgba = std::move(pixels);
    m_baked_skin.panel_tile = baked.panel_tile;
    m_baked_skin.panel_tiles = baked.panel_tiles;
    m_baked_skin.panel_border_rgba = baked.panel_border_rgba;
    m_baked_skin.frame = baked.frame;
    m_baked_skin.window_frame = baked.window_frame;
    m_baked_skin.scrollbar_thumb = baked.scrollbar_thumb;
    m_baked_skin.cursor = baked.cursor;
    m_baked_skin.cursor_alt = baked.cursor_alt;
    m_baked_skin.ps_buttons = baked.ps_buttons;
    m_baked_skin.font_ascii = baked.font_ascii;
    m_baked_skin.font_symbols = baked.font_symbols;
    m_baked_skin.icons8 = baked.icons8;
    m_baked_skin.icons16 = baked.icons16;
    return true;
}

bool SkinAtlas::EnsureLoaded(Backend* backend, runtime::AbiDiscReader disc,
                             const runtime::UISkinProviderApi* provider,
                             const std::filesystem::path& cache_dir,
                             const runtime::SkinImages& images)
{
    if (m_texture != kInvalidTexture)
    {
        return true;
    }
    if (m_attempted || backend == nullptr || disc.read_file == nullptr || provider == nullptr ||
        provider->source_hash == nullptr || provider->bake == nullptr)
    {
        return false;
    }
    m_attempted = true;
    std::uint64_t hash = 0U;
    if (!provider->source_hash(provider->ctx, disc, &hash))
    {
        return false;
    }
    runtime::BakedUISkin baked;
    const std::filesystem::path cache_file =
        !cache_dir.empty() ? SkinCachePath(cache_dir, hash) : std::filesystem::path{};
    if (!cache_file.empty() && LoadSkinCache(cache_file, hash, baked))
    {
        core::Log::Info("ui", "loaded cached UI skin atlas ({}x{})", baked.width, baked.height);
    }
    else
    {
        if (!provider->bake(provider->ctx, disc, runtime::MakeBakedSkinSink(baked)))
        {
            core::Log::Warn("ui", "UI skin bake failed; falling back to modern style");
            return false;
        }
        if (!cache_file.empty())
        {
            (void)SaveSkinCache(cache_file, baked);
        }
        core::Log::Info("ui", "baked UI skin atlas from disc ({}x{})", baked.width, baked.height);
    }
    ApplyImages(baked, provider->Regions(), images);
    return LoadFromBaked(backend, baked);
}

void SkinAtlas::PlaySfx(platform::audio::IAudioOutput* audio, runtime::SkinSfxID id,
                        float gain) const
{
    const auto idx = static_cast<std::size_t>(id);
    if (audio == nullptr || idx >= m_sfx.size() || !m_sfx[idx].Valid() || gain <= 0.0F)
    {
        return;
    }
    const runtime::SkinSfxClip& clip = m_sfx[idx];
    audio->PlayUISfx(clip.pcm, static_cast<int>(clip.sample_rate),
                     core::math::Clamp(gain, 0.0F, 1.0F));
}

void SkinAtlas::Release(Backend* backend)
{
    if (backend != nullptr && m_texture != kInvalidTexture)
    {
        backend->DestroyTexture(m_texture);
    }
    if (backend != nullptr && m_panel_tile_tex != kInvalidTexture)
    {
        backend->DestroyTexture(m_panel_tile_tex);
    }
    m_texture = kInvalidTexture;
    m_panel_tile_tex = kInvalidTexture;
    m_atlas_bytes = 0U;
    m_sfx_bytes = 0U;
    m_attempted = false;
    m_frame = {};
    m_window_frame = {};
    m_scrollbar_thumb = {};
    m_panel_tile = {};
    m_panel_tiles = {};
    m_panel_borders = {};
    m_cursor = {};
    m_cursor_alt = {};
    m_ps_buttons = {};
    m_font_ascii = {};
    m_font_symbols = {};
    m_icons8 = {};
    m_icons16 = {};
    for (runtime::SkinSfxClip& clip : m_sfx)
    {
        clip.pcm.clear();
        clip.pcm.shrink_to_fit();
        clip.sample_rate = runtime::kSkinSfxSampleRate;
    }
    m_baked_skin = {};
}

}

namespace ui
{

namespace
{

void ApplyGameThemeColors(UITheme& t, bool game_style) noexcept
{
    if (game_style)
    {
        t.backdrop = kGameNativeBackdrop;
        t.rail = kGameNativeRail;
        t.card = kGameNativeCard;
        t.card_active = kGameNativeCardActive;
        t.border = kGameNativeBorder;
        t.accent = kGameNativeFocus;
        t.surface_elevated = kGameNativeCardActive;
        t.surface_top = kGameSurfaceTop;
        t.surface_bottom = kGameSurfaceBottom;
        t.warning = kGameNativeFocus;
        t.code_bg = kGameCodeBg;
        t.quote_rail = kGameNativeFocus;
        t.table_stripe = kGameTableStripe;
    }
    else
    {
        t.backdrop = kGameBackdrop;
        t.rail = kGameRail;
        t.card = kGameCard;
        t.card_active = kGameCardActive;
        t.border = kGameBorder;
        t.accent = kGameAccent;
        t.surface_elevated = kGameCardActive;
        t.surface_top = kGameCard;
        t.surface_bottom = kGameBackdrop;
        t.warning = kGameAccent;
        t.code_bg = kGameBackdrop;
        t.quote_rail = kGameAccent;
        t.table_stripe = kGameAccentTint;
    }
    t.accent_tint = kGameAccentTint;
    t.text_primary = kGameTextPrimary;
    t.text_secondary = kGameTextSecondary;
    t.text_muted = kGameTextMuted;
    t.danger = kDanger;
    t.shadow = kShadow;
    t.info = kToneInfo;
    t.success = kToneSuccess;
    t.error = kToneError;
    t.code_text = kGameTextPrimary;
}

void AttachGameSkinAssets(UITheme& t, const ui::SkinAtlas& skin) noexcept
{
    t.skin_tex = skin.Texture();
    const runtime::SkinNineSlice& f = skin.Frame();
    t.frame = ui::NineSlice{
        .uv_min = {f.u0, f.v0},
        .uv_max = {f.u1, f.v1},
        .uv_inner_min = {f.inner_u0, f.inner_v0},
        .uv_inner_max = {f.inner_u1, f.inner_v1},
        .border_l = f.border_l,
        .border_t = f.border_t,
        .border_r = f.border_r,
        .border_b = f.border_b,
    };
    t.window_frame = skin.WindowFrame();
    t.scrollbar_thumb = skin.ScrollbarThumb();
    t.panel_tile = skin.PanelTile();
    t.panel_tiles = skin.PanelTiles();
    t.panel_tile_tex = skin.PanelTileTexture();
    t.cursor = skin.Cursor();
    t.cursor_alt = skin.CursorAlt();
    t.ps_buttons = skin.PsButtons();
    t.font_ascii = skin.FontAscii();
    t.font_symbols = skin.FontSymbols();
    t.icons8 = skin.Icons8();
    t.icons16 = skin.Icons16();
}

} // namespace

UITheme MakeGameTheme(const ui::SkinAtlas* skin, bool game_style, float anim_time_sec) noexcept
{
    if (skin == nullptr || !skin->Loaded())
    {
        return MakeNeutralTheme();
    }
    UITheme t;
    t.game_skin = true;
    t.game_style = game_style;
    t.anim_time_sec = anim_time_sec;
    ApplyGameThemeColors(t, game_style);
    AttachGameSkinAssets(t, *skin);
    return t;
}

}
