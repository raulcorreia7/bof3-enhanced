#pragma once

#include "compat/psx/gpu/video.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace platform::gfx
{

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
};

class ITextureSource
{
public:
    virtual ~ITextureSource() = default;

    [[nodiscard]] virtual psx::SpriteOffset SpriteOffsetFor(const void* /*packet*/) const noexcept
    {
        return {};
    }

    [[nodiscard]] virtual bool HasItemIcons() const noexcept { return false; }

    [[nodiscard]] virtual bool Resolve(int width, int height, const TextureSourceInfo& info,
                                       std::span<const std::uint32_t> original,
                                       std::span<std::uint32_t> output) = 0;

    [[nodiscard]] virtual bool SetModPacks(std::span<const std::filesystem::path> /*packs*/)
    {
        return false;
    }

    [[nodiscard]] virtual std::optional<std::string> ReadRenderOverridesTOML() const
    {
        return std::nullopt;
    }
};

void SetTextureSource(std::unique_ptr<ITextureSource> source);
void SetTextureModPacks(std::span<const std::filesystem::path> packs);

} // namespace platform::gfx
