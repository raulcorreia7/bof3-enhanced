#include "engine/core/math/geometry.h"
#include "engine/core/text/utf8.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/provider/overlay_stack.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/markdown.h"
#include "engine/ui/toolkit/mod_theme.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <limits>
#include <memory>
#include <string_view>

namespace ui_test_suite
{
namespace
{

constexpr float kEps = 1e-3F;

struct HeadlessGui
{
    HeadlessGui() : backend(std::make_unique<ui::Backend>()) { backend->InitHeadless(); }

    ~HeadlessGui()
    {
        if (backend)
        {
            backend->Shutdown();
        }
    }

    HeadlessGui(const HeadlessGui&) = delete;
    HeadlessGui& operator=(const HeadlessGui&) = delete;

    std::unique_ptr<ui::Backend> backend;
};

constexpr std::string_view kSampleMarkdown = R"md(# Dragon Codex

Read the **Kaiser** guide with *emphasis*, ~~old notes~~, and `Force + Trance`.
Visit [Wiki](https://example.com/wiki) and ![Crest](crest_icon).

> Remember: camp before crossing the Desert of Death at night!

- Unordered item
  - Nested item
- [x] Collect Infinity gene
- [ ] Beat Myria

1. First step
2. Second step

```lua
local power = 999
return power * 2
```

| Form | Role | Cost |
| :--- | :---: | ---: |
| Kaiser | Endgame | 20 AP |
| Pygmy | Evasion | 2 AP |

---

<script>alert('xss')</script>
)md";

void CheckParsedBlocks(const ui::MarkdownDocument& doc)
{
    bool has_h1 = false;
    bool has_quote = false;
    bool has_task_done = false;
    bool has_task_todo = false;
    bool has_ordered = false;
    bool has_code_lua = false;
    bool has_table = false;
    bool has_hr = false;
    bool has_script_text = false;
    for (std::uint32_t i = 0U; i < doc.blocks.size(); ++i)
    {
        const ui::MdBlock& blk = doc.blocks[i];
        has_h1 = has_h1 || (blk.kind == ui::MdBlockKind::Heading && blk.heading_level == 1U);
        has_quote = has_quote || (blk.kind == ui::MdBlockKind::BlockQuote);
        has_task_done = has_task_done ||
                        (blk.kind == ui::MdBlockKind::ListItem && blk.is_task && blk.task_checked);
        has_task_todo = has_task_todo ||
                        (blk.kind == ui::MdBlockKind::ListItem && blk.is_task && !blk.task_checked);
        has_ordered = has_ordered || (blk.kind == ui::MdBlockKind::ListItem && blk.ordered);
        has_code_lua =
            has_code_lua || (blk.kind == ui::MdBlockKind::CodeBlock && doc.BlockLang(blk) == "lua");
        has_hr = has_hr || (blk.kind == ui::MdBlockKind::ThematicBreak);
        if (blk.kind == ui::MdBlockKind::Table && blk.table_index < doc.tables.size())
        {
            const auto& tbl = doc.tables[blk.table_index];
            has_table = tbl.col_count == 3U && tbl.RowCount() == 3U &&
                        tbl.col_align[0] == ui::MdAlign::Left &&
                        tbl.col_align[1] == ui::MdAlign::Center &&
                        tbl.col_align[2] == ui::MdAlign::Right;
        }
        has_script_text = has_script_text || doc.BlockPlainText(i).contains("alert(");
    }
    CHECK((has_h1 && has_quote && has_task_done && has_task_todo && has_ordered));
    CHECK((has_code_lua && has_table && has_hr && !has_script_text));
}

void CheckParsedSpans(const ui::MarkdownDocument& doc)
{
    bool has_strong = false;
    bool has_em = false;
    bool has_strike = false;
    bool has_code = false;
    bool has_link = false;
    bool has_img = false;
    for (const ui::MdInlineSpan& sp : doc.spans)
    {
        has_strong = has_strong || (sp.flags & ui::kMdSpanStrong) != 0U;
        has_em = has_em || (sp.flags & ui::kMdSpanEmphasis) != 0U;
        has_strike = has_strike || (sp.flags & ui::kMdSpanStrike) != 0U;
        has_code = has_code || (sp.flags & ui::kMdSpanCode) != 0U;
        has_link = has_link || ((sp.flags & ui::kMdSpanLink) != 0U &&
                                doc.SpanURL(sp) == "https://example.com/wiki");
        has_img =
            has_img || ((sp.flags & ui::kMdSpanImage) != 0U && doc.SpanURL(sp) == "crest_icon");
    }
    CHECK((has_strong && has_em && has_strike && has_code && has_link && has_img));
}

void TestMarkdownParsingAndCache()
{
    const ui::MarkdownDocument doc = ui::ParseMarkdown(kSampleMarkdown);
    CHECK(!doc.Empty());
    CheckParsedBlocks(doc);
    CheckParsedSpans(doc);
    CHECK(ui::ParseMarkdown("").Empty());
    CHECK(!ui::ParseMarkdown("**unclosed `code\n|a|b\n```").Empty());

    constexpr float kW = 1280.0F;
    constexpr float kH = 720.0F;
    constexpr float kWrapA = 640.0F;
    constexpr float kWrapB = 360.0F;
    constexpr float kFontPx = 15.0F;
    HeadlessGui gui;
    gui.backend->BeginFrame({kW, kH});
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame({kW, kH}, 1.0F, {}));
    const ui::UITheme theme = ui::MakeNeutralTheme();
    ui::MarkdownLayoutCache cache;
    const auto& l1 = cache.EnsureLayout(kSampleMarkdown, kWrapA, kFontPx, canvas, theme);
    CHECK((cache.ParseCount() == 1U && cache.LayoutBuildCount() == 1U && !l1.lines.empty()));
    (void)cache.EnsureLayout(kSampleMarkdown, kWrapA, kFontPx, canvas, theme);
    CHECK((cache.ParseCount() == 1U && cache.LayoutBuildCount() == 1U));
    (void)cache.EnsureLayout(kSampleMarkdown, kWrapB, kFontPx, canvas, theme);
    CHECK((cache.ParseCount() == 1U && cache.LayoutBuildCount() == 2U));
    CHECK(!ui::FindMarkdownMatches(cache.Layout(), "kaiser").empty());
    CHECK(ui::FindMarkdownMatches(cache.Layout(), "nonexistent-xyz").empty());
    const ui::MarkdownDocument li_code = ui::ParseMarkdown("- ```\n  hello\n  ```\n");
    bool saw_code_with_text = false;
    for (const ui::MdBlock& blk : li_code.blocks)
    {
        if (blk.kind == ui::MdBlockKind::CodeBlock && blk.span_count > 0U)
        {
            saw_code_with_text = true;
        }
    }
    CHECK(saw_code_with_text);
    gui.backend->EndFrame();

    // FitUIText single-pass UTF-8, multiline, exact-fit, and tiny-width semantics.
    gui.backend->BeginFrame({kW, kH});
    const ui::Canvas fit_canvas(gui.backend.get(), ui::MakeFrame({kW, kH}, 1.0F, {}));
    ui::UITheme pixel_theme = theme;
    pixel_theme.ui_font = ui::UIFontMode::Pixel;
    constexpr float kFont = 14.0F;
    CHECK(ui::FitUIText(fit_canvas, "Short", kFont, 240.0F, pixel_theme).starts_with("Short"));
    CHECK(ui::FitUIText(fit_canvas, "This definitely overflows", kFont, 4.0F, pixel_theme).empty());
    std::string long_ascii(4096U, 'A');
    const std::string fit_ascii = ui::FitUIText(fit_canvas, long_ascii, kFont, 120.0F, pixel_theme);
    CHECK(fit_ascii.ends_with("..."));
    CHECK(ui::MeasureUIText(fit_canvas, fit_ascii, kFont, pixel_theme).x <= 120.0F);
    std::string long_utf8;
    for (int i = 0; i < 200; ++i)
    {
        long_utf8 += "AéñüΩЖ語 ";
    }
    const std::string fit_utf8 = ui::FitUIText(fit_canvas, long_utf8, kFont, 120.0F, pixel_theme);
    CHECK(fit_utf8.ends_with("..."));
    CHECK(long_utf8.starts_with(fit_utf8.substr(0U, fit_utf8.size() - 3U)));
    CHECK(ui::MeasureUIText(fit_canvas, fit_utf8, kFont, pixel_theme).x <= 120.0F);
    std::size_t pos = 0U;
    while (pos < fit_utf8.size())
    {
        CHECK(core::string::NextUTF8Codepoint(fit_utf8, pos) !=
              core::string::kReplacementCodepoint);
    }
    const std::string fit_multi =
        ui::FitUIText(fit_canvas, "abc\ndefghijklmnop", kFont, 48.0F, pixel_theme);
    CHECK(fit_multi.starts_with("abc\n"));
    CHECK(fit_multi.ends_with("..."));
    CHECK(ui::MeasureUIText(fit_canvas, fit_multi, kFont, pixel_theme).x <= 48.0F);
    gui.backend->EndFrame();
}

constexpr std::string_view kSchema1Theme = R"toml(
schema = 1
[ui]
style = "modern"
backdrop = 0x101318
rail = 0x161B22
card = 0x1D2430
card_active = 0x2A3548
border = 0x4E5A6E
accent = 0xE6C97E
text_primary = 0xF5F1E6
text_secondary = 0xAEB7C9
text_muted = 0x6E788C
danger = 0xCF5A5A
[tokens]
radius_md = 8.0
space_md = 14.0
code_bg = 0x0E1217
[tones]
success = 0x55C886
warning = 0xF0B850
[textures]
panel = { sprite = "custom_panel", border = 8 }
card = "custom_card"
)toml";

void TestSchema1Theme()
{
    CHECK((ui::ValidateModTheme(kSchema1Theme) && ui::ApplyModTheme(kSchema1Theme)));
    const auto active = ui::ActiveModTheme();
    CHECK((active != nullptr && std::fabs(active->radius_md - 8.0F) < kEps));
    CHECK((active != nullptr && active->sprite_overrides != nullptr &&
           active->sprite_overrides->panel == "custom_panel" &&
           active->sprite_overrides->card == "custom_card"));
    CHECK(ui::ApplyModTheme(""));
}

void TestModernUIThemesLayoutsAndMotion()
{
    // Clamp bounds for all three option axes.
    CHECK(ui::ClampUILayoutStyle(-1) == ui::UILayoutStyle::Modern);
    CHECK(ui::ClampUILayoutStyle(99) == ui::UILayoutStyle::Modern);
    CHECK(ui::ClampUIThemeStyle(-1) == ui::UIThemeStyle::MidnightSlate);
    CHECK(ui::ClampUIThemeStyle(99) == ui::UIThemeStyle::MidnightSlate);
    CHECK(ui::ClampUIMotionFeel(-1) == ui::UIMotionFeel::Crisp);
    CHECK(ui::ClampUIMotionFeel(99) == ui::UIMotionFeel::Crisp);

    // WCAG 2.2 contrast invariants & zero harsh #FFFFFF glare across all 4 themes.
    constexpr std::array<ui::UIThemeStyle, 4> kThemes = {
        ui::UIThemeStyle::MidnightSlate,
        ui::UIThemeStyle::ChrysmAzure,
        ui::UIThemeStyle::WarmPaper,
        ui::UIThemeStyle::HighContrast,
    };
    for (const ui::UIThemeStyle style : kThemes)
    {
        ui::UITheme th = ui::MakeNeutralTheme();
        ui::ApplyThemeStyle(th, style);
        const float min_req = (style == ui::UIThemeStyle::HighContrast) ? 7.0F : 4.5F;
        for (const ui::Color4 fg : {th.text_primary, th.text_secondary, th.text_muted, th.accent})
        {
            for (const ui::Color4 bg : {th.backdrop, th.rail, th.card, th.card_active})
            {
                CHECK(ui::ContrastRatio(fg, bg) >= min_req);
            }
        }
        // Zero harsh pure #FFFFFF glare.
        CHECK(std::max({th.text_primary.r, th.text_primary.g, th.text_primary.b}) < 0.99F);
        if (style == ui::UIThemeStyle::HighContrast)
        {
            CHECK(th.strong_focus_outline);
            CHECK(ui::ContrastRatio(th.border, th.backdrop) >= 3.0F);
        }
        else
        {
            CHECK_FALSE(th.strong_focus_outline);
        }
    }

    // Safe-zone geometry, bounded card aspect, and 1:1 uniform square-pixel scaling across
    // 4:3, 16:10, 16:9, 21:9, and 32:9 viewports.
    constexpr std::array<ui::Vec2, 5> kViewports = {{
        {960.0F, 720.0F}, // 4:3
        {1280.0F, 800.0F}, // 16:10 (Steam Deck)
        {1920.0F, 1080.0F}, // 16:9
        {2560.0F, 1080.0F}, // 21:9
        {3840.0F, 1080.0F}, // 32:9
    }};
    constexpr std::array<ui::UILayoutStyle, 4> kLayouts = {
        ui::UILayoutStyle::Modern,
        ui::UILayoutStyle::Compact,
        ui::UILayoutStyle::Handheld,
        ui::UILayoutStyle::Classic,
    };
    for (const ui::Vec2 vp : kViewports)
    {
        const ui::UIFrame fr = ui::MakeFrame(vp, 1.0F, {0.0F, 0.0F, vp.x, vp.y});
        // Uniform 1:1 square-pixel scaling regardless of viewport aspect ratio.
        CHECK(std::fabs(fr.scale_x - fr.scale_y) < 0.001F);
        const ui::Rect safe = fr.Safe();
        for (const ui::UILayoutStyle style : kLayouts)
        {
            const ui::UILayoutSpec spec = ui::ResolveLayoutSpec(style);
            CHECK(spec.min_font_px >= 12.0F);
            const ui::Rect panel = ui::ComputeMenuPanelRect(fr, style, false, 1.0F, 0.90F);
            // Strictly inside viewport safe zone.
            const float min_inset_x = safe.W() * spec.safe_inset_frac - 0.5F;
            const float min_inset_y = safe.H() * spec.safe_inset_frac - 0.5F;
            CHECK(panel.x0 >= safe.x0 + min_inset_x);
            CHECK(panel.x1 <= safe.x1 - min_inset_x);
            CHECK(panel.y0 >= safe.y0 + min_inset_y);
            CHECK(panel.y1 <= safe.y1 - min_inset_y);
            // Bounded card aspect ratio: never stretched into a wide banner on 21:9 or 32:9.
            const float card_aspect = panel.W() / std::max(1.0F, panel.H());
            CHECK(card_aspect <= spec.max_card_aspect + 0.01F);
        }
        // Compact is strictly tighter than Modern, Handheld uses 90% SMPTE safe zone.
        const ui::Rect modern =
            ui::ComputeMenuPanelRect(fr, ui::UILayoutStyle::Modern, false, 1.0F, 0.90F);
        const ui::Rect compact =
            ui::ComputeMenuPanelRect(fr, ui::UILayoutStyle::Compact, false, 1.0F, 0.90F);
        CHECK(compact.W() < modern.W());
        CHECK(compact.H() < modern.H());
        CHECK(ui::ResolveLayoutSpec(ui::UILayoutStyle::Compact).preview_width_frac <= 0.22F + kEps);
        CHECK(ui::ResolveLayoutSpec(ui::UILayoutStyle::Modern).preview_width_frac <= 0.27F + kEps);
        CHECK(ui::ResolveLayoutSpec(ui::UILayoutStyle::Handheld).safe_inset_frac >= 0.05F - kEps);
    }

    // Motion feel invariants: zero lockout, Instant snaps, Crisp <= 100ms, flash_reduction snaps.
    CHECK(ui::MotionFadeSpeedPerSec(ui::UIMotionFeel::Instant, false) == 0.0F);
    CHECK(ui::MotionFadeSpeedPerSec(ui::UIMotionFeel::Crisp, true) == 0.0F);
    CHECK(ui::MotionFadeSpeedPerSec(ui::UIMotionFeel::Fluid, true) == 0.0F);
    CHECK(ui::MotionFadeSpeedPerSec(ui::UIMotionFeel::Crisp, false) >= 10.0F);
    float vel = 0.0F;
    CHECK(ui::StepMotionSpring(0.0F, vel, 1.0F, 0.016F, ui::UIMotionFeel::Instant, false) == 1.0F);
    vel = 0.0F;
    CHECK(ui::StepMotionSpring(0.0F, vel, 1.0F, 0.016F, ui::UIMotionFeel::Fluid, true) == 1.0F);
    vel = 0.0F;
    float pos = 0.0F;
    for (int i = 0; i < 6; ++i) // ~96ms @ 60Hz
    {
        pos = ui::StepMotionSpring(pos, vel, 1.0F, 0.016F, ui::UIMotionFeel::Crisp, false);
    }
    CHECK(pos > 0.85F);
}

void TestOverlayStackAndNotifications()
{
    auto make_entry = [](std::string_view id, ui::OverlayBand band, bool blocks = false,
                         std::uint32_t pack = 0U, std::uint64_t gen = 0U)
    {
        ui::OverlayEntry e{};
        e.id = std::string{id};
        e.band = band;
        e.owner_pack_id = pack;
        e.generation = gen;
        e.visible = true;
        e.blocks_lower_input = blocks;
        return e;
    };
    ui::OverlayStack stack;
    CHECK(stack.Empty());
    CHECK(stack.PushOverlay(make_entry("hud", ui::OverlayBand::BaseHud)));
    CHECK(stack.PushOverlay(make_entry("toast", ui::OverlayBand::Toasts)));
    CHECK(stack.PushOverlay(make_entry("mod_dialog", ui::OverlayBand::Dialogue, true, 42U, 7U)));
    CHECK(stack.TopBlockingBand() == ui::OverlayBand::Dialogue);
    CHECK(!stack.CanReceiveInput(ui::OverlayBand::BaseHud));
    CHECK(stack.CanReceiveInput(ui::OverlayBand::Dialogue));
    CHECK(stack.CanReceiveInput(ui::OverlayBand::Toasts));
    CHECK(stack.FocusedOverlay() != nullptr);
    CHECK(stack.FocusedOverlay()->id == "mod_dialog");

    CHECK(stack.SetVisible("mod_dialog", false));
    CHECK(!stack.TopBlockingBand().has_value());
    CHECK(stack.CanReceiveInput(ui::OverlayBand::BaseHud));
    CHECK(stack.RemoveByOwner(42U, 7U) == 1U);
    CHECK(stack.Find("mod_dialog") == nullptr);
    CHECK(stack.Count() == 2U);

    auto make_note = [](std::string_view key, ui::NotificationSeverity sev, float ttl)
    {
        ui::Notification n{};
        n.dedup_key = std::string{key};
        n.severity = sev;
        n.ttl_seconds = ttl;
        return n;
    };
    ui::NotificationQueue queue(2U);
    ui::Notification n1 = make_note("save_ok", ui::NotificationSeverity::Info, 1.0F);
    n1.action.action_id = "open_saves";
    n1.action.owner_pack_id = 3U;
    n1.action.generation = 9U;
    const std::uint64_t s1 = queue.PushNotification(std::move(n1));
    CHECK(queue.ResolveAction(s1, 3U, 9U) == std::string_view{"open_saves"});
    CHECK(!queue.ResolveAction(s1, 3U, 10U).has_value());
    const std::uint64_t s2 =
        queue.PushNotification(make_note("save_ok", ui::NotificationSeverity::Success, 2.0F));
    CHECK(queue.Size() == 1U);
    CHECK(queue.FindBySequence(s2) != nullptr);
    CHECK(queue.FindBySequence(s2)->update_count == 2U);
    (void)queue.PushNotification(make_note("err", ui::NotificationSeverity::Error, 5.0F));
    (void)queue.PushNotification(make_note("warn", ui::NotificationSeverity::Warning, 5.0F));
    CHECK(queue.Size() == 2U);
    CHECK(queue.FindByDedupKey("save_ok") == nullptr);
    CHECK(queue.FindByDedupKey("err") != nullptr);
    CHECK(queue.Tick(6.0F) == 2U);
    CHECK(queue.Empty());
}

void TestOverlayProviderAndRmlUiSeam()
{
    HeadlessGui gui;
    const std::array<ui::Vec2, 4> aspects = {
        {{1024.0F, 768.0F}, {1280.0F, 720.0F}, {2560.0F, 1080.0F}, {3840.0F, 1080.0F}}};
    for (const ui::Vec2 size : aspects)
    {
        const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
        runtime::UISettings settings{};
        settings.layout_style = runtime::kUILayoutHandheld;
        settings.theme_style = runtime::kUIThemeHighContrast;
        settings.motion_feel = runtime::kUIMotionInstant;
        settings.flash_reduction = true;
        const ui::OverlayStyleBinding binding = ui::BuildOverlayStyleBinding(settings, frame);
        CHECK(binding.layout_class == "layout-handheld");
        CHECK(binding.theme_class == "theme-high-contrast");
        CHECK(binding.motion_class == "motion-instant");
        CHECK(binding.body_classes.find("flash-reduction") != std::string::npos);
        CHECK(binding.safe_panel.W() <= binding.safe_panel.H() * 1.79F);
        const std::string tokens = ui::BuildThemeTokensRcss(binding);
        CHECK(tokens.find(".ui-confirm-modal") != std::string::npos);
        CHECK(tokens.find(".ui-safe-zone") != std::string::npos);
    }

    // Native canvas fallback provider always initializes and emits draw commands.
    {
        std::unique_ptr<ui::IUIOverlayProvider> fallback = ui::CreateOverlayProvider(false);
        CHECK(fallback != nullptr);
        if (fallback == nullptr)
        {
            return;
        }
        CHECK(fallback->Kind() == ui::OverlayProviderKind::NativeCanvas);
        const ui::UIFrame frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 1280.0F, 720.0F});
        CHECK(fallback->Initialize(frame));
        CHECK(fallback->LoadDocument(ui::kConfirmModalRmlPath));
        runtime::UISettings settings{};
        settings.theme_style = runtime::kUIThemeWarmPaper;
        fallback->ApplySettings(settings, frame);
        gui.backend->BeginFrame(frame.size);
        fallback->Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        const ui::DrawFrameData draw = gui.backend->CaptureDrawData();
        CHECK(!draw.cmds.empty());
        CHECK(!draw.indices.empty());
        fallback->Shutdown();
    }

    // Active provider (RmlUi when built with BOF3_ENABLE_RMLUI + local RmlUi, else fallback).
    {
        std::unique_ptr<ui::IUIOverlayProvider> provider = ui::CreateOverlayProvider(true);
        CHECK(provider != nullptr);
        if (provider == nullptr)
        {
            return;
        }
        const ui::UIFrame frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 1280.0F, 720.0F});
        CHECK(provider->Initialize(frame));
        CHECK(provider->LoadDocument(ui::kConfirmModalRmlPath));

        if (ui::IsRmlUiOverlayAvailable())
        {
            CHECK(provider->Kind() == ui::OverlayProviderKind::RmlUi);
            CHECK(ui::ActiveRmlUiHostCount() == 1U);

            gui.backend->BeginFrame(frame.size);
            provider->Render(*gui.backend, frame, true);
            gui.backend->EndFrame();
            const ui::DrawFrameData draw1 = gui.backend->CaptureDrawData();
            CHECK(!provider->LastFrame().commands.empty());
            CHECK(!provider->LastFrame().vertices.empty());
            CHECK(!provider->LastFrame().textures.empty());
            CHECK(!draw1.cmds.empty());
            CHECK(draw1.textures.size() >= 2U); // Atlas + RmlUi glyph/image texture.

            // Theme + layout switch invalidates cache and binds new classes cleanly.
            runtime::UISettings settings{};
            settings.layout_style = runtime::kUILayoutCompact;
            settings.theme_style = runtime::kUIThemeChrysmAzure;
            settings.motion_feel = runtime::kUIMotionFluid;
            provider->ApplySettings(settings, frame);
            CHECK(provider->StyleBinding().theme_class == "theme-chrysm-azure");
            gui.backend->BeginFrame(frame.size);
            provider->Render(*gui.backend, frame, true);
            gui.backend->EndFrame();
            CHECK(!provider->LastFrame().commands.empty());

            // Verify strict 3-tier resolution independence: changing game_res (1x/2x/4x)
            // never changes dp_ratio, platform_res, safe_panel, or emitted geometry.
            const ui::UIFrame deck_1x =
                ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
            const ui::UIFrame deck_4x =
                ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 1280.0F, 960.0F});
            const ui::OverlayResolutionSpec res_1x = ui::ResolveOverlayResolution(deck_1x);
            const ui::OverlayResolutionSpec res_4x = ui::ResolveOverlayResolution(deck_4x);
            CHECK(res_1x.platform_width == 1280);
            CHECK(res_1x.platform_height == 800);
            CHECK(res_1x.dp_ratio == 1.0F);
            CHECK(res_4x.platform_width == res_1x.platform_width);
            CHECK(res_4x.platform_height == res_1x.platform_height);
            CHECK(res_4x.dp_ratio == res_1x.dp_ratio);

            // Doubling client->platform DPI doubles RmlUi physical viewport while keeping
            // logical client_res identical.
            const ui::UIFrame hidpi =
                ui::MakeFrame({1280.0F, 800.0F}, 2.0F, {0.0F, 0.0F, 320.0F, 240.0F});
            const ui::OverlayResolutionSpec res_hidpi = ui::ResolveOverlayResolution(hidpi);
            CHECK(res_hidpi.platform_width == 2560);
            CHECK(res_hidpi.platform_height == 1600);
            CHECK(res_hidpi.client_width == 1280.0F);
            CHECK(res_hidpi.dp_ratio == 2.0F);

            // Verify RmlUi frame cache hit helper, dp_ratio scaling, and embedded font measurement.
            std::unique_ptr<ui::IOverlayHost> host = ui::CreateRmlUiOverlayHost();
            CHECK(host != nullptr);
            if (host == nullptr)
            {
                provider->Shutdown();
                return;
            }
            CHECK(host->Initialize(640, 360, "cache_probe"));
            CHECK(ui::ActiveRmlUiHostCount() == 2U);
            CHECK(host->LoadEmbeddedModernFonts());
            CHECK(host->MeasureTextWidth("Hello BOF3", 18) > 0);
            CHECK(host->LoadDocument(ui::kConfirmModalRmlPath));
            ui::OverlayFrameOutput cache;
            ui::OverlayTextureCache tex_cache;
            gui.backend->BeginFrame({640.0F, 360.0F});
            CHECK(
                !ui::EmitOverlayFrame(*host, cache, *gui.backend, tex_cache, 640, 360, 1.0F, true));
            CHECK(
                ui::EmitOverlayFrame(*host, cache, *gui.backend, tex_cache, 640, 360, 1.0F, true));
            // Changing dp_ratio invalidates cache and scales to physical pixels.
            CHECK(!ui::EmitOverlayFrame(*host, cache, *gui.backend, tex_cache, 1280, 720, 2.0F,
                                        true));
            CHECK(host->DensityIndependentPixelRatio() == 2.0F);
            tex_cache.Clear(*gui.backend);
            gui.backend->EndFrame();
            host->Shutdown();
            CHECK(ui::ActiveRmlUiHostCount() == 1U);
        }
        else
        {
            CHECK(provider->Kind() == ui::OverlayProviderKind::NativeCanvas);
        }

        provider->Shutdown();
        CHECK(ui::ActiveRmlUiHostCount() == 0U);
    }
}

[[nodiscard]] runtime::BakedUISkin MakeSyntheticBakedSkin()
{
    runtime::BakedUISkin skin{};
    skin.width = 64;
    skin.height = 64;
    skin.source_hash = 0x123456789ABCDEF0ULL;
    skin.rgba.assign(
        static_cast<std::size_t>(skin.width) * static_cast<std::size_t>(skin.height) * 4U, 0U);
    auto fill_rect = [&](int rx, int ry, int rw, int rh, std::uint8_t r, std::uint8_t g,
                         std::uint8_t b, std::uint8_t a) -> runtime::SkinUvRect
    {
        for (int y = ry; y < ry + rh; ++y)
        {
            for (int x = rx; x < rx + rw; ++x)
            {
                const std::size_t off =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(skin.width) +
                     static_cast<std::size_t>(x)) *
                    4U;
                skin.rgba[off] = r;
                skin.rgba[off + 1U] = g;
                skin.rgba[off + 2U] = b;
                skin.rgba[off + 3U] = a;
            }
        }
        return runtime::SkinUvRect{
            .u0 = static_cast<float>(rx) / static_cast<float>(skin.width),
            .v0 = static_cast<float>(ry) / static_cast<float>(skin.height),
            .u1 = static_cast<float>(rx + rw) / static_cast<float>(skin.width),
            .v1 = static_cast<float>(ry + rh) / static_cast<float>(skin.height),
            .width = rw,
            .height = rh,
        };
    };

    skin.frame = runtime::SkinNineSlice{
        .u0 = 0.0F,
        .v0 = 0.0F,
        .u1 = 0.5F,
        .v1 = 0.5F,
        .inner_u0 = 0.125F,
        .inner_v0 = 0.125F,
        .inner_u1 = 0.375F,
        .inner_v1 = 0.375F,
        .border_l = 8.0F,
        .border_t = 8.0F,
        .border_r = 8.0F,
        .border_b = 8.0F,
    };
    skin.window_frame.tl = fill_rect(0, 0, 8, 8, 224U, 196U, 112U, 255U);
    skin.window_frame.t = fill_rect(8, 0, 8, 8, 180U, 160U, 104U, 255U);
    skin.window_frame.tr = fill_rect(16, 0, 8, 8, 224U, 196U, 112U, 255U);
    skin.window_frame.l = fill_rect(0, 8, 8, 8, 140U, 132U, 96U, 255U);
    skin.window_frame.fill = fill_rect(8, 8, 8, 8, 32U, 48U, 96U, 240U);
    skin.window_frame.r = fill_rect(16, 8, 8, 8, 140U, 132U, 96U, 255U);
    skin.window_frame.bl = fill_rect(0, 16, 8, 8, 224U, 196U, 112U, 255U);
    skin.window_frame.b = fill_rect(8, 16, 8, 8, 180U, 160U, 104U, 255U);
    skin.window_frame.br = fill_rect(16, 16, 8, 8, 224U, 196U, 112U, 255U);
    skin.panel_tile = skin.window_frame.fill;
    skin.cursor = fill_rect(24, 0, 16, 12, 248U, 228U, 120U, 255U);
    // Inject a low-alpha fringe pixel to verify clean alpha matte suppression.
    skin.rgba[(0U * 64U + 24U) * 4U + 3U] = 4U;
    skin.icons16[0] = fill_rect(0, 32, 16, 16, 72U, 200U, 136U, 255U);
    skin.icons16[1] = fill_rect(16, 32, 16, 16, 88U, 144U, 236U, 255U);
    skin.scrollbar_thumb = fill_rect(40, 0, 8, 16, 196U, 188U, 164U, 255U);
    return skin;
}

void TestGameUiTextureBridgeAndNativeThemes()
{
    // 1. URI parsing and traversal rejection.
    CHECK(ui::ParseGameUiTextureUri("game://ui/window_frame") ==
          ui::GameUiTextureToken::WindowFrame);
    CHECK(ui::ParseGameUiTextureUri("game://ui/corner_ornament?v=1") ==
          ui::GameUiTextureToken::CornerOrnament);
    CHECK(ui::ParseGameUiTextureUri("game://ui/cursor#active") == ui::GameUiTextureToken::Cursor);
    CHECK(ui::ParseGameUiTextureUri("game://ui/hp_bar") == ui::GameUiTextureToken::HpBar);
    CHECK(ui::ParseGameUiTextureUri("game://ui/ap_bar") == ui::GameUiTextureToken::ApBar);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_item") == ui::GameUiTextureToken::IconItem);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_magic") == ui::GameUiTextureToken::IconMagic);
    CHECK(ui::ParseGameUiTextureUri("game://ui/divider") == ui::GameUiTextureToken::Divider);
    CHECK(!ui::ParseGameUiTextureUri("game://ui/").has_value());
    CHECK(!ui::ParseGameUiTextureUri("game://ui/unknown_token").has_value());
    CHECK(!ui::ParseGameUiTextureUri("game://ui/../cursor").has_value());
    CHECK(!ui::ParseGameUiTextureUri("http://example.com/cursor.png").has_value());

    // 2. Disc-free procedural fallback is 100% deterministic across all tokens.
    ui::GameUiTextureBridge bridge;
    for (std::size_t i = 0U; i < static_cast<std::size_t>(ui::GameUiTextureToken::Count); ++i)
    {
        const auto token = static_cast<ui::GameUiTextureToken>(i);
        const ui::GameUiTextureData tex = bridge.ResolveToken(token);
        CHECK(tex.Valid());
        CHECK(tex.source == ui::GameUiTextureSource::ProceduralFallback);
        const bool any_opaque =
            std::ranges::any_of(tex.rgba, [](std::uint8_t byte) noexcept { return byte > 0U; });
        CHECK(any_opaque);
    }
    const auto wf_proc = bridge.ResolveUri("game://ui/window_frame");
    CHECK(wf_proc.has_value());
    CHECK(wf_proc->width == 64);
    CHECK(wf_proc->height == 64);

    // 3. Live disc BakedUISkin extraction + 2x/4x modernization + alpha matte cleanup.
    const runtime::BakedUISkin synthetic_skin = MakeSyntheticBakedSkin();
    CHECK(synthetic_skin.Valid());
    bridge.SetBakedSkin(&synthetic_skin);
    const auto wf_disc_2x = bridge.ResolveUri("game://ui/window_frame");
    CHECK(wf_disc_2x.has_value());
    CHECK(wf_disc_2x->source == ui::GameUiTextureSource::DiscExtracted);
    CHECK(wf_disc_2x->width == 64);
    CHECK(wf_disc_2x->height == 64);
    const auto cursor_disc = bridge.ResolveToken(ui::GameUiTextureToken::Cursor);
    CHECK(cursor_disc.Valid());
    CHECK(cursor_disc.source == ui::GameUiTextureSource::DiscExtracted);
    CHECK(cursor_disc.width == 32);
    CHECK(cursor_disc.height == 24);
    CHECK(cursor_disc.rgba[3U] == 0U); // Fringe alpha pixel was matted to 0.

    ui::GameUiTextureBridgeConfig cfg4x = bridge.Config();
    cfg4x.upscale = ui::GameUiModernizeScale::Scale4x;
    bridge.SetConfig(cfg4x);
    const auto wf_disc_4x = bridge.ResolveToken(ui::GameUiTextureToken::WindowFrame);
    CHECK(wf_disc_4x.Valid());
    CHECK(wf_disc_4x.width == 128);
    CHECK(wf_disc_4x.height == 128);

    // 4. Pack override precedence (PNG decoded via Wuffs beats disc extraction & fallback).
    static constexpr std::array<std::uint8_t, 74U> kTestPng2x2 = {
        0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU, 0x00U, 0x00U, 0x00U, 0x0DU, 0x49U,
        0x48U, 0x44U, 0x52U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x02U, 0x08U, 0x06U,
        0x00U, 0x00U, 0x00U, 0x72U, 0xB6U, 0x0DU, 0x24U, 0x00U, 0x00U, 0x00U, 0x11U, 0x49U, 0x44U,
        0x41U, 0x54U, 0x78U, 0x9CU, 0x63U, 0xB8U, 0xA3U, 0x61U, 0xF3U, 0x1FU, 0x84U, 0x19U, 0x60U,
        0x0CU, 0x00U, 0x4FU, 0xF4U, 0x08U, 0xFDU, 0xA3U, 0xACU, 0x5CU, 0x36U, 0x00U, 0x00U, 0x00U,
        0x00U, 0x49U, 0x45U, 0x4EU, 0x44U, 0xAEU, 0x42U, 0x60U, 0x82U};
    auto pack_reader = [](void*, std::string_view path, std::string& out) -> bool
    {
        if (path == "media/ui_textures/hd_pack/cursor.png")
        {
            out.assign(reinterpret_cast<const char*>(kTestPng2x2.data()), kTestPng2x2.size());
            return true;
        }
        return false;
    };
    bridge.SetFileLoader(ui::OverlayFileLoader{.ctx = nullptr, .read = pack_reader});
    ui::GameUiTextureBridgeConfig pack_cfg{};
    pack_cfg.active_pack = "hd_pack";
    pack_cfg.upscale = ui::GameUiModernizeScale::Scale2x;
    bridge.SetConfig(pack_cfg);
    const auto cursor_pack = bridge.ResolveUri("game://ui/cursor");
    CHECK(cursor_pack.has_value());
    CHECK(cursor_pack->source == ui::GameUiTextureSource::PackOverride);
    CHECK(cursor_pack->width == 2);
    CHECK(cursor_pack->height == 2);
    CHECK(cursor_pack->rgba[0U] == 220U);
    CHECK(cursor_pack->rgba[1U] == 40U);
    CHECK(cursor_pack->rgba[2U] == 60U);
    CHECK(cursor_pack->rgba[3U] == 255U);

    // Disabling pack overrides falls cleanly back to disc extraction.
    pack_cfg.allow_pack_overrides = false;
    bridge.SetConfig(pack_cfg);
    CHECK(bridge.ResolveToken(ui::GameUiTextureToken::Cursor).source ==
          ui::GameUiTextureSource::DiscExtracted);

    // 5. Builtin native_themes.rcss contains all 4 themes, ninepatch, and >=18dp handheld body.
    const std::string_view native_rcss = ui::BuiltinNativeThemesRcss();
    CHECK(native_rcss.find("game://ui/window_frame") != std::string_view::npos);
    CHECK(native_rcss.find("decorator: ninepatch(") != std::string_view::npos);
    CHECK(native_rcss.find("theme-classic-chrome") != std::string_view::npos);
    CHECK(native_rcss.find("theme-parchment-brass") != std::string_view::npos);
    CHECK(native_rcss.find("theme-translucent-obsidian") != std::string_view::npos);
    CHECK(native_rcss.find("theme-compact-handheld") != std::string_view::npos);
    CHECK(native_rcss.find("font-size: 18dp;") != std::string_view::npos);

    // 6. RmlUi LoadTexture wiring + ninepatch + strict single-authority zero-pixel bypass.
    if (ui::IsRmlUiOverlayAvailable())
    {
        HeadlessGui gui;
        std::unique_ptr<ui::IUIOverlayProvider> provider = ui::CreateOverlayProvider(true);
        CHECK(provider != nullptr);
        if (provider == nullptr)
        {
            return;
        }
        const ui::UIFrame frame =
            ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(provider->Initialize(frame));
        provider->SetTextureBridge(&bridge);

        constexpr std::string_view kNativePanelRml = R"rml(
<rml>
<head>
    <title>Native Panel</title>
    <link type="text/rcss" href="ui/theme_tokens.rcss" />
    <link type="text/rcss" href="ui/native_themes.rcss" />
</head>
<body class="ui-root theme-classic-chrome">
    <div id="overlay-safe-zone" class="ui-safe-zone">
        <div class="ui-native-panel">
            <span class="ui-native-corner"></span>
            <span class="ui-native-cursor"></span>
            <span class="ui-native-title">Status</span>
            <div class="ui-native-divider"></div>
            <div class="ui-native-body">
                <span class="ui-native-icon-item"></span>
                <span class="ui-native-hp-bar"></span>
                <span class="ui-native-icon-magic"></span>
                <span class="ui-native-ap-bar"></span>
            </div>
        </div>
    </div>
</body>
</rml>
)rml";
        CHECK(provider->LoadDocumentFromMemory(kNativePanelRml));

        // Strict zero-pixel bypass when GameNativeOnly (default replacement gate).
        provider->SetReplacementGate(ui::OverlayReplacementGate{
            .authority = ui::OverlayRenderAuthority::GameNativeOnly,
            .replaced_screen_mask = 0U,
            .native_draw_suppressed = false,
            .game_state_bound = false,
        });
        gui.backend->BeginFrame(frame.size);
        provider->Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(provider->LastFrame().vertices.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Strict zero-pixel bypass when native draw is NOT suppressed (prevents double HUD).
        provider->SetReplacementGate(ui::OverlayReplacementGate{
            .authority = ui::OverlayRenderAuthority::RmlUiExclusive,
            .replaced_screen_mask = 1U,
            .native_draw_suppressed = false,
            .game_state_bound = true,
        });
        gui.backend->BeginFrame(frame.size);
        provider->Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Strict zero-pixel bypass when in Vanilla / Classic layout mode.
        runtime::UISettings classic_settings{};
        classic_settings.layout_style = runtime::kUILayoutClassic;
        provider->ApplySettings(classic_settings, frame);
        provider->SetReplacementGate(ui::OverlayReplacementGate{
            .authority = ui::OverlayRenderAuthority::RmlUiExclusive,
            .replaced_screen_mask = 1U,
            .native_draw_suppressed = true,
            .game_state_bound = true,
        });
        gui.backend->BeginFrame(frame.size);
        provider->Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Authorized exclusive RmlUi render (native suppressed + game state bound +
        // Modern/Handheld).
        runtime::UISettings handheld_settings{};
        handheld_settings.layout_style = runtime::kUILayoutHandheld;
        handheld_settings.theme_style = runtime::kUIThemeWarmPaper;
        provider->ApplySettings(handheld_settings, frame);
        gui.backend->BeginFrame(frame.size);
        provider->Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(!provider->LastFrame().commands.empty());
        CHECK(!provider->LastFrame().vertices.empty());
        const bool has_ninepatch_frame_tex = std::ranges::any_of(
            provider->LastFrame().textures,
            [](const ui::OverlayTexture& t) noexcept { return t.width == 64 && t.height == 64; });
        CHECK(has_ninepatch_frame_tex);
        CHECK(!gui.backend->CaptureDrawData().cmds.empty());

        provider->Shutdown();
    }
}

void TestOverlayResolutionIndependenceAndZeroPixelBypass()
{
    HeadlessGui gui;

    // 1. Extreme/non-finite DPI and client sizes clamp cleanly without overflow.
    {
        ui::UIFrame malformed{};
        malformed.size = {std::numeric_limits<float>::quiet_NaN(), -50.0F};
        malformed.dpi = std::numeric_limits<float>::infinity();
        const ui::OverlayResolutionSpec spec_nan = ui::ResolveOverlayResolution(malformed);
        CHECK(spec_nan.platform_width == 1);
        CHECK(spec_nan.platform_height == 1);
        CHECK(spec_nan.dp_ratio == 1.0F);

        const ui::UIFrame huge_dpi =
            ui::MakeFrame({1280.0F, 800.0F}, 64.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        const ui::OverlayResolutionSpec spec_huge = ui::ResolveOverlayResolution(huge_dpi);
        CHECK(spec_huge.dp_ratio == 8.0F);
        CHECK(spec_huge.platform_width == 10240);
        CHECK(spec_huge.platform_height == 6400);
    }

    // 2. NativeCanvas fallback enforces strict single-authority zero-pixel bypass too.
    {
        std::unique_ptr<ui::IUIOverlayProvider> fallback = ui::CreateOverlayProvider(false);
        CHECK(fallback != nullptr);
        if (fallback == nullptr)
        {
            return;
        }
        const ui::UIFrame deck =
            ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(fallback->Initialize(deck));

        // Inactive: zero loaded documents renders zero commands.
        gui.backend->BeginFrame(deck.size);
        fallback->Render(*gui.backend, deck, true);
        gui.backend->EndFrame();
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        CHECK(fallback->LoadDocument(ui::kConfirmModalRmlPath));

        // Classic layout bypasses even without an explicit replacement gate.
        runtime::UISettings classic{};
        classic.layout_style = runtime::kUILayoutClassic;
        fallback->ApplySettings(classic, deck);
        gui.backend->BeginFrame(deck.size);
        fallback->Render(*gui.backend, deck, true);
        gui.backend->EndFrame();
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Vanilla mode bypasses even under Modern layout.
        runtime::UISettings modern{};
        modern.layout_style = runtime::kUILayoutModern;
        fallback->ApplySettings(modern, deck);
        fallback->SetVanillaMode(true);
        gui.backend->BeginFrame(deck.size);
        fallback->Render(*gui.backend, deck, true);
        gui.backend->EndFrame();
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Hidden overlay stack bypasses.
        fallback->SetVanillaMode(false);
        ui::OverlayEntry entry{};
        entry.id = "modal";
        entry.band = ui::OverlayBand::Menus;
        entry.visible = false;
        CHECK(fallback->Stack().PushOverlay(entry));
        gui.backend->BeginFrame(deck.size);
        fallback->Render(*gui.backend, deck, true);
        gui.backend->EndFrame();
        CHECK(gui.backend->CaptureDrawData().cmds.empty());
        CHECK(fallback->Stack().SetVisible("modal", true));
        gui.backend->BeginFrame(deck.size);
        fallback->Render(*gui.backend, deck, true);
        gui.backend->EndFrame();
        CHECK(!gui.backend->CaptureDrawData().cmds.empty());
        fallback->Shutdown();
    }

    if (!ui::IsRmlUiOverlayAvailable())
    {
        return;
    }

    // 3. Full 3-tier resolution independence across 4:3, 16:10 (Steam Deck), 16:9, 21:9, 32:9,
    //    overscan safe-area insets, and HiDPI/Retina (1.25x, 1.5x, 2.0x).
    {
        std::unique_ptr<ui::IUIOverlayProvider> provider = ui::CreateOverlayProvider(true);
        CHECK(provider != nullptr);
        if (provider == nullptr)
        {
            return;
        }
        const ui::UIFrame init_frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(provider->Initialize(init_frame));
        CHECK(provider->LoadDocument(ui::kConfirmModalRmlPath));

        struct ViewportCase
        {
            ui::Vec2 client;
            float dpi;
            bool inset_safe;
        };

        constexpr std::array<ViewportCase, 9> kCases = {{
            {{640.0F, 480.0F}, 1.0F, false}, // 4:3 small
            {{960.0F, 720.0F}, 1.0F, false}, // 4:3
            {{1280.0F, 800.0F}, 1.0F, false}, // 16:10 Steam Deck
            {{1280.0F, 800.0F}, 2.0F, false}, // 16:10 HiDPI / Retina
            {{1920.0F, 1080.0F}, 1.0F, false}, // 16:9
            {{1920.0F, 1080.0F}, 1.5F, true}, // 16:9 fractional HiDPI + TV overscan safe area
            {{1920.0F, 1080.0F}, 2.0F, false}, // 16:9 4K Retina (3840x2160 physical)
            {{2560.0F, 1080.0F}, 1.0F, false}, // 21:9 ultrawide
            {{3840.0F, 1080.0F}, 1.0F, false}, // 32:9 super-ultrawide
        }};

        for (const ViewportCase& vc : kCases)
        {
            const ui::Rect safe_in = vc.inset_safe
                                         ? ui::Rect{vc.client.x * 0.05F, vc.client.y * 0.05F,
                                                    vc.client.x * 0.95F, vc.client.y * 0.95F}
                                         : ui::Rect{};
            const ui::UIFrame fr_1x =
                ui::MakeFrame(vc.client, vc.dpi, {0.0F, 0.0F, 320.0F, 240.0F}, safe_in);
            const ui::UIFrame fr_4x =
                ui::MakeFrame(vc.client, vc.dpi, {0.0F, 0.0F, 1280.0F, 960.0F}, safe_in);

            gui.backend->BeginFrame(fr_1x.size);
            provider->Render(*gui.backend, fr_1x, true);
            gui.backend->EndFrame();
            const ui::DrawFrameData draw_1x = gui.backend->CaptureDrawData();

            gui.backend->BeginFrame(fr_4x.size);
            provider->Render(*gui.backend, fr_4x, true);
            gui.backend->EndFrame();
            const ui::DrawFrameData draw_4x = gui.backend->CaptureDrawData();

            CHECK(!draw_1x.cmds.empty());
            CHECK(!draw_1x.vertices.empty());
            // Changing game_res (1x vs 4x) emits bit-for-bit identical UI geometry.
            CHECK(draw_1x.vertices.size() == draw_4x.vertices.size());
            CHECK(draw_1x.indices.size() == draw_4x.indices.size());
            for (std::size_t i = 0U; i < draw_1x.vertices.size(); ++i)
            {
                CHECK(draw_1x.vertices[i].x == draw_4x.vertices[i].x);
                CHECK(draw_1x.vertices[i].y == draw_4x.vertices[i].y);
            }

            const ui::OverlayStyleBinding& b = provider->StyleBinding();
            CHECK(b.resolution.platform_width ==
                  static_cast<std::int32_t>(std::round(vc.client.x * vc.dpi)));
            CHECK(b.resolution.platform_height ==
                  static_cast<std::int32_t>(std::round(vc.client.y * vc.dpi)));
            CHECK(std::fabs(b.resolution.dp_ratio - vc.dpi) <= 1e-4F);
            CHECK(b.safe_panel.W() <= b.safe_panel.H() * 1.79F);
            CHECK(b.safe_panel.x0 >= fr_1x.Safe().x0 - 0.5F);
            CHECK(b.safe_panel.x1 <= fr_1x.Safe().x1 + 0.5F);

            // Every emitted vertex stays strictly inside the centered safe_panel (no clipping or
            // ultrawide stretching).
            float min_x = 1e9F;
            float max_x = -1e9F;
            float min_y = 1e9F;
            float max_y = -1e9F;
            for (const ui::DrawVertex& v : draw_1x.vertices)
            {
                min_x = std::min(min_x, v.x);
                max_x = std::max(max_x, v.x);
                min_y = std::min(min_y, v.y);
                max_y = std::max(max_y, v.y);
                CHECK(std::isfinite(v.u));
                CHECK(std::isfinite(v.v));
                CHECK(v.u >= -0.001F);
                CHECK(v.u <= 1.001F);
                CHECK(v.v >= -0.001F);
                CHECK(v.v <= 1.001F);
            }
            CHECK(min_x >= b.safe_panel.x0 - 2.0F);
            CHECK(max_x <= b.safe_panel.x1 + 2.0F);
            CHECK(min_y >= b.safe_panel.y0 - 2.0F);
            CHECK(max_y <= b.safe_panel.y1 + 2.0F);
        }

        // Compare 1280x800 @ 1.0x vs 1280x800 @ 2.0x logical vertex bounds (Retina parity).
        const ui::UIFrame deck_1x =
            ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        const ui::UIFrame deck_2x =
            ui::MakeFrame({1280.0F, 800.0F}, 2.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        const ui::DrawFrameData d1 = gui.backend->CaptureDrawData();

        gui.backend->BeginFrame(deck_2x.size);
        provider->Render(*gui.backend, deck_2x, true);
        gui.backend->EndFrame();
        const ui::DrawFrameData d2 = gui.backend->CaptureDrawData();

        auto bounds = [](const ui::DrawFrameData& df) -> ui::Rect
        {
            ui::Rect r{1e9F, 1e9F, -1e9F, -1e9F};
            for (const ui::DrawVertex& v : df.vertices)
            {
                r.x0 = std::min(r.x0, v.x);
                r.y0 = std::min(r.y0, v.y);
                r.x1 = std::max(r.x1, v.x);
                r.y1 = std::max(r.y1, v.y);
            }
            return r;
        };
        const ui::Rect b1 = bounds(d1);
        const ui::Rect b2 = bounds(d2);
        CHECK(std::fabs(b1.x0 - b2.x0) <= 2.0F);
        CHECK(std::fabs(b1.y0 - b2.y0) <= 2.0F);
        CHECK(std::fabs(b1.W() - b2.W()) <= 4.0F);
        CHECK(std::fabs(b1.H() - b2.H()) <= 4.0F);

        // 4. Strict single-authority zero-pixel bypass on RmlUi provider.
        //    (a) Vanilla mode bypasses even without replacement gate.
        provider->SetVanillaMode(true);
        CHECK(provider->IsVanillaMode());
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(provider->LastFrame().vertices.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        //    (b) Classic layout bypasses even without replacement gate.
        provider->SetVanillaMode(false);
        runtime::UISettings classic_cfg{};
        classic_cfg.layout_style = runtime::kUILayoutClassic;
        provider->ApplySettings(classic_cfg, deck_1x);
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        //    (c) Modern layout with replacement gate vanilla_mode=true bypasses.
        runtime::UISettings modern_cfg{};
        modern_cfg.layout_style = runtime::kUILayoutModern;
        provider->ApplySettings(modern_cfg, deck_1x);
        provider->SetReplacementGate(ui::OverlayReplacementGate{
            .authority = ui::OverlayRenderAuthority::RmlUiExclusive,
            .replaced_screen_mask = 1U,
            .native_draw_suppressed = true,
            .game_state_bound = true,
            .vanilla_mode = true,
        });
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        //    (d) Inactive via hidden stack bypasses cleanly.
        provider->ClearReplacementGate();
        ui::OverlayEntry stack_entry{};
        stack_entry.id = "confirm";
        stack_entry.band = ui::OverlayBand::Menus;
        stack_entry.visible = false;
        CHECK(provider->Stack().PushOverlay(stack_entry));
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        //    (e) Inactive via zero loaded documents bypasses cleanly.
        provider->Stack().Clear();
        provider->UnloadAllDocuments();
        gui.backend->BeginFrame(deck_1x.size);
        provider->Render(*gui.backend, deck_1x, true);
        gui.backend->EndFrame();
        CHECK(provider->LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        provider->Shutdown();
    }

    // 5. Live GameUiTextureBridge hot-swap via Revision() + HiDPI glyph atlas growth safety.
    {
        ui::GameUiTextureBridge bridge;
        std::unique_ptr<ui::IUIOverlayProvider> provider = ui::CreateOverlayProvider(true);
        CHECK(provider != nullptr);
        if (provider == nullptr)
        {
            return;
        }
        const ui::UIFrame retina =
            ui::MakeFrame({1280.0F, 800.0F}, 2.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(provider->Initialize(retina));
        provider->SetTextureBridge(&bridge);
        runtime::UISettings hc_cfg{};
        hc_cfg.layout_style = runtime::kUILayoutHandheld;
        hc_cfg.theme_style = runtime::kUIThemeHighContrast;
        provider->ApplySettings(hc_cfg, retina);

        constexpr std::string_view kAtlasStressRml = R"rml(
<rml>
<head>
    <title>Atlas Stress</title>
    <link type="text/rcss" href="ui/theme_tokens.rcss" />
    <link type="text/rcss" href="ui/native_themes.rcss" />
</head>
<body class="ui-root layout-handheld theme-high-contrast">
    <div id="overlay-safe-zone" class="ui-safe-zone">
        <div class="ui-native-panel">
            <div class="ui-native-title">ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789</div>
            <div class="ui-native-body">abcdefghijklmnopqrstuvwxyz !?@#$%&amp;*()[]{}+=-_/:;.,</div>
            <div class="ui-native-body">Breath of Fire III Chrysm Dragon Ryu Nina Garr Rei Teepo Momo Peco</div>
        </div>
    </div>
</body>
</rml>
)rml";
        CHECK(provider->LoadDocumentFromMemory(kAtlasStressRml));

        // Initial render uses 2x procedural window_frame (64x64).
        gui.backend->BeginFrame(retina.size);
        provider->Render(*gui.backend, retina, true);
        gui.backend->EndFrame();
        const bool has_64 = std::ranges::any_of(provider->LastFrame().textures,
                                                [](const ui::OverlayTexture& t) noexcept
                                                { return t.width == 64 && t.height == 64; });
        CHECK(has_64);
        for (const ui::DrawVertex& v : gui.backend->CaptureDrawData().vertices)
        {
            CHECK(v.u >= -0.001F);
            CHECK(v.u <= 1.001F);
            CHECK(v.v >= -0.001F);
            CHECK(v.v <= 1.001F);
        }

        // Mutate bridge in-place (disc skin + 4x upscale) WITHOUT re-calling SetTextureBridge.
        const runtime::BakedUISkin skin = MakeSyntheticBakedSkin();
        bridge.SetBakedSkin(&skin);
        ui::GameUiTextureBridgeConfig cfg4x = bridge.Config();
        cfg4x.upscale = ui::GameUiModernizeScale::Scale4x;
        bridge.SetConfig(cfg4x);

        gui.backend->BeginFrame(retina.size);
        provider->Render(*gui.backend, retina, true);
        gui.backend->EndFrame();
        const bool has_128 = std::ranges::any_of(provider->LastFrame().textures,
                                                 [](const ui::OverlayTexture& t) noexcept
                                                 { return t.width == 128 && t.height == 128; });
        CHECK(has_128);

        provider->Shutdown();
    }
}

} // namespace
} // namespace ui_test_suite

TEST_CASE("ui_components_markdown_test: markdown and schema1 theme")
{
    ui_test_suite::TestMarkdownParsingAndCache();
    ui_test_suite::TestSchema1Theme();
    ui_test_suite::TestModernUIThemesLayoutsAndMotion();
    ui_test_suite::TestOverlayStackAndNotifications();
    ui_test_suite::TestOverlayProviderAndRmlUiSeam();
    ui_test_suite::TestGameUiTextureBridgeAndNativeThemes();
    ui_test_suite::TestOverlayResolutionIndependenceAndZeroPixelBypass();
}
