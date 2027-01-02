#include "engine/core/text/utf8.h"
#include "engine/ui/provider/overlay_rml_internal.h"
#include "engine/ui/sfnt_validate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#if defined(UI_HAS_RMLUI)

namespace ui::detail
{
namespace
{

constexpr float kFontUnderlinePosRatio = 0.12F;
constexpr float kFontUnderlineThicknessRatio = 0.06F;
constexpr float kFallbackAdvanceRatio = 0.60F;
constexpr std::int32_t kMaxAtlasSize = 2048;
constexpr std::uint32_t kFallbackBitmapW = 5U;
constexpr std::uint32_t kFallbackBitmapH = 7U;
constexpr std::uint8_t kAsciiPrintableMin = 32U;
constexpr std::uint8_t kAsciiPrintableMax = 126U;
constexpr std::uint8_t kFallbackBorderMask = 0x11U;
constexpr std::uint8_t kFallbackCapRowMask = 0x0EU;
constexpr std::uint8_t kFallbackInnerBitsMask = 0x07U;
constexpr std::uint8_t kFallbackSeedShiftA = 2U;
constexpr std::uint8_t kFallbackSeedShiftB = 4U;

[[nodiscard]] std::string ToLowerAscii(std::string_view raw)
{
    std::string out(raw);
    for (char& ch : out)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] std::string_view TrimAscii(std::string_view raw) noexcept
{
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t' || raw.front() == '\r' ||
                            raw.front() == '\n'))
    {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() &&
           (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '\r' || raw.back() == '\n'))
    {
        raw.remove_suffix(1U);
    }
    return raw;
}

[[nodiscard]] std::string NormalizeFontFamily(std::string_view raw)
{
    std::string_view trimmed = TrimAscii(raw);
    while (!trimmed.empty() && (trimmed.front() == '"' || trimmed.front() == '\''))
    {
        trimmed.remove_prefix(1U);
    }
    while (!trimmed.empty() && (trimmed.back() == '"' || trimmed.back() == '\''))
    {
        trimmed.remove_suffix(1U);
    }
    return ToLowerAscii(TrimAscii(trimmed));
}

[[nodiscard]] std::uint64_t HashStr64(std::string_view s) noexcept
{
    constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
    constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
    std::uint64_t h = kFnvOffset;
    for (const char ch : s)
    {
        h ^= static_cast<std::uint8_t>(ch);
        h *= kFnvPrime;
    }
    return h;
}

[[nodiscard]] std::string InferFamilyFromPath(std::string_view path)
{
    const std::size_t slash = path.find_last_of("/\\");
    std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1U);
    if (const std::size_t dot = name.rfind('.'); dot != std::string_view::npos)
    {
        name = name.substr(0U, dot);
    }
    if (const std::size_t dash = name.find('-'); dash != std::string_view::npos)
    {
        name = name.substr(0U, dash);
    }
    return NormalizeFontFamily(name);
}

[[nodiscard]] std::uint16_t ResolveFontWeight(Rml::Style::FontWeight weight,
                                              std::string_view file_name)
{
    if (weight != Rml::Style::FontWeight::Auto)
    {
        return static_cast<std::uint16_t>(weight);
    }
    const std::string lower = ToLowerAscii(file_name);
    if (lower.find("bold") != std::string::npos)
    {
        return kFontWeightBold;
    }
    return kFontWeightRegular;
}

[[nodiscard]] std::uint8_t InferFontStyleFromPath(std::string_view file_name)
{
    const std::string lower = ToLowerAscii(file_name);
    if (lower.find("italic") != std::string::npos || lower.find("oblique") != std::string::npos)
    {
        return static_cast<std::uint8_t>(Rml::Style::FontStyle::Italic);
    }
    return kFontStyleNormal;
}

// Deterministic 5x7 fallback stroke mask when no TTF is registered.
[[nodiscard]] std::array<std::uint8_t, kFallbackBitmapH>
FallbackGlyphRows(std::uint8_t codepoint) noexcept
{
    if (codepoint <= kAsciiPrintableMin || codepoint > kAsciiPrintableMax)
    {
        return {0U, 0U, 0U, 0U, 0U, 0U, 0U};
    }
    const auto seed = static_cast<std::uint8_t>(codepoint - kAsciiPrintableMin);
    const auto mid_bar =
        static_cast<std::uint8_t>(kFallbackBorderMask | ((seed & kFallbackInnerBitsMask) << 1U));
    const auto inner_a = static_cast<std::uint8_t>(
        kFallbackBorderMask | (((seed >> kFallbackSeedShiftA) & kFallbackInnerBitsMask) << 1U));
    const auto inner_b = static_cast<std::uint8_t>(
        kFallbackBorderMask | (((seed >> kFallbackSeedShiftB) & kFallbackInnerBitsMask) << 1U));
    return {kFallbackCapRowMask, inner_a, mid_bar, inner_b, mid_bar, inner_a, kFallbackCapRowMask};
}

[[nodiscard]] RasterGlyphBitmap RasterizeFallbackGlyph(std::uint8_t ch, std::int32_t size_px)
{
    const auto scale = static_cast<std::uint32_t>(
        std::max(1, size_px / static_cast<std::int32_t>(kFallbackBitmapH)));
    const std::uint32_t w = kFallbackBitmapW * scale;
    const std::uint32_t h = kFallbackBitmapH * scale;
    RasterGlyphBitmap out{
        .left = 0,
        .top = static_cast<std::int32_t>(h),
        .width = w,
        .height = h,
        .coverage = {},
    };
    out.coverage.assign(static_cast<std::size_t>(w) * h, 0U);
    const auto rows = FallbackGlyphRows(ch);
    for (std::uint32_t gy = 0U; gy < kFallbackBitmapH; ++gy)
    {
        for (std::uint32_t gx = 0U; gx < kFallbackBitmapW; ++gx)
        {
            if ((rows[gy] & (1U << (kFallbackBitmapW - 1U - gx))) == 0U)
            {
                continue;
            }
            for (std::uint32_t sy = 0U; sy < scale; ++sy)
            {
                for (std::uint32_t sx = 0U; sx < scale; ++sx)
                {
                    const std::size_t idx = (static_cast<std::size_t>((gy * scale) + sy) * w) +
                                            static_cast<std::size_t>((gx * scale) + sx);
                    out.coverage[idx] = kWhiteChannel;
                }
            }
        }
    }
    return out;
}

[[nodiscard]] RasterGlyphBitmap RasterizeBitmapHexGlyph(const core::i18n::BitmapGlyph& glyph,
                                                        std::int32_t size_px,
                                                        std::int32_t ascent_px)
{
    const std::int32_t src_w = std::max(1, glyph.width);
    constexpr std::int32_t kSrcH = static_cast<std::int32_t>(core::i18n::BitmapGlyph::kHeight);
    const std::int32_t dst_h = std::max(1, size_px);
    const std::int32_t dst_w = std::max(
        1, static_cast<std::int32_t>(std::lround(
               static_cast<float>(src_w) * static_cast<float>(dst_h) / static_cast<float>(kSrcH))));
    RasterGlyphBitmap out{
        .left = 0,
        .top = ascent_px > 0 ? ascent_px : dst_h,
        .width = static_cast<std::uint32_t>(dst_w),
        .height = static_cast<std::uint32_t>(dst_h),
        .coverage = {},
    };
    out.coverage.assign(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h), 0U);
    for (std::int32_t y = 0; y < dst_h; ++y)
    {
        const std::size_t src_y = static_cast<std::size_t>((y * kSrcH) / dst_h);
        const std::uint16_t row = glyph.rows[src_y];
        for (std::int32_t x = 0; x < dst_w; ++x)
        {
            const std::int32_t src_x = (x * src_w) / dst_w;
            if ((row & (1U << (src_w - 1 - src_x))) != 0U)
            {
                out.coverage[(static_cast<std::size_t>(y) * static_cast<std::size_t>(dst_w)) +
                             static_cast<std::size_t>(x)] = kWhiteChannel;
            }
        }
    }
    return out;
}

[[nodiscard]] bool InitStbFont(const std::vector<std::uint8_t>& bytes,
                               stbtt_fontinfo& info) noexcept
{
    if (!ValidateSfntFont(bytes))
    {
        return false;
    }
    const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
    if (offset < 0)
    {
        return false;
    }
    return stbtt_InitFont(&info, bytes.data(), offset) != 0;
}

} // namespace

RmlGlyphAtlas::RmlGlyphAtlas()
{
    Reset();
}

void RmlGlyphAtlas::Reset()
{
    m_render_textures.clear();
    m_width = kInitialAtlasSize;
    m_height = kInitialAtlasSize;
    m_cursor_x = kAtlasGlyphPad;
    m_cursor_y = kAtlasGlyphPad;
    m_shelf_height = 0;
    m_rgba.assign(
        static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height) * kRgbaStride, 0U);
    m_glyphs.clear();
    m_version = 1;
}

void RmlGlyphAtlas::InvalidateEntries()
{
    m_cursor_x = kAtlasGlyphPad;
    m_cursor_y = kAtlasGlyphPad;
    m_shelf_height = 0;
    std::ranges::fill(m_rgba, std::uint8_t{0U});
    m_glyphs.clear();
    ++m_version;
}

void RmlGlyphAtlas::ReleaseAllTextures() noexcept
{
    m_render_textures.clear();
}

void RmlGlyphAtlas::PurgeRetiredTextures(Rml::RenderManager& render_manager) noexcept
{
    if (const auto it = m_render_textures.find(&render_manager); it != m_render_textures.end())
    {
        it->second.retired.clear();
    }
}

const PackedGlyph* RmlGlyphAtlas::Find(const GlyphKey& key) const noexcept
{
    const auto it = m_glyphs.find(key);
    return it == m_glyphs.end() ? nullptr : &it->second;
}

const PackedGlyph* RmlGlyphAtlas::Insert(const GlyphKey& key, const RasterGlyphBitmap& bitmap)
{
    const auto gw = static_cast<std::int32_t>(bitmap.width);
    const auto gh = static_cast<std::int32_t>(bitmap.height);
    if (gw <= 0 || gh <= 0 ||
        bitmap.coverage.size() < static_cast<std::size_t>(gw) * static_cast<std::size_t>(gh))
    {
        const auto [it, _] =
            m_glyphs.emplace(key, PackedGlyph{0, 0, 0U, 0U, bitmap.left, bitmap.top});
        return &it->second;
    }
    if (!ReserveShelfSlot(gw, gh))
    {
        return nullptr;
    }

    const std::int32_t dst_x = m_cursor_x;
    const std::int32_t dst_y = m_cursor_y;
    m_cursor_x += gw + kAtlasGlyphPad;
    m_shelf_height = std::max(m_shelf_height, gh);
    BlitPremultipliedCoverage(dst_x, dst_y, gw, gh, bitmap.coverage);

    ++m_version;
    const auto [it, _] = m_glyphs.emplace(
        key, PackedGlyph{dst_x, dst_y, bitmap.width, bitmap.height, bitmap.left, bitmap.top});
    return &it->second;
}

Rml::Texture RmlGlyphAtlas::ResolveTexture(Rml::RenderManager& render_manager)
{
    auto& slot = m_render_textures[&render_manager];
    const bool dims_changed = (slot.width != m_width || slot.height != m_height);
    if (!slot.current || dims_changed || (slot.materialized && slot.version != m_version))
    {
        if (slot.current)
        {
            slot.retired.push_back(std::move(slot.current));
        }
        RmlGlyphAtlas* self = this;
        Rml::RenderManager* rm_ptr = &render_manager;
        auto snap = std::make_shared<FrozenAtlas>();
        slot.pending_snapshot = snap;
        slot.width = m_width;
        slot.height = m_height;
        slot.materialized = false;
        slot.version = m_version;
        slot.current = render_manager.MakeCallbackTexture(
            [self, rm_ptr, snap](const Rml::CallbackTextureInterface& iface) -> bool
            {
                if (snap && !snap->rgba.empty())
                {
                    const Rml::Span<const Rml::byte> bytes{
                        reinterpret_cast<const Rml::byte*>(snap->rgba.data()),
                        snap->rgba.size(),
                    };
                    return iface.GenerateTexture(bytes, Rml::Vector2i{snap->width, snap->height});
                }
                if (const auto it = self->m_render_textures.find(rm_ptr);
                    it != self->m_render_textures.end())
                {
                    it->second.materialized = true;
                    it->second.version = self->m_version;
                    it->second.pending_snapshot.reset();
                }
                const Rml::Span<const Rml::byte> bytes{
                    reinterpret_cast<const Rml::byte*>(self->m_rgba.data()),
                    self->m_rgba.size(),
                };
                return iface.GenerateTexture(bytes, Rml::Vector2i{self->m_width, self->m_height});
            });
    }
    return Rml::Texture(slot.current);
}

bool RmlGlyphAtlas::GrowAtlas()
{
    const std::int32_t next_w = std::min(m_width * 2, kMaxAtlasSize);
    const std::int32_t next_h = std::min(m_height * 2, kMaxAtlasSize);
    if (next_w == m_width && next_h == m_height)
    {
        return false;
    }

    // Freeze any unmaterialized texture callbacks at the pre-grow dimensions so meshes
    // already emitted in this frame keep matching UVs.
    for (auto& [rm_ptr, slot] : m_render_textures)
    {
        (void)rm_ptr;
        if (slot.current && !slot.materialized && slot.pending_snapshot &&
            slot.pending_snapshot->rgba.empty())
        {
            slot.pending_snapshot->width = m_width;
            slot.pending_snapshot->height = m_height;
            slot.pending_snapshot->rgba = m_rgba;
        }
    }

    std::vector<std::uint8_t> next_rgba(
        static_cast<std::size_t>(next_w) * static_cast<std::size_t>(next_h) * kRgbaStride, 0U);
    const std::size_t old_row_bytes = static_cast<std::size_t>(m_width) * kRgbaStride;
    const std::size_t new_row_bytes = static_cast<std::size_t>(next_w) * kRgbaStride;
    for (std::int32_t y = 0; y < m_height; ++y)
    {
        std::memcpy(next_rgba.data() + (static_cast<std::size_t>(y) * new_row_bytes),
                    m_rgba.data() + (static_cast<std::size_t>(y) * old_row_bytes), old_row_bytes);
    }
    m_width = next_w;
    m_height = next_h;
    m_rgba = std::move(next_rgba);
    return true;
}

bool RmlGlyphAtlas::ReserveShelfSlot(std::int32_t gw, std::int32_t gh)
{
    while (true)
    {
        if (m_cursor_x + gw + kAtlasGlyphPad > m_width)
        {
            m_cursor_x = kAtlasGlyphPad;
            m_cursor_y += m_shelf_height + kAtlasGlyphPad;
            m_shelf_height = 0;
        }
        if (m_cursor_y + gh + kAtlasGlyphPad <= m_height &&
            m_cursor_x + gw + kAtlasGlyphPad <= m_width)
        {
            return true;
        }
        if (!GrowAtlas())
        {
            return false;
        }
    }
}

void RmlGlyphAtlas::BlitPremultipliedCoverage(std::int32_t dst_x, std::int32_t dst_y,
                                              std::int32_t gw, std::int32_t gh,
                                              const std::vector<std::uint8_t>& coverage) noexcept
{
    for (std::int32_t row = 0; row < gh; ++row)
    {
        for (std::int32_t col = 0; col < gw; ++col)
        {
            const std::uint8_t cov =
                coverage[(static_cast<std::size_t>(row) * static_cast<std::size_t>(gw)) +
                         static_cast<std::size_t>(col)];
            const std::size_t off =
                ((static_cast<std::size_t>(dst_y + row) * static_cast<std::size_t>(m_width)) +
                 static_cast<std::size_t>(dst_x + col)) *
                kRgbaStride;
            m_rgba[off] = m_rgba[off + 1U] = m_rgba[off + 2U] = m_rgba[off + kRgbaAlphaOffset] =
                cov;
        }
    }
}

bool RmlFontBackend::RegisterFontMemory(std::span<const std::uint8_t> bytes, std::string_view key,
                                        std::string_view family, Rml::Style::FontStyle style,
                                        Rml::Style::FontWeight weight, bool fallback_face)
{
    if (!ValidateSfntFont(bytes))
    {
        return false;
    }
    auto source = std::make_unique<FontSource>();
    source->source_id = m_next_source_id++;
    source->key = std::string{key};
    source->normalized_family =
        family.empty() ? InferFamilyFromPath(key) : NormalizeFontFamily(family);
    source->style = static_cast<std::uint8_t>(style);
    source->weight = ResolveFontWeight(weight, key);
    source->bytes.assign(bytes.begin(), bytes.end());
    if (!InitStbFont(source->bytes, source->font_info))
    {
        return false;
    }

    if (!fallback_face)
    {
        const auto existing =
            std::ranges::find_if(m_registered_fonts,
                                 [&](const std::unique_ptr<FontSource>& entry)
                                 {
                                     return entry->normalized_family == source->normalized_family &&
                                            entry->weight == source->weight &&
                                            entry->style == source->style;
                                 });
        if (existing != m_registered_fonts.end())
        {
            *existing = std::move(source);
        }
        else
        {
            m_registered_fonts.push_back(std::move(source));
        }
    }
    else
    {
        const auto existing =
            std::ranges::find_if(m_fallback_fonts, [&](const std::unique_ptr<FontSource>& entry)
                                 { return entry->key == source->key; });
        if (existing != m_fallback_fonts.end())
        {
            *existing = std::move(source);
        }
        else
        {
            m_fallback_fonts.push_back(std::move(source));
        }
    }

    RefreshFacesAfterFontChange();
    return true;
}

bool RmlFontBackend::RegisterBitmapFontHex(std::string_view hex_data, std::string_view key)
{
    core::i18n::BitmapFont parsed;
    if (!parsed.LoadHex(hex_data) || parsed.Empty())
    {
        return false;
    }
    const auto existing = std::ranges::find_if(
        m_bitmap_fallbacks, [&](const BitmapFallbackSource& entry) { return entry.key == key; });
    if (existing != m_bitmap_fallbacks.end())
    {
        existing->source_id = m_next_source_id++;
        existing->font = std::move(parsed);
    }
    else
    {
        m_bitmap_fallbacks.push_back(BitmapFallbackSource{
            .source_id = m_next_source_id++,
            .key = std::string{key},
            .font = std::move(parsed),
        });
    }
    RefreshFacesAfterFontChange();
    return true;
}

void RmlFontBackend::SetLocalizationFonts(std::span<const std::uint8_t> regular_ttf,
                                          std::span<const std::uint8_t> bold_ttf,
                                          std::vector<core::i18n::BitmapFont> bitmap_fonts)
{
    std::erase_if(m_bitmap_fallbacks,
                  [](const BitmapFallbackSource& src) { return src.key.starts_with("l10n-hex-"); });

    auto load_outline = [this](std::span<const std::uint8_t> bytes, std::string_view key,
                               Rml::Style::FontWeight weight) -> std::unique_ptr<FontSource>
    {
        if (bytes.empty() || !ValidateSfntFont(bytes))
        {
            return nullptr;
        }
        auto src = std::make_unique<FontSource>();
        src->source_id = m_next_source_id++;
        src->key = std::string{key};
        src->normalized_family = "l10n";
        src->style = kFontStyleNormal;
        src->weight = static_cast<std::uint16_t>(weight);
        src->bytes.assign(bytes.begin(), bytes.end());
        if (!InitStbFont(src->bytes, src->font_info))
        {
            return nullptr;
        }
        return src;
    };
    m_regular_override = load_outline(regular_ttf, "regular", Rml::Style::FontWeight::Normal);
    m_bold_override = load_outline(bold_ttf, "bold", Rml::Style::FontWeight::Bold);

    std::size_t hex_idx = 0U;
    for (core::i18n::BitmapFont& bf : bitmap_fonts)
    {
        if (bf.Empty())
        {
            continue;
        }
        m_bitmap_fallbacks.push_back(BitmapFallbackSource{
            .source_id = m_next_source_id++,
            .key = "l10n-hex-" + std::to_string(hex_idx++),
            .font = std::move(bf),
        });
    }
    RefreshFacesAfterFontChange();
}

void RmlFontBackend::RefreshFacesAfterFontChange()
{
    ++m_font_revision;
    m_atlas.InvalidateEntries();
    for (auto& [handle, rec] : m_faces)
    {
        (void)handle;
        ConfigureFaceFont(rec);
    }
}

bool RmlFontBackend::LoadFontFace(const Rml::String& file_name, int, bool fallback_face,
                                  Rml::Style::FontWeight weight)
{
    if (m_file_loader.read == nullptr || file_name.empty())
    {
        return false;
    }
    std::string raw;
    if (!m_file_loader.read(m_file_loader.ctx, file_name, raw) || raw.empty())
    {
        return false;
    }
    const auto span = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size());
    const auto style = static_cast<Rml::Style::FontStyle>(InferFontStyleFromPath(file_name));
    return RegisterFontMemory(span, file_name, {}, style, weight, fallback_face);
}

Rml::FontFaceHandle RmlFontBackend::GetFontFaceHandle(const Rml::String& family,
                                                      Rml::Style::FontStyle style,
                                                      Rml::Style::FontWeight weight, int size)
{
    const std::int32_t clamped = std::clamp(size, kMinFontSizePx, kMaxFontSizePx);
    const std::string normalized_family = NormalizeFontFamily(family);
    const auto style_val = static_cast<std::uint8_t>(style);
    const std::uint16_t weight_val = weight == Rml::Style::FontWeight::Auto
                                         ? kFontWeightRegular
                                         : static_cast<std::uint16_t>(weight);
    const FaceKey key{
        .family_hash = normalized_family.empty() ? 0U : HashStr64(normalized_family),
        .style = style_val,
        .weight = weight_val,
        .size_px = clamped,
    };
    if (const auto existing = m_face_lookup.find(key); existing != m_face_lookup.end())
    {
        return existing->second;
    }

    FaceRecord rec{};
    rec.normalized_family = normalized_family;
    rec.style = style_val;
    rec.weight = weight_val;
    rec.size_px = clamped;
    rec.metrics.size = clamped;
    rec.metrics.ascent = static_cast<float>(clamped) * kFontAscentRatio;
    rec.metrics.descent = static_cast<float>(clamped) * kFontDescentRatio;
    rec.metrics.line_spacing = static_cast<float>(clamped) * kFontLineSpacingRatio;
    rec.metrics.x_height = static_cast<float>(clamped) * kFontXHeightRatio;
    rec.metrics.underline_position = static_cast<float>(clamped) * kFontUnderlinePosRatio;
    rec.metrics.underline_thickness =
        std::max(1.0F, static_cast<float>(clamped) * kFontUnderlineThicknessRatio);
    ConfigureFaceFont(rec);

    const auto handle = static_cast<Rml::FontFaceHandle>(m_next_face_handle++);
    m_faces.emplace(handle, std::move(rec));
    m_face_lookup.emplace(key, handle);
    return handle;
}

const Rml::FontMetrics& RmlFontBackend::GetFontMetrics(Rml::FontFaceHandle handle)
{
    const auto it = m_faces.find(handle);
    return it != m_faces.end() ? it->second.metrics : m_default_metrics;
}

int RmlFontBackend::GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string,
                                   const Rml::TextShapingContext&, Rml::Character)
{
    const std::string_view text{string.begin(), string.size()};
    if (text.empty())
    {
        return 0;
    }
    const auto it = m_faces.find(handle);
    if (it == m_faces.end())
    {
        return MeasureUtf8(text, kDefaultFontSizePx);
    }
    return MeasureFaceWidth(it->second, text);
}

RmlFontBackend::ResolvedGlyph RmlFontBackend::ResolveCodepoint(const FaceRecord& face,
                                                               char32_t cp) const noexcept
{
    const auto outline = [cp](const stbtt_fontinfo& info, std::uint32_t id,
                              float scale) -> ResolvedGlyph
    {
        const int glyph = stbtt_FindGlyphIndex(&info, static_cast<int>(cp));
        return {.kind = ResolvedGlyphKind::Outline,
                .source_id = id,
                .outline_info = &info,
                .outline_scale = scale,
                .glyph_id = static_cast<std::uint32_t>(glyph)};
    };
    if (face.loaded_font)
    {
        if (const auto glyph = outline(face.font_info, face.source_id, face.scale);
            glyph.glyph_id != 0U)
        {
            return glyph;
        }
    }
    const auto fallback = [&](const FontSource& src)
    {
        return outline(src.font_info, src.source_id,
                       stbtt_ScaleForPixelHeight(&src.font_info, static_cast<float>(face.size_px)));
    };
    if (face.original)
    {
        if (const auto glyph = fallback(*face.original); glyph.glyph_id != 0U)
        {
            return glyph;
        }
    }
    for (const auto& fb : m_fallback_fonts)
    {
        if (const auto glyph = fallback(*fb); glyph.glyph_id != 0U)
        {
            return glyph;
        }
    }
    for (const BitmapFallbackSource& bf : m_bitmap_fallbacks)
    {
        if (const core::i18n::BitmapGlyph* glyph = bf.font.Find(cp); glyph != nullptr)
        {
            return ResolvedGlyph{
                .kind = ResolvedGlyphKind::BitmapHex,
                .source_id = bf.source_id,
                .outline_info = nullptr,
                .outline_scale = 1.0F,
                .glyph_id = static_cast<std::uint32_t>(cp),
                .bitmap_glyph = glyph,
            };
        }
    }
    return {.kind = ResolvedGlyphKind::StrokeFallback, .glyph_id = static_cast<std::uint32_t>(cp)};
}

int RmlFontBackend::MeasureFaceWidth(const FaceRecord& face, std::string_view text) const noexcept
{
    if (text.empty())
    {
        return 0;
    }
    float width = 0.0F;
    std::size_t idx = 0U;
    char32_t prev_cp = 0U;
    const stbtt_fontinfo* prev_font = nullptr;
    const float fallback_adv = static_cast<float>(face.size_px) * kFallbackAdvanceRatio;
    while (idx < text.size())
    {
        const char32_t cp = core::string::NextUTF8Codepoint(text, idx);
        const ResolvedGlyph resolved = ResolveCodepoint(face, cp);
        if (resolved.kind == ResolvedGlyphKind::Outline && resolved.outline_info != nullptr)
        {
            if (prev_cp != 0U && prev_font == resolved.outline_info)
            {
                width +=
                    static_cast<float>(stbtt_GetCodepointKernAdvance(
                        resolved.outline_info, static_cast<int>(prev_cp), static_cast<int>(cp))) *
                    resolved.outline_scale;
            }
            int adv = 0;
            int lsb = 0;
            stbtt_GetGlyphHMetrics(resolved.outline_info, static_cast<int>(resolved.glyph_id), &adv,
                                   &lsb);
            width += static_cast<float>(adv) * resolved.outline_scale;
            prev_font = resolved.outline_info;
        }
        else if (resolved.kind == ResolvedGlyphKind::BitmapHex && resolved.bitmap_glyph != nullptr)
        {
            const float cell_w = static_cast<float>(std::max(1, resolved.bitmap_glyph->width)) *
                                 static_cast<float>(face.size_px) /
                                 static_cast<float>(core::i18n::BitmapGlyph::kHeight);
            width += std::max(1.0F, std::round(cell_w));
            prev_font = nullptr;
        }
        else
        {
            width += fallback_adv;
            prev_font = nullptr;
        }
        prev_cp = cp;
    }
    return static_cast<int>(std::lround(width));
}

int RmlFontBackend::GenerateString(Rml::RenderManager& render_manager,
                                   Rml::FontFaceHandle face_handle, Rml::FontEffectsHandle,
                                   Rml::StringView string, Rml::Vector2f position,
                                   Rml::ColourbPremultiplied colour, float,
                                   const Rml::TextShapingContext&, Rml::TexturedMeshList& mesh_list)
{
    const std::string_view text{string.begin(), string.size()};
    if (text.empty())
    {
        return 0;
    }

    auto it = m_faces.find(face_handle);
    FaceRecord default_face{};
    default_face.size_px = kDefaultFontSizePx;
    default_face.metrics = m_default_metrics;
    const FaceRecord& face = it != m_faces.end() ? it->second : default_face;
    Rml::Mesh mesh{};
    const std::int32_t advance_px = EmitStackedGlyphQuads(face, text, position, colour, mesh);
    if (mesh.vertices.empty())
    {
        return advance_px;
    }

    mesh_list.push_back(Rml::TexturedMesh{std::move(mesh), m_atlas.ResolveTexture(render_manager)});
    return advance_px;
}

int RmlFontBackend::GetVersion(Rml::FontFaceHandle)
{
    return m_atlas.Version() + static_cast<int>(m_font_revision);
}

void RmlFontBackend::ReleaseFontResources()
{
    m_atlas.ReleaseAllTextures();
    m_faces.clear();
    m_face_lookup.clear();
}

void RmlFontBackend::PurgeRetiredTextures(Rml::RenderManager& render_manager) noexcept
{
    m_atlas.PurgeRetiredTextures(render_manager);
}

void RmlFontBackend::Reset()
{
    m_file_loader = {};
    m_registered_fonts.clear();
    m_regular_override.reset();
    m_bold_override.reset();
    m_fallback_fonts.clear();
    m_bitmap_fallbacks.clear();
    m_next_face_handle = 1U;
    m_next_source_id = 1U;
    m_font_revision = 1U;
    m_faces.clear();
    m_face_lookup.clear();
    m_atlas.Reset();
}

std::int32_t RmlFontBackend::MeasureUtf8(std::string_view text, std::int32_t size_px)
{
    if (text.empty())
    {
        return 0;
    }
    const std::int32_t clamped = std::clamp(size_px, kMinFontSizePx, kMaxFontSizePx);
    const Rml::FontFaceHandle handle = GetFontFaceHandle({}, Rml::Style::FontStyle::Normal,
                                                         Rml::Style::FontWeight::Normal, clamped);
    if (const auto it = m_faces.find(handle); it != m_faces.end())
    {
        return static_cast<std::int32_t>(MeasureFaceWidth(it->second, text));
    }
    const float glyph_advance = static_cast<float>(clamped) * kFallbackAdvanceRatio;
    return static_cast<std::int32_t>(std::lround(static_cast<float>(text.size()) * glyph_advance));
}

const RmlFontBackend::FontSource*
RmlFontBackend::ResolveFontSource(std::string_view normalized_family, std::uint8_t style,
                                  std::uint16_t weight) const noexcept
{
    if (!normalized_family.empty())
    {
        for (const std::unique_ptr<FontSource>& src : m_registered_fonts)
        {
            if (src->normalized_family == normalized_family && src->weight == weight &&
                src->style == style)
            {
                return src.get();
            }
        }
        for (const std::unique_ptr<FontSource>& src : m_registered_fonts)
        {
            if (src->normalized_family == normalized_family && src->weight == kFontWeightRegular &&
                src->style == style)
            {
                return src.get();
            }
        }
        for (const std::unique_ptr<FontSource>& src : m_registered_fonts)
        {
            if (src->normalized_family == normalized_family)
            {
                return src.get();
            }
        }
    }
    for (const std::unique_ptr<FontSource>& src : m_registered_fonts)
    {
        if (src->weight == weight && src->style == style)
        {
            return src.get();
        }
    }
    if (!m_registered_fonts.empty())
    {
        return m_registered_fonts.front().get();
    }
    if (!m_fallback_fonts.empty())
    {
        return m_fallback_fonts.front().get();
    }
    return nullptr;
}

void RmlFontBackend::ConfigureFaceFont(FaceRecord& rec)
{
    rec.loaded_font = false;
    rec.source_id = 0U;
    const auto* source = ResolveFontSource(rec.normalized_family, rec.style, rec.weight);
    rec.original = nullptr;
    // Keep explicitly named document faces intact. Modern and the default family
    // use the same per-weight override order as the toolkit.
    if (rec.normalized_family.empty() || rec.normalized_family == "modern")
    {
        const auto* replacement =
            (rec.weight >= kFontWeightBold && m_bold_override ? m_bold_override
                                                              : m_regular_override)
                .get();
        if (replacement != nullptr && replacement != source)
        {
            rec.original = source;
            source = replacement;
        }
    }
    if (source == nullptr || !InitStbFont(source->bytes, rec.font_info))
    {
        return;
    }
    rec.source_id = source->source_id;
    rec.scale = stbtt_ScaleForPixelHeight(&rec.font_info, static_cast<float>(rec.size_px));
    int ascent = 0;
    int descent = 0;
    int line_gap = 0;
    stbtt_GetFontVMetrics(&rec.font_info, &ascent, &descent, &line_gap);
    rec.metrics.ascent = static_cast<float>(ascent) * rec.scale;
    rec.metrics.descent = static_cast<float>(-descent) * rec.scale;
    rec.metrics.line_spacing = static_cast<float>(ascent - descent + line_gap) * rec.scale;
    rec.metrics.x_height = rec.metrics.ascent * 0.625F;
    rec.loaded_font = true;
}

void RmlFontBackend::AppendGlyphQuad(Rml::Mesh& mesh, const PackedGlyph& glyph, float x0, float y0,
                                     Rml::ColourbPremultiplied colour) const
{
    if (glyph.width == 0U || glyph.height == 0U)
    {
        return;
    }
    const float inv_aw = 1.0F / static_cast<float>(m_atlas.Width());
    const float inv_ah = 1.0F / static_cast<float>(m_atlas.Height());
    const float u0 = static_cast<float>(glyph.x) * inv_aw;
    const float v0 = static_cast<float>(glyph.y) * inv_ah;
    const float u1 = static_cast<float>(glyph.x + static_cast<std::int32_t>(glyph.width)) * inv_aw;
    const float v1 = static_cast<float>(glyph.y + static_cast<std::int32_t>(glyph.height)) * inv_ah;
    const float x1 = x0 + static_cast<float>(glyph.width);
    const float y1 = y0 + static_cast<float>(glyph.height);
    const auto base = static_cast<int>(mesh.vertices.size());
    mesh.vertices.push_back(Rml::Vertex{{x0, y0}, colour, {u0, v0}});
    mesh.vertices.push_back(Rml::Vertex{{x1, y0}, colour, {u1, v0}});
    mesh.vertices.push_back(Rml::Vertex{{x1, y1}, colour, {u1, v1}});
    mesh.vertices.push_back(Rml::Vertex{{x0, y1}, colour, {u0, v1}});
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 2);
    mesh.indices.push_back(base + 3);
}

std::int32_t RmlFontBackend::EmitStackedGlyphQuads(const FaceRecord& face, std::string_view text,
                                                   Rml::Vector2f position,
                                                   Rml::ColourbPremultiplied colour,
                                                   Rml::Mesh& mesh)
{
    float pen_x = position.x;
    const float pen_y = position.y;
    const float fallback_adv = static_cast<float>(face.size_px) * kFallbackAdvanceRatio;
    const auto ascent_px = static_cast<std::int32_t>(std::lround(face.metrics.ascent));
    std::size_t idx = 0U;
    char32_t prev_cp = 0U;
    const stbtt_fontinfo* prev_font = nullptr;

    auto insert_with_rescale = [&](const GlyphKey& key,
                                   const RasterGlyphBitmap& raster) -> const PackedGlyph*
    {
        const std::int32_t prev_w = m_atlas.Width();
        const std::int32_t prev_h = m_atlas.Height();
        const PackedGlyph* packed = m_atlas.Insert(key, raster);
        if (m_atlas.Width() != prev_w || m_atlas.Height() != prev_h)
        {
            const float sx = static_cast<float>(prev_w) / static_cast<float>(m_atlas.Width());
            const float sy = static_cast<float>(prev_h) / static_cast<float>(m_atlas.Height());
            for (Rml::Vertex& v : mesh.vertices)
            {
                v.tex_coord.x *= sx;
                v.tex_coord.y *= sy;
            }
        }
        return packed;
    };

    while (idx < text.size())
    {
        const char32_t cp = core::string::NextUTF8Codepoint(text, idx);
        const ResolvedGlyph resolved = ResolveCodepoint(face, cp);
        if (resolved.kind == ResolvedGlyphKind::Outline && resolved.outline_info != nullptr)
        {
            if (prev_cp != 0U && prev_font == resolved.outline_info)
            {
                pen_x +=
                    static_cast<float>(stbtt_GetCodepointKernAdvance(
                        resolved.outline_info, static_cast<int>(prev_cp), static_cast<int>(cp))) *
                    resolved.outline_scale;
            }
            int adv = 0;
            int lsb = 0;
            stbtt_GetGlyphHMetrics(resolved.outline_info, static_cast<int>(resolved.glyph_id), &adv,
                                   &lsb);
            const GlyphKey key{resolved.source_id, face.size_px, resolved.glyph_id};
            const PackedGlyph* packed = m_atlas.Find(key);
            if (packed == nullptr)
            {
                int w = 0;
                int h = 0;
                int xoff = 0;
                int yoff = 0;
                std::uint8_t* bitmap = stbtt_GetGlyphBitmap(
                    resolved.outline_info, resolved.outline_scale, resolved.outline_scale,
                    static_cast<int>(resolved.glyph_id), &w, &h, &xoff, &yoff);
                RasterGlyphBitmap raster{};
                if (bitmap != nullptr && w > 0 && h > 0)
                {
                    raster.left = xoff;
                    raster.top = -yoff;
                    raster.width = static_cast<std::uint32_t>(w);
                    raster.height = static_cast<std::uint32_t>(h);
                    raster.coverage.assign(bitmap, bitmap + (static_cast<std::size_t>(w) *
                                                             static_cast<std::size_t>(h)));
                }
                if (bitmap != nullptr)
                {
                    stbtt_FreeBitmap(bitmap, nullptr);
                }
                packed = insert_with_rescale(key, raster);
            }
            if (packed != nullptr && packed->width > 0U && packed->height > 0U)
            {
                const float gx = std::floor(pen_x + static_cast<float>(packed->bearing_x));
                const float gy = std::floor(pen_y - static_cast<float>(packed->bearing_y));
                AppendGlyphQuad(mesh, *packed, gx, gy, colour);
            }
            pen_x += static_cast<float>(adv) * resolved.outline_scale;
            prev_font = resolved.outline_info;
        }
        else if (resolved.kind == ResolvedGlyphKind::BitmapHex && resolved.bitmap_glyph != nullptr)
        {
            const GlyphKey key{resolved.source_id, face.size_px, resolved.glyph_id};
            const PackedGlyph* packed = m_atlas.Find(key);
            if (packed == nullptr)
            {
                packed = insert_with_rescale(
                    key, RasterizeBitmapHexGlyph(*resolved.bitmap_glyph, face.size_px, ascent_px));
            }
            if (packed != nullptr && packed->width > 0U && packed->height > 0U)
            {
                const float gy = pen_y - static_cast<float>(packed->bearing_y);
                AppendGlyphQuad(mesh, *packed, std::floor(pen_x), std::floor(gy), colour);
            }
            const float cell_w = static_cast<float>(std::max(1, resolved.bitmap_glyph->width)) *
                                 static_cast<float>(face.size_px) /
                                 static_cast<float>(core::i18n::BitmapGlyph::kHeight);
            pen_x += std::max(1.0F, std::round(cell_w));
            prev_font = nullptr;
        }
        else
        {
            const auto ch = cp <= kAsciiPrintableMax ? static_cast<std::uint8_t>(cp)
                                                     : static_cast<std::uint8_t>('?');
            if (ch > kAsciiPrintableMin)
            {
                const GlyphKey key{0U, face.size_px, static_cast<std::uint32_t>(ch)};
                const PackedGlyph* packed = m_atlas.Find(key);
                if (packed == nullptr)
                {
                    packed = insert_with_rescale(key, RasterizeFallbackGlyph(ch, face.size_px));
                }
                if (packed != nullptr && packed->width > 0U && packed->height > 0U)
                {
                    const float gy = pen_y - static_cast<float>(packed->bearing_y);
                    AppendGlyphQuad(mesh, *packed, std::floor(pen_x), std::floor(gy), colour);
                }
            }
            pen_x += fallback_adv;
            prev_font = nullptr;
        }
        prev_cp = cp;
    }
    return static_cast<std::int32_t>(std::lround(pen_x - position.x));
}

} // namespace ui::detail

#endif
