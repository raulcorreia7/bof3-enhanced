#include "ui/toolkit/texture_bank.h"

#include "base/fs.h"
#include "base/geometry.h"
#include "base/math.h"
#include "engine/media/image_decode.h"
#include "runtime/ui_skin.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/skin_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace ui
{
namespace
{

constexpr std::size_t kRgbaBytesPerPixel = 4U;

ui::Backend::TexFilter ToBackendFilter(SpriteFilter filter) noexcept
{
    switch (filter)
    {
    case SpriteFilter::Linear:
        return ui::Backend::TexFilter::Linear;
    case SpriteFilter::Nearest:
        return ui::Backend::TexFilter::Nearest;
    case SpriteFilter::PixelArtAA:
        return ui::Backend::TexFilter::PixelArtAA;
    }
    return ui::Backend::TexFilter::Linear;
}

bool ValidBorder(float v) noexcept
{
    return std::isfinite(v) && v >= 0.0F;
}

bool ValidBorders(const BorderInsets& b) noexcept
{
    return ValidBorder(b.left) && ValidBorder(b.top) && ValidBorder(b.right) &&
           ValidBorder(b.bottom);
}

ui::Color32 MultiplyTint(ui::Color32 a, ui::Color32 b) noexcept
{
    if (b == ui::kWhite)
    {
        return a;
    }
    if (a == ui::kWhite)
    {
        return b;
    }
    constexpr unsigned kMask = 0xFFU;
    constexpr unsigned kDiv = 255U;
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    auto mul = [](unsigned ca, unsigned cb) noexcept
    { return static_cast<std::uint8_t>((ca * cb) / kDiv); };
    return ui::Rgba32(mul(a & kMask, b & kMask),
                      mul((a >> kShiftG) & kMask, (b >> kShiftG) & kMask),
                      mul((a >> kShiftB) & kMask, (b >> kShiftB) & kMask),
                      mul((a >> kShiftA) & kMask, (b >> kShiftA) & kMask));
}

} // namespace

bool SpriteSpec::Valid() const noexcept
{
    return texture != ui::kInvalidTexture && width > 0 && height > 0 && ValidateUvRect(uv0, uv1);
}

bool ValidateRgbaSize(int width, int height, std::size_t byte_count,
                      std::size_t& out_bytes) noexcept
{
    out_bytes = 0U;
    if (width <= 0 || height <= 0)
    {
        return false;
    }
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    if (w > std::numeric_limits<std::size_t>::max() / h)
    {
        return false;
    }
    const std::size_t pixels = w * h;
    if (pixels > std::numeric_limits<std::size_t>::max() / kRgbaBytesPerPixel)
    {
        return false;
    }
    const std::size_t required = pixels * kRgbaBytesPerPixel;
    if (byte_count < required)
    {
        return false;
    }
    out_bytes = required;
    return true;
}

bool ValidateUvRect(core::Vec2 uv0, core::Vec2 uv1) noexcept
{
    if (!std::isfinite(uv0.x) || !std::isfinite(uv0.y) || !std::isfinite(uv1.x) ||
        !std::isfinite(uv1.y))
    {
        return false;
    }
    return uv0.x >= 0.0F && uv0.y >= 0.0F && uv1.x <= 1.0F && uv1.y <= 1.0F && uv0.x < uv1.x &&
           uv0.y < uv1.y;
}

ui::NineSlice MakeNineSliceFromPixels(int tex_w, int tex_h, core::Vec2 uv0, core::Vec2 uv1,
                                      const BorderInsets& borders) noexcept
{
    ui::NineSlice ns{};
    ns.uv_min = uv0;
    ns.uv_max = uv1;
    if (tex_w <= 0 || tex_h <= 0 || !ValidateUvRect(uv0, uv1) || !ValidBorders(borders))
    {
        ns.uv_inner_min = uv0;
        ns.uv_inner_max = uv1;
        return ns;
    }
    const auto fw = static_cast<float>(tex_w);
    const auto fh = static_cast<float>(tex_h);
    const float du = std::max(0.0F, uv1.x - uv0.x);
    const float dv = std::max(0.0F, uv1.y - uv0.y);
    const float reg_w = du * fw;
    const float reg_h = dv * fh;
    constexpr float kHalf = 0.5F;
    const float bl = std::min(borders.left, reg_w * kHalf);
    const float br = std::min(borders.right, reg_w * kHalf);
    const float bt = std::min(borders.top, reg_h * kHalf);
    const float bb = std::min(borders.bottom, reg_h * kHalf);
    ns.border_l = bl;
    ns.border_t = bt;
    ns.border_r = br;
    ns.border_b = bb;
    ns.uv_inner_min = {uv0.x + (bl / fw), uv0.y + (bt / fh)};
    ns.uv_inner_max = {uv1.x - (br / fw), uv1.y - (bb / fh)};
    return ns;
}

core::Rect ComputeFittedRect(const core::Rect& bounds, int src_w, int src_h, ImageFit fit) noexcept
{
    if (bounds.Empty() || src_w <= 0 || src_h <= 0 || fit == ImageFit::Stretch ||
        fit == ImageFit::Tile)
    {
        return bounds;
    }
    const float bw = bounds.W();
    const float bh = bounds.H();
    constexpr float kHalf = 0.5F;
    const auto sw = static_cast<float>(src_w);
    const auto sh = static_cast<float>(src_h);
    const float scale =
        fit == ImageFit::Contain ? std::min(bw / sw, bh / sh) : std::max(bw / sw, bh / sh);
    const float dw = sw * scale;
    const float dh = sh * scale;
    const float cx = (bounds.x0 + bounds.x1) * kHalf;
    const float cy = (bounds.y0 + bounds.y1) * kHalf;
    return {cx - (dw * kHalf), cy - (dh * kHalf), cx + (dw * kHalf), cy + (dh * kHalf)};
}

struct UITextureBank::Impl
{
    struct Entry
    {
        SpriteSpec spec{};
        std::size_t bytes = 0U;
        bool owned = false;
    };

    struct StringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
    };

    static void DestroyEntryIfOwned(ui::Backend* backend, Entry& entry) noexcept
    {
        if (entry.owned && backend != nullptr && entry.spec.texture != ui::kInvalidTexture)
        {
            backend->DestroyTexture(entry.spec.texture);
            entry.spec.texture = ui::kInvalidTexture;
        }
    }

    bool StoreEntry(ui::Backend* backend, std::string_view name, Entry entry)
    {
        if (name.empty())
        {
            DestroyEntryIfOwned(backend, entry);
            return false;
        }
        if (auto it = entries.find(name); it != entries.end())
        {
            total_bytes -= std::min(total_bytes, it->second.bytes);
            DestroyEntryIfOwned(backend, it->second);
            total_bytes += entry.bytes;
            it->second = entry;
        }
        else
        {
            total_bytes += entry.bytes;
            entries.emplace(std::string(name), entry);
        }
        ++revision;
        return true;
    }

    std::unordered_map<std::string, Entry, StringHash, std::equal_to<>> entries;
    std::size_t total_bytes = 0U;
    std::uint64_t revision = 1U;
};

UITextureBank::UITextureBank() noexcept = default;

UITextureBank::~UITextureBank() = default;
UITextureBank::UITextureBank(UITextureBank&&) noexcept = default;
UITextureBank& UITextureBank::operator=(UITextureBank&&) noexcept = default;

UITextureBank::Impl& UITextureBank::EnsureImpl()
{
    if (m_impl == nullptr)
    {
        m_impl = std::make_unique<Impl>();
    }
    return *m_impl;
}

std::uint64_t UITextureBank::Revision() const noexcept
{
    return m_impl != nullptr ? m_impl->revision : 1U;
}

std::size_t UITextureBank::Count() const noexcept
{
    return m_impl != nullptr ? m_impl->entries.size() : 0U;
}

std::size_t UITextureBank::TotalGPUBytes() const noexcept
{
    return m_impl != nullptr ? m_impl->total_bytes : 0U;
}

bool UITextureBank::RegisterRgba(ui::Backend* backend, std::string_view name, int width, int height,
                                 std::span<const std::uint8_t> rgba, SpriteFilter filter,
                                 std::optional<BorderInsets> nine_slice_px)
{
    std::size_t expected_bytes = 0U;
    if (backend == nullptr || name.empty() ||
        !ValidateRgbaSize(width, height, rgba.size(), expected_bytes))
    {
        return false;
    }
    const ui::TextureHandle handle =
        backend->CreateTextureRgba8(width, height, rgba, ToBackendFilter(filter));
    if (handle == ui::kInvalidTexture)
    {
        return false;
    }
    SpriteSpec spec{};
    spec.texture = handle;
    spec.uv0 = {0.0F, 0.0F};
    spec.uv1 = {1.0F, 1.0F};
    spec.filter = filter;
    spec.width = width;
    spec.height = height;
    if (nine_slice_px.has_value() && ValidBorders(*nine_slice_px))
    {
        spec.nine_slice =
            MakeNineSliceFromPixels(width, height, spec.uv0, spec.uv1, *nine_slice_px);
        spec.has_nine_slice = true;
    }
    return EnsureImpl().StoreEntry(
        backend, name, Impl::Entry{.spec = spec, .bytes = expected_bytes, .owned = true});
}

bool UITextureBank::RegisterEncoded(ui::Backend* backend, std::string_view name,
                                    std::span<const std::uint8_t> encoded, SpriteFilter filter,
                                    std::optional<BorderInsets> nine_slice_px)
{
    if (backend == nullptr || name.empty() || encoded.empty())
    {
        return false;
    }
    const auto decoded = platform::media::DecodeRgba(encoded);
    if (!decoded.has_value())
    {
        return false;
    }
    return RegisterRgba(backend, name, decoded->width, decoded->height, decoded->rgba, filter,
                        nine_slice_px);
}

bool UITextureBank::LoadFile(ui::Backend* backend, std::string_view name,
                             const std::filesystem::path& path, SpriteFilter filter,
                             std::optional<BorderInsets> nine_slice_px)
{
    if (backend == nullptr || name.empty() || path.empty())
    {
        return false;
    }
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes.has_value())
    {
        return false;
    }
    return RegisterEncoded(backend, name, *bytes, filter, nine_slice_px);
}

bool UITextureBank::RegisterSkinRegion(std::string_view name, const ui::SkinAtlas& atlas,
                                       const runtime::SkinUvRect& region, SpriteFilter filter,
                                       std::optional<BorderInsets> nine_slice_px)
{
    if (name.empty() || !atlas.Loaded() || !region.Valid())
    {
        return false;
    }
    const core::Vec2 uv0{region.u0, region.v0};
    const core::Vec2 uv1{region.u1, region.v1};
    if (!ValidateUvRect(uv0, uv1))
    {
        return false;
    }
    SpriteSpec spec{};
    spec.texture = atlas.Texture();
    spec.uv0 = uv0;
    spec.uv1 = uv1;
    spec.filter = filter;
    spec.width = std::max(1, static_cast<int>(region.width));
    spec.height = std::max(1, static_cast<int>(region.height));
    if (nine_slice_px.has_value() && ValidBorders(*nine_slice_px))
    {
        const float du = uv1.x - uv0.x;
        const float dv = uv1.y - uv0.y;
        const int atlas_w =
            du > core::kEpsilon<float>
                ? std::max(spec.width,
                           static_cast<int>(std::lround(static_cast<float>(spec.width) / du)))
                : spec.width;
        const int atlas_h =
            dv > core::kEpsilon<float>
                ? std::max(spec.height,
                           static_cast<int>(std::lround(static_cast<float>(spec.height) / dv)))
                : spec.height;
        spec.nine_slice = MakeNineSliceFromPixels(atlas_w, atlas_h, uv0, uv1, *nine_slice_px);
        spec.has_nine_slice = true;
    }
    return EnsureImpl().StoreEntry(nullptr, name,
                                   Impl::Entry{.spec = spec, .bytes = 0U, .owned = false});
}

bool UITextureBank::RegisterExternal(std::string_view name, const SpriteSpec& spec)
{
    if (name.empty() || !spec.Valid())
    {
        return false;
    }
    return EnsureImpl().StoreEntry(nullptr, name,
                                   Impl::Entry{.spec = spec, .bytes = 0U, .owned = false});
}

const SpriteSpec* UITextureBank::Find(std::string_view name) const noexcept
{
    if (m_impl == nullptr || name.empty())
    {
        return nullptr;
    }
    const auto it = m_impl->entries.find(name);
    if (it == m_impl->entries.end() || !it->second.spec.Valid())
    {
        return nullptr;
    }
    return &it->second.spec;
}

bool UITextureBank::Remove(ui::Backend* backend, std::string_view name)
{
    if (m_impl == nullptr)
    {
        return false;
    }
    const auto it = m_impl->entries.find(name);
    if (it == m_impl->entries.end())
    {
        return false;
    }
    m_impl->total_bytes -= std::min(m_impl->total_bytes, it->second.bytes);
    Impl::DestroyEntryIfOwned(backend, it->second);
    m_impl->entries.erase(it);
    ++m_impl->revision;
    return true;
}

void UITextureBank::ReleaseAll(ui::Backend* backend)
{
    if (m_impl == nullptr || m_impl->entries.empty())
    {
        return;
    }
    for (auto& [key, entry] : m_impl->entries)
    {
        (void)key;
        Impl::DestroyEntryIfOwned(backend, entry);
    }
    m_impl->entries.clear();
    m_impl->total_bytes = 0U;
    ++m_impl->revision;
}

bool UITextureBank::DrawSprite(const ui::Canvas& canvas, std::string_view name,
                               const core::Rect& dst, ImageFit fit, ui::Color32 tint) const
{
    const SpriteSpec* spec = Find(name);
    if (spec == nullptr || dst.Empty())
    {
        return false;
    }
    const ui::Color32 final_tint = MultiplyTint(spec->tint, tint);
    if (fit == ImageFit::Tile)
    {
        canvas.DrawTiled(spec->texture, dst, spec->uv0, spec->uv1,
                         {static_cast<float>(spec->width), static_cast<float>(spec->height)},
                         final_tint);
        return true;
    }
    const core::Rect fitted = ComputeFittedRect(dst, spec->width, spec->height, fit);
    if (fit == ImageFit::Cover)
    {
        canvas.PushClipRect(dst, true);
        canvas.Image(spec->texture, fitted, spec->uv0, spec->uv1, final_tint);
        canvas.PopClipRect();
        return true;
    }
    canvas.Image(spec->texture, fitted, spec->uv0, spec->uv1, final_tint);
    return true;
}

bool UITextureBank::DrawNineSliceSprite(const ui::Canvas& canvas, std::string_view name,
                                        const core::Rect& dst, ui::Color32 tint) const
{
    const SpriteSpec* spec = Find(name);
    if (spec == nullptr || !spec->has_nine_slice || dst.Empty())
    {
        return false;
    }
    const ui::Color32 final_tint = MultiplyTint(spec->tint, tint);
    canvas.DrawNineSlice(spec->texture, dst, spec->nine_slice, final_tint);
    return true;
}

} // namespace ui
