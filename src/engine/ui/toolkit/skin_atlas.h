#pragma once

#include "engine/ui/toolkit/backend.h"
#include "sdk/runtime/ui_skin.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace platform::audio
{
class IAudioOutput;
} // namespace platform::audio

namespace ui
{

class SkinAtlas
{
public:
    SkinAtlas() = default;
    ~SkinAtlas() = default;

    SkinAtlas(const SkinAtlas&) = delete;
    SkinAtlas& operator=(const SkinAtlas&) = delete;

    bool EnsureLoaded(Backend* backend, runtime::AbiDiscReader disc,
                      const runtime::UISkinProviderApi* provider,
                      const std::filesystem::path& cache_dir,
                      const runtime::SkinImages& images = {});
    static void ApplyImages(runtime::BakedUISkin& skin, runtime::SkinRegionLookup lookup,
                            const runtime::SkinImages& images);
    bool LoadFromBaked(Backend* backend, const runtime::BakedUISkin& baked);
    void Release(Backend* backend);
    void PlaySfx(platform::audio::IAudioOutput* audio, runtime::SkinSfxID id, float gain) const;

    [[nodiscard]] bool Loaded() const noexcept { return m_texture != kInvalidTexture; }

    [[nodiscard]] bool Attempted() const noexcept { return m_attempted; }

    [[nodiscard]] std::size_t AtlasBytes() const noexcept { return m_atlas_bytes; }

    [[nodiscard]] std::size_t SfxBytes() const noexcept { return m_sfx_bytes; }

    [[nodiscard]] std::size_t TotalBytes() const noexcept { return m_atlas_bytes + m_sfx_bytes; }

    [[nodiscard]] TextureHandle Texture() const noexcept { return m_texture; }

    [[nodiscard]] TextureHandle PanelTileTexture() const noexcept { return m_panel_tile_tex; }

    [[nodiscard]] const runtime::SkinNineSlice& Frame() const noexcept { return m_frame; }

    [[nodiscard]] const runtime::SkinWindowFrame& WindowFrame() const noexcept
    {
        return m_window_frame;
    }

    [[nodiscard]] const runtime::SkinUvRect& ScrollbarThumb() const noexcept
    {
        return m_scrollbar_thumb;
    }

    [[nodiscard]] const runtime::SkinUvRect& PanelTile() const noexcept { return m_panel_tile; }

    [[nodiscard]] const std::array<runtime::SkinUvRect, runtime::kSkinWindowStyleCount>&
    PanelTiles() const noexcept
    {
        return m_panel_tiles;
    }

    [[nodiscard]] const runtime::SkinUvRect& Cursor() const noexcept { return m_cursor; }

    [[nodiscard]] const runtime::SkinUvRect& CursorAlt() const noexcept { return m_cursor_alt; }

    [[nodiscard]] const std::array<runtime::SkinUvRect, runtime::kSkinPsButtonCount>&
    PsButtons() const noexcept
    {
        return m_ps_buttons;
    }

    [[nodiscard]] const std::array<runtime::SkinGlyph, runtime::kSkinAsciiCount>&
    FontAscii() const noexcept
    {
        return m_font_ascii;
    }

    [[nodiscard]] const std::array<runtime::SkinUvRect, runtime::kSkinSymbolCount>&
    FontSymbols() const noexcept
    {
        return m_font_symbols;
    }

    [[nodiscard]] const std::array<runtime::SkinUvRect, runtime::kSkinIcon8Count>&
    Icons8() const noexcept
    {
        return m_icons8;
    }

    [[nodiscard]] const std::array<runtime::SkinUvRect, runtime::kSkinIcon16Count>&
    Icons16() const noexcept
    {
        return m_icons16;
    }

    [[nodiscard]] const runtime::BakedUISkin* BakedSkin() const noexcept
    {
        return m_baked_skin.Valid() ? &m_baked_skin : nullptr;
    }

private:
    TextureHandle m_texture = kInvalidTexture;
    TextureHandle m_panel_tile_tex = kInvalidTexture;
    std::size_t m_atlas_bytes = 0U;
    std::size_t m_sfx_bytes = 0U;
    bool m_attempted = false;
    runtime::SkinNineSlice m_frame{};
    runtime::SkinWindowFrame m_window_frame{};
    runtime::SkinUvRect m_scrollbar_thumb{};
    runtime::SkinUvRect m_panel_tile{};
    std::array<runtime::SkinUvRect, runtime::kSkinWindowStyleCount> m_panel_tiles{};
    std::array<std::uint32_t, runtime::kSkinWindowStyleCount> m_panel_borders{};
    runtime::SkinUvRect m_cursor{};
    runtime::SkinUvRect m_cursor_alt{};
    std::array<runtime::SkinUvRect, runtime::kSkinPsButtonCount> m_ps_buttons{};
    std::array<runtime::SkinGlyph, runtime::kSkinAsciiCount> m_font_ascii{};
    std::array<runtime::SkinUvRect, runtime::kSkinSymbolCount> m_font_symbols{};
    std::array<runtime::SkinUvRect, runtime::kSkinIcon8Count> m_icons8{};
    std::array<runtime::SkinUvRect, runtime::kSkinIcon16Count> m_icons16{};
    std::array<runtime::SkinSfxClip, runtime::kSkinSfxCount> m_sfx{};
    runtime::BakedUISkin m_baked_skin{};
};

[[nodiscard]] std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                                  std::uint64_t source_hash);
[[nodiscard]] bool SaveSkinCache(const std::filesystem::path& path,
                                 const runtime::BakedUISkin& skin);
[[nodiscard]] bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                                 runtime::BakedUISkin& out);

}
