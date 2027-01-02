#pragma once

#include "engine/core/enhancement_policy.h"
#include "engine/ui/provider/overlay_stack.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

class GameUiTextureBridge;
class Localization;

inline constexpr std::string_view kOverlaySkinRcssPath = "ui/overlay_skin.rcss";
inline constexpr std::string_view kConfirmModalRmlPath = "ui/confirm_modal.rml";
inline constexpr std::string_view kSettingsOverlayRmlPath = "ui/settings_overlay.rml";

struct OverlayVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint8_t r = 255U;
    std::uint8_t g = 255U;
    std::uint8_t b = 255U;
    std::uint8_t a = 255U;
};

struct OverlayScissorRect
{
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    bool enabled = false;
};

struct OverlayTexture
{
    std::uint64_t id = 0U;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint64_t revision = 1U;
    bool repeat = false;
    bool pixel_art = false;
    std::vector<std::uint8_t> rgba{}; // Premultiplied RGBA8 texels (owned fallback for fixtures).
    std::shared_ptr<const std::vector<std::uint8_t>> shared_rgba{};

    [[nodiscard]] std::span<const std::uint8_t> RgbaBytes() const noexcept
    {
        if (shared_rgba != nullptr)
        {
            return *shared_rgba;
        }
        return rgba;
    }
};

struct OverlayDrawCommand
{
    std::uint64_t geometry_id = 0U;
    std::uint64_t texture_id = 0U;
    float translate_x = 0.0F;
    float translate_y = 0.0F;
    OverlayScissorRect scissor{};
    std::size_t vertex_offset = 0U;
    std::size_t vertex_count = 0U;
    std::size_t index_offset = 0U;
    std::size_t index_count = 0U;
};

struct OverlayFrameOutput
{
    std::vector<OverlayVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<OverlayDrawCommand> commands;
    std::vector<OverlayTexture> textures;
    std::uint64_t compiled_geometry_count = 0U;
    std::uint64_t active_texture_count = 0U;
    std::int32_t cached_viewport_width = 0;
    std::int32_t cached_viewport_height = 0;
    float cached_dp_ratio = 1.0F;
    std::uint64_t cached_content_generation = 0U;
    bool cached_has_focus = true;
    bool valid = false;

    void ClearFrame() noexcept
    {
        vertices.clear();
        indices.clear();
        commands.clear();
        textures.clear();
        valid = false;
    }

    void InvalidateCache() noexcept { valid = false; }

    [[nodiscard]] bool IsCacheValidFor(std::int32_t viewport_width, std::int32_t viewport_height,
                                       float dp_ratio, bool has_focus,
                                       std::uint64_t content_generation) const noexcept
    {
        const float dp_delta = cached_dp_ratio >= dp_ratio ? (cached_dp_ratio - dp_ratio)
                                                           : (dp_ratio - cached_dp_ratio);
        return valid && cached_viewport_width == viewport_width &&
               cached_viewport_height == viewport_height && dp_delta <= 1e-4F &&
               cached_has_focus == has_focus && cached_content_generation == content_generation;
    }

    [[nodiscard]] const OverlayTexture* FindTexture(std::uint64_t texture_id) const noexcept
    {
        for (const OverlayTexture& tex : textures)
        {
            if (tex.id == texture_id)
            {
                return &tex;
            }
        }
        return nullptr;
    }
};

struct OverlayFileLoader
{
    void* ctx = nullptr;
    bool (*read)(void* ctx, std::string_view path, std::string& out_bytes) = nullptr;
};

// Strict 3-tier resolution independence: maps client_res (UI logical dp) and platform_res
// (physical swapchain px) without ever reading game_res (frame.game / internal_res).
struct OverlayResolutionSpec
{
    std::int32_t platform_width = 1;
    std::int32_t platform_height = 1;
    float client_width = 1.0F;
    float client_height = 1.0F;
    float dp_ratio = 1.0F;
};

struct OverlaySettingsTabItem
{
    std::string id;
    std::string label;
    std::string icon_class;
    bool active = false;
    bool focused = false;
    bool hovered = false;
    Rect bounds{};
};

struct OverlaySettingsRowItem
{
    std::string label;
    std::string value_text;
    std::string badge_text;
    float slider_fraction = -1.0F;
    bool is_header = false;
    bool is_link = false;
    bool is_expander = false;
    bool expanded = false;
    bool is_value = false;
    bool focused = false;
    bool editing = false;
    bool enabled = true;
    bool show_arrows = false;
    std::uint8_t indent = 0U;
    Rect bounds{};
    Rect label_box{};
    Rect value{};
    Rect track{};
};

struct OverlaySettingsViewState
{
    std::string title;
    std::string help_text;
    std::string breadcrumb;
    std::string footer_text;
    std::vector<OverlaySettingsTabItem> tabs;
    std::vector<OverlaySettingsRowItem> rows;
    Rect help_bar_rect{};
    Rect rail_rect{};
    Rect list_frame_rect{};
    Rect footer_rect{};
    float font = 0.0F;
    Rect row_area{};
    Rect breadcrumb_rect{};
    Rect scrollbar_rect{};
    Rect dialog_rect{};
    std::array<Rect, 2> dialog_buttons{};
    float scroll_fraction = 0.0F;
    float visible_fraction = 1.0F;
    bool show_scrollbar = false;
    bool touch = false;
    bool in_subpage = false;
    bool in_tabs = false;
    bool dialog_open = false;
    std::string dialog_title;
    std::string dialog_body;
    std::string dialog_cancel_label;
    std::string dialog_confirm_label;
    int dialog_focused_btn = 0;
    float opacity = 1.0F;
};

[[nodiscard]] OverlayResolutionSpec ResolveOverlayResolution(const UIFrame& frame) noexcept;
[[nodiscard]] std::string_view BuiltinOverlaySkinRcss() noexcept;
[[nodiscard]] std::string_view BuiltinConfirmModalRml() noexcept;
[[nodiscard]] std::string_view BuiltinSettingsOverlayRml() noexcept;

class OverlayTextureCache
{
public:
    void Clear(Backend& backend) noexcept;
    [[nodiscard]] TextureHandle Resolve(Backend& backend, const OverlayTexture& tex);
    void PruneMissing(Backend& backend, const OverlayFrameOutput& frame) noexcept;

    [[nodiscard]] std::vector<std::pair<std::uint64_t, TextureHandle>>& ResolvedScratch() noexcept
    {
        return m_resolved_scratch;
    }

    [[nodiscard]] std::vector<DrawVertex>& VertexScratch() noexcept { return m_vertex_scratch; }

private:
    struct Entry
    {
        std::uint64_t overlay_id = 0U;
        std::uint64_t revision = 0U;
        TextureHandle handle = kInvalidTexture;
    };

    std::vector<Entry> m_entries;
    std::vector<std::pair<std::uint64_t, TextureHandle>> m_resolved_scratch;
    std::vector<DrawVertex> m_vertex_scratch;
};

// Single concrete overlay host: backed by RmlUi when UI_HAS_RMLUI=1, with a minimal Canvas
// fallback when UI_HAS_RMLUI=0. Enforces the single explicit `vanilla_mode || !active`
// zero-pixel bypass invariant and dirty-generation geometry caching.
class OverlayHost
{
public:
    OverlayHost();
    ~OverlayHost();

    OverlayHost(const OverlayHost&) = delete;
    OverlayHost& operator=(const OverlayHost&) = delete;

    void SetFileLoader(OverlayFileLoader loader) noexcept;
    void SetTextureBridge(GameUiTextureBridge* bridge) noexcept;
    void SetLocalization(const Localization* localization) noexcept;
    void SetPolicy(core::EnhancementPolicy policy) noexcept;
    [[nodiscard]] core::EnhancementPolicy Policy() const noexcept;
    void SetVanillaMode(bool enabled) noexcept;
    [[nodiscard]] bool IsVanillaMode() const noexcept;
    void SetActive(bool active) noexcept;
    [[nodiscard]] bool IsActive() const noexcept;

    [[nodiscard]] bool Initialize(const UIFrame& frame, std::string_view context_name = "overlay");
    void Shutdown() noexcept;
    [[nodiscard]] bool IsInitialized() const noexcept;

    [[nodiscard]] bool LoadFontFace(std::string_view font_path, bool fallback_face = false);
    [[nodiscard]] bool LoadFontMemory(std::span<const std::uint8_t> bytes, std::string_view family,
                                      bool bold = false, bool fallback_face = false);
    [[nodiscard]] bool LoadBitmapFontHex(std::string_view hex_data);
    [[nodiscard]] std::int32_t MeasureTextWidth(std::string_view text,
                                                std::int32_t font_size_px = 16) const;

    [[nodiscard]] bool LoadDocument(std::string_view document_path);
    [[nodiscard]] bool LoadDocumentFromMemory(std::string_view document_markup);
    void UnloadAllDocuments();

    void AdvanceClock(double dt_seconds) noexcept;
    void MarkContentDirty() noexcept;
    void SyncSettingsOverlay(const OverlaySettingsViewState& state);

    // Returns true on cache hit (no RmlUi Update/Render needed), false when freshly rendered or
    // bypassed.
    bool Render(Backend& backend, const UIFrame& frame, bool has_focus = true);

    [[nodiscard]] OverlayStack& Stack() noexcept;
    [[nodiscard]] const OverlayStack& Stack() const noexcept;
    [[nodiscard]] const OverlayFrameOutput& LastFrame() const noexcept;
    [[nodiscard]] const OverlayResolutionSpec& Resolution() const noexcept;
    [[nodiscard]] Rect SafePanel() const noexcept;
    [[nodiscard]] bool IsHandheld() const noexcept;
    [[nodiscard]] std::string ActiveBodyClasses() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] bool IsRmlUiOverlayAvailable() noexcept;
[[nodiscard]] std::uint64_t ActiveRmlUiHostCount() noexcept;

void EmitOverlayFrameToBackend(const OverlayFrameOutput& overlay_frame, Backend& backend,
                               OverlayTextureCache& tex_cache, std::int32_t platform_width,
                               std::int32_t platform_height, float dp_ratio = 1.0F);

} // namespace ui
