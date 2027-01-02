#include "../test_util.h"
#include "engine/core/math/geometry.h"
#include "engine/core/text/utf8.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/platform/os/os.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/provider/overlay_stack.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/markdown.h"
#include "engine/ui/toolkit/mod_theme.h"
#include "engine/ui/toolkit/skin_atlas.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/gameplay.h"
#include "ui_raster.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <doctest.h>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string_view>

#if CORE_PLATFORM_WINDOWS
  #include <malloc.h>
#endif

BOF3_TEST_DEFINE_ALLOC_COUNTER()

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
    // Clamp bounds for motion feel.
    CHECK(ui::ClampUIMotionFeel(-1) == ui::UIMotionFeel::Crisp);
    CHECK(ui::ClampUIMotionFeel(99) == ui::UIMotionFeel::Crisp);

    // Safe-zone geometry, bounded card aspect, and 1:1 uniform square-pixel scaling across
    // 4:3, 16:10, 16:9, 21:9, and 32:9 viewports.
    constexpr std::array<ui::Vec2, 5> kViewports = {{
        {960.0F, 720.0F}, // 4:3
        {1280.0F, 800.0F}, // 16:10 (Steam Deck)
        {1920.0F, 1080.0F}, // 16:9
        {2560.0F, 1080.0F}, // 21:9
        {3840.0F, 1080.0F}, // 32:9
    }};
    for (const ui::Vec2 vp : kViewports)
    {
        const ui::UIFrame fr = ui::MakeFrame(vp, 1.0F, {0.0F, 0.0F, vp.x, vp.y});
        CHECK(std::fabs(fr.scale_x - fr.scale_y) < 0.001F);
        const ui::Rect safe = fr.Safe();
        for (const bool handheld : {false, true})
        {
            const ui::UILayoutSpec spec = ui::ResolveLayoutSpec(handheld);
            CHECK(spec.min_font_px >= 12.0F);
            const ui::Rect panel = ui::ComputeMenuPanelRect(fr, handheld, false, 1.0F, 0.90F);
            const float min_inset_x = safe.W() * spec.safe_inset_frac - 0.5F;
            const float min_inset_y = safe.H() * spec.safe_inset_frac - 0.5F;
            CHECK(panel.x0 >= safe.x0 + min_inset_x);
            CHECK(panel.x1 <= safe.x1 - min_inset_x);
            CHECK(panel.y0 >= safe.y0 + min_inset_y);
            CHECK(panel.y1 <= safe.y1 - min_inset_y);
            const float card_aspect = panel.W() / std::max(1.0F, panel.H());
            CHECK(card_aspect <= spec.max_card_aspect + 0.01F);
        }
        CHECK(ui::ResolveLayoutSpec(false).preview_width_frac <= 0.27F + kEps);
        CHECK(ui::ResolveLayoutSpec(true).safe_inset_frac >= 0.05F - kEps);
    }

    // Automatic Steam Deck handheld viewport detection.
    CHECK(ui::IsHandheldViewport(
        ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F})));
    CHECK_FALSE(ui::IsHandheldViewport(
        ui::MakeFrame({1920.0F, 1080.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F})));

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
    for (int i = 0; i < 6; ++i)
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
    skin.window_frame.fill = fill_rect(8, 8, 8, 8, 36U, 40U, 30U, 240U);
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
    skin.icons8[6] = fill_rect(32, 32, 8, 8, 220U, 220U, 200U, 255U);
    skin.icons8[8] = fill_rect(40, 32, 8, 8, 232U, 196U, 96U, 255U);
    skin.icons8[9] = fill_rect(48, 32, 8, 8, 200U, 204U, 188U, 255U);
    skin.icons8[10] = fill_rect(56, 32, 8, 8, 184U, 196U, 212U, 255U);
    skin.icons8[14] = fill_rect(32, 40, 8, 8, 212U, 208U, 196U, 255U);
    skin.icons8[15] = fill_rect(40, 40, 8, 8, 96U, 148U, 244U, 255U);
    skin.scrollbar_thumb = fill_rect(40, 0, 8, 16, 196U, 188U, 164U, 255U);
    return skin;
}

void TestLayeredSkin()
{
    auto skin = MakeSyntheticBakedSkin();
    const auto original = skin;
    using enum runtime::SkinPart;
    const auto lookup = [](runtime::SkinPart part,
                           std::size_t index) noexcept -> runtime::SkinRegion
    {
        if (part == FontPage)
        {
            return {15, 0, 0, 256, 256};
        }
        if (part == Icon16)
        {
            return {15, static_cast<int>(index) * 16, 0, 16, 16};
        }
        return {};
    };
    const auto page = std::make_shared<runtime::SkinImage>(
        FontPage, 0U, 1024, 1024, std::vector<std::uint8_t>(1024U * 1024U * 4U, 93U));
    const auto icon = std::make_shared<runtime::SkinImage>(
        Icon16, 0U, 32, 32, std::vector<std::uint8_t>(32U * 32U * 4U, 155U));
    ui::SkinAtlas::ApplyImages(skin, lookup, {page, icon});
    CHECK((skin.width == original.width * 4 && skin.height == original.height * 4));
    CHECK((skin.icons16[0].width == 16 && skin.icons16[0].u1 == original.icons16[0].u1));
    CHECK(skin.rgba[0] == original.rgba[0]);
    const auto row = 128U * 256U * 4U;
    CHECK(skin.rgba[row + 63U * 4U] == 155U);
    CHECK(skin.rgba[row + 64U * 4U] == 93U);
    skin = original;
    ui::SkinAtlas::ApplyImages(skin, lookup, {icon, page});
    CHECK(skin.rgba[row] == 93U);
}

void TestGameUiTextureBridgeAndCanonicalSkin()
{
    // 1. URI parsing and traversal rejection across all tokens including 6 category tab icons.
    CHECK(ui::ParseGameUiTextureUri("game://ui/window_frame") ==
          ui::GameUiTextureToken::WindowFrame);
    CHECK(ui::ParseGameUiTextureUri("game://ui/panel_tile") == ui::GameUiTextureToken::PanelTile);
    CHECK(ui::ParseGameUiTextureUri("game://ui/corner_ornament?v=1") ==
          ui::GameUiTextureToken::CornerOrnament);
    CHECK(ui::ParseGameUiTextureUri("game://ui/cursor#active") == ui::GameUiTextureToken::Cursor);
    CHECK(ui::ParseGameUiTextureUri("game://ui/hp_bar") == ui::GameUiTextureToken::HpBar);
    CHECK(ui::ParseGameUiTextureUri("game://ui/ap_bar") == ui::GameUiTextureToken::ApBar);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_item") == ui::GameUiTextureToken::IconItem);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_magic") == ui::GameUiTextureToken::IconMagic);
    CHECK(ui::ParseGameUiTextureUri("game://ui/divider") == ui::GameUiTextureToken::Divider);
    CHECK(ui::ParseGameUiTextureUri("game://ui/scrollbar_thumb") ==
          ui::GameUiTextureToken::ScrollbarThumb);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_play") ==
          ui::GameUiTextureToken::IconTabPlay);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_gameplay") ==
          ui::GameUiTextureToken::IconTabGameplay);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_display") ==
          ui::GameUiTextureToken::IconTabDisplay);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_audio") ==
          ui::GameUiTextureToken::IconTabAudio);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_controls") ==
          ui::GameUiTextureToken::IconTabControls);
    CHECK(ui::ParseGameUiTextureUri("game://ui/icon_tab_system") ==
          ui::GameUiTextureToken::IconTabSystem);
    CHECK(!ui::ParseGameUiTextureUri("game://ui/").has_value());
    CHECK(!ui::ParseGameUiTextureUri("game://ui/unknown_token").has_value());
    CHECK(!ui::ParseGameUiTextureUri("game://ui/../cursor").has_value());
    CHECK(!ui::ParseGameUiTextureUri("http://example.com/cursor.png").has_value());

    // 2. Disc-free procedural fallback is 100% deterministic across all 16 tokens.
    ui::GameUiTextureBridge bridge;
    for (std::size_t i = 0U; i < static_cast<std::size_t>(ui::GameUiTextureToken::Count); ++i)
    {
        const auto token = static_cast<ui::GameUiTextureToken>(i);
        const ui::GameUiTextureData tex = bridge.ResolveToken(token);
        CHECK(tex.Valid());
        CHECK(tex.source == ui::GameUiTextureSource::ProceduralFallback);
        bool visible = false;
        bool neutral = true;
        constexpr std::size_t kChannels = 4;
        for (std::size_t offset = 0; offset + kChannels <= tex.rgba.size(); offset += kChannels)
        {
            visible |= tex.rgba[offset + 3] != 0;
            neutral &= tex.rgba[offset] == tex.rgba[offset + 1] &&
                       tex.rgba[offset] == tex.rgba[offset + 2];
        }
        CHECK(visible);
        CHECK(neutral);
    }

    // 3. Live disc BakedUISkin extraction + 2x/4x modernization + alpha matte cleanup.
    const runtime::BakedUISkin synthetic_skin = MakeSyntheticBakedSkin();
    CHECK(synthetic_skin.Valid());
    bridge.SetBakedSkin(&synthetic_skin);
    const auto wf_disc_2x = bridge.ResolveUri("game://ui/window_frame");
    CHECK(wf_disc_2x.has_value());
    CHECK(wf_disc_2x->source == ui::GameUiTextureSource::DiscExtracted);
    CHECK(wf_disc_2x->width == 64);
    CHECK(wf_disc_2x->height == 64);
    // Window frame interior is transparent so tiled panel_tile renders cleanly underneath.
    const std::size_t center_alpha_off = ((32U * 64U) + 32U) * 4U + 3U;
    CHECK(wf_disc_2x->rgba[center_alpha_off] == 0U);

    const auto panel_tile_disc = bridge.ResolveUri("game://ui/panel_tile");
    CHECK(panel_tile_disc.has_value());
    CHECK(panel_tile_disc->source == ui::GameUiTextureSource::DiscExtracted);
    CHECK(panel_tile_disc->width == 16);
    CHECK(panel_tile_disc->height == 16);

    const auto cursor_disc = bridge.ResolveToken(ui::GameUiTextureToken::Cursor);
    CHECK(cursor_disc.Valid());
    CHECK(cursor_disc.source == ui::GameUiTextureSource::DiscExtracted);
    CHECK(cursor_disc.width == 32);
    CHECK(cursor_disc.height == 24);
    CHECK(cursor_disc.rgba[3U] == 0U); // Fringe alpha pixel was matted to 0.

    for (const ui::GameUiTextureToken tab_tok : {
             ui::GameUiTextureToken::IconTabPlay,
             ui::GameUiTextureToken::IconTabGameplay,
             ui::GameUiTextureToken::IconTabDisplay,
             ui::GameUiTextureToken::IconTabAudio,
             ui::GameUiTextureToken::IconTabControls,
             ui::GameUiTextureToken::IconTabSystem,
         })
    {
        const ui::GameUiTextureData icon = bridge.ResolveToken(tab_tok);
        CHECK(icon.Valid());
        CHECK(icon.source == ui::GameUiTextureSource::DiscExtracted);
        CHECK(icon.width == 16);
        CHECK(icon.height == 16);
    }

    ui::GameUiTextureBridgeConfig cfg4x = bridge.Config();
    cfg4x.upscale = ui::GameUiModernizeScale::Scale4x;
    bridge.SetConfig(cfg4x);
    const auto wf_disc_4x = bridge.ResolveToken(ui::GameUiTextureToken::WindowFrame);
    CHECK(wf_disc_4x.Valid());
    CHECK(wf_disc_4x.width == 128);
    CHECK(wf_disc_4x.height == 128);

    // 4. Pack override precedence beats disc extraction & fallback.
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

    pack_cfg.allow_pack_overrides = false;
    bridge.SetConfig(pack_cfg);
    CHECK(bridge.ResolveToken(ui::GameUiTextureToken::Cursor).source ==
          ui::GameUiTextureSource::DiscExtracted);

    // 5. Canonical overlay_skin.rcss exposes single game-textured skin + reusable primitives.
    const std::string_view skin_rcss = ui::BuiltinOverlaySkinRcss();
    CHECK(skin_rcss.find("game://ui/window_frame") != std::string_view::npos);
    CHECK(skin_rcss.find("game://ui/panel_tile repeat") != std::string_view::npos);
    CHECK(skin_rcss.find("decorator: ninepatch(window-frame-outer, window-frame-inner, 10dp)") !=
          std::string_view::npos);
    for (const std::string_view primitive : {
             std::string_view{".ui-window"},
             std::string_view{".ui-help-bar"},
             std::string_view{".ui-tab-list"},
             std::string_view{".ui-tab"},
             std::string_view{".ui-row"},
             std::string_view{".ui-row-selected"},
             std::string_view{".ui-cursor"},
             std::string_view{".ui-divider"},
             std::string_view{".ui-bar-hp"},
             std::string_view{".ui-bar-ap"},
             std::string_view{".ui-dialogue-box"},
             std::string_view{".ui-status-card"},
             std::string_view{".ui-modal"},
             std::string_view{".ui-icon"},
             std::string_view{"body.layout-handheld"},
             std::string_view{"font-size: 18dp;"},
         })
    {
        CHECK(skin_rcss.find(primitive) != std::string_view::npos);
    }
    // Theme-switcher bloat is completely gone.
    CHECK(skin_rcss.find("theme-midnight-slate") == std::string_view::npos);
    CHECK(skin_rcss.find("theme-warm-paper") == std::string_view::npos);
    CHECK(skin_rcss.find("theme-high-contrast") == std::string_view::npos);
    // Modernized BOF3 classic skin guarantees drop-shadow, crisp chevrons, keycap footer, and AAA
    // mode.
    CHECK(skin_rcss.find("font-effect: shadow(") != std::string_view::npos);
    CHECK(skin_rcss.find(".ui-row-chevron") != std::string_view::npos);
    CHECK(skin_rcss.find(".ui-row-value-text") != std::string_view::npos);
    CHECK(skin_rcss.find(".ui-keycap-chip") != std::string_view::npos);
    CHECK(skin_rcss.find("body.high-contrast") != std::string_view::npos);
    CHECK(skin_rcss.find("body.reduced-motion") != std::string_view::npos);
}

void TestOverlayHostSettingsAndResolutionIndependence()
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

    if (!ui::IsRmlUiOverlayAvailable())
    {
        return;
    }

    // 2. Concrete OverlayHost: Pause/Settings overlay + Confirm Modal + dirty-gen cache +
    //    live BakedUISkin hot-swap + zero-pixel bypass invariant (`vanilla_mode || !active`).
    {
        ui::GameUiTextureBridge bridge;
        const runtime::BakedUISkin skin = MakeSyntheticBakedSkin();
        bridge.SetBakedSkin(&skin);

        ui::OverlayHost host;
        host.SetTextureBridge(&bridge);
        const ui::UIFrame frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(host.Initialize(frame, "settings_test"));
        CHECK(ui::ActiveRmlUiHostCount() == 1U);
        CHECK(host.MeasureTextWidth("Settings", 18) > 0);
        CHECK(host.LoadDocument(ui::kSettingsOverlayRmlPath));

        ui::OverlaySettingsViewState state{};
        state.title = "Settings";
        state.help_text = "Return immediately to the game.";
        state.tabs = {
            {.id = "play", .label = "Play", .icon_class = "ui-tab-icon-play", .active = true},
            {.id = "gameplay", .label = "Gameplay", .icon_class = "ui-tab-icon-gameplay"},
            {.id = "display", .label = "Display", .icon_class = "ui-tab-icon-display"},
            {.id = "audio", .label = "Audio", .icon_class = "ui-tab-icon-audio"},
            {.id = "controls", .label = "Controls", .icon_class = "ui-tab-icon-controls"},
            {.id = "system", .label = "System", .icon_class = "ui-tab-icon-system"},
        };
        ui::OverlaySettingsRowItem r0{};
        r0.label = "Resume";
        r0.focused = true;
        ui::OverlaySettingsRowItem r1{};
        r1.label = "Extras";
        r1.is_header = true;
        ui::OverlaySettingsRowItem r2{};
        r2.label = "Memory Cards";
        r2.value_text = "card1.mcr";
        r2.is_link = true;
        ui::OverlaySettingsRowItem r3{};
        r3.label = "Volume";
        r3.value_text = "80%";
        r3.slider_fraction = 0.8F;
        r3.is_value = true;
        state.rows = {std::move(r0), std::move(r1), std::move(r2), std::move(r3)};
        state.footer_text = "Enter: Select | Esc: Back | Tab: Category";
        host.SyncSettingsOverlay(state);

        // Verify zero bottom overflow across 4:3, 16:9, 16:10 handheld, and 21:9 viewports
        // with realistic ComputeLayout rects populated, both for settings and confirm modal.
        for (const ui::Vec2 vp : std::array<ui::Vec2, 4>{
                 {{1024.0F, 768.0F}, {1280.0F, 720.0F}, {1280.0F, 800.0F}, {2560.0F, 1080.0F}}})
        {
            const ui::UIFrame aspect_frame = ui::MakeFrame(vp, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
            const float margin_x = vp.x * 0.08F;
            const float margin_y = vp.y * 0.07F;
            const float x0 = margin_x;
            const float x1 = vp.x - margin_x;
            const float y0 = margin_y;
            const float y1 = vp.y - margin_y;
            state.help_bar_rect = {x0, y0, x1, y0 + 72.0F};
            state.footer_rect = {x0, y1 - 38.0F, x1, y1};
            state.rail_rect = {x0, y0 + 82.0F, x0 + 228.0F, y1 - 48.0F};
            state.list_frame_rect = {x0 + 240.0F, y0 + 82.0F, x1, y1 - 48.0F};
            for (const bool modal_open : {false, true})
            {
                state.dialog_open = modal_open;
                state.dialog_title = modal_open ? "Confirm" : "";
                state.dialog_body = modal_open ? "Restart the game from the beginning?" : "";
                host.SyncSettingsOverlay(state);
                gui.backend->BeginFrame(aspect_frame.size);
                (void)host.Render(*gui.backend, aspect_frame, true);
                gui.backend->EndFrame();
                CHECK(!host.LastFrame().vertices.empty());
                float max_x = 0.0F;
                float max_y = 0.0F;
                for (const ui::OverlayDrawCommand& cmd : host.LastFrame().commands)
                {
                    const std::size_t end = std::min(cmd.vertex_offset + cmd.vertex_count,
                                                     host.LastFrame().vertices.size());
                    for (std::size_t vi = cmd.vertex_offset; vi < end; ++vi)
                    {
                        const ui::OverlayVertex& v = host.LastFrame().vertices[vi];
                        max_x = std::max(max_x, cmd.translate_x + v.x);
                        max_y = std::max(max_y, cmd.translate_y + v.y);
                    }
                }
                CHECK(max_x <= vp.x + 1.0F);
                CHECK(max_y <= vp.y + 1.0F);
                CHECK(max_y <= y1 + 2.0F);
            }

            // Unspaced CJK confirm modal strings must wrap inside the 576dp (max 90%) modal box
            // across desktop (1280x720), handheld 18dp (1280x800), and 4:3 (1024x768) viewports.
            for (const std::string_view cjk_body : std::array<std::string_view, 2>{{
                     "最初からゲームをやり直しますか？未保存の進行状況は失われます。",
                     "最初からゲームをやり直しますか？未保存の進行状況は失われます。"
                     "最初からゲームをやり直しますか？未保存の進行状況は失われます。",
                 }})
            {
                state.dialog_open = true;
                state.dialog_title = "決定";
                state.dialog_body = std::string(cjk_body);
                state.dialog_cancel_label = "キャンセル";
                state.dialog_confirm_label = "ソフトリセット";
                host.SyncSettingsOverlay(state);
                gui.backend->BeginFrame(aspect_frame.size);
                (void)host.Render(*gui.backend, aspect_frame, true);
                gui.backend->EndFrame();
                CHECK(!host.LastFrame().vertices.empty());
                float max_x = 0.0F;
                float max_y = 0.0F;
                for (const ui::OverlayDrawCommand& cmd : host.LastFrame().commands)
                {
                    const std::size_t end = std::min(cmd.vertex_offset + cmd.vertex_count,
                                                     host.LastFrame().vertices.size());
                    for (std::size_t vi = cmd.vertex_offset; vi < end; ++vi)
                    {
                        const ui::OverlayVertex& v = host.LastFrame().vertices[vi];
                        max_x = std::max(max_x, cmd.translate_x + v.x);
                        max_y = std::max(max_y, cmd.translate_y + v.y);
                    }
                }
                CHECK(max_x <= vp.x + 1.0F);
                CHECK(max_y <= vp.y + 1.0F);
                CHECK(max_y <= y1 + 2.0F);
            }
        }
        state.dialog_open = false;
        state.dialog_title.clear();
        state.dialog_body.clear();
        state.help_bar_rect = {102.0F, 50.0F, 1178.0F, 122.0F};
        state.footer_rect = {102.0F, 632.0F, 1178.0F, 670.0F};
        state.rail_rect = {102.0F, 132.0F, 330.0F, 622.0F};
        state.list_frame_rect = {342.0F, 132.0F, 1178.0F, 622.0F};

        // Empirical RmlUi 6.3 check: verify "card1.mcr" inside .ui-row-value emits real glyphs.
        state.rows[2].value_text.clear();
        host.SyncSettingsOverlay(state);
        gui.backend->BeginFrame(frame.size);
        (void)host.Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        const std::size_t verts_without_card = host.LastFrame().vertices.size();

        state.rows[2].value_text = "card1.mcr";
        host.SyncSettingsOverlay(state);

        // First render at 1280x720 builds geometry; second identical render hits dirty-gen cache.
        gui.backend->BeginFrame(frame.size);
        CHECK_FALSE(host.Render(*gui.backend, frame, true));
        gui.backend->EndFrame();
        CHECK(!host.LastFrame().commands.empty());
        CHECK(!host.LastFrame().vertices.empty());
        CHECK(host.LastFrame().vertices.size() > verts_without_card);
        const bool has_window_frame =
            std::ranges::any_of(host.LastFrame().textures, [](const ui::OverlayTexture& t) noexcept
                                { return t.width == 64 && t.height == 64; });
        const bool has_repeating_panel_tile =
            std::ranges::any_of(host.LastFrame().textures, [](const ui::OverlayTexture& t) noexcept
                                { return t.repeat && t.pixel_art; });
        CHECK(has_window_frame);
        CHECK(has_repeating_panel_tile);

        gui.backend->BeginFrame(frame.size);
        CHECK(host.Render(*gui.backend, frame, true)); // Cache hit!
        gui.backend->EndFrame();

        // A geometry-only change must move the focused row to its new hit rectangle.
        state.row_area = state.list_frame_rect.Inset(20.0F);
        for (const float top : {187.0F, 238.0F})
        {
            state.rows.front().bounds = {365.0F, top, 1127.0F, top + 39.0F};
            host.SyncSettingsOverlay(state);
            gui.backend->BeginFrame(frame.size);
            CHECK_FALSE(host.Render(*gui.backend, frame, true));
            gui.backend->EndFrame();
            const auto& output = host.LastFrame();
            const auto has_corner = [&output](float x, float y)
            {
                return std::ranges::any_of(
                    output.commands,
                    [&](const ui::OverlayDrawCommand& cmd)
                    {
                        const auto vertices =
                            std::span(output.vertices).subspan(cmd.vertex_offset, cmd.vertex_count);
                        return std::ranges::any_of(
                            vertices, [&](const ui::OverlayVertex& v)
                            { return cmd.translate_x + v.x == x && cmd.translate_y + v.y == y; });
                    });
            };
            CHECK(has_corner(365.0F, top));
            CHECK(has_corner(1127.0F, top + 39.0F));
        }

        // Opening integrated Confirm Modal invalidates cache and renders modal.
        state.dialog_open = true;
        state.dialog_title = "Confirm";
        state.dialog_body = "Restart the game from the beginning?";
        state.dialog_cancel_label = "Cancel";
        state.dialog_confirm_label = "Soft Reset";
        state.dialog_focused_btn = 1;
        host.SyncSettingsOverlay(state);
        gui.backend->BeginFrame(frame.size);
        CHECK_FALSE(host.Render(*gui.backend, frame, true));
        gui.backend->EndFrame();
        CHECK(!host.LastFrame().commands.empty());

        // Single explicit zero-pixel bypass: vanilla_mode=true emits 0 commands, 0 vertices.
        host.SetVanillaMode(true);
        CHECK(host.IsVanillaMode());
        gui.backend->BeginFrame(frame.size);
        host.Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(host.LastFrame().commands.empty());
        CHECK(host.LastFrame().vertices.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Single explicit zero-pixel bypass: active=false emits 0 commands, 0 vertices.
        host.SetVanillaMode(false);
        host.SetActive(false);
        gui.backend->BeginFrame(frame.size);
        host.Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        CHECK(host.LastFrame().commands.empty());
        CHECK(gui.backend->CaptureDrawData().cmds.empty());

        // Re-activating and mutating texture bridge scale (2x -> 4x) hot-swaps textures via
        // Revision().
        host.SetActive(true);
        ui::GameUiTextureBridgeConfig cfg4x = bridge.Config();
        cfg4x.upscale = ui::GameUiModernizeScale::Scale4x;
        bridge.SetConfig(cfg4x);
        gui.backend->BeginFrame(frame.size);
        host.Render(*gui.backend, frame, true);
        gui.backend->EndFrame();
        const bool has_128 =
            std::ranges::any_of(host.LastFrame().textures, [](const ui::OverlayTexture& t) noexcept
                                { return t.width == 128 && t.height == 128; });
        CHECK(has_128);

        host.Shutdown();
        CHECK(ui::ActiveRmlUiHostCount() == 0U);
    }

    // 3. Full 3-tier resolution independence across 4:3, 16:10 (Steam Deck), 16:9, 21:9, 32:9,
    //    overscan safe-area insets, and HiDPI/Retina (1.5x, 2.0x) on confirm_modal.rml.
    {
        ui::OverlayHost host;
        const ui::UIFrame init_frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(host.Initialize(init_frame, "res_probe"));
        CHECK(host.LoadDocument(ui::kConfirmModalRmlPath));

        struct ViewportCase
        {
            ui::Vec2 client;
            float dpi;
            bool inset_safe;
        };

        constexpr std::array<ViewportCase, 12> kCases = {{
            {{640.0F, 480.0F}, 0.75F, false},
            {{640.0F, 480.0F}, 1.0F, false},
            {{960.0F, 720.0F}, 1.0F, false},
            {{1280.0F, 800.0F}, 1.0F, false},
            {{1280.0F, 800.0F}, 2.0F, false},
            {{1920.0F, 1080.0F}, 1.0F, false},
            {{1920.0F, 1080.0F}, 1.5F, true},
            {{1920.0F, 1080.0F}, 2.0F, false},
            {{1280.0F, 720.0F}, 3.0F, false},
            {{1280.0F, 720.0F}, 4.0F, false},
            {{2560.0F, 1080.0F}, 1.0F, false},
            {{3840.0F, 1080.0F}, 1.0F, false},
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
            host.Render(*gui.backend, fr_1x, true);
            gui.backend->EndFrame();
            const ui::DrawFrameData draw_1x = gui.backend->CaptureDrawData();

            gui.backend->BeginFrame(fr_4x.size);
            host.Render(*gui.backend, fr_4x, true);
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

            const ui::OverlayResolutionSpec& r = host.Resolution();
            CHECK(r.platform_width == static_cast<std::int32_t>(std::round(vc.client.x * vc.dpi)));
            CHECK(r.platform_height == static_cast<std::int32_t>(std::round(vc.client.y * vc.dpi)));
            CHECK(std::fabs(r.dp_ratio - vc.dpi) <= 1e-4F);
            const ui::Rect safe_panel = host.SafePanel();
            CHECK(safe_panel.W() <= safe_panel.H() * 1.79F);
            for (const ui::DrawVertex& v : draw_1x.vertices)
            {
                CHECK(std::isfinite(v.u));
                CHECK(std::isfinite(v.v));
                CHECK(v.u >= -0.001F);
                CHECK(v.v >= -0.001F);
            }
        }
        host.Shutdown();
    }

    // 4. RmlUi FontFaceStack: primary Latin outline + .hex BitmapFont fallback (CJK & Cyrillic)
    //    synced from Localization, plus SFNT rejection on corrupt font memory.
    {
        ui::Localization loc;
        constexpr std::string_view kHexFallback =
            "0414:000000001824242424247E4200000000\n"
            "904A:0000000000007FFE400247E2442247E2440244027FFE00000000000000000000\n";
        CHECK(loc.ApplyModCatalog("version = 1\n[strings]\n\"t\" = \"ok\"\n", kHexFallback));

        ui::OverlayHost host;
        host.SetLocalization(&loc);
        const ui::UIFrame frame =
            ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        CHECK(host.Initialize(frame, "font_stack_test"));

        // Corrupt font buffer rejected before stb_truetype.
        const std::array<std::uint8_t, 16> bad_font{0U, 1U, 0U, 0U, 0U, 99U};
        CHECK_FALSE(host.LoadFontMemory(bad_font, "BadFont", false, true));

        // Latin resolves via primary face; CJK (U+904A, 16x16) and Cyrillic (U+0414, 8x16)
        // resolve via active .hex BitmapFont with distinct proportional advances.
        const std::int32_t latin_w = host.MeasureTextWidth("AB", 16);
        const std::int32_t cjk_w = host.MeasureTextWidth("\xE9\x81\x8A", 16);
        const std::int32_t cyr_w = host.MeasureTextWidth("\xD0\x94", 16);
        CHECK(latin_w > 0);
        CHECK(cjk_w == 16);
        CHECK(cyr_w == 8);

        // A distinguishable face must replace Latin on a live host, without hiding CJK.
        constexpr std::string_view probe = "iiiiiiiiWWWWWWWW";
        const auto initial = host.MeasureTextWidth(probe, 32);
        const auto custom = ui::FontAtlas::EmbeddedModernBoldTtf();
        loc.SetModOutlineFonts({.regular = {custom.begin(), custom.end()}, .bold = {}});
        ui::FontAtlas atlas(&loc);
        CHECK(atlas.Init());
        CHECK(atlas.UsingCustomRegularFont());
        CHECK(atlas.UsingCustomBoldFont());
        CHECK(host.MeasureTextWidth(probe, 32) != initial);
        CHECK(host.MeasureTextWidth("\xE9\x81\x8A", 16) == cjk_w);
        loc.SetModOutlineFonts({});
        CHECK(host.MeasureTextWidth(probe, 32) == initial);

        // Render mixed Latin + CJK + Cyrillic document and confirm non-empty glyph atlas coverage.
        constexpr std::string_view kMixedDoc =
            "<rml><head><style>body{font-family:Modern;font-size:16px;color:#ffffff;}</style>"
            "</head><body>AB\xE9\x81\x8A\xD0\x94</body></rml>";
        CHECK(host.LoadDocumentFromMemory(kMixedDoc));
        gui.backend->BeginFrame(frame.size);
        CHECK_FALSE(host.Render(*gui.backend, frame, true));
        gui.backend->EndFrame();
        CHECK(!host.LastFrame().commands.empty());
        CHECK(host.LastFrame().vertices.size() >= 16U); // >= 4 glyphs * 4 vertices
        bool has_nonzero_alpha = false;
        for (const ui::OverlayTexture& tex : host.LastFrame().textures)
        {
            const auto pixels = tex.RgbaBytes();
            for (std::size_t i = 3U; i < pixels.size(); i += 4U)
            {
                if (pixels[i] != 0U)
                {
                    has_nonzero_alpha = true;
                    break;
                }
            }
        }
        CHECK(has_nonzero_alpha);
        host.Shutdown();
    }
}

void TestPremultipliedAlphaBlendingParity()
{
    HeadlessGui gui;
    ui::OverlayTextureCache cache;

    // Premultiplied 50% alpha pixel (R=100, G=50, B=25, A=128) represents straight
    // (R~200, G~100, B~50, A=128). EmitOverlayFrameToBackend must upload raw premultiplied
    // bytes with zero CPU unpremultiplication and tag commands UI2dBlendMode::Premultiplied.
    ui::OverlayFrameOutput frame{};
    frame.textures.push_back(ui::OverlayTexture{
        .id = 42U,
        .width = 1,
        .height = 1,
        .revision = 1U,
        .rgba = {100U, 50U, 25U, 128U},
    });
    frame.vertices = {
        {.x = 0.0F, .y = 0.0F, .u = 0.0F, .v = 0.0F, .r = 255U, .g = 255U, .b = 255U, .a = 255U},
        {.x = 16.0F, .y = 0.0F, .u = 1.0F, .v = 0.0F, .r = 255U, .g = 255U, .b = 255U, .a = 255U},
        {.x = 16.0F, .y = 16.0F, .u = 1.0F, .v = 1.0F, .r = 255U, .g = 255U, .b = 255U, .a = 255U},
        {.x = 0.0F, .y = 16.0F, .u = 0.0F, .v = 1.0F, .r = 255U, .g = 255U, .b = 255U, .a = 255U},
    };
    frame.indices = {0U, 1U, 2U, 0U, 2U, 3U};
    frame.commands.push_back(ui::OverlayDrawCommand{
        .texture_id = 42U,
        .vertex_offset = 0U,
        .vertex_count = 4U,
        .index_offset = 0U,
        .index_count = 6U,
    });

    gui.backend->BeginFrame({16.0F, 16.0F});
    ui::EmitOverlayFrameToBackend(frame, *gui.backend, cache, 16, 16, 1.0F);
    gui.backend->EndFrame();
    const ui::DrawFrameData premul_data = gui.backend->CaptureDrawData();

    CHECK(premul_data.cmds.size() == 1U);
    CHECK(premul_data.cmds[0].blend == platform::gfx::UI2dBlendMode::Premultiplied);
    const int tex_idx = premul_data.cmds[0].texture_index;
    CHECK(tex_idx >= 0);
    if (tex_idx >= 0 && static_cast<std::size_t>(tex_idx) < premul_data.textures.size())
    {
        const ui::CPUTextureView& tv = premul_data.textures[static_cast<std::size_t>(tex_idx)];
        CHECK(tv.pixels != nullptr);
        if (tv.pixels != nullptr)
        {
            CHECK(tv.pixels[0] == 100U);
            CHECK(tv.pixels[1] == 50U);
            CHECK(tv.pixels[2] == 25U);
            CHECK(tv.pixels[3] == 128U);
        }
    }

    runtime::ui_test::Raster premul_raster(16, 16);
    premul_raster.Draw(premul_data);

    gui.backend->BeginFrame({16.0F, 16.0F});
    gui.backend->AddRectFilled({0.0F, 0.0F, 16.0F, 16.0F}, ui::Rgba32(200U, 100U, 50U, 128U), 0.0F);
    gui.backend->EndFrame();
    const ui::DrawFrameData straight_data = gui.backend->CaptureDrawData();
    CHECK(!straight_data.cmds.empty());
    CHECK(straight_data.cmds[0].blend == platform::gfx::UI2dBlendMode::Straight);

    runtime::ui_test::Raster straight_raster(16, 16);
    straight_raster.Draw(straight_data);

    const auto p_px = premul_raster.Pixels();
    const auto s_px = straight_raster.Pixels();
    const std::size_t center = ((8U * 16U) + 8U) * 4U;
    CHECK(std::abs(static_cast<int>(p_px[center]) - static_cast<int>(s_px[center])) <= 1);
    CHECK(std::abs(static_cast<int>(p_px[center + 1U]) - static_cast<int>(s_px[center + 1U])) <= 1);
    CHECK(std::abs(static_cast<int>(p_px[center + 2U]) - static_cast<int>(s_px[center + 2U])) <= 1);
    cache.Clear(*gui.backend);
}

void TestSteadyStateHudAndOverlayZeroAlloc()
{
    HeadlessGui gui;
    const ui::UIFrame frame = ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {0.0F, 0.0F, 1280.0F, 720.0F});
    const ui::UITheme theme = ui::MakeNeutralTheme();
    const runtime::Keybindings keys = runtime::DefaultKeybindings();
    ui::RuntimeMetrics metrics{};
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.6F;
    runtime::InfoPanel info{};
    info.line_count = 4U;
    std::snprintf(info.lines[0], sizeof(info.lines[0]), "Area 024: Dauna Mine");
    std::snprintf(info.lines[1], sizeof(info.lines[1]), "Camera: 120, 48, 320");
    std::snprintf(info.lines[2], sizeof(info.lines[2]), "Party: Ryu Nina Garr");
    std::snprintf(info.lines[3], sizeof(info.lines[3]), "FPS: 60.0  VRAM: 48%%");

    auto hud_cache = ui::MakeHUDDrawCache();
    ui::HUDScene scene{};
    scene.level = 2;
    scene.metrics = &metrics;
    scene.bindings = &keys;
    scene.ui_theme = &theme;
    scene.banner = true;
    scene.input_display = true;
    scene.card_save_status = "Saving memory card...";
    scene.info_panel = &info;
    scene.cache = hud_cache.get();
    scene.dragon_tier = 2;

    ui::OverlayTextureCache tex_cache;
    ui::OverlayFrameOutput ov_frame{};
    ov_frame.textures.push_back(ui::OverlayTexture{
        .id = 1U,
        .width = 64,
        .height = 64,
        .revision = 1U,
        .shared_rgba =
            std::make_shared<const std::vector<std::uint8_t>>(std::size_t{64U} * 64U * 4U, 200U),
    });
    for (int q = 0; q < 64; ++q)
    {
        const std::size_t vo = ov_frame.vertices.size();
        const std::size_t io = ov_frame.indices.size();
        ov_frame.vertices.push_back({0.0F, 0.0F, 0.0F, 0.0F, 255U, 255U, 255U, 255U});
        ov_frame.vertices.push_back({32.0F, 0.0F, 1.0F, 0.0F, 255U, 255U, 255U, 255U});
        ov_frame.vertices.push_back({32.0F, 32.0F, 1.0F, 1.0F, 255U, 255U, 255U, 255U});
        ov_frame.vertices.push_back({0.0F, 32.0F, 0.0F, 1.0F, 255U, 255U, 255U, 255U});
        ov_frame.indices.insert(ov_frame.indices.end(), {0U, 1U, 2U, 0U, 2U, 3U});
        ov_frame.commands.push_back(ui::OverlayDrawCommand{
            .geometry_id = static_cast<std::uint64_t>(q + 1),
            .texture_id = 1U,
            .vertex_offset = vo,
            .vertex_count = 4U,
            .index_offset = io,
            .index_count = 6U,
        });
    }

    // Warm up internal scratch and draw-list capacities before enforcing zero steady allocations.
    for (int i = 0; i < 8; ++i)
    {
        gui.backend->BeginFrame(frame.size);
        const ui::Canvas canvas(gui.backend.get(), frame);
        ui::DrawHUDScene(canvas, scene);
        ui::EmitOverlayFrameToBackend(ov_frame, *gui.backend, tex_cache, 1280, 720, 1.0F);
        gui.backend->EndFrame();
    }

    constexpr int kSteadyFrames = 120;
    bof3_test_alloc::g_count.store(0U, std::memory_order_relaxed);
    bof3_test_alloc::g_enabled.store(true, std::memory_order_release);
    void* volatile probe = ::operator new(1U);
    ::operator delete(probe);
    const std::size_t probe_allocs =
        bof3_test_alloc::g_count.exchange(0U, std::memory_order_relaxed);

    for (int i = 0; i < kSteadyFrames; ++i)
    {
        gui.backend->BeginFrame(frame.size);
        const ui::Canvas canvas(gui.backend.get(), frame);
        ui::DrawHUDScene(canvas, scene);
        ui::EmitOverlayFrameToBackend(ov_frame, *gui.backend, tex_cache, 1280, 720, 1.0F);
        gui.backend->EndFrame();
    }
    bof3_test_alloc::g_enabled.store(false, std::memory_order_release);
    const std::size_t steady_allocs = bof3_test_alloc::g_count.load(std::memory_order_relaxed);

    CHECK(probe_allocs > 0U);
    CHECK(steady_allocs == 0U);
    tex_cache.Clear(*gui.backend);
}

} // namespace
} // namespace ui_test_suite

TEST_CASE("ui_components_markdown_test: markdown and schema1 theme")
{
    ui_test_suite::TestMarkdownParsingAndCache();
    ui_test_suite::TestSchema1Theme();
    ui_test_suite::TestModernUIThemesLayoutsAndMotion();
    ui_test_suite::TestOverlayStackAndNotifications();
    ui_test_suite::TestLayeredSkin();
    ui_test_suite::TestGameUiTextureBridgeAndCanonicalSkin();
    ui_test_suite::TestOverlayHostSettingsAndResolutionIndependence();
    ui_test_suite::TestPremultipliedAlphaBlendingParity();
    ui_test_suite::TestSteadyStateHudAndOverlayZeroAlloc();
}
