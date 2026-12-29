#pragma once

#include "engine/settings/ui_settings.h"
#include "engine/ui/provider/overlay_stack.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/theme.h"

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

inline constexpr std::string_view kThemeTokensRcssPath = "ui/theme_tokens.rcss";
inline constexpr std::string_view kConfirmModalRcssPath = "ui/confirm_modal.rcss";
inline constexpr std::string_view kConfirmModalRmlPath = "ui/confirm_modal.rml";

enum class OverlayProviderKind : std::uint8_t
{
    NativeCanvas = 0U,
    RmlUi = 1U,
};

enum class OverlayRenderAuthority : std::uint8_t
{
    GameNativeOnly = 0U,
    RmlUiExclusive = 1U,
};

struct OverlayReplacementGate
{
    OverlayRenderAuthority authority = OverlayRenderAuthority::GameNativeOnly;
    std::uint32_t replaced_screen_mask = 0U;
    bool native_draw_suppressed = false;
    bool game_state_bound = false;
    bool vanilla_mode = false;

    [[nodiscard]] constexpr bool AllowsRmlUiRender(UILayoutStyle layout_style) const noexcept
    {
        return !vanilla_mode && authority == OverlayRenderAuthority::RmlUiExclusive &&
               layout_style != UILayoutStyle::Classic && replaced_screen_mask != 0U &&
               native_draw_suppressed && game_state_bound;
    }
};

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
    std::uint64_t revision = 0U;
    std::vector<std::uint8_t> rgba; // Premultiplied RGBA8 texels.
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

struct OverlayStyleBinding
{
    UILayoutStyle layout_style = UILayoutStyle::Modern;
    UIThemeStyle theme_style = UIThemeStyle::MidnightSlate;
    UIMotionFeel motion_feel = UIMotionFeel::Crisp;
    bool flash_reduction = false;
    UITheme theme{};
    UILayoutSpec layout{};
    OverlayResolutionSpec resolution{};
    Rect safe_panel{};
    std::string layout_class;
    std::string theme_class;
    std::string motion_class;
    std::string body_classes;
};

[[nodiscard]] OverlayResolutionSpec ResolveOverlayResolution(const UIFrame& frame) noexcept;
[[nodiscard]] bool RefreshOverlayBindingForFrame(OverlayStyleBinding& binding,
                                                 const UIFrame& frame) noexcept;
[[nodiscard]] OverlayStyleBinding BuildOverlayStyleBinding(const runtime::UISettings& settings,
                                                           const UIFrame& frame);
[[nodiscard]] std::string BuildThemeTokensRcss(const OverlayStyleBinding& binding);
[[nodiscard]] std::string_view BuiltinConfirmModalRml() noexcept;
[[nodiscard]] std::string_view BuiltinConfirmModalRcss() noexcept;

class OverlayTextureCache
{
public:
    void Clear(Backend& backend) noexcept;
    [[nodiscard]] TextureHandle Resolve(Backend& backend, const OverlayTexture& tex);
    void PruneMissing(Backend& backend, const OverlayFrameOutput& frame) noexcept;

private:
    struct Entry
    {
        std::uint64_t overlay_id = 0U;
        std::uint64_t revision = 0U;
        TextureHandle handle = kInvalidTexture;
    };

    std::vector<Entry> m_entries;
};

class IOverlayHost
{
public:
    virtual ~IOverlayHost() = default;

    virtual void SetFileLoader(OverlayFileLoader loader) noexcept = 0;

    virtual void SetTextureBridge(GameUiTextureBridge* bridge) noexcept { (void)bridge; }

    virtual void SetReplacementGate(OverlayReplacementGate gate) noexcept { (void)gate; }

    virtual void ClearReplacementGate() noexcept {}

    virtual void SetVanillaMode(bool enabled) noexcept { (void)enabled; }

    [[nodiscard]] virtual bool IsVanillaMode() const noexcept { return false; }

    [[nodiscard]] virtual bool Initialize(std::int32_t viewport_width, std::int32_t viewport_height,
                                          std::string_view context_name = "main") = 0;
    virtual void Shutdown() noexcept = 0;
    [[nodiscard]] virtual bool IsInitialized() const noexcept = 0;

    virtual void Resize(std::int32_t viewport_width, std::int32_t viewport_height) = 0;
    virtual void SetDensityIndependentPixelRatio(float dp_ratio) = 0;
    [[nodiscard]] virtual float DensityIndependentPixelRatio() const noexcept = 0;
    virtual void AdvanceClock(double dt_seconds) noexcept = 0;
    virtual void MarkContentDirty() noexcept = 0;
    [[nodiscard]] virtual std::uint64_t ContentGeneration() const noexcept = 0;

    [[nodiscard]] virtual bool LoadFontFace(std::string_view font_path,
                                            bool fallback_face = false) = 0;
    [[nodiscard]] virtual bool LoadFontMemory(std::span<const std::uint8_t> bytes,
                                              std::string_view family, bool bold = false,
                                              bool fallback_face = false) = 0;
    [[nodiscard]] virtual bool LoadEmbeddedModernFonts() = 0;
    [[nodiscard]] virtual bool LoadDocument(std::string_view document_path) = 0;
    [[nodiscard]] virtual bool LoadDocumentFromMemory(std::string_view document_markup) = 0;
    virtual void UnloadAllDocuments() = 0;

    virtual void ApplyStyleBinding(const OverlayStyleBinding& binding) = 0;
    [[nodiscard]] virtual std::string ActiveBodyClasses() const = 0;

    [[nodiscard]] virtual std::int32_t MeasureTextWidth(std::string_view text,
                                                        std::int32_t font_size_px = 16) const = 0;
    virtual void UpdateAndRender(OverlayFrameOutput& out_frame) = 0;
};

class IUIOverlayProvider
{
public:
    virtual ~IUIOverlayProvider() = default;

    [[nodiscard]] virtual OverlayProviderKind Kind() const noexcept = 0;
    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;
    [[nodiscard]] virtual bool IsAvailable() const noexcept = 0;

    virtual void SetFileLoader(OverlayFileLoader loader) noexcept = 0;

    virtual void SetTextureBridge(GameUiTextureBridge* bridge) noexcept { (void)bridge; }

    virtual void SetReplacementGate(OverlayReplacementGate gate) noexcept { (void)gate; }

    virtual void ClearReplacementGate() noexcept {}

    virtual void SetVanillaMode(bool enabled) noexcept { (void)enabled; }

    [[nodiscard]] virtual bool IsVanillaMode() const noexcept { return false; }

    [[nodiscard]] virtual bool Initialize(const UIFrame& frame) = 0;
    virtual void Shutdown() noexcept = 0;
    [[nodiscard]] virtual bool IsInitialized() const noexcept = 0;

    virtual void ApplySettings(const runtime::UISettings& settings, const UIFrame& frame) = 0;
    [[nodiscard]] virtual const OverlayStyleBinding& StyleBinding() const noexcept = 0;

    [[nodiscard]] virtual bool LoadDocument(std::string_view document_path) = 0;
    [[nodiscard]] virtual bool LoadDocumentFromMemory(std::string_view document_markup) = 0;
    virtual void UnloadAllDocuments() = 0;
    virtual void AdvanceClock(double dt_seconds) noexcept = 0;
    virtual void Render(Backend& backend, const UIFrame& frame, bool has_focus = true) = 0;

    [[nodiscard]] virtual OverlayStack& Stack() noexcept = 0;
    [[nodiscard]] virtual const OverlayStack& Stack() const noexcept = 0;
    [[nodiscard]] virtual const OverlayFrameOutput& LastFrame() const noexcept = 0;
};

class NativeCanvasOverlayProvider final : public IUIOverlayProvider
{
public:
    NativeCanvasOverlayProvider();
    ~NativeCanvasOverlayProvider() override = default;

    [[nodiscard]] OverlayProviderKind Kind() const noexcept override
    {
        return OverlayProviderKind::NativeCanvas;
    }

    [[nodiscard]] std::string_view Name() const noexcept override { return "native-canvas"; }

    [[nodiscard]] bool IsAvailable() const noexcept override { return true; }

    void SetFileLoader(OverlayFileLoader loader) noexcept override;
    void SetReplacementGate(OverlayReplacementGate gate) noexcept override;
    void ClearReplacementGate() noexcept override;
    void SetVanillaMode(bool enabled) noexcept override;

    [[nodiscard]] bool IsVanillaMode() const noexcept override { return m_vanilla_mode; }

    [[nodiscard]] bool Initialize(const UIFrame& frame) override;
    void Shutdown() noexcept override;

    [[nodiscard]] bool IsInitialized() const noexcept override { return m_initialized; }

    void ApplySettings(const runtime::UISettings& settings, const UIFrame& frame) override;

    [[nodiscard]] const OverlayStyleBinding& StyleBinding() const noexcept override
    {
        return m_binding;
    }

    [[nodiscard]] bool LoadDocument(std::string_view document_path) override;
    [[nodiscard]] bool LoadDocumentFromMemory(std::string_view document_markup) override;
    void UnloadAllDocuments() override;
    void AdvanceClock(double dt_seconds) noexcept override;
    void Render(Backend& backend, const UIFrame& frame, bool has_focus = true) override;

    [[nodiscard]] OverlayStack& Stack() noexcept override { return m_stack; }

    [[nodiscard]] const OverlayStack& Stack() const noexcept override { return m_stack; }

    [[nodiscard]] const OverlayFrameOutput& LastFrame() const noexcept override
    {
        return m_last_frame;
    }

    [[nodiscard]] std::size_t LoadedDocumentCount() const noexcept { return m_documents.size(); }

private:
    OverlayFileLoader m_loader{};
    OverlayReplacementGate m_replacement_gate{};
    bool m_replacement_gate_active = false;
    bool m_vanilla_mode = false;
    OverlayStyleBinding m_binding{};
    OverlayStack m_stack{};
    OverlayFrameOutput m_last_frame{};
    std::vector<std::string> m_documents;
    double m_elapsed = 0.0;
    bool m_initialized = false;
};

[[nodiscard]] bool IsRmlUiOverlayAvailable() noexcept;
[[nodiscard]] std::uint64_t ActiveRmlUiHostCount() noexcept;
[[nodiscard]] std::unique_ptr<IOverlayHost> CreateRmlUiOverlayHost();
[[nodiscard]] std::unique_ptr<IUIOverlayProvider> CreateOverlayProvider(bool prefer_rmlui = true);

void EmitOverlayFrameToBackend(const OverlayFrameOutput& overlay_frame, Backend& backend,
                               OverlayTextureCache& tex_cache, std::int32_t platform_width,
                               std::int32_t platform_height, float dp_ratio = 1.0F);

bool EmitOverlayFrame(IOverlayHost& host, OverlayFrameOutput& cache, Backend& backend,
                      OverlayTextureCache& tex_cache, std::int32_t platform_width,
                      std::int32_t platform_height, float dp_ratio, bool has_focus);

} // namespace ui
