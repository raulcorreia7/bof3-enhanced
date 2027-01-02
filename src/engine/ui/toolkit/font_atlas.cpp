#include "engine/ui/toolkit/font_atlas.h"

#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/core/text/utf8.h"
#include "engine/ui/sfnt_validate.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/fonts.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/localization.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stb_rect_pack.h>
#include <stb_truetype.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{
#include "BOF3-Modern-Bold.inc"
#include "BOF3-Modern.inc"

constexpr float kOversampleMaxPx = 36.0F;
constexpr int kInitialAtlasW = 1024;
constexpr int kInitialAtlasH = 256;
constexpr int kMaxAtlasH = 4096;
constexpr int kGlyphPadding = 1;
constexpr int kWhiteBlockPx = 2;
constexpr std::size_t kRgbaStride = 4U;
constexpr std::size_t kAlphaChannel = 3U;

constexpr std::uint32_t kBase85Radix = 85U;
constexpr std::size_t kBase85GroupIn = 5U;
constexpr std::size_t kBase85GroupOut = 4U;
constexpr std::size_t kByteIdx3 = 3U;
constexpr std::size_t kByteIdx4 = 4U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr unsigned kShift8 = 8U;
constexpr unsigned kShift16 = 16U;
constexpr unsigned kShift24 = 24U;

constexpr std::uint32_t kStbMagic = 0x57BC0000U;
constexpr std::size_t kStbHeaderBytes = 16U;
constexpr std::size_t kStbHeaderReservedOff = 4U;
constexpr std::size_t kStbHeaderSizeOff = 8U;
constexpr std::uint8_t kStbEnd0 = 0x05U;
constexpr std::uint8_t kStbEnd1 = 0xFAU;

std::uint32_t Decode85Byte(char ch) noexcept
{
    constexpr int kOffsetHigh = 36;
    constexpr int kOffsetLow = 35;
    const int val = static_cast<unsigned char>(ch);
    return static_cast<std::uint32_t>(ch >= '\\' ? val - kOffsetHigh : val - kOffsetLow);
}

std::vector<std::uint8_t> DecodeBase85(const char* src)
{
    const std::size_t len = std::strlen(src);
    const std::size_t out_len = ((len + kBase85GroupOut) / kBase85GroupIn) * kBase85GroupOut;
    std::vector<std::uint8_t> dst(out_len, 0U);
    std::size_t s = 0U;
    std::size_t d = 0U;
    while (s + kBase85GroupIn <= len)
    {
        std::uint32_t tmp = Decode85Byte(src[s + kByteIdx4]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + kByteIdx3]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + 2U]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s + 1U]);
        tmp = (tmp * kBase85Radix) + Decode85Byte(src[s]);
        dst[d + 0U] = static_cast<std::uint8_t>(tmp & kByteMask);
        dst[d + 1U] = static_cast<std::uint8_t>((tmp >> kShift8) & kByteMask);
        dst[d + 2U] = static_cast<std::uint8_t>((tmp >> kShift16) & kByteMask);
        dst[d + kByteIdx3] = static_cast<std::uint8_t>((tmp >> kShift24) & kByteMask);
        s += kBase85GroupIn;
        d += kBase85GroupOut;
    }
    return dst;
}

struct StbDecompState
{
    std::span<const std::uint8_t> in;
    std::size_t in_pos = 0U;
    std::vector<std::uint8_t> out;
    std::size_t out_pos = 0U;
    bool error = false;

    void CopyMatch(std::size_t dist, std::size_t len)
    {
        if (dist == 0U || dist > out_pos || out_pos + len > out.size())
        {
            error = true;
            return;
        }
        std::size_t src = out_pos - dist;
        for (std::size_t i = 0U; i < len; ++i)
        {
            out[out_pos++] = out[src++];
        }
    }

    void CopyLit(std::size_t src_off, std::size_t len)
    {
        if (src_off + len > in.size() || out_pos + len > out.size())
        {
            error = true;
            return;
        }
        std::memcpy(out.data() + out_pos, in.data() + src_off, len);
        out_pos += len;
    }
};

constexpr std::size_t kTokLen3 = 3U;
constexpr std::size_t kTokLen4 = 4U;
constexpr std::size_t kTokLen5 = 5U;
constexpr std::size_t kTokLen6 = 6U;

bool StepSmallToken(StbDecompState& st, std::uint8_t b0)
{
    constexpr std::uint8_t kTagMatchShort = 0x80U;
    constexpr std::uint8_t kTagMatchMed = 0x40U;
    constexpr std::uint8_t kTagLitShort = 0x20U;
    constexpr std::uint32_t kMedBase = 0x4000U;
    const std::size_t avail = st.in.size() - st.in_pos;
    const std::uint8_t* p = st.in.data() + st.in_pos;
    if (b0 >= kTagMatchShort)
    {
        if (avail < 2U)
        {
            st.error = true;
            return false;
        }
        st.CopyMatch(static_cast<std::size_t>(p[1]) + 1U,
                     static_cast<std::size_t>(b0 - kTagMatchShort) + 1U);
        st.in_pos += 2U;
        return true;
    }
    if (b0 >= kTagMatchMed)
    {
        if (avail < kTokLen3)
        {
            st.error = true;
            return false;
        }
        st.CopyMatch(static_cast<std::size_t>(core::endian::ReadBe16(p) - kMedBase) + 1U,
                     static_cast<std::size_t>(p[2]) + 1U);
        st.in_pos += kTokLen3;
        return true;
    }
    const std::size_t len = static_cast<std::size_t>(b0 - kTagLitShort) + 1U;
    st.CopyLit(st.in_pos + 1U, len);
    st.in_pos += 1U + len;
    return true;
}

bool StepLargeToken(StbDecompState& st, std::uint8_t b0)
{
    constexpr std::uint8_t kTagMatch24A = 0x18U;
    constexpr std::uint8_t kTagMatch24B = 0x10U;
    constexpr std::uint8_t kTagLitMed = 0x08U;
    constexpr std::uint8_t kTagLitLong = 0x07U;
    constexpr std::uint8_t kTagMatchLongA = 0x06U;
    constexpr std::uint8_t kTagMatchLongB = 0x04U;
    constexpr std::uint32_t kBase24A = 0x180000U;
    constexpr std::uint32_t kBase24B = 0x100000U;
    constexpr std::uint32_t kBaseLitMed = 0x0800U;
    const std::size_t avail = st.in.size() - st.in_pos;
    const std::uint8_t* p = st.in.data() + st.in_pos;
    if (b0 >= kTagMatch24A)
    {
        if (avail < kTokLen4)
        {
            st.error = true;
            return false;
        }
        st.CopyMatch(static_cast<std::size_t>(core::endian::ReadBe24(p) - kBase24A) + 1U,
                     static_cast<std::size_t>(p[kByteIdx3]) + 1U);
        st.in_pos += kTokLen4;
        return true;
    }
    if (b0 >= kTagMatch24B)
    {
        if (avail < kTokLen5)
        {
            st.error = true;
            return false;
        }
        st.CopyMatch(static_cast<std::size_t>(core::endian::ReadBe24(p) - kBase24B) + 1U,
                     static_cast<std::size_t>(core::endian::ReadBe16(p + kByteIdx3)) + 1U);
        st.in_pos += kTokLen5;
        return true;
    }
    if (b0 >= kTagLitMed)
    {
        if (avail < 2U)
        {
            st.error = true;
            return false;
        }
        const std::size_t len =
            static_cast<std::size_t>(core::endian::ReadBe16(p) - kBaseLitMed) + 1U;
        st.CopyLit(st.in_pos + 2U, len);
        st.in_pos += 2U + len;
        return true;
    }
    if (b0 == kTagLitLong)
    {
        if (avail < kTokLen3)
        {
            st.error = true;
            return false;
        }
        const std::size_t len = static_cast<std::size_t>(core::endian::ReadBe16(p + 1)) + 1U;
        st.CopyLit(st.in_pos + kTokLen3, len);
        st.in_pos += kTokLen3 + len;
        return true;
    }
    if (b0 == kTagMatchLongA || b0 == kTagMatchLongB)
    {
        const bool is_a = b0 == kTagMatchLongA;
        const std::size_t hdr = is_a ? kTokLen5 : kTokLen6;
        if (avail < hdr)
        {
            st.error = true;
            return false;
        }
        const std::size_t len = (is_a ? static_cast<std::size_t>(p[kByteIdx4])
                                      : core::endian::ReadBe16(p + kByteIdx4)) +
                                1U;
        st.CopyMatch(static_cast<std::size_t>(core::endian::ReadBe24(p + 1)) + 1U, len);
        st.in_pos += is_a ? kTokLen5 : kTokLen6;
        return true;
    }
    return false;
}

std::vector<std::uint8_t> DecodeCompressedBase85(const char* b85)
{
    const std::vector<std::uint8_t> comp = DecodeBase85(b85);
    if (comp.size() < kStbHeaderBytes || core::endian::ReadBe32(comp.data()) != kStbMagic ||
        core::endian::ReadBe32(comp.data() + kStbHeaderReservedOff) != 0U)
    {
        return {};
    }
    const std::uint32_t out_len = core::endian::ReadBe32(comp.data() + kStbHeaderSizeOff);
    StbDecompState st{
        .in = comp, .in_pos = kStbHeaderBytes, .out = std::vector<std::uint8_t>(out_len)};
    constexpr std::uint8_t kSmallThreshold = 0x20U;
    while (!st.error && st.in_pos < comp.size())
    {
        const std::uint8_t b0 = comp[st.in_pos];
        const bool stepped =
            b0 >= kSmallThreshold ? StepSmallToken(st, b0) : StepLargeToken(st, b0);
        if (!stepped)
        {
            if (st.in_pos + 1U < comp.size() && b0 == kStbEnd0 &&
                comp[st.in_pos + 1U] == kStbEnd1 && st.out_pos == out_len)
            {
                return std::move(st.out);
            }
            return {};
        }
    }
    return {};
}

bool InitTtf(const char* b85, std::vector<std::uint8_t>& buf, stbtt_fontinfo& info)
{
    buf = DecodeCompressedBase85(b85);
    if (buf.empty())
    {
        return false;
    }
    const int offset = stbtt_GetFontOffsetForIndex(buf.data(), 0);
    return offset >= 0 && stbtt_InitFont(&info, buf.data(), offset) != 0;
}

bool TryInitOutlineFontBytes(std::span<const std::uint8_t> bytes, std::vector<std::uint8_t>& buf,
                             stbtt_fontinfo& info)
{
    if (!ValidateSfntFont(bytes))
    {
        return false;
    }
    std::vector<std::uint8_t> candidate(bytes.begin(), bytes.end());
    stbtt_fontinfo candidate_info{};
    const int offset = stbtt_GetFontOffsetForIndex(candidate.data(), 0);
    if (offset < 0 || stbtt_InitFont(&candidate_info, candidate.data(), offset) == 0)
    {
        return false;
    }
    buf = std::move(candidate);
    info = candidate_info;
    return true;
}

} // namespace

struct FontAtlas::Impl
{
    struct GlyphSource
    {
        const stbtt_fontinfo* font = nullptr;
        const BitmapGlyph* bitmap = nullptr;
        const GamePixelGlyph* pixel = nullptr;
        int index = 0;
        bool icon = false;
        bool fallback = false;

        [[nodiscard]] bool Missing() const noexcept
        {
            return font == nullptr && bitmap == nullptr && pixel == nullptr;
        }
    };

    struct FaceKey
    {
        int size_px = 0;
        bool bold = false;
        FontLayout layout = FontLayout::Default;

        bool operator==(const FaceKey& other) const noexcept = default;
    };

    struct FaceKeyHash
    {
        std::size_t operator()(const FaceKey& k) const noexcept
        {
            return (static_cast<std::size_t>(k.size_px) << 2U) | (k.bold ? 2U : 0U) |
                   static_cast<std::size_t>(k.layout);
        }
    };

    struct OutlineMetrics
    {
        Vec2 scale{};
        float baseline = 0.0F;
    };

    struct FaceMetrics
    {
        float size_px = 0.0F;
        OutlineMetrics base{};
        OutlineMetrics icons{};
        OutlineMetrics fallback{};

        [[nodiscard]] const OutlineMetrics& For(const GlyphSource& source) const noexcept
        {
            return source.icon ? icons : (source.fallback ? fallback : base);
        }
    };

    struct BakedFace
    {
        static constexpr std::size_t kAsciiCacheSize = 128U;

        FaceMetrics metrics{};
        ankerl::unordered_dense::map<char32_t, BakedGlyph> glyphs;
        ankerl::unordered_dense::map<char32_t, float> advances;
        std::array<std::uint8_t, kAsciiCacheSize> ascii_glyph_valid{};
        std::array<BakedGlyph, kAsciiCacheSize> ascii_glyphs{};
        std::array<std::uint8_t, kAsciiCacheSize> ascii_adv_valid{};
        std::array<float, kAsciiCacheSize> ascii_advances{};
    };

    stbtt_fontinfo regular{};
    stbtt_fontinfo semibold{};
    stbtt_fontinfo icons{};
    std::array<stbtt_fontinfo, 2> fallback{};
    std::array<std::vector<std::uint8_t>, 2> fallback_ttf;
    std::array<ankerl::unordered_dense::map<std::uint64_t, float>, 2> kerning;
    std::vector<stbrp_node> pack_nodes;
    stbrp_context pack_ctx{};

    std::vector<std::uint8_t> regular_ttf;
    std::vector<std::uint8_t> semibold_ttf;
    std::vector<std::uint8_t> icons_ttf;
    std::vector<std::uint8_t> bake_scratch;
    const Localization* localization = nullptr;

    int width = 0;
    int height = 0;
    int band_y = 0;
    std::vector<std::uint8_t> pixels;
    mutable ankerl::unordered_dense::segmented_map<FaceKey, BakedFace, FaceKeyHash> faces;
    std::uint32_t generation = 0U;
    int dirty_x0 = 0;
    int dirty_y0 = 0;
    int dirty_x1 = 0;
    int dirty_y1 = 0;
    bool dirty = false;
    bool ready = false;
    bool custom_regular = false;
    bool custom_bold = false;

    explicit Impl(const Localization* loc) noexcept : localization(loc) {}

    [[nodiscard]] bool LoadRegularFace()
    {
        custom_regular = false;
        const std::span<const std::uint8_t> override_regular =
            localization != nullptr ? localization->ResolveOutlineFontRegular()
                                    : std::span<const std::uint8_t>{};
        if (!override_regular.empty())
        {
            if (TryInitOutlineFontBytes(override_regular, regular_ttf, regular))
            {
                custom_regular = true;
                return true;
            }
            core::Log::Warn("ui", "Ignoring invalid custom UI font; falling back to BOF3 Modern");
        }
        return TryInitOutlineFontBytes(kModernRegular, regular_ttf, regular);
    }

    [[nodiscard]] bool LoadBoldFace()
    {
        custom_bold = false;
        const std::span<const std::uint8_t> override_bold =
            localization != nullptr ? localization->ResolveOutlineFontBold()
                                    : std::span<const std::uint8_t>{};
        if (!override_bold.empty())
        {
            if (TryInitOutlineFontBytes(override_bold, semibold_ttf, semibold))
            {
                custom_bold = true;
                return true;
            }
            core::Log::Warn("ui", "Ignoring invalid custom bold UI font; falling back");
        }
        if (custom_regular)
        {
            semibold_ttf = regular_ttf;
            const int offset = stbtt_GetFontOffsetForIndex(semibold_ttf.data(), 0);
            custom_bold =
                offset >= 0 && stbtt_InitFont(&semibold, semibold_ttf.data(), offset) != 0;
            return custom_bold;
        }
        return TryInitOutlineFontBytes(kModernBold, semibold_ttf, semibold);
    }

    [[nodiscard]] const stbtt_fontinfo& BaseFont(bool bold) const noexcept
    {
        return bold ? semibold : regular;
    }

    [[nodiscard]] static OutlineMetrics DefaultOutlineMetrics(const stbtt_fontinfo& font,
                                                              float size) noexcept
    {
        const float scale = stbtt_ScaleForPixelHeight(&font, size);
        int ascent = 0;
        stbtt_GetFontVMetrics(&font, &ascent, nullptr, nullptr);
        return {{scale, scale}, std::round(static_cast<float>(ascent) * scale)};
    }

    void ClearDirty() noexcept
    {
        dirty = false;
        dirty_x0 = 0;
        dirty_y0 = 0;
        dirty_x1 = 0;
        dirty_y1 = 0;
    }

    void MarkDirtyRect(int x, int y, int w, int h) noexcept;
    void InitWhiteBlock();
    [[nodiscard]] GlyphSource ExactGlyph(char32_t cp, bool bold) const noexcept;
    [[nodiscard]] GlyphSource PickGlyphSource(char32_t cp, bool bold) const noexcept;
    [[nodiscard]] GlyphSource ResolveGlyphSource(char32_t cp, bool bold) const noexcept;
    [[nodiscard]] OutlineMetrics BaseOutlineMetrics(float size, bool bold,
                                                    FontLayout layout) const noexcept;
    [[nodiscard]] FaceMetrics MakeFaceMetrics(float size, bool bold,
                                              FontLayout layout) const noexcept;
    [[nodiscard]] static float GlyphAdvance(const GlyphSource& source,
                                            const FaceMetrics& face) noexcept;
    [[nodiscard]] float CachedAdvance(BakedFace& face, char32_t cp, bool bold) const;
    BakedFace& GetOrCreateFace(float baked_size, bool bold, FontLayout layout) const;
    bool GrowAtlasHeight();
    bool PackRect(int w, int h, int& out_x, int& out_y);
    void BlitAlphaToAtlas(int dst_x, int dst_y, int w, int h, const std::uint8_t* alpha);
    void BakeGlyphBitmap(const GlyphSource& source, const FaceMetrics& face, BakedGlyph& g);
    void BakeBitmapGlyph(const GlyphSource& source, float size, BakedGlyph& g);
    void SetGlyphUvs(int x, int y, int w, int h, BakedGlyph& g) const noexcept;
};

FontAtlas::FontAtlas(const Localization* localization)
    : m_impl(std::make_unique<Impl>(localization))
{
}

FontAtlas::~FontAtlas() = default;

bool FontAtlas::Ready() const noexcept
{
    return m_impl->ready;
}

bool FontAtlas::HasGlyph(char32_t cp, bool bold) const noexcept
{
    return Ready() && !m_impl->PickGlyphSource(cp, bold).Missing();
}

int FontAtlas::Width() const noexcept
{
    return m_impl->width;
}

int FontAtlas::Height() const noexcept
{
    return m_impl->height;
}

std::uint32_t FontAtlas::Generation() const noexcept
{
    return m_impl->generation;
}

bool FontAtlas::Dirty() const noexcept
{
    return m_impl->dirty;
}

AtlasDirtyRect FontAtlas::DirtyRect() const noexcept
{
    if (!m_impl->dirty || m_impl->dirty_x1 <= m_impl->dirty_x0 ||
        m_impl->dirty_y1 <= m_impl->dirty_y0)
    {
        return {};
    }
    return {m_impl->dirty_x0, m_impl->dirty_y0, m_impl->dirty_x1 - m_impl->dirty_x0,
            m_impl->dirty_y1 - m_impl->dirty_y0};
}

void FontAtlas::ClearDirty() noexcept
{
    m_impl->ClearDirty();
}

Vec2 FontAtlas::WhiteUv() const noexcept
{
    constexpr float kHalf = 0.5F;
    return {kHalf / static_cast<float>(m_impl->width), kHalf / static_cast<float>(m_impl->height)};
}

CPUTextureView FontAtlas::TextureView() const noexcept
{
    return {m_impl->pixels.data(), m_impl->width, m_impl->height, false};
}

const std::vector<std::uint8_t>& FontAtlas::Pixels() const noexcept
{
    return m_impl->pixels;
}

std::span<const std::uint8_t> FontAtlas::RegularTtfBytes() const noexcept
{
    return m_impl->regular_ttf;
}

bool FontAtlas::UsingCustomRegularFont() const noexcept
{
    return m_impl->custom_regular;
}

bool FontAtlas::UsingCustomBoldFont() const noexcept
{
    return m_impl->custom_bold;
}

float FontAtlas::QuantizeSize(float size) noexcept
{
    return std::max(1.0F, std::round(size));
}

std::span<const std::uint8_t> FontAtlas::EmbeddedModernRegularTtf() noexcept
{
    return kModernRegular;
}

std::span<const std::uint8_t> FontAtlas::EmbeddedModernBoldTtf() noexcept
{
    return kModernBold;
}

bool FontAtlas::ValidateOutlineFont(std::span<const std::uint8_t> bytes) noexcept
{
    if (!ValidateSfntFont(bytes))
    {
        return false;
    }
    stbtt_fontinfo info{};
    const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
    return offset >= 0 && stbtt_InitFont(&info, bytes.data(), offset) != 0;
}

bool FontAtlas::Init()
{
    Impl& impl = *m_impl;
    const bool faces_ok = impl.LoadRegularFace() && impl.LoadBoldFace();
    if (!faces_ok || !InitTtf(ui::FontPromptIconsBase85(), impl.icons_ttf, impl.icons))
    {
        return false;
    }
    if (!InitTtf(FontInterRegularBase85(), impl.fallback_ttf[0], impl.fallback[0]) ||
        !InitTtf(FontInterSemiBoldBase85(), impl.fallback_ttf[1], impl.fallback[1]))
    {
        return false;
    }
    impl.kerning = {};
    impl.width = kInitialAtlasW;
    impl.height = kInitialAtlasH;
    impl.band_y = 0;
    impl.pixels.assign(static_cast<std::size_t>(impl.width) *
                           static_cast<std::size_t>(impl.height) * kRgbaStride,
                       0U);
    impl.pack_nodes.resize(static_cast<std::size_t>(impl.width));
    stbrp_init_target(&impl.pack_ctx, impl.width, impl.height, impl.pack_nodes.data(),
                      static_cast<int>(impl.pack_nodes.size()));
    impl.faces.clear();
    impl.generation = 1U;
    impl.ClearDirty();
    impl.InitWhiteBlock();
    impl.MarkDirtyRect(0, 0, impl.width, impl.height);
    impl.ready = true;
    return true;
}

void FontAtlas::Reset() noexcept
{
    Impl& impl = *m_impl;
    std::vector<std::uint8_t>().swap(impl.regular_ttf);
    std::vector<std::uint8_t>().swap(impl.semibold_ttf);
    std::vector<std::uint8_t>().swap(impl.icons_ttf);
    impl.fallback_ttf = {};
    impl.kerning = {};
    std::vector<std::uint8_t>().swap(impl.pixels);
    std::vector<stbrp_node>().swap(impl.pack_nodes);
    impl.faces.clear();
    impl.width = 0;
    impl.height = 0;
    impl.band_y = 0;
    impl.generation = 0U;
    impl.ClearDirty();
    impl.ready = false;
    impl.custom_regular = false;
    impl.custom_bold = false;
}

void FontAtlas::Impl::MarkDirtyRect(int x, int y, int w, int h) noexcept
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    const int x0 = core::math::Clamp(x, 0, width);
    const int y0 = core::math::Clamp(y, 0, height);
    const int x1 = core::math::Clamp(x + w, 0, width);
    const int y1 = core::math::Clamp(y + h, 0, height);
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    if (!dirty)
    {
        dirty_x0 = x0;
        dirty_y0 = y0;
        dirty_x1 = x1;
        dirty_y1 = y1;
        dirty = true;
        return;
    }
    dirty_x0 = std::min(dirty_x0, x0);
    dirty_y0 = std::min(dirty_y0, y0);
    dirty_x1 = std::max(dirty_x1, x1);
    dirty_y1 = std::max(dirty_y1, y1);
}

void FontAtlas::Impl::InitWhiteBlock()
{
    int wx = 0;
    int wy = 0;
    if (!PackRect(kWhiteBlockPx, kWhiteBlockPx, wx, wy))
    {
        return;
    }
    for (int y = 0; y < kWhiteBlockPx; ++y)
    {
        for (int x = 0; x < kWhiteBlockPx; ++x)
        {
            const std::size_t off =
                ((static_cast<std::size_t>(wy + y) * static_cast<std::size_t>(width)) +
                 static_cast<std::size_t>(wx + x)) *
                kRgbaStride;
            pixels[off + 0U] = kFullByte;
            pixels[off + 1U] = kFullByte;
            pixels[off + 2U] = kFullByte;
            pixels[off + kAlphaChannel] = kFullByte;
        }
    }
}

namespace
{
const auto* FindLocalizedGlyph(const Localization* localization, char32_t cp) noexcept
{
    constexpr auto kFirstNonAscii = 0x80U;
    if (cp < kFirstNonAscii || localization == nullptr)
    {
        return static_cast<decltype(localization->Font().Find(cp))>(nullptr);
    }
    for (const auto* font :
         {&localization->ModFont(), &localization->Font(), &localization->LanguageFont()})
    {
        if (const auto* glyph = font->Find(cp))
        {
            return glyph;
        }
    }
    return static_cast<decltype(localization->Font().Find(cp))>(nullptr);
}
} // namespace

FontAtlas::Impl::GlyphSource FontAtlas::Impl::ExactGlyph(char32_t cp, bool bold) const noexcept
{
    if (cp >= ui::detail::kPromptRangeStart && cp <= ui::detail::kPromptRangeEnd)
    {
        if (const int index = stbtt_FindGlyphIndex(&icons, static_cast<int>(cp)); index != 0)
        {
            return {.font = &icons, .index = index, .icon = true};
        }
    }
    const stbtt_fontinfo& base = BaseFont(bold);
    const int index = stbtt_FindGlyphIndex(&base, static_cast<int>(cp));
    if (index == 0 || !(bold ? custom_bold : custom_regular))
    {
        if (const auto* glyph = FindLocalizedGlyph(localization, cp))
        {
            return {.bitmap = glyph};
        }
    }
    if (index != 0)
    {
        return {.font = &base, .index = index};
    }
    const int alt = stbtt_FindGlyphIndex(&fallback[bold], static_cast<int>(cp));
    if (alt != 0)
    {
        return {.font = &fallback[bold], .index = alt, .fallback = true};
    }
    return {.pixel = LookupGamePixelGlyph(cp)};
}

FontAtlas::Impl::GlyphSource FontAtlas::Impl::PickGlyphSource(char32_t cp, bool bold) const noexcept
{
    const auto exact = ExactGlyph(cp, bold);
    // The game encodes some marks as fullwidth. Preserve them when the font has them.
    if (exact.Missing() && cp >= U'\uFF01' && cp <= U'\uFF5E')
    {
        return ExactGlyph(U'!' + (cp - U'\uFF01'), bold);
    }
    return exact;
}

FontAtlas::Impl::GlyphSource FontAtlas::Impl::ResolveGlyphSource(char32_t cp,
                                                                 bool bold) const noexcept
{
    GlyphSource source = PickGlyphSource(cp, bold);
    if (source.Missing() && cp != core::string::kReplacementCodepoint)
    {
        source = ExactGlyph(core::string::kReplacementCodepoint, bold);
    }
    return source.Missing() ? ExactGlyph(U'?', bold) : source;
}

FontAtlas::Impl::OutlineMetrics
FontAtlas::Impl::BaseOutlineMetrics(float size, bool bold, FontLayout layout) const noexcept
{
    const auto& base = BaseFont(bold);
    if (layout == FontLayout::Game)
    {
        int x_height = 0;
        int n_advance = 0;
        stbtt_GetCodepointBox(&base, 'x', nullptr, nullptr, nullptr, &x_height);
        stbtt_GetCodepointHMetrics(&base, 'n', &n_advance, nullptr);
        if (x_height > 0 && n_advance > 0)
        {
            // In the disc's 8×12 text cells, x spans nine rows and n advances eight pixels.
            constexpr float kCellHeight = 12.0F;
            constexpr float kXHeight = 9.0F;
            constexpr float kNAdvance = 8.0F;
            const float cell_scale = size / kCellHeight;
            return {{(kNAdvance * cell_scale) / static_cast<float>(n_advance),
                     (kXHeight * cell_scale) / static_cast<float>(x_height)},
                    size};
        }
    }
    return DefaultOutlineMetrics(base, size);
}

FontAtlas::Impl::FaceMetrics FontAtlas::Impl::MakeFaceMetrics(float size, bool bold,
                                                              FontLayout layout) const noexcept
{
    const auto base = BaseOutlineMetrics(size, bold, layout);
    auto alt = DefaultOutlineMetrics(fallback[bold], size);
    alt.baseline = base.baseline;
    return {.size_px = size,
            .base = base,
            .icons = DefaultOutlineMetrics(icons, size),
            .fallback = alt};
}

float FontAtlas::Impl::GlyphAdvance(const GlyphSource& source, const FaceMetrics& face) noexcept
{
    if (source.bitmap != nullptr)
    {
        return face.size_px * static_cast<float>(source.bitmap->width) /
               static_cast<float>(BitmapGlyph::kHeight);
    }
    if (source.pixel != nullptr)
    {
        return face.size_px * static_cast<float>(source.pixel->advance) / kGamePixelGlyphHeight;
    }
    if (source.font == nullptr)
    {
        return 0.0F;
    }
    int adv = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(source.font, source.index, &adv, &lsb);
    return static_cast<float>(adv) * face.For(source).scale.x;
}

float FontAtlas::Impl::CachedAdvance(BakedFace& face, char32_t cp, bool bold) const
{
    if (cp < BakedFace::kAsciiCacheSize)
    {
        const auto idx = static_cast<std::size_t>(cp);
        if (face.ascii_adv_valid[idx] != 0U)
        {
            return face.ascii_advances[idx];
        }
        const float adv = GlyphAdvance(ResolveGlyphSource(cp, bold), face.metrics);
        face.ascii_advances[idx] = adv;
        face.ascii_adv_valid[idx] = 1U;
        return adv;
    }
    if (const auto it = face.advances.find(cp); it != face.advances.end())
    {
        return it->second;
    }
    const float adv = GlyphAdvance(ResolveGlyphSource(cp, bold), face.metrics);
    face.advances.emplace(cp, adv);
    return adv;
}

float FontAtlas::Kerning(char32_t left, char32_t right, float size, bool bold) const
{
    Impl& impl = *m_impl;
    if (!impl.ready || left == 0 || right == 0)
    {
        return 0.0F;
    }
    // Pair adjustments are proportional to height and shared by every DPI bucket.
    auto& pairs = impl.kerning[bold ? 1U : 0U];
    const auto key = (static_cast<std::uint64_t>(left) << 32U) | right;
    if (const auto it = pairs.find(key); it != pairs.end())
    {
        return it->second * size;
    }
    const auto a = impl.PickGlyphSource(left, bold);
    const auto b = impl.PickGlyphSource(right, bold);
    float adjustment = 0.0F;
    if (a.font != nullptr && a.font == b.font && !a.icon)
    {
        adjustment = static_cast<float>(stbtt_GetGlyphKernAdvance(a.font, a.index, b.index)) *
                     stbtt_ScaleForPixelHeight(a.font, 1.0F);
    }
    constexpr std::size_t kMaxCachedPairs = 16384U;
    if (pairs.size() < kMaxCachedPairs)
    {
        pairs.emplace(key, adjustment);
    }
    return adjustment * size;
}

Vec2 FontAtlas::MeasureText(std::string_view text, float size, bool bold, FontLayout layout) const
{
    Impl& impl = *m_impl;
    if (!impl.ready || size <= 0.0F)
    {
        return {};
    }
    const float baked_size = QuantizeSize(size);
    const float scale = size / baked_size;
    Impl::BakedFace& face = impl.GetOrCreateFace(baked_size, bold, layout);
    char32_t previous = 0;
    float line_w = 0.0F;
    float max_w = 0.0F;
    float total_h = size;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const char32_t cp = core::string::NextUTF8Codepoint(text, pos);
        if (cp == U'\r')
        {
            continue;
        }
        if (cp == U'\n')
        {
            max_w = std::max(max_w, line_w);
            previous = 0;
            line_w = 0.0F;
            total_h += size;
            continue;
        }
        if (layout == FontLayout::Default)
        {
            line_w += Kerning(previous, cp, size, bold);
            previous = cp;
        }
        line_w += impl.CachedAdvance(face, cp, bold) * scale;
    }
    return {std::max(max_w, line_w), total_h};
}

std::string FontAtlas::FitText(std::string_view text, float size, float max_w, bool bold,
                               FontLayout layout) const
{
    constexpr float kRoundingSlack = 0.5F;
    constexpr std::string_view kEllipsis = "...";
    Impl& impl = *m_impl;
    if (!impl.ready || size <= 0.0F)
    {
        return 0.0F <= max_w + kRoundingSlack ? std::string(text) : std::string(kEllipsis);
    }
    const float baked_size = QuantizeSize(size);
    const float scale = size / baked_size;
    Impl::BakedFace& face = impl.GetOrCreateFace(baked_size, bold, layout);
    const float dot_w = impl.CachedAdvance(face, U'.', bold) * scale;
    const float dot_pair = layout == FontLayout::Default ? Kerning(U'.', U'.', size, bold) : 0.0F;
    char32_t previous = 0;
    float line_w = 0.0F;
    float prev_max_w = 0.0F;
    std::size_t best_prefix = 0U;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const float first_dot = line_w + Kerning(previous, U'.', size, bold) + dot_w;
        const float suffix_end = first_dot + dot_pair + dot_w + dot_pair + dot_w;
        if (std::max(prev_max_w, suffix_end) <= max_w)
        {
            best_prefix = pos;
        }
        const char32_t cp = core::string::NextUTF8Codepoint(text, pos);
        if (cp == U'\n')
        {
            prev_max_w = std::max(prev_max_w, line_w);
            previous = 0;
            line_w = 0.0F;
        }
        else if (cp != U'\r')
        {
            if (layout == FontLayout::Default)
            {
                line_w += Kerning(previous, cp, size, bold);
                previous = cp;
            }
            line_w += impl.CachedAdvance(face, cp, bold) * scale;
        }
    }
    if (std::max(prev_max_w, line_w) <= max_w + kRoundingSlack)
    {
        return std::string(text);
    }
    if (best_prefix == 0U && dot_w + dot_pair + dot_w + dot_pair + dot_w > max_w)
    {
        return {};
    }
    std::string out;
    out.reserve(best_prefix + kEllipsis.size());
    out.append(text.substr(0U, best_prefix));
    out.append(kEllipsis);
    return out;
}

FontAtlas::Impl::BakedFace& FontAtlas::Impl::GetOrCreateFace(float baked_size, bool bold,
                                                             FontLayout layout) const
{
    const FaceKey key{static_cast<int>(baked_size), bold, layout};
    if (const auto it = faces.find(key); it != faces.end())
    {
        return it->second;
    }
    BakedFace face{
        .metrics = MakeFaceMetrics(baked_size, bold, layout), .glyphs = {}, .advances = {}};
    return faces.emplace(key, std::move(face)).first->second;
}

bool FontAtlas::Impl::GrowAtlasHeight()
{
    if (height >= kMaxAtlasH)
    {
        return false;
    }
    const int old_h = height;
    height *= 2;
    pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbaStride,
                  0U);
    constexpr float kGrowHalf = 0.5F;
    for (auto& [key, face] : faces)
    {
        (void)key;
        for (auto& [cp, g] : face.glyphs)
        {
            (void)cp;
            g.v0 *= kGrowHalf;
            g.v1 *= kGrowHalf;
        }
        for (std::size_t i = 0U; i < face.ascii_glyphs.size(); ++i)
        {
            if (face.ascii_glyph_valid[i] != 0U)
            {
                face.ascii_glyphs[i].v0 *= kGrowHalf;
                face.ascii_glyphs[i].v1 *= kGrowHalf;
            }
        }
    }
    band_y = old_h;
    pack_nodes.assign(static_cast<std::size_t>(width), stbrp_node{});
    stbrp_init_target(&pack_ctx, width, height - band_y, pack_nodes.data(),
                      static_cast<int>(pack_nodes.size()));
    ++generation;
    MarkDirtyRect(0, 0, width, height);
    return true;
}

bool FontAtlas::Impl::PackRect(int w, int h, int& out_x, int& out_y)
{
    stbrp_rect rect{};
    rect.w = w + kGlyphPadding;
    rect.h = h + kGlyphPadding;
    if (stbrp_pack_rects(&pack_ctx, &rect, 1) == 0 &&
        (!GrowAtlasHeight() || stbrp_pack_rects(&pack_ctx, &rect, 1) == 0))
    {
        return false;
    }
    out_x = rect.x;
    out_y = band_y + rect.y;
    return true;
}

void FontAtlas::Impl::BlitAlphaToAtlas(int dst_x, int dst_y, int w, int h,
                                       const std::uint8_t* alpha)
{
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t dst_off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(width)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaStride;
            pixels[dst_off + 0U] = kFullByte;
            pixels[dst_off + 1U] = kFullByte;
            pixels[dst_off + 2U] = kFullByte;
            pixels[dst_off + kAlphaChannel] =
                alpha[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                      static_cast<std::size_t>(x)];
        }
    }
    MarkDirtyRect(dst_x, dst_y, w, h);
}

void FontAtlas::Impl::BakeGlyphBitmap(const GlyphSource& source, const FaceMetrics& face,
                                      BakedGlyph& g)
{
    const auto& metrics = face.For(source);
    const float sx = metrics.scale.x;
    const float sy = metrics.scale.y;
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetGlyphBitmapBox(source.font, source.index, sx, sy, &x0, &y0, &x1, &y1);
    const int w = x1 - x0;
    const int h = y1 - y0;
    int px = 0;
    int py = 0;
    if (w <= 0 || h <= 0 || !PackRect(w, h, px, py))
    {
        return;
    }
    const auto count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (face.size_px <= kOversampleMaxPx)
    {
        // Resolve coverage at bake time so odd glyph bounds retain their outer half pixels
        // and the atlas still holds one texel per physical pixel.
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        stbtt_GetGlyphBitmapBox(source.font, source.index, sx * 2, sy * 2, &left, &top, &right,
                                &bottom);
        const int stride = w * 2;
        const auto offset = static_cast<std::size_t>((top - y0 * 2) * stride + left - x0 * 2);
        bake_scratch.assign(count * 4U, 0U);
        stbtt_MakeGlyphBitmap(source.font, bake_scratch.data() + offset, right - left, bottom - top,
                              stride, sx * 2, sy * 2, source.index);
        for (int y = 0; y < h; ++y)
        {
            const auto* row = bake_scratch.data() + y * 2 * stride;
            for (int x = 0; x < w; ++x)
            {
                const auto* block = row + x * 2;
                const int sum = block[0] + block[1] + block[stride] + block[stride + 1];
                bake_scratch[static_cast<std::size_t>(y * w + x)] =
                    static_cast<std::uint8_t>((sum + 2) / 4);
            }
        }
    }
    else
    {
        bake_scratch.resize(count);
        stbtt_MakeGlyphBitmap(source.font, bake_scratch.data(), w, h, w, sx, sy, source.index);
    }
    BlitAlphaToAtlas(px, py, w, h, bake_scratch.data());
    g.x0 = static_cast<float>(x0);
    g.x1 = static_cast<float>(x1);
    g.y0 = static_cast<float>(y0) + metrics.baseline;
    g.y1 = static_cast<float>(y1) + metrics.baseline;
    SetGlyphUvs(px, py, w, h, g);
}

void FontAtlas::Impl::BakeBitmapGlyph(const GlyphSource& source, float size, BakedGlyph& g)
{
    const auto* pixel = source.pixel;
    const int glyph_height = pixel ? kGamePixelGlyphHeight : static_cast<int>(BitmapGlyph::kHeight);
    const int glyph_width = pixel ? kGamePixelGlyphWidth : source.bitmap->width;
    std::array<std::uint8_t, BitmapGlyph::kHeight * BitmapGlyph::kHeight> alpha{};
    bool visible = false;
    for (int y = 0; y < glyph_height; ++y)
    {
        const auto i = static_cast<std::size_t>(y);
        const auto row = static_cast<unsigned>(pixel ? pixel->rows[i] : source.bitmap->rows[i]);
        for (int x = 0; x < glyph_width; ++x)
        {
            if ((row & (1U << (glyph_width - 1 - x))) != 0U)
            {
                alpha[static_cast<std::size_t>(y * glyph_width + x)] = kFullByte;
                visible = true;
            }
        }
    }
    int px = 0;
    int py = 0;
    if (!visible || !PackRect(glyph_width, glyph_height, px, py))
    {
        return;
    }
    BlitAlphaToAtlas(px, py, glyph_width, glyph_height, alpha.data());
    const float scale = size / static_cast<float>(glyph_height);
    g.x0 = pixel ? -static_cast<float>(pixel->bearing_x) * scale : 0.0F;
    g.x1 = g.x0 + static_cast<float>(glyph_width) * scale;
    g.y1 = size;
    SetGlyphUvs(px, py, glyph_width, glyph_height, g);
}

void FontAtlas::Impl::SetGlyphUvs(int x, int y, int w, int h, BakedGlyph& g) const noexcept
{
    const float inv_w = 1.0F / static_cast<float>(width);
    const float inv_h = 1.0F / static_cast<float>(height);
    g.u0 = static_cast<float>(x) * inv_w;
    g.v0 = static_cast<float>(y) * inv_h;
    g.u1 = static_cast<float>(x + w) * inv_w;
    g.v1 = static_cast<float>(y + h) * inv_h;
    g.visible = true;
}

namespace
{
template <typename Face> const BakedGlyph* FindCachedGlyph(const Face& face, char32_t cp) noexcept
{
    if (cp < Face::kAsciiCacheSize)
    {
        const auto idx = static_cast<std::size_t>(cp);
        return face.ascii_glyph_valid[idx] != 0U ? &face.ascii_glyphs[idx] : nullptr;
    }
    const auto it = face.glyphs.find(cp);
    return it != face.glyphs.end() ? &it->second : nullptr;
}

template <typename Face>
const BakedGlyph* StoreCachedGlyph(Face& face, char32_t cp, const BakedGlyph& g)
{
    if (cp < Face::kAsciiCacheSize)
    {
        const auto idx = static_cast<std::size_t>(cp);
        face.ascii_advances[idx] = g.advance_x;
        face.ascii_adv_valid[idx] = 1U;
        face.ascii_glyphs[idx] = g;
        face.ascii_glyph_valid[idx] = 1U;
        return &face.ascii_glyphs[idx];
    }
    face.advances.emplace(cp, g.advance_x);
    return &face.glyphs.emplace(cp, g).first->second;
}
} // namespace

const BakedGlyph* FontAtlas::GetGlyph(char32_t cp, float baked_size, bool bold, FontLayout layout)
{
    Impl& impl = *m_impl;
    if (!impl.ready)
    {
        return nullptr;
    }
    Impl::BakedFace& face = impl.GetOrCreateFace(baked_size, bold, layout);
    if (const BakedGlyph* cached = FindCachedGlyph(face, cp))
    {
        return cached;
    }
    const Impl::GlyphSource source = impl.ResolveGlyphSource(cp, bold);
    BakedGlyph g{};
    g.advance_x = Impl::GlyphAdvance(source, face.metrics);
    if (source.bitmap != nullptr || source.pixel != nullptr)
    {
        impl.BakeBitmapGlyph(source, baked_size, g);
    }
    else if (source.font != nullptr)
    {
        impl.BakeGlyphBitmap(source, face.metrics, g);
        if (layout == FontLayout::Game && !source.icon && g.visible)
        {
            const float glyph_h = std::min(g.y1 - g.y0, baked_size);
            g.y0 = core::math::Clamp(g.y0, 0.0F, baked_size - glyph_h);
            g.y1 = g.y0 + glyph_h;
        }
    }
    return StoreCachedGlyph(face, cp, g);
}

} // namespace ui
