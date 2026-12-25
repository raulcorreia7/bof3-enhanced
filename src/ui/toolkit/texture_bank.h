#pragma once

#include "base/math/geometry.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace runtime
{
struct SkinUvRect;
} // namespace runtime

namespace ui
{

class Backend;
class Canvas;
class SkinAtlas;

enum class SpriteFilter : std::uint8_t
{
    Linear = 0,
    Nearest = 1,
    PixelArtAA = 2,
};

enum class ImageFit : std::uint8_t
{
    Stretch = 0,
    Contain = 1,
    Cover = 2,
    Tile = 3,
};

struct BorderInsets
{
    float left = 0.0F;
    float top = 0.0F;
    float right = 0.0F;
    float bottom = 0.0F;

    [[nodiscard]] static constexpr BorderInsets All(float px) noexcept { return {px, px, px, px}; }

    [[nodiscard]] static constexpr BorderInsets XY(float x, float y) noexcept
    {
        return {x, y, x, y};
    }
};

struct SpriteSpec
{
    ui::TextureHandle texture = ui::kInvalidTexture;
    core::Vec2 uv0{0.0F, 0.0F};
    core::Vec2 uv1{1.0F, 1.0F};
    ui::NineSlice nine_slice{};
    bool has_nine_slice = false;
    SpriteFilter filter = SpriteFilter::Linear;
    ui::Color32 tint = ui::kWhite;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool Valid() const noexcept;
};

[[nodiscard]] bool ValidateRgbaSize(int width, int height, std::size_t byte_count,
                                    std::size_t& out_bytes) noexcept;
[[nodiscard]] bool ValidateUvRect(core::Vec2 uv0, core::Vec2 uv1) noexcept;
[[nodiscard]] ui::NineSlice MakeNineSliceFromPixels(int tex_w, int tex_h, core::Vec2 uv0,
                                                    core::Vec2 uv1,
                                                    const BorderInsets& borders) noexcept;
[[nodiscard]] core::Rect ComputeFittedRect(const core::Rect& bounds, int src_w, int src_h,
                                           ImageFit fit) noexcept;

// Owns textures registered through RGBA/encoded/file loaders and tracks non-owning atlas regions.
// Call ReleaseAll(backend) before shutting down the backend.
class UITextureBank
{
public:
    UITextureBank() noexcept;
    ~UITextureBank();

    UITextureBank(const UITextureBank&) = delete;
    UITextureBank& operator=(const UITextureBank&) = delete;
    UITextureBank(UITextureBank&&) noexcept;
    UITextureBank& operator=(UITextureBank&&) noexcept;

    bool RegisterRgba(ui::Backend* backend, std::string_view name, int width, int height,
                      std::span<const std::uint8_t> rgba,
                      SpriteFilter filter = SpriteFilter::Linear,
                      std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterEncoded(ui::Backend* backend, std::string_view name,
                         std::span<const std::uint8_t> encoded,
                         SpriteFilter filter = SpriteFilter::Linear,
                         std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool LoadFile(ui::Backend* backend, std::string_view name, const std::filesystem::path& path,
                  SpriteFilter filter = SpriteFilter::Linear,
                  std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterSkinRegion(std::string_view name, const ui::SkinAtlas& atlas,
                            const runtime::SkinUvRect& region,
                            SpriteFilter filter = SpriteFilter::Nearest,
                            std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterExternal(std::string_view name, const SpriteSpec& spec);

    [[nodiscard]] const SpriteSpec* Find(std::string_view name) const noexcept;
    bool Remove(ui::Backend* backend, std::string_view name);
    void ReleaseAll(ui::Backend* backend);

    [[nodiscard]] std::uint64_t Revision() const noexcept;
    [[nodiscard]] std::size_t Count() const noexcept;
    [[nodiscard]] std::size_t TotalGPUBytes() const noexcept;

    bool DrawSprite(const ui::Canvas& canvas, std::string_view name, const core::Rect& dst,
                    ImageFit fit = ImageFit::Contain, ui::Color32 tint = ui::kWhite) const;

    bool DrawNineSliceSprite(const ui::Canvas& canvas, std::string_view name, const core::Rect& dst,
                             ui::Color32 tint = ui::kWhite) const;

private:
    struct Impl;
    [[nodiscard]] Impl& EnsureImpl();
    std::unique_ptr<Impl> m_impl;
};

static_assert(static_cast<std::uint8_t>(SpriteFilter::Linear) == 0U &&
              static_cast<std::uint8_t>(SpriteFilter::Nearest) == 1U &&
              static_cast<std::uint8_t>(SpriteFilter::PixelArtAA) == 2U);
static_assert(sizeof(SpriteFilter) == 1U);
static_assert(sizeof(ImageFit) == 1U);
static_assert(sizeof(BorderInsets) == 16U);

} // namespace ui
