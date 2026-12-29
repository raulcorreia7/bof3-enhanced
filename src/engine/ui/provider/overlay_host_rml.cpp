#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_rml_internal.h"
#include "engine/ui/toolkit/font_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace ui
{

#if defined(UI_HAS_RMLUI)

namespace
{

struct RmlGlobalRuntime
{
    std::mutex mutex;
    detail::RmlSystemBackend system{};
    detail::RmlRenderBackend render{};
    detail::RmlFontBackend font{};
    detail::RmlFileBackend files{};
    std::uint64_t active_hosts = 0U;
    std::uint64_t next_context_id = 1U;

    [[nodiscard]] bool AcquireLocked()
    {
        if (active_hosts == 0U)
        {
            Rml::SetSystemInterface(&system);
            Rml::SetRenderInterface(&render);
            Rml::SetFontEngineInterface(&font);
            Rml::SetFileInterface(&files);
            if (!Rml::Initialise())
            {
                Rml::SetFileInterface(nullptr);
                Rml::SetFontEngineInterface(nullptr);
                Rml::SetRenderInterface(nullptr);
                Rml::SetSystemInterface(nullptr);
                return false;
            }
        }
        ++active_hosts;
        return true;
    }

    void ReleaseLocked() noexcept
    {
        if (active_hosts == 0U)
        {
            return;
        }
        --active_hosts;
        if (active_hosts == 0U)
        {
            font.ReleaseFontResources();
            Rml::Shutdown();
            Rml::SetFileInterface(nullptr);
            Rml::SetFontEngineInterface(nullptr);
            Rml::SetRenderInterface(nullptr);
            Rml::SetSystemInterface(nullptr);
            render.Reset();
            font.Reset();
            files.Reset();
            system.Reset();
        }
    }
};

[[nodiscard]] RmlGlobalRuntime& GlobalRmlRuntime() noexcept
{
    static RmlGlobalRuntime runtime{};
    return runtime;
}

class ScopedHostBindings
{
public:
    ScopedHostBindings(RmlGlobalRuntime& runtime, OverlayFileLoader loader,
                       GameUiTextureBridge* texture_bridge, const std::string& theme_tokens_rcss,
                       double elapsed) noexcept
        : m_runtime(runtime)
    {
        m_runtime.files.SetLoader(loader);
        m_runtime.files.SetVirtualThemeTokensRcss(theme_tokens_rcss);
        m_runtime.font.SetFileLoader(loader);
        m_runtime.render.SetTextureBridge(texture_bridge);
        m_runtime.system.SetElapsed(elapsed);
    }

    ~ScopedHostBindings() noexcept
    {
        m_runtime.files.SetLoader(OverlayFileLoader{});
        m_runtime.font.SetFileLoader(OverlayFileLoader{});
        m_runtime.render.SetTextureBridge(nullptr);
    }

    ScopedHostBindings(const ScopedHostBindings&) = delete;
    ScopedHostBindings& operator=(const ScopedHostBindings&) = delete;

private:
    RmlGlobalRuntime& m_runtime;
};

[[nodiscard]] std::string DpString(float dp)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1fdp", std::round(dp));
    return std::string{buf};
}

void ApplyBindingToDocument(Rml::ElementDocument* doc, const OverlayStyleBinding& binding)
{
    if (doc == nullptr)
    {
        return;
    }
    doc->SetAttribute("class", Rml::String{binding.body_classes});
    if (Rml::Element* safe = doc->GetElementById("overlay-safe-zone"))
    {
        safe->SetProperty("left", DpString(binding.safe_panel.x0));
        safe->SetProperty("top", DpString(binding.safe_panel.y0));
        safe->SetProperty("width", DpString(binding.safe_panel.W()));
        safe->SetProperty("height", DpString(binding.safe_panel.H()));
    }
}

class RmlUiOverlayHost final : public IOverlayHost
{
public:
    RmlUiOverlayHost() = default;

    ~RmlUiOverlayHost() override { Shutdown(); }

    RmlUiOverlayHost(const RmlUiOverlayHost&) = delete;
    RmlUiOverlayHost& operator=(const RmlUiOverlayHost&) = delete;

    void SetFileLoader(OverlayFileLoader loader) noexcept override
    {
        m_file_loader = loader;
        m_default_texture_bridge.SetFileLoader(loader);
    }

    void SetTextureBridge(GameUiTextureBridge* bridge) noexcept override
    {
        m_external_texture_bridge = bridge;
        m_last_bridge_revision = 0U;
        ++m_content_generation;
        if (m_initialized && m_context != nullptr)
        {
            auto& runtime = GlobalRmlRuntime();
            std::scoped_lock lock{runtime.mutex};
            Rml::ReleaseTextures();
        }
    }

    void SetReplacementGate(OverlayReplacementGate gate) noexcept override
    {
        m_replacement_gate = gate;
        m_replacement_gate_active = true;
        ++m_content_generation;
    }

    void ClearReplacementGate() noexcept override
    {
        m_replacement_gate = OverlayReplacementGate{};
        m_replacement_gate_active = false;
        ++m_content_generation;
    }

    void SetVanillaMode(bool enabled) noexcept override
    {
        if (m_vanilla_mode == enabled)
        {
            return;
        }
        m_vanilla_mode = enabled;
        ++m_content_generation;
    }

    [[nodiscard]] bool IsVanillaMode() const noexcept override { return m_vanilla_mode; }

    [[nodiscard]] bool Initialize(std::int32_t viewport_width, std::int32_t viewport_height,
                                  std::string_view context_name) override
    {
        if (m_initialized)
        {
            Shutdown();
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (!runtime.AcquireLocked())
        {
            return false;
        }
        const std::int32_t w = std::max(1, viewport_width);
        const std::int32_t h = std::max(1, viewport_height);
        Rml::String name = context_name.empty() ? Rml::String{"main"} : Rml::String{context_name};
        if (Rml::GetContext(name) != nullptr)
        {
            name += "#" + std::to_string(runtime.next_context_id++);
        }
        ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                    m_theme_tokens_rcss, m_elapsed};
        m_context = Rml::CreateContext(name, Rml::Vector2i{w, h});
        if (m_context == nullptr)
        {
            runtime.ReleaseLocked();
            return false;
        }
        m_context_name = std::move(name);
        m_viewport_width = w;
        m_viewport_height = h;
        m_last_bridge_revision = ActiveTextureBridge()->Revision();
        m_context->SetDensityIndependentPixelRatio(m_dp_ratio);
        m_initialized = true;
        ++m_content_generation;
        return true;
    }

    void Shutdown() noexcept override
    {
        if (!m_initialized)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (m_context != nullptr)
        {
            ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                        m_theme_tokens_rcss, m_elapsed};
            m_context->UnloadAllDocuments();
            Rml::RemoveContext(m_context_name);
            m_context = nullptr;
        }
        m_context_name.clear();
        m_initialized = false;
        ++m_content_generation;
        runtime.ReleaseLocked();
    }

    [[nodiscard]] bool IsInitialized() const noexcept override { return m_initialized; }

    void Resize(std::int32_t viewport_width, std::int32_t viewport_height) override
    {
        if (!m_initialized || m_context == nullptr)
        {
            return;
        }
        const std::int32_t w = std::max(1, viewport_width);
        const std::int32_t h = std::max(1, viewport_height);
        if (m_viewport_width == w && m_viewport_height == h)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        m_context->SetDimensions(Rml::Vector2i{w, h});
        m_viewport_width = w;
        m_viewport_height = h;
        ++m_content_generation;
    }

    void SetDensityIndependentPixelRatio(float dp_ratio) override
    {
        constexpr float kMinDpRatio = 0.25F;
        constexpr float kMaxDpRatio = 8.0F;
        const float clamped = (dp_ratio > 0.0F && std::isfinite(dp_ratio))
                                  ? std::clamp(dp_ratio, kMinDpRatio, kMaxDpRatio)
                                  : 1.0F;
        if (std::fabs(m_dp_ratio - clamped) <= 1e-4F)
        {
            return;
        }
        m_dp_ratio = clamped;
        if (!m_initialized || m_context == nullptr)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        m_context->SetDensityIndependentPixelRatio(m_dp_ratio);
        ++m_content_generation;
    }

    [[nodiscard]] float DensityIndependentPixelRatio() const noexcept override
    {
        return m_dp_ratio;
    }

    void AdvanceClock(double dt_seconds) noexcept override
    {
        if (dt_seconds > 0.0)
        {
            m_elapsed += dt_seconds;
        }
    }

    void MarkContentDirty() noexcept override { ++m_content_generation; }

    [[nodiscard]] std::uint64_t ContentGeneration() const noexcept override
    {
        return EffectiveContentGeneration();
    }

    [[nodiscard]] bool LoadFontFace(std::string_view font_path, bool fallback_face) override
    {
        if (!m_initialized)
        {
            return false;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                    m_theme_tokens_rcss, m_elapsed};
        const bool ok = Rml::LoadFontFace(Rml::String{font_path}, fallback_face);
        if (ok)
        {
            ++m_content_generation;
        }
        return ok;
    }

    [[nodiscard]] bool LoadFontMemory(std::span<const std::uint8_t> bytes, std::string_view family,
                                      bool bold, bool fallback_face) override
    {
        if (!m_initialized)
        {
            return false;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        const auto weight = bold ? Rml::Style::FontWeight::Bold : Rml::Style::FontWeight::Normal;
        const std::string key = std::string{family} + (bold ? "-Bold" : "-Regular");
        const bool ok = runtime.font.RegisterFontMemory(
            bytes, key, family, Rml::Style::FontStyle::Normal, weight, fallback_face);
        if (ok)
        {
            ++m_content_generation;
        }
        return ok;
    }

    [[nodiscard]] bool LoadEmbeddedModernFonts() override
    {
        const bool reg_ok =
            LoadFontMemory(FontAtlas::EmbeddedModernRegularTtf(), "Modern", false, false);
        const bool bold_ok =
            LoadFontMemory(FontAtlas::EmbeddedModernBoldTtf(), "Modern", true, false);
        return reg_ok && bold_ok;
    }

    [[nodiscard]] bool LoadDocument(std::string_view document_path) override
    {
        if (!m_initialized || m_context == nullptr || document_path.empty())
        {
            return false;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                    m_theme_tokens_rcss, m_elapsed};
        Rml::ElementDocument* doc = m_context->LoadDocument(Rml::String{document_path});
        if (doc == nullptr)
        {
            return false;
        }
        ApplyBindingToDocument(doc, m_binding);
        doc->Show();
        ++m_content_generation;
        return true;
    }

    [[nodiscard]] bool LoadDocumentFromMemory(std::string_view document_markup) override
    {
        if (!m_initialized || m_context == nullptr)
        {
            return false;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                    m_theme_tokens_rcss, m_elapsed};
        Rml::ElementDocument* doc = m_context->LoadDocumentFromMemory(Rml::String{document_markup});
        if (doc == nullptr)
        {
            return false;
        }
        ApplyBindingToDocument(doc, m_binding);
        doc->Show();
        ++m_content_generation;
        return true;
    }

    void UnloadAllDocuments() override
    {
        if (!m_initialized || m_context == nullptr)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        ScopedHostBindings bindings{runtime, m_file_loader, ActiveTextureBridge(),
                                    m_theme_tokens_rcss, m_elapsed};
        m_context->UnloadAllDocuments();
        ++m_content_generation;
    }

    void ApplyStyleBinding(const OverlayStyleBinding& binding) override
    {
        m_binding = binding;
        m_theme_tokens_rcss = BuildThemeTokensRcss(binding);
        if (!m_initialized || m_context == nullptr)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        const int doc_count = m_context->GetNumDocuments();
        for (int i = 0; i < doc_count; ++i)
        {
            ApplyBindingToDocument(m_context->GetDocument(i), m_binding);
        }
        ++m_content_generation;
    }

    [[nodiscard]] std::string ActiveBodyClasses() const override
    {
        if (!m_initialized || m_context == nullptr)
        {
            return m_binding.body_classes;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (m_context->GetNumDocuments() == 0)
        {
            return m_binding.body_classes;
        }
        Rml::ElementDocument* doc = m_context->GetDocument(0);
        if (doc == nullptr)
        {
            return m_binding.body_classes;
        }
        return doc->GetAttribute<Rml::String>("class", "");
    }

    [[nodiscard]] std::int32_t MeasureTextWidth(std::string_view text,
                                                std::int32_t font_size_px) const override
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        return runtime.font.MeasureUtf8(
            text, std::clamp(font_size_px, detail::kMinFontSizePx, detail::kMaxFontSizePx));
    }

    void UpdateAndRender(OverlayFrameOutput& out_frame) override
    {
        out_frame.ClearFrame();
        if (!m_initialized || m_context == nullptr)
        {
            return;
        }
        const std::uint64_t effective_gen = EffectiveContentGeneration();
        const bool bypass_authority =
            m_vanilla_mode || m_binding.layout_style == UILayoutStyle::Classic ||
            (m_replacement_gate_active &&
             !m_replacement_gate.AllowsRmlUiRender(m_binding.layout_style));
        if (bypass_authority)
        {
            // Strict zero-pixel bypass: native game UI owns the screen or Vanilla/Classic is
            // active, so RmlUi must emit zero commands and zero pixels.
            out_frame.cached_viewport_width = m_viewport_width;
            out_frame.cached_viewport_height = m_viewport_height;
            out_frame.cached_dp_ratio = m_dp_ratio;
            out_frame.cached_content_generation = effective_gen;
            out_frame.valid = true;
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (m_context->GetNumDocuments() == 0)
        {
            out_frame.cached_viewport_width = m_viewport_width;
            out_frame.cached_viewport_height = m_viewport_height;
            out_frame.cached_dp_ratio = m_dp_ratio;
            out_frame.cached_content_generation = effective_gen;
            out_frame.valid = true;
            return;
        }
        GameUiTextureBridge* bridge = ActiveTextureBridge();
        const std::uint64_t bridge_rev = bridge->Revision();
        if (bridge_rev != m_last_bridge_revision)
        {
            m_last_bridge_revision = bridge_rev;
            Rml::ReleaseTextures();
        }
        ScopedHostBindings bindings{runtime, m_file_loader, bridge, m_theme_tokens_rcss, m_elapsed};
        m_context->Update();
        runtime.render.BeginFrame(out_frame);
        m_context->Render();
        runtime.render.EndFrame(m_viewport_width, m_viewport_height, effective_gen);
        out_frame.cached_dp_ratio = m_dp_ratio;
        runtime.font.PurgeRetiredTextures(m_context->GetRenderManager());
    }

private:
    [[nodiscard]] GameUiTextureBridge* ActiveTextureBridge() noexcept
    {
        return m_external_texture_bridge != nullptr ? m_external_texture_bridge
                                                    : &m_default_texture_bridge;
    }

    [[nodiscard]] const GameUiTextureBridge* ActiveTextureBridgeConst() const noexcept
    {
        return m_external_texture_bridge != nullptr ? m_external_texture_bridge
                                                    : &m_default_texture_bridge;
    }

    [[nodiscard]] std::uint64_t EffectiveContentGeneration() const noexcept
    {
        return m_content_generation + ActiveTextureBridgeConst()->Revision();
    }

    OverlayFileLoader m_file_loader{};
    GameUiTextureBridge m_default_texture_bridge{};
    GameUiTextureBridge* m_external_texture_bridge = nullptr;
    OverlayReplacementGate m_replacement_gate{};
    bool m_replacement_gate_active = false;
    bool m_vanilla_mode = false;
    OverlayStyleBinding m_binding{};
    std::string m_theme_tokens_rcss;
    Rml::String m_context_name;
    Rml::Context* m_context = nullptr;
    double m_elapsed = 0.0;
    std::int32_t m_viewport_width = 0;
    std::int32_t m_viewport_height = 0;
    float m_dp_ratio = 1.0F;
    std::uint64_t m_content_generation = 0U;
    std::uint64_t m_last_bridge_revision = 0U;
    bool m_initialized = false;
};

class RmlUiOverlayProvider final : public IUIOverlayProvider
{
public:
    RmlUiOverlayProvider() : m_host(std::make_unique<RmlUiOverlayHost>()) {}

    ~RmlUiOverlayProvider() override { Shutdown(); }

    [[nodiscard]] OverlayProviderKind Kind() const noexcept override
    {
        return OverlayProviderKind::RmlUi;
    }

    [[nodiscard]] std::string_view Name() const noexcept override { return "rmlui"; }

    [[nodiscard]] bool IsAvailable() const noexcept override { return true; }

    void SetFileLoader(OverlayFileLoader loader) noexcept override
    {
        m_host->SetFileLoader(loader);
    }

    void SetTextureBridge(GameUiTextureBridge* bridge) noexcept override
    {
        m_host->SetTextureBridge(bridge);
        m_frame_cache.InvalidateCache();
    }

    void SetReplacementGate(OverlayReplacementGate gate) noexcept override
    {
        m_host->SetReplacementGate(gate);
        m_frame_cache.InvalidateCache();
    }

    void ClearReplacementGate() noexcept override
    {
        m_host->ClearReplacementGate();
        m_frame_cache.InvalidateCache();
    }

    void SetVanillaMode(bool enabled) noexcept override
    {
        m_host->SetVanillaMode(enabled);
        m_frame_cache.InvalidateCache();
    }

    [[nodiscard]] bool IsVanillaMode() const noexcept override { return m_host->IsVanillaMode(); }

    [[nodiscard]] bool Initialize(const UIFrame& frame) override
    {
        m_tex_cache_backend = nullptr;
        m_binding = BuildOverlayStyleBinding(runtime::UISettings{}, frame);
        m_host->SetDensityIndependentPixelRatio(m_binding.resolution.dp_ratio);
        m_host->ApplyStyleBinding(m_binding);
        if (!m_host->Initialize(m_binding.resolution.platform_width,
                                m_binding.resolution.platform_height, "ui_overlay"))
        {
            return false;
        }
        (void)m_host->LoadEmbeddedModernFonts();
        m_frame_cache.InvalidateCache();
        return true;
    }

    void Shutdown() noexcept override
    {
        if (m_tex_cache_backend != nullptr)
        {
            m_tex_cache.Clear(*m_tex_cache_backend);
            m_tex_cache_backend = nullptr;
        }
        m_frame_cache.ClearFrame();
        m_stack.Clear();
        m_host->Shutdown();
    }

    [[nodiscard]] bool IsInitialized() const noexcept override { return m_host->IsInitialized(); }

    void ApplySettings(const runtime::UISettings& settings, const UIFrame& frame) override
    {
        m_binding = BuildOverlayStyleBinding(settings, frame);
        m_host->SetDensityIndependentPixelRatio(m_binding.resolution.dp_ratio);
        m_host->ApplyStyleBinding(m_binding);
        m_frame_cache.InvalidateCache();
    }

    [[nodiscard]] const OverlayStyleBinding& StyleBinding() const noexcept override
    {
        return m_binding;
    }

    [[nodiscard]] bool LoadDocument(std::string_view document_path) override
    {
        return m_host->LoadDocument(document_path);
    }

    [[nodiscard]] bool LoadDocumentFromMemory(std::string_view document_markup) override
    {
        return m_host->LoadDocumentFromMemory(document_markup);
    }

    void UnloadAllDocuments() override
    {
        m_host->UnloadAllDocuments();
        m_frame_cache.InvalidateCache();
    }

    void AdvanceClock(double dt_seconds) noexcept override { m_host->AdvanceClock(dt_seconds); }

    void Render(Backend& backend, const UIFrame& frame, bool has_focus) override
    {
        if (m_tex_cache_backend != &backend)
        {
            if (m_tex_cache_backend != nullptr)
            {
                m_tex_cache.Clear(*m_tex_cache_backend);
            }
            m_tex_cache_backend = &backend;
        }
        // Always derive platform_res, dp_ratio, and safe_panel from client_res/safe, never
        // game_res.
        if (RefreshOverlayBindingForFrame(m_binding, frame))
        {
            m_host->SetDensityIndependentPixelRatio(m_binding.resolution.dp_ratio);
            m_host->ApplyStyleBinding(m_binding);
            m_frame_cache.InvalidateCache();
        }
        if (!m_stack.Empty() && m_stack.FocusedOverlay() == nullptr)
        {
            // Every stacked overlay is hidden: strict zero-pixel bypass and prune textures.
            m_frame_cache.ClearFrame();
            m_tex_cache.PruneMissing(backend, m_frame_cache);
            return;
        }
        const OverlayResolutionSpec& res = m_binding.resolution;
        EmitOverlayFrame(*m_host, m_frame_cache, backend, m_tex_cache, res.platform_width,
                         res.platform_height, res.dp_ratio, has_focus);
    }

    [[nodiscard]] OverlayStack& Stack() noexcept override { return m_stack; }

    [[nodiscard]] const OverlayStack& Stack() const noexcept override { return m_stack; }

    [[nodiscard]] const OverlayFrameOutput& LastFrame() const noexcept override
    {
        return m_frame_cache;
    }

private:
    std::unique_ptr<RmlUiOverlayHost> m_host;
    OverlayStyleBinding m_binding{};
    OverlayStack m_stack{};
    OverlayFrameOutput m_frame_cache{};
    OverlayTextureCache m_tex_cache{};
    Backend* m_tex_cache_backend = nullptr;
};

} // namespace

bool IsRmlUiOverlayAvailable() noexcept
{
    return true;
}

std::uint64_t ActiveRmlUiHostCount() noexcept
{
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    return runtime.active_hosts;
}

std::unique_ptr<IOverlayHost> CreateRmlUiOverlayHost()
{
    return std::make_unique<RmlUiOverlayHost>();
}

std::unique_ptr<IUIOverlayProvider> CreateOverlayProvider(bool prefer_rmlui)
{
    if (prefer_rmlui)
    {
        return std::make_unique<RmlUiOverlayProvider>();
    }
    return std::make_unique<NativeCanvasOverlayProvider>();
}

#else

bool IsRmlUiOverlayAvailable() noexcept
{
    return false;
}

std::uint64_t ActiveRmlUiHostCount() noexcept
{
    return 0U;
}

std::unique_ptr<IOverlayHost> CreateRmlUiOverlayHost()
{
    return nullptr;
}

std::unique_ptr<IUIOverlayProvider> CreateOverlayProvider(bool)
{
    return std::make_unique<NativeCanvasOverlayProvider>();
}

#endif

} // namespace ui
