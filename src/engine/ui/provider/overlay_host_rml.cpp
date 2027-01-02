#include "engine/core/math/hash.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_rml_internal.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/localization.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
namespace
{

constexpr float kLayoutFrameWidthFrac = 0.90F;

[[nodiscard]] Rect ResolveSafePanel(const UIFrame& frame, bool handheld) noexcept
{
    return ComputeMenuPanelRect(frame, handheld, false, 1.0F, kLayoutFrameWidthFrac);
}

[[nodiscard]] bool RefreshFrameMetrics(OverlayResolutionSpec& res, Rect& safe_panel, bool& handheld,
                                       const UIFrame& frame) noexcept
{
    const OverlayResolutionSpec next_res = ResolveOverlayResolution(frame);
    const bool next_handheld = IsHandheldViewport(frame);
    const Rect next_safe = ResolveSafePanel(frame, next_handheld);
    const bool changed = res.platform_width != next_res.platform_width ||
                         res.platform_height != next_res.platform_height ||
                         std::fabs(res.dp_ratio - next_res.dp_ratio) > 1e-4F ||
                         std::fabs(res.client_width - next_res.client_width) > 0.5F ||
                         std::fabs(res.client_height - next_res.client_height) > 0.5F ||
                         handheld != next_handheld ||
                         std::fabs(safe_panel.x0 - next_safe.x0) > 0.5F ||
                         std::fabs(safe_panel.y0 - next_safe.y0) > 0.5F ||
                         std::fabs(safe_panel.x1 - next_safe.x1) > 0.5F ||
                         std::fabs(safe_panel.y1 - next_safe.y1) > 0.5F;
    if (!changed)
    {
        return false;
    }
    res = next_res;
    handheld = next_handheld;
    safe_panel = next_safe;
    return true;
}

[[nodiscard]] std::string BodyClassesFor(bool handheld)
{
    return handheld ? std::string{"ui-root layout-handheld"} : std::string{"ui-root"};
}

#if defined(UI_HAS_RMLUI)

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
                       GameUiTextureBridge* texture_bridge, double elapsed) noexcept
        : m_runtime(runtime)
    {
        m_runtime.files.SetLoader(loader);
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

[[nodiscard]] std::string PctString(float pct)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f%%", std::clamp(pct, 0.0F, 100.0F));
    return std::string{buf};
}

[[nodiscard]] std::string EscapeRml(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size() + 8U);
    for (const char ch : raw)
    {
        switch (ch)
        {
        case '&':
            out.append("&amp;");
            break;
        case '<':
            out.append("&lt;");
            break;
        case '>':
            out.append("&gt;");
            break;
        case '"':
            out.append("&quot;");
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

void ApplyFrameToDocument(Rml::ElementDocument* doc, const std::string& body_classes,
                          const Rect& safe_panel)
{
    if (doc == nullptr)
    {
        return;
    }
    doc->SetAttribute("class", Rml::String{body_classes});
    if (Rml::Element* safe = doc->GetElementById("overlay-safe-zone");
        safe != nullptr && !safe->IsClassSet("is-placed"))
    {
        safe->SetProperty("left", DpString(safe_panel.x0));
        safe->SetProperty("top", DpString(safe_panel.y0));
        safe->SetProperty("width", DpString(safe_panel.W()));
        safe->SetProperty("height", DpString(safe_panel.H()));
    }
}

void SetHiddenClass(Rml::Element* el, bool hidden)
{
    if (el != nullptr)
    {
        el->SetClass("is-hidden", hidden);
    }
}

[[nodiscard]] std::uint64_t FingerprintSettingsState(const OverlaySettingsViewState& s) noexcept
{
    std::uint64_t h = core::hash::kFnv1a64OffsetBasis;
    const auto mix_u64 = [&h](std::uint64_t v) noexcept
    { h = (h ^ v) * core::hash::kFnv1a64Prime; };
    const auto mix_str = [&mix_u64](std::string_view str) noexcept
    {
        mix_u64(str.size());
        for (const char ch : str)
        {
            mix_u64(static_cast<unsigned char>(ch));
        }
    };
    const auto mix_rect = [&mix_u64](const Rect& r) noexcept
    {
        mix_u64(static_cast<std::uint64_t>(std::lround(r.x0)));
        mix_u64(static_cast<std::uint64_t>(std::lround(r.y0)));
        mix_u64(static_cast<std::uint64_t>(std::lround(r.x1)));
        mix_u64(static_cast<std::uint64_t>(std::lround(r.y1)));
    };

    mix_u64(s.touch);
    mix_str(s.title);
    mix_str(s.help_text);
    mix_str(s.breadcrumb);
    mix_str(s.footer_text);
    mix_rect(s.help_bar_rect);
    mix_rect(s.rail_rect);
    mix_rect(s.list_frame_rect);
    mix_rect(s.footer_rect);
    mix_u64(static_cast<std::uint64_t>(std::lround(s.font)));
    mix_rect(s.row_area);
    mix_rect(s.breadcrumb_rect);
    mix_rect(s.scrollbar_rect);
    mix_u64(static_cast<std::uint64_t>(std::lround(s.scroll_fraction * 1000.0F)));
    mix_u64(static_cast<std::uint64_t>(std::lround(s.visible_fraction * 1000.0F)));
    mix_u64(static_cast<std::uint64_t>(std::lround(s.opacity * 255.0F)));
    mix_u64(static_cast<std::uint64_t>(s.show_scrollbar) |
            (static_cast<std::uint64_t>(s.in_subpage) << 1U) |
            (static_cast<std::uint64_t>(s.in_tabs) << 2U) |
            (static_cast<std::uint64_t>(s.dialog_open) << 3U));
    if (s.dialog_open)
    {
        mix_rect(s.dialog_rect);
        for (const Rect& button : s.dialog_buttons)
        {
            mix_rect(button);
        }
        mix_str(s.dialog_title);
        mix_str(s.dialog_body);
        mix_str(s.dialog_cancel_label);
        mix_str(s.dialog_confirm_label);
        mix_u64(static_cast<std::uint64_t>(s.dialog_focused_btn));
    }
    mix_u64(s.tabs.size());
    for (const OverlaySettingsTabItem& tab : s.tabs)
    {
        mix_rect(tab.bounds);
        mix_str(tab.id);
        mix_str(tab.label);
        mix_str(tab.icon_class);
        mix_u64(static_cast<std::uint64_t>(tab.active) |
                (static_cast<std::uint64_t>(tab.focused) << 1U) |
                (static_cast<std::uint64_t>(tab.hovered) << 2U));
    }
    mix_u64(s.rows.size());
    for (const OverlaySettingsRowItem& row : s.rows)
    {
        mix_rect(row.bounds);
        mix_rect(row.label_box);
        mix_rect(row.value);
        mix_rect(row.track);
        mix_str(row.label);
        mix_str(row.value_text);
        mix_str(row.badge_text);
        mix_u64(static_cast<std::uint64_t>(std::lround(row.slider_fraction * 1000.0F)));
        mix_u64(static_cast<std::uint64_t>(row.is_header) |
                (static_cast<std::uint64_t>(row.is_link) << 1U) |
                (static_cast<std::uint64_t>(row.is_expander) << 2U) |
                (static_cast<std::uint64_t>(row.expanded) << 3U) |
                (static_cast<std::uint64_t>(row.is_value) << 4U) |
                (static_cast<std::uint64_t>(row.focused) << 5U) |
                (static_cast<std::uint64_t>(row.editing) << 6U) |
                (static_cast<std::uint64_t>(row.enabled) << 7U) |
                (static_cast<std::uint64_t>(row.show_arrows) << 8U) |
                (static_cast<std::uint64_t>(row.indent) << 9U));
    }
    return h;
}

[[nodiscard]] std::string BuildTabsInnerRml(const std::vector<OverlaySettingsTabItem>& tabs)
{
    std::string html;
    html.reserve(tabs.size() * 128U);
    for (const OverlaySettingsTabItem& tab : tabs)
    {
        html += "<div class=\"ui-tab";
        if (tab.active)
        {
            html += " is-active";
        }
        if (tab.hovered && !tab.active)
        {
            html += " is-hovered";
        }
        if (tab.focused || !tab.icon_class.empty())
        {
            html += "\"><span class=\"ui-tab-icon-slot ";
            html += tab.focused ? "ui-tab-cursor" : EscapeRml(tab.icon_class);
            html += "\"></span>";
        }
        else
        {
            html += " ui-tab-back\">";
        }
        html += "<span class=\"ui-tab-label\">";
        html += EscapeRml(tab.label);
        html += "</span></div>";
    }
    return html;
}

[[nodiscard]] std::string BuildRowsInnerRml(const std::vector<OverlaySettingsRowItem>& rows)
{
    std::string html;
    html.reserve(rows.size() * 200U);
    for (const OverlaySettingsRowItem& row : rows)
    {
        if (row.is_header)
        {
            html += "<div class=\"ui-row-header\"><span>";
            html += EscapeRml(row.label);
            html += "</span></div>";
            continue;
        }
        html += "<div class=\"ui-row";
        if (row.focused)
        {
            html += " is-focused";
        }
        if (row.editing)
        {
            html += " is-editing";
        }
        if (!row.enabled)
        {
            html += " is-disabled";
        }
        html += "\">";
        html += "<span class=\"ui-row-cursor-slot";
        if (row.focused)
        {
            html += " is-visible";
        }
        html += "\"></span>";
        html += "<span class=\"ui-row-label\">";
        if (row.indent > 0U)
        {
            html.append(static_cast<std::size_t>(row.indent) * 2U, ' ');
        }
        html += "<span>" + EscapeRml(row.label) + "</span>";
        if (!row.badge_text.empty())
        {
            html += "<span class=\"ui-row-badge\">";
            html += EscapeRml(row.badge_text);
            html += "</span>";
        }
        html += "</span>";
        if (row.slider_fraction >= 0.0F)
        {
            html +=
                "<span class=\"ui-row-slider\"><span class=\"ui-row-slider-fill\" style=\"width: ";
            html += PctString(row.slider_fraction * 100.0F);
            html += ";\"></span></span>";
        }
        const bool has_value_col = !row.value_text.empty() || row.is_link || row.is_expander;
        if (has_value_col)
        {
            html += "<span class=\"ui-row-value\">";
            if (row.show_arrows)
            {
                html += "<span class=\"ui-row-chevron-left\"></span>";
            }
            if (!row.value_text.empty())
            {
                html += "<span class=\"ui-row-value-text\">";
                html += EscapeRml(row.value_text);
                html += "</span>";
            }
            if (row.show_arrows)
            {
                html += "<span class=\"ui-row-chevron\"></span>";
            }
            else if (row.is_link)
            {
                html += "<span class=\"ui-row-chevron\"></span>";
            }
            else if (row.is_expander)
            {
                html += row.expanded ? "<span class=\"ui-row-arrow\">-</span>"
                                     : "<span class=\"ui-row-arrow\">+</span>";
            }
            html += "</span>";
        }
        html += "</div>";
    }
    return html;
}

[[nodiscard]] std::string BuildFooterInnerRml(std::string_view footer_text)
{
    std::string html;
    std::size_t pos = 0U;
    while (pos < footer_text.size())
    {
        const std::size_t sep = footer_text.find('|', pos);
        std::string_view seg = sep == std::string_view::npos ? footer_text.substr(pos)
                                                             : footer_text.substr(pos, sep - pos);
        while (!seg.empty() && seg.front() == ' ')
        {
            seg.remove_prefix(1U);
        }
        while (!seg.empty() && seg.back() == ' ')
        {
            seg.remove_suffix(1U);
        }
        if (!seg.empty())
        {
            const std::size_t colon = seg.find(':');
            html += "<span class=\"ui-keycap-hint\">";
            if (colon != std::string_view::npos && colon > 0U && colon + 1U < seg.size())
            {
                std::string_view key = seg.substr(0U, colon);
                std::string_view label = seg.substr(colon + 1U);
                while (!key.empty() && key.back() == ' ')
                {
                    key.remove_suffix(1U);
                }
                while (!label.empty() && label.front() == ' ')
                {
                    label.remove_prefix(1U);
                }
                html += "<span class=\"ui-keycap-chip\">" + EscapeRml(key) + "</span>";
                html += "<span class=\"ui-keycap-label\">" + EscapeRml(label) + "</span>";
            }
            else
            {
                html += "<span class=\"ui-keycap-label\">" + EscapeRml(seg) + "</span>";
            }
            html += "</span>";
        }
        if (sep == std::string_view::npos)
        {
            break;
        }
        pos = sep + 1U;
    }
    return html;
}

// Use the same snapped edges as the canvas hit targets, including shared row boundaries.
void Place(Rml::Element* element, Rect box, Rect parent = {})
{
    if (element == nullptr || box.Empty())
    {
        return;
    }
    element->SetClass("is-placed", true);
    element->SetProperty("left", DpString(std::round(box.x0) - std::round(parent.x0)));
    element->SetProperty("top", DpString(std::round(box.y0) - std::round(parent.y0)));
    element->SetProperty("width", DpString(std::round(box.x1) - std::round(box.x0)));
    element->SetProperty("height", DpString(std::round(box.y1) - std::round(box.y0)));
}

void PlaceSettingsPanels(Rml::ElementDocument& doc, const OverlaySettingsViewState& state)
{
    if (state.help_bar_rect.Empty())
    {
        return;
    }
    Rect bounds = state.help_bar_rect;
    for (const Rect& box : {state.rail_rect, state.list_frame_rect, state.footer_rect})
    {
        if (!box.Empty())
        {
            bounds.x0 = std::min(bounds.x0, box.x0);
            bounds.y0 = std::min(bounds.y0, box.y0);
            bounds.x1 = std::max(bounds.x1, box.x1);
            bounds.y1 = std::max(bounds.y1, box.y1);
        }
    }
    if (auto* safe = doc.GetElementById("overlay-safe-zone"))
    {
        Place(safe, bounds);
        safe->SetClass("is-touch", state.touch);
        if (state.font > 0.0F)
        {
            safe->SetProperty("font-size", DpString(state.font));
        }
    }
    Place(doc.GetElementById("help-bar"), state.help_bar_rect, bounds);
    Place(doc.GetElementById("footer-bar"), state.footer_rect, bounds);
    Place(doc.GetElementById("settings-body"), bounds, bounds);
    SetHiddenClass(doc.GetElementById("sidebar-panel"), state.touch && state.in_subpage);
    Place(doc.GetElementById("sidebar-panel"), state.rail_rect, bounds);
    Place(doc.GetElementById("content-panel"), state.list_frame_rect, bounds);
    Place(doc.GetElementById("subpage-header"), state.breadcrumb_rect, state.list_frame_rect);
    Place(doc.GetElementById("row-list"), state.row_area, state.list_frame_rect);
    Place(doc.GetElementById("scrollbar-track"), state.scrollbar_rect, state.list_frame_rect);
    if (!state.tabs.empty() && !state.tabs.front().bounds.Empty())
    {
        const Rect rail = state.rail_rect;
        const Rect title{rail.x0, rail.y0, rail.x1, state.tabs.front().bounds.y0};
        Place(doc.GetElementById("sidebar-title"), title, rail);
    }
    if (state.dialog_open)
    {
        Place(doc.GetElementById("confirm-modal-box"), state.dialog_rect, bounds);
    }
}

void SyncSettingsDocumentDom(Rml::ElementDocument* doc, const OverlaySettingsViewState& state)
{
    if (doc == nullptr)
    {
        return;
    }
    PlaceSettingsPanels(*doc, state);
    if (Rml::Element* help = doc->GetElementById("help-text"))
    {
        help->SetInnerRML(EscapeRml(state.help_text));
    }
    if (Rml::Element* title = doc->GetElementById("sidebar-title"))
    {
        title->SetInnerRML("<span>" + EscapeRml(state.title.empty() ? "Settings" : state.title) +
                           "</span>");
    }
    if (Rml::Element* tab_list = doc->GetElementById("tab-list"))
    {
        tab_list->SetInnerRML(BuildTabsInnerRml(state.tabs));
        int index = 0;
        for (const auto& tab : state.tabs)
        {
            Place(tab_list->GetChild(index++), tab.bounds, state.rail_rect);
        }
    }
    if (Rml::Element* sub_hdr = doc->GetElementById("subpage-header"))
    {
        SetHiddenClass(sub_hdr, !state.in_subpage || state.breadcrumb.empty());
        if (state.in_subpage && !state.breadcrumb.empty())
        {
            sub_hdr->SetInnerRML("<span>" + EscapeRml(state.breadcrumb) + "</span>");
        }
    }
    if (Rml::Element* row_list = doc->GetElementById("row-list"))
    {
        row_list->SetInnerRML(BuildRowsInnerRml(state.rows));
        int index = 0;
        for (const auto& row : state.rows)
        {
            auto* element = row_list->GetChild(index++);
            Place(element, row.bounds, state.row_area);
            if (element == nullptr || row.is_header)
            {
                continue;
            }
            if (!row.label_box.Empty())
            {
                Place(element->QuerySelector(".ui-row-label"), row.label_box, row.bounds);
            }
            if (row.slider_fraction >= 0.0F)
            {
                Place(element->QuerySelector(".ui-row-slider"), row.track, row.bounds);
            }
            if (!row.value_text.empty())
            {
                Place(element->QuerySelector(".ui-row-value"), row.value, row.bounds);
            }
        }
    }
    if (Rml::Element* track = doc->GetElementById("scrollbar-track"))
    {
        SetHiddenClass(track, !state.show_scrollbar);
        if (state.show_scrollbar)
        {
            if (Rml::Element* thumb = doc->GetElementById("scrollbar-thumb"))
            {
                const float vis_pct = std::clamp(state.visible_fraction * 100.0F, 12.0F, 100.0F);
                const float top_pct =
                    std::clamp(state.scroll_fraction, 0.0F, 1.0F) * (100.0F - vis_pct);
                thumb->SetProperty("height", PctString(vis_pct));
                thumb->SetProperty("top", PctString(top_pct));
            }
        }
    }
    if (Rml::Element* footer = doc->GetElementById("footer-bar"))
    {
        const bool show_footer = !state.footer_text.empty();
        SetHiddenClass(footer, !show_footer);
        if (show_footer)
        {
            footer->SetInnerRML(state.touch ? "<span>" + EscapeRml(state.footer_text) + "</span>"
                                            : BuildFooterInnerRml(state.footer_text));
        }
    }
    if (Rml::Element* backdrop = doc->GetElementById("confirm-modal-backdrop"))
    {
        SetHiddenClass(backdrop, !state.dialog_open);
        if (state.dialog_open)
        {
            if (Rml::Element* mtitle = doc->GetElementById("confirm-modal-title"))
            {
                mtitle->SetInnerRML(EscapeRml(state.dialog_title.empty()
                                                  ? std::string_view{"Confirm"}
                                                  : std::string_view{state.dialog_title}));
            }
            if (Rml::Element* mbody = doc->GetElementById("confirm-modal-body"))
            {
                mbody->SetInnerRML(EscapeRml(state.dialog_body));
            }
            if (Rml::Element* actions = doc->GetElementById("confirm-modal-actions"))
            {
                const std::string_view cancel_lbl =
                    state.dialog_cancel_label.empty() ? std::string_view{"Cancel"}
                                                      : std::string_view{state.dialog_cancel_label};
                const std::string_view confirm_lbl =
                    state.dialog_confirm_label.empty()
                        ? std::string_view{"Confirm"}
                        : std::string_view{state.dialog_confirm_label};
                std::string btn_html;
                btn_html += "<div class=\"ui-modal-btn";
                if (state.dialog_focused_btn == 0)
                {
                    btn_html += " is-focused";
                }
                btn_html += "\">";
                if (state.dialog_focused_btn == 0)
                {
                    btn_html += "<span class=\"ui-modal-btn-cursor\"></span>";
                }
                btn_html += "<span>" + EscapeRml(cancel_lbl) + "</span></div>";

                btn_html += "<div class=\"ui-modal-btn";
                if (state.dialog_focused_btn == 1)
                {
                    btn_html += " is-focused";
                }
                btn_html += "\">";
                if (state.dialog_focused_btn == 1)
                {
                    btn_html += "<span class=\"ui-modal-btn-cursor\"></span>";
                }
                btn_html += "<span>" + EscapeRml(confirm_lbl) + "</span></div>";
                actions->SetInnerRML(btn_html);
                int index = 0;
                for (const Rect& button : state.dialog_buttons)
                {
                    Place(actions->GetChild(index++), button, state.dialog_rect);
                }
            }
        }
    }
}

#endif

} // namespace

struct OverlayHost::Impl
{
    OverlayFileLoader file_loader{};
    GameUiTextureBridge default_texture_bridge{};
    GameUiTextureBridge* external_texture_bridge = nullptr;
    const Localization* localization = nullptr;
    OverlayResolutionSpec resolution{};
    Rect safe_panel{};
    bool handheld = false;
    core::EnhancementPolicy policy = core::EnhancementPolicy::FromVanilla(false);
    bool active = true;
    bool initialized = false;
    double elapsed = 0.0;
    std::uint64_t content_generation = 0U;
    std::uint64_t last_bridge_revision = 0U;
    std::uint64_t last_localization_revision = 0U;
    bool localization_synced = false;
    std::uint64_t last_settings_fingerprint = 0U;
    bool has_settings_fingerprint = false;
    OverlayStack stack{};
    OverlayFrameOutput frame_cache{};
    OverlayTextureCache tex_cache{};
    Backend* tex_cache_backend = nullptr;
#if defined(UI_HAS_RMLUI)
    Rml::String context_name;
    Rml::Context* context = nullptr;
#else
    std::vector<std::string> fallback_documents;
#endif

    [[nodiscard]] GameUiTextureBridge* ActiveTextureBridge() noexcept
    {
        return external_texture_bridge != nullptr ? external_texture_bridge
                                                  : &default_texture_bridge;
    }

    [[nodiscard]] const GameUiTextureBridge* ActiveTextureBridgeConst() const noexcept
    {
        return external_texture_bridge != nullptr ? external_texture_bridge
                                                  : &default_texture_bridge;
    }

    [[nodiscard]] std::uint64_t EffectiveGeneration() const noexcept
    {
        return content_generation + ActiveTextureBridgeConst()->Revision();
    }

    [[nodiscard]] bool ShouldBypass() const noexcept
    {
        const bool stack_hidden = !stack.Empty() && stack.FocusedOverlay() == nullptr;
        return !policy.allow_rmlui_overlay || !active || stack_hidden;
    }

#if defined(UI_HAS_RMLUI)
    void SyncLocalizationFontsLocked(RmlGlobalRuntime& runtime)
    {
        if (localization == nullptr)
        {
            if (!localization_synced)
            {
                runtime.font.SetLocalizationFonts({}, {}, {});
                localization_synced = true;
            }
            return;
        }
        const std::uint64_t rev = localization->FontRevision();
        if (localization_synced && rev == last_localization_revision)
        {
            return;
        }
        std::vector<core::i18n::BitmapFont> bitmaps;
        for (const core::i18n::BitmapFont* font :
             {&localization->ModFont(), &localization->Font(), &localization->LanguageFont()})
        {
            if (font != nullptr && !font->Empty())
            {
                bitmaps.push_back(*font);
            }
        }
        runtime.font.SetLocalizationFonts(localization->ResolveOutlineFontRegular(),
                                          localization->ResolveOutlineFontBold(),
                                          std::move(bitmaps));
        last_localization_revision = rev;
        localization_synced = true;
        ++content_generation;
        frame_cache.InvalidateCache();
    }
#endif

    void Shutdown() noexcept
    {
        if (tex_cache_backend != nullptr)
        {
            tex_cache.Clear(*tex_cache_backend);
            tex_cache_backend = nullptr;
        }
        frame_cache.ClearFrame();
        stack.Clear();
        has_settings_fingerprint = false;
        last_settings_fingerprint = 0U;
#if defined(UI_HAS_RMLUI)
        if (!initialized)
        {
            return;
        }
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (context != nullptr)
        {
            ScopedHostBindings bindings{runtime, file_loader, ActiveTextureBridge(), elapsed};
            context->UnloadAllDocuments();
            Rml::RemoveContext(context_name);
            context = nullptr;
        }
        context_name.clear();
        initialized = false;
        ++content_generation;
        runtime.ReleaseLocked();
#else
        fallback_documents.clear();
        initialized = false;
#endif
    }
};

OverlayHost::OverlayHost() : m_impl(std::make_unique<Impl>()) {}

OverlayHost::~OverlayHost()
{
    Shutdown();
}

void OverlayHost::SetFileLoader(OverlayFileLoader loader) noexcept
{
    m_impl->file_loader = loader;
    m_impl->default_texture_bridge.SetFileLoader(loader);
}

void OverlayHost::SetTextureBridge(GameUiTextureBridge* bridge) noexcept
{
    m_impl->external_texture_bridge = bridge;
    m_impl->last_bridge_revision = 0U;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
#if defined(UI_HAS_RMLUI)
    if (m_impl->initialized && m_impl->context != nullptr)
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        Rml::ReleaseTextures();
    }
#endif
}

void OverlayHost::SetLocalization(const Localization* localization) noexcept
{
    m_impl->localization = localization;
    m_impl->localization_synced = false;
    m_impl->last_localization_revision = 0U;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
#if defined(UI_HAS_RMLUI)
    if (m_impl->initialized)
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        m_impl->SyncLocalizationFontsLocked(runtime);
    }
#endif
}

void OverlayHost::SetPolicy(core::EnhancementPolicy policy) noexcept
{
    if (m_impl->policy == policy)
    {
        return;
    }
    m_impl->policy = policy;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
}

core::EnhancementPolicy OverlayHost::Policy() const noexcept
{
    return m_impl->policy;
}

void OverlayHost::SetVanillaMode(bool enabled) noexcept
{
    SetPolicy(core::EnhancementPolicy::FromVanilla(enabled));
}

bool OverlayHost::IsVanillaMode() const noexcept
{
    return m_impl->policy.vanilla;
}

void OverlayHost::SetActive(bool active) noexcept
{
    if (m_impl->active == active)
    {
        return;
    }
    m_impl->active = active;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
}

bool OverlayHost::IsActive() const noexcept
{
    return m_impl->active;
}

bool OverlayHost::Initialize(const UIFrame& frame, std::string_view context_name)
{
    if (m_impl->initialized)
    {
        Shutdown();
    }
    m_impl->resolution = ResolveOverlayResolution(frame);
    m_impl->handheld = IsHandheldViewport(frame);
    m_impl->safe_panel = ResolveSafePanel(frame, m_impl->handheld);
#if defined(UI_HAS_RMLUI)
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    if (!runtime.AcquireLocked())
    {
        return false;
    }
    const std::int32_t w = std::max(1, m_impl->resolution.platform_width);
    const std::int32_t h = std::max(1, m_impl->resolution.platform_height);
    Rml::String name = context_name.empty() ? Rml::String{"overlay"} : Rml::String{context_name};
    if (Rml::GetContext(name) != nullptr)
    {
        name += "#" + std::to_string(runtime.next_context_id++);
    }
    ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                m_impl->elapsed};
    m_impl->context = Rml::CreateContext(name, Rml::Vector2i{w, h});
    if (m_impl->context == nullptr)
    {
        runtime.ReleaseLocked();
        return false;
    }
    m_impl->context_name = std::move(name);
    m_impl->last_bridge_revision = m_impl->ActiveTextureBridge()->Revision();
    m_impl->context->SetDensityIndependentPixelRatio(m_impl->resolution.dp_ratio);
    (void)runtime.font.RegisterFontMemory(FontAtlas::EmbeddedModernRegularTtf(), "Modern-Regular",
                                          "Modern", Rml::Style::FontStyle::Normal,
                                          Rml::Style::FontWeight::Normal, false);
    (void)runtime.font.RegisterFontMemory(FontAtlas::EmbeddedModernBoldTtf(), "Modern-Bold",
                                          "Modern", Rml::Style::FontStyle::Normal,
                                          Rml::Style::FontWeight::Bold, false);
    m_impl->localization_synced = false;
    m_impl->SyncLocalizationFontsLocked(runtime);
    m_impl->initialized = true;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
    return true;
#else
    (void)context_name;
    m_impl->initialized = true;
    ++m_impl->content_generation;
    return true;
#endif
}

void OverlayHost::Shutdown() noexcept
{
    m_impl->Shutdown();
}

bool OverlayHost::IsInitialized() const noexcept
{
    return m_impl->initialized;
}

bool OverlayHost::LoadFontFace(std::string_view font_path, bool fallback_face)
{
#if defined(UI_HAS_RMLUI)
    if (!m_impl->initialized)
    {
        return false;
    }
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                m_impl->elapsed};
    const bool ok = Rml::LoadFontFace(Rml::String{font_path}, fallback_face);
    if (ok)
    {
        ++m_impl->content_generation;
    }
    return ok;
#else
    (void)font_path;
    (void)fallback_face;
    return m_impl->initialized;
#endif
}

bool OverlayHost::LoadFontMemory(std::span<const std::uint8_t> bytes, std::string_view family,
                                 bool bold, bool fallback_face)
{
#if defined(UI_HAS_RMLUI)
    if (!m_impl->initialized)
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
        ++m_impl->content_generation;
        m_impl->frame_cache.InvalidateCache();
    }
    return ok;
#else
    (void)bytes;
    (void)family;
    (void)bold;
    (void)fallback_face;
    return m_impl->initialized;
#endif
}

bool OverlayHost::LoadBitmapFontHex(std::string_view hex_data)
{
#if defined(UI_HAS_RMLUI)
    if (!m_impl->initialized)
    {
        return false;
    }
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    const bool ok = runtime.font.RegisterBitmapFontHex(hex_data);
    if (ok)
    {
        ++m_impl->content_generation;
        m_impl->frame_cache.InvalidateCache();
    }
    return ok;
#else
    (void)hex_data;
    return m_impl->initialized;
#endif
}

std::int32_t OverlayHost::MeasureTextWidth(std::string_view text, std::int32_t font_size_px) const
{
#if defined(UI_HAS_RMLUI)
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    if (m_impl->initialized)
    {
        m_impl->SyncLocalizationFontsLocked(runtime);
    }
    return runtime.font.MeasureUtf8(
        text, std::clamp(font_size_px, detail::kMinFontSizePx, detail::kMaxFontSizePx));
#else
    return static_cast<std::int32_t>(text.size()) * std::max(6, font_size_px / 2);
#endif
}

bool OverlayHost::LoadDocument(std::string_view document_path)
{
    if (!m_impl->initialized || document_path.empty())
    {
        return false;
    }
#if defined(UI_HAS_RMLUI)
    if (m_impl->context == nullptr)
    {
        return false;
    }
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                m_impl->elapsed};
    Rml::ElementDocument* doc = m_impl->context->LoadDocument(Rml::String{document_path});
    if (doc == nullptr)
    {
        return false;
    }
    ApplyFrameToDocument(doc, BodyClassesFor(m_impl->handheld), m_impl->safe_panel);
    doc->Show();
    ++m_impl->content_generation;
    m_impl->has_settings_fingerprint = false;
    m_impl->frame_cache.InvalidateCache();
    return true;
#else
    std::string content;
    if (m_impl->file_loader.read != nullptr &&
        m_impl->file_loader.read(m_impl->file_loader.ctx, document_path, content))
    {
        m_impl->fallback_documents.push_back(std::move(content));
        ++m_impl->content_generation;
        return true;
    }
    if (document_path == kConfirmModalRmlPath)
    {
        m_impl->fallback_documents.emplace_back(BuiltinConfirmModalRml());
        ++m_impl->content_generation;
        return true;
    }
    if (document_path == kSettingsOverlayRmlPath)
    {
        m_impl->fallback_documents.emplace_back(BuiltinSettingsOverlayRml());
        ++m_impl->content_generation;
        return true;
    }
    return false;
#endif
}

bool OverlayHost::LoadDocumentFromMemory(std::string_view document_markup)
{
    if (!m_impl->initialized || document_markup.empty())
    {
        return false;
    }
#if defined(UI_HAS_RMLUI)
    if (m_impl->context == nullptr)
    {
        return false;
    }
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                m_impl->elapsed};
    Rml::ElementDocument* doc =
        m_impl->context->LoadDocumentFromMemory(Rml::String{document_markup});
    if (doc == nullptr)
    {
        return false;
    }
    ApplyFrameToDocument(doc, BodyClassesFor(m_impl->handheld), m_impl->safe_panel);
    doc->Show();
    ++m_impl->content_generation;
    m_impl->has_settings_fingerprint = false;
    m_impl->frame_cache.InvalidateCache();
    return true;
#else
    m_impl->fallback_documents.emplace_back(document_markup);
    ++m_impl->content_generation;
    return true;
#endif
}

void OverlayHost::UnloadAllDocuments()
{
    if (!m_impl->initialized)
    {
        return;
    }
#if defined(UI_HAS_RMLUI)
    if (m_impl->context != nullptr)
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                    m_impl->elapsed};
        m_impl->context->UnloadAllDocuments();
    }
#else
    m_impl->fallback_documents.clear();
#endif
    m_impl->has_settings_fingerprint = false;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
}

void OverlayHost::AdvanceClock(double dt_seconds) noexcept
{
    if (dt_seconds > 0.0)
    {
        m_impl->elapsed += dt_seconds;
    }
}

void OverlayHost::MarkContentDirty() noexcept
{
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
}

void OverlayHost::SyncSettingsOverlay(const OverlaySettingsViewState& state)
{
#if defined(UI_HAS_RMLUI)
    if (!m_impl->initialized || m_impl->context == nullptr || m_impl->ShouldBypass())
    {
        return;
    }
    const std::uint64_t fp = FingerprintSettingsState(state);
    if (m_impl->has_settings_fingerprint && fp == m_impl->last_settings_fingerprint)
    {
        return;
    }
    auto& runtime = GlobalRmlRuntime();
    std::scoped_lock lock{runtime.mutex};
    if (m_impl->context->GetNumDocuments() == 0)
    {
        return;
    }
    ScopedHostBindings bindings{runtime, m_impl->file_loader, m_impl->ActiveTextureBridge(),
                                m_impl->elapsed};
    Rml::ElementDocument* doc = m_impl->context->GetDocument(0);
    SyncSettingsDocumentDom(doc, state);
    m_impl->last_settings_fingerprint = fp;
    m_impl->has_settings_fingerprint = true;
    ++m_impl->content_generation;
    m_impl->frame_cache.InvalidateCache();
#else
    (void)state;
#endif
}

bool OverlayHost::Render(Backend& backend, const UIFrame& frame, bool has_focus)
{
    if (!m_impl->initialized)
    {
        return false;
    }
    if (m_impl->tex_cache_backend != &backend)
    {
        if (m_impl->tex_cache_backend != nullptr)
        {
            m_impl->tex_cache.Clear(*m_impl->tex_cache_backend);
        }
        m_impl->tex_cache_backend = &backend;
    }
    const bool frame_changed =
        RefreshFrameMetrics(m_impl->resolution, m_impl->safe_panel, m_impl->handheld, frame);
    if (m_impl->ShouldBypass())
    {
        // Single explicit zero-pixel bypass invariant: emit zero RmlUi calls and zero pixels.
        m_impl->frame_cache.ClearFrame();
        m_impl->tex_cache.PruneMissing(backend, m_impl->frame_cache);
        return false;
    }
    const OverlayResolutionSpec& res = m_impl->resolution;
#if defined(UI_HAS_RMLUI)
    if (m_impl->context == nullptr)
    {
        return false;
    }
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        m_impl->SyncLocalizationFontsLocked(runtime);
    }
    if (frame_changed)
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        m_impl->context->SetDimensions(Rml::Vector2i{res.platform_width, res.platform_height});
        m_impl->context->SetDensityIndependentPixelRatio(res.dp_ratio);
        const std::string classes = BodyClassesFor(m_impl->handheld);
        for (int i = 0; i < m_impl->context->GetNumDocuments(); ++i)
        {
            ApplyFrameToDocument(m_impl->context->GetDocument(i), classes, m_impl->safe_panel);
        }
        m_impl->has_settings_fingerprint = false;
        ++m_impl->content_generation;
        m_impl->frame_cache.InvalidateCache();
    }
    const std::uint64_t effective_gen = m_impl->EffectiveGeneration();
    if (m_impl->frame_cache.IsCacheValidFor(res.platform_width, res.platform_height, res.dp_ratio,
                                            has_focus, effective_gen))
    {
        EmitOverlayFrameToBackend(m_impl->frame_cache, backend, m_impl->tex_cache,
                                  res.platform_width, res.platform_height, res.dp_ratio);
        return true;
    }
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (m_impl->context->GetNumDocuments() == 0)
        {
            m_impl->frame_cache.ClearFrame();
            m_impl->tex_cache.PruneMissing(backend, m_impl->frame_cache);
            return false;
        }
        GameUiTextureBridge* bridge = m_impl->ActiveTextureBridge();
        const std::uint64_t bridge_rev = bridge->Revision();
        if (bridge_rev != m_impl->last_bridge_revision)
        {
            m_impl->last_bridge_revision = bridge_rev;
            Rml::ReleaseTextures();
        }
        ScopedHostBindings bindings{runtime, m_impl->file_loader, bridge, m_impl->elapsed};
        m_impl->context->Update();
        runtime.render.BeginFrame(m_impl->frame_cache);
        m_impl->context->Render();
        runtime.render.EndFrame(res.platform_width, res.platform_height, effective_gen);
        m_impl->frame_cache.cached_dp_ratio = res.dp_ratio;
        m_impl->frame_cache.cached_has_focus = has_focus;
        runtime.font.PurgeRetiredTextures(m_impl->context->GetRenderManager());
    }
    EmitOverlayFrameToBackend(m_impl->frame_cache, backend, m_impl->tex_cache, res.platform_width,
                              res.platform_height, res.dp_ratio);
    return false;
#else
    (void)frame_changed;
    (void)has_focus;
    if (m_impl->fallback_documents.empty())
    {
        m_impl->frame_cache.ClearFrame();
        return false;
    }
    Canvas canvas(&backend, frame);
    const Rect panel = m_impl->safe_panel.Empty() ? frame.Safe() : m_impl->safe_panel;
    const float modal_w = std::min(panel.W(), frame.Px(420.0F));
    const float modal_h = std::min(panel.H(), frame.Px(160.0F));
    const float x0 = panel.x0 + ((panel.W() - modal_w) * 0.5F);
    const float y0 = panel.y0 + ((panel.H() - modal_h) * 0.5F);
    const Rect card{x0, y0, x0 + modal_w, y0 + modal_h};
    canvas.Fill(card, Color(kGameNativeCard), 6.0F);
    canvas.Border(card, Color(kGameNativeFocus), 2.0F, 6.0F);
    canvas.Text({x0 + frame.Px(18.0F), y0 + frame.Px(18.0F)}, frame.FontPx(18.0F),
                Color(kGameTextPrimary), "Apply Display Changes?", true);
    m_impl->frame_cache.valid = true;
    m_impl->frame_cache.cached_viewport_width = res.platform_width;
    m_impl->frame_cache.cached_viewport_height = res.platform_height;
    m_impl->frame_cache.cached_dp_ratio = res.dp_ratio;
    return false;
#endif
}

OverlayStack& OverlayHost::Stack() noexcept
{
    return m_impl->stack;
}

const OverlayStack& OverlayHost::Stack() const noexcept
{
    return m_impl->stack;
}

const OverlayFrameOutput& OverlayHost::LastFrame() const noexcept
{
    return m_impl->frame_cache;
}

const OverlayResolutionSpec& OverlayHost::Resolution() const noexcept
{
    return m_impl->resolution;
}

Rect OverlayHost::SafePanel() const noexcept
{
    return m_impl->safe_panel;
}

bool OverlayHost::IsHandheld() const noexcept
{
    return m_impl->handheld;
}

std::string OverlayHost::ActiveBodyClasses() const
{
#if defined(UI_HAS_RMLUI)
    if (m_impl->initialized && m_impl->context != nullptr)
    {
        auto& runtime = GlobalRmlRuntime();
        std::scoped_lock lock{runtime.mutex};
        if (m_impl->context->GetNumDocuments() > 0)
        {
            if (Rml::ElementDocument* doc = m_impl->context->GetDocument(0); doc != nullptr)
            {
                return doc->GetAttribute<Rml::String>("class", "");
            }
        }
    }
#endif
    return BodyClassesFor(m_impl->handheld);
}

#if defined(UI_HAS_RMLUI)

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

#else

bool IsRmlUiOverlayAvailable() noexcept
{
    return false;
}

std::uint64_t ActiveRmlUiHostCount() noexcept
{
    return 0U;
}

#endif

} // namespace ui
