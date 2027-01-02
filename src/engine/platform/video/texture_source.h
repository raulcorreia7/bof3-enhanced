#pragma once
#include "compat/psx/gpu/video.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
struct SpellRecipe;
}

namespace platform::gfx
{

// One notification for all images requested while resolving a material.
struct TextureUpdate
{
    explicit TextureUpdate(const std::shared_ptr<std::atomic_bool>& replay) : paused_replay(replay)
    {
    }

    // Resolve owns the first count so an early worker cannot publish a partial set.
    std::atomic_uint pending{1U};
    std::atomic_bool published{false};
    std::shared_ptr<std::atomic_bool> paused_replay;

    void Complete(bool available) noexcept
    {
        if (available)
        {
            published.store(true, std::memory_order_relaxed);
        }
        if (pending.fetch_sub(1U, std::memory_order_acq_rel) == 1U &&
            published.load(std::memory_order_relaxed))
        {
            paused_replay->store(true, std::memory_order_release);
        }
    }
};

using PendingTextureUpdate = std::shared_ptr<const TextureUpdate>;

struct TextureSourceInfo
{
    int page_x = 0;
    int page_y = 0;
    int bpp = 0;
    std::uint16_t clut = 0;
    // When true on return, alpha bits 0..6 carry emission and bit 7 retains PS1 STP.
    bool* authored_brightmap = nullptr;
    // Some lists use one generic tile for many records. Zero selects the ordinary render key.
    std::uint16_t item_key = 0;
    // Raw VRAM texel hash (CLUT-independent) for animated palette companion lookup.
    std::uint64_t raw_vram_hash = 0;
    std::vector<std::uint32_t>* normal_rgba = nullptr;
    std::vector<std::uint32_t>* orm_rgba = nullptr;
    bool* has_normal = nullptr;
    bool* has_orm = nullptr;
    bool* companion_only = nullptr;
    PendingTextureUpdate* pending = nullptr;
    std::span<const std::uint8_t> indices{};
    std::span<const std::uint32_t> palette{};
    std::uint16_t area = 0;
    std::string_view surface{};
    int width = 0;
    int height = 0;
    std::uint64_t rgba_hash = 0;
};

struct SpriteExtensionImage
{
    int width = 0;
    int height = 0;
    int scale = 0; // 4 when file_4x is selected, 1 when file_1x is selected
    std::vector<std::uint32_t> rgba;
};

// Only live world submissions carry the original ability and loaded module IDs.
// Neither the spell name nor a module's filename suffix identifies its ability.
struct SpellSource
{
    std::uint64_t revision = 0;
    std::uint16_t area = 0;
    std::uint16_t ability = 0;
    std::uint16_t module = 0;
    bool pal = false;
    bool battle = false;
};

// Selected once at mount. The renderer consults these flags for every submitted cell.
struct TextureSourceFeatures
{
    bool painted = true;
    bool indexed = false;
    bool scoped = false;
    bool spells = false;
};

class ITextureSource
{
protected:
    TextureSourceFeatures m_features;

public:
    [[nodiscard]] const TextureSourceFeatures& Features() const noexcept { return m_features; }

    virtual ~ITextureSource() = default;

    [[nodiscard]] virtual psx::SpriteOffset SpriteOffsetFor(const void* /*packet*/) const noexcept
    {
        return {};
    }

    [[nodiscard]] virtual bool HasItemIcons() const noexcept { return false; }

    // Cell replacements and dump keys use the original VRAM rectangles.
    [[nodiscard]] virtual bool NeedsCellTextures() const noexcept { return true; }

    [[nodiscard]] virtual bool MayOverrideSize(int, int) const noexcept
    {
        return NeedsCellTextures();
    }

    [[nodiscard]] virtual bool MatchesMaterial(const TextureSourceInfo&) const noexcept
    {
        return NeedsCellTextures();
    }

    [[nodiscard]] virtual bool Resolve(int width, int height, const TextureSourceInfo& info,
                                       std::span<const std::uint32_t> original,
                                       std::span<std::uint32_t> output) = 0;

    [[nodiscard]] virtual bool ConsumePausedReplay() noexcept { return false; }

    [[nodiscard]] virtual bool SetModPacks(std::span<const std::filesystem::path> /*packs*/)
    {
        return false;
    }

    [[nodiscard]] virtual bool Reload() { return false; }

    [[nodiscard]] virtual std::shared_ptr<const runtime::SpellRecipe>
    Spell(std::uint16_t /*ability*/, std::uint16_t /*module*/) const noexcept
    {
        return {};
    }

    [[nodiscard]] virtual std::uint64_t SpriteExtensionRevision() const noexcept { return 0U; }

    [[nodiscard]] virtual std::size_t
    MatchSpriteExtensions(std::uint16_t /*area*/, std::span<const std::uint8_t> /*active_cells*/,
                          std::size_t /*origin_index*/, std::span<psx::SpriteExtensionTile> /*out*/,
                          std::uint8_t* covered_sides = nullptr) const noexcept
    {
        if (covered_sides != nullptr)
        {
            *covered_sides = 0U;
        }
        return 0U;
    }

    [[nodiscard]] virtual psx::SpriteComposition
    ComposeSprite(const psx::SpriteState&, const psx::SpriteCell&) const noexcept
    {
        return {};
    }

    [[nodiscard]] virtual std::optional<SpriteExtensionImage>
    DecodeSpriteExtension(std::uint32_t /*id*/, bool /*prefer_4x*/) const
    {
        return std::nullopt;
    }
};

inline constexpr unsigned kTpagePageMask = 0x019FU;

[[nodiscard]] inline bool HasOverridePage(std::uint32_t pages, unsigned tpage) noexcept
{
    const auto page = tpage & kTpagePageMask;
    return page < 32U && (pages & (1U << page)) != 0U;
}

void SetPageOverrides(std::vector<psx::TextureOverride> layers);
void SetTextureSource(std::unique_ptr<ITextureSource> source);
void SetTextureModPacks(std::span<const std::filesystem::path> packs);
[[nodiscard]] SpellSource CurrentSpellSource() noexcept;
[[nodiscard]] std::shared_ptr<const runtime::SpellRecipe>
ActiveSpellRecipe(std::uint16_t ability, std::uint16_t module) noexcept;

} // namespace platform::gfx
