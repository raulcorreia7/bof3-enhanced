#pragma once

#include "base/geometry.h"
#include "runtime/ui_skin.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ui
{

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
    engine::ui::TextureHandle texture = engine::ui::kInvalidTexture;
    core::Vec2 uv0{0.0F, 0.0F};
    core::Vec2 uv1{1.0F, 1.0F};
    engine::ui::NineSlice nine_slice{};
    bool has_nine_slice = false;
    SpriteFilter filter = SpriteFilter::Linear;
    engine::ui::Color32 tint = engine::ui::kWhite;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool Valid() const noexcept;
};

[[nodiscard]] bool ValidateRgbaSize(int width, int height, std::size_t byte_count,
                                    std::size_t& out_bytes) noexcept;
[[nodiscard]] bool ValidateUvRect(core::Vec2 uv0, core::Vec2 uv1) noexcept;
[[nodiscard]] engine::ui::NineSlice MakeNineSliceFromPixels(int tex_w, int tex_h, core::Vec2 uv0,
                                                            core::Vec2 uv1,
                                                            const BorderInsets& borders) noexcept;
[[nodiscard]] core::Rect ComputeFittedRect(const core::Rect& bounds, int src_w, int src_h,
                                           ImageFit fit) noexcept;

// Owns textures registered through RGBA/encoded/file loaders and tracks non-owning atlas regions.
// Call ReleaseAll(backend) before shutting down the backend.
class UITextureBank
{
public:
    UITextureBank() = default;
    ~UITextureBank() = default;

    UITextureBank(const UITextureBank&) = delete;
    UITextureBank& operator=(const UITextureBank&) = delete;
    UITextureBank(UITextureBank&&) noexcept = default;
    UITextureBank& operator=(UITextureBank&&) noexcept = default;

    bool RegisterRgba(engine::ui::Backend* backend, std::string_view name, int width, int height,
                      std::span<const std::uint8_t> rgba,
                      SpriteFilter filter = SpriteFilter::Linear,
                      std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterEncoded(engine::ui::Backend* backend, std::string_view name,
                         std::span<const std::uint8_t> encoded,
                         SpriteFilter filter = SpriteFilter::Linear,
                         std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool LoadFile(engine::ui::Backend* backend, std::string_view name,
                  const std::filesystem::path& path, SpriteFilter filter = SpriteFilter::Linear,
                  std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterSkinRegion(std::string_view name, const engine::ui::SkinAtlas& atlas,
                            const machine::SkinUvRect& region,
                            SpriteFilter filter = SpriteFilter::Nearest,
                            std::optional<BorderInsets> nine_slice_px = std::nullopt);

    bool RegisterExternal(std::string_view name, const SpriteSpec& spec);

    [[nodiscard]] const SpriteSpec* Find(std::string_view name) const noexcept;
    bool Remove(engine::ui::Backend* backend, std::string_view name);
    void ReleaseAll(engine::ui::Backend* backend);

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

    [[nodiscard]] std::size_t Count() const noexcept { return m_entries.size(); }

    [[nodiscard]] std::size_t TotalGpuBytes() const noexcept { return m_total_bytes; }

    bool DrawSprite(const engine::ui::Canvas& canvas, std::string_view name, const core::Rect& dst,
                    ImageFit fit = ImageFit::Contain,
                    engine::ui::Color32 tint = engine::ui::kWhite) const;

    bool DrawNineSliceSprite(const engine::ui::Canvas& canvas, std::string_view name,
                             const core::Rect& dst,
                             engine::ui::Color32 tint = engine::ui::kWhite) const;

private:
    struct Entry
    {
        SpriteSpec spec{};
        std::size_t bytes = 0U;
        bool owned = false;
    };

    static void DestroyEntryIfOwned(engine::ui::Backend* backend, Entry& entry) noexcept;
    bool StoreEntry(engine::ui::Backend* backend, std::string_view name, Entry entry);

    struct StringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
    };

    std::unordered_map<std::string, Entry, StringHash, std::equal_to<>> m_entries;
    std::size_t m_total_bytes = 0U;
    std::uint64_t m_revision = 1U;
};

static_assert(static_cast<std::uint8_t>(SpriteFilter::Linear) == 0U &&
              static_cast<std::uint8_t>(SpriteFilter::Nearest) == 1U &&
              static_cast<std::uint8_t>(SpriteFilter::PixelArtAA) == 2U);
static_assert(sizeof(SpriteFilter) == 1U);
static_assert(sizeof(ImageFit) == 1U);
static_assert(sizeof(BorderInsets) == 16U);

} // namespace ui
