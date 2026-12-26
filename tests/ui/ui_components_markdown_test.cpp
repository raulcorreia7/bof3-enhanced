#include "base/math/geometry.h"
#include "base/text/utf8.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/mod_theme.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/ui_document.h"
#include "ui/toolkit/ui_node.h"
#include "ui/toolkit/ui_state.h"
#include "ui/toolkit/widgets.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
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

    // DrawDetailCard must pass base_font_px consistently so layout cache never thrashes.
    ui::DetailCardSpec card_spec{};
    card_spec.id = "cache.card";
    card_spec.title = "Codex";
    card_spec.markdown = kSampleMarkdown;
    for (const ui::Vec2 sz : {ui::Vec2{1280.0F, 720.0F}, ui::Vec2{2560.0F, 1440.0F}})
    {
        ui::MarkdownLayoutCache card_cache;
        const ui::UIFrame card_frame = ui::MakeFrame(sz, 1.0F, {});
        for (int i = 0; i < 5; ++i)
        {
            gui.backend->BeginFrame(sz);
            ui::DrawDetailCard(ui::Canvas(gui.backend.get(), card_frame),
                               {0.0F, 0.0F, 640.0F, 900.0F}, card_spec, theme, nullptr,
                               &card_cache);
            gui.backend->EndFrame();
        }
        CHECK(card_cache.ParseCount() == 1U);
        CHECK(card_cache.LayoutBuildCount() == 1U);
    }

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
        CHECK(core::NextUTF8Codepoint(fit_utf8, pos) != core::kReplacementCodepoint);
    }
    const std::string fit_multi =
        ui::FitUIText(fit_canvas, "abc\ndefghijklmnop", kFont, 48.0F, pixel_theme);
    CHECK(fit_multi.starts_with("abc\n"));
    CHECK(fit_multi.ends_with("..."));
    CHECK(ui::MeasureUIText(fit_canvas, fit_multi, kFont, pixel_theme).x <= 48.0F);
    gui.backend->EndFrame();
}

void TestUIDataStoreAndFsm()
{
    ui::UIDataStore store;
    const std::uint64_t r0 = store.Revision();
    store.SetString("hero", "Ryu");
    store.SetInt("level", 42);
    store.SetBool("has_kaiser", true);
    store.SetDouble("progress", 0.75);
    store.SetList("genes", {"Infinity", "Trance", "Radiance"});
    CHECK(store.Revision() > r0);
    const std::uint64_t r_same = store.Revision();
    store.SetString("hero", "Ryu");
    CHECK(store.Revision() == r_same);
    CHECK(store.Interpolate("${hero} Lv.${level} (${genes}) $$100 ${missing}") ==
          "Ryu Lv.42 (Infinity, Trance, Radiance) $100 ");
    CHECK(store.Interpolate("unclosed ${oops") == "unclosed ${oops");
    CHECK((store.EvalCondition("has_kaiser") && !store.EvalCondition("!has_kaiser")));
    CHECK(store.EvalCondition("hero == \"Ryu\" && level == 42"));
    CHECK((store.EvalCondition("hero != 'Nina'") && store.EvalCondition("missing || has_kaiser")));
    CHECK((!store.EvalCondition("missing && has_kaiser") && store.EvalCondition("")));

    ui::ViewStateMachine fsm;
    CHECK((fsm.IsIdle() && fsm.TransitionTo(ui::ViewState::Loading) && fsm.IsLoading()));
    CHECK((fsm.TransitionTo(ui::ViewState::Error, "Network timeout") && fsm.IsError()));
    CHECK((!fsm.TransitionTo(ui::ViewState::Ready) && fsm.IsError()));
    CHECK((fsm.TransitionTo(ui::ViewState::Loading) && fsm.error_message.empty()));
    CHECK((fsm.TransitionTo(ui::ViewState::Ready) && fsm.IsReady()));
}

void TestResponsiveBreakpoints()
{
    const auto m43 = ui::ComputeResponsiveMetrics(ui::MakeFrame({640.0F, 480.0F}, 1.0F, {}));
    const auto m169 = ui::ComputeResponsiveMetrics(ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    const auto m219 = ui::ComputeResponsiveMetrics(ui::MakeFrame({2560.0F, 1080.0F}, 1.0F, {}));
    const auto m329 = ui::ComputeResponsiveMetrics(ui::MakeFrame({5120.0F, 1440.0F}, 1.0F, {}));
    const auto mport = ui::ComputeResponsiveMetrics(
        ui::MakeFrame({412.0F, 915.0F}, 1.0F, {}, {12.0F, 48.0F, 400.0F, 880.0F}));
    CHECK((m43.breakpoint == ui::Breakpoint::Standard && m43.recommended_columns == 2));
    CHECK((m169.breakpoint == ui::Breakpoint::Standard && m169.recommended_columns == 3));
    CHECK((m219.breakpoint == ui::Breakpoint::Wide && m219.recommended_columns == 3));
    CHECK((m329.breakpoint == ui::Breakpoint::Ultrawide && m329.recommended_columns == 4));
    CHECK((mport.portrait && mport.breakpoint == ui::Breakpoint::Compact &&
           mport.recommended_columns == 1 && mport.safe.y0 == 48.0F));
}

void TestUINodeResponsiveLayoutAndScroll()
{
    TestResponsiveBreakpoints();
    ui::UIDataStore store;
    store.SetBool("show_secret", false);
    const ui::UINode root = ui::VStack(
        {
            ui::HStack(
                {ui::Card("Left").ID("left").Flex(1.0F), ui::Card("Right").ID("right").Flex(3.0F)},
                10.0F),
            ui::Text("Hidden").ID("secret").VisibleWhen("show_secret"),
            ui::ScrollView({ui::Card("Top").ID("s0").Size(-1.0F, 100.0F),
                            ui::Card("Mid").ID("s1").Size(-1.0F, 100.0F),
                            ui::Card("Bot").ID("s2").Size(-1.0F, 100.0F),
                            ui::Card("Far").ID("s3").Size(-1.0F, 100.0F)},
                           0.0F, 10.0F)
                .ID("scroll")
                .Size(-1.0F, 150.0F),
        },
        12.0F);
    ui::LayoutContext ctx{};
    ctx.store = &store;
    ui::LayoutResult res;
    ui::ComputeLayout(root, {0.0F, 0.0F, 810.0F, 400.0F}, ctx, res);
    const auto* left = res.FindByID("left");
    const auto* right = res.FindByID("right");
    CHECK((left != nullptr && right != nullptr));
    if (left != nullptr && right != nullptr)
    {
        CHECK(right->rect.W() > left->rect.W() * 2.0F);
    }
    CHECK(res.FindByID("secret") == nullptr);
    const auto* s0 = res.FindByID("s0");
    const auto* s3 = res.FindByID("s3");
    CHECK((s0 != nullptr && !s0->clipped_out && s3 != nullptr && s3->clipped_out));
    const std::size_t cap_boxes = res.boxes.capacity();
    const std::size_t cap_nodes = res.scratch_nodes.capacity();
    const std::size_t cap_sizes = res.scratch_sizes.capacity();
    ui::ComputeLayout(root, {0.0F, 0.0F, 810.0F, 400.0F}, ctx, res);
    CHECK((res.boxes.capacity() == cap_boxes && res.scratch_nodes.capacity() == cap_nodes &&
           res.scratch_sizes.capacity() == cap_sizes));
}

constexpr std::string_view kValidUIDoc = R"toml(
schema = 1
id = "mod.overview"
title = "Mod Overview"
[root]
kind = "Panel"
id = "panel"
[root.style]
padding = 16
gap = 10
[[root.children]]
kind = "Banner"
text = "${title}"
subtitle = "Build ${version}"
sprite = "banner_art"
tone = "accent"
[[root.children]]
kind = "ProgressBar"
value = 0.65
text = "65%"
tone = "success"
[[root.children]]
kind = "Markdown"
markdown = "## Changelog\n- Added **nine-slice** frames"
[[root.children]]
kind = "Button"
text = "Install"
action = "mod.install"
focused = true
visible_when = "can_install"
)toml";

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

void TestUIDocumentAndSchema1Theme()
{
    CHECK(!ui::LoadUIDocumentTOML("schema = 2\n[root]\nkind = \"VStack\"\n").Ok());
    CHECK(!ui::LoadUIDocumentTOML("schema = 1\n[root]\nkind = \"BogusWidget\"\n").Ok());
    const auto loaded = ui::LoadUIDocumentTOML(kValidUIDoc);
    CHECK(loaded.Ok());
    if (loaded.document.has_value())
    {
        CHECK(loaded.document->id == "mod.overview");
        CHECK(loaded.document->root.kind == ui::NodeKind::Panel);
        CHECK(loaded.document->root.children.size() == 4U);
        CHECK(loaded.document->root.children[2].kind == ui::NodeKind::Markdown);
        CHECK(loaded.document->root.children[3].action_id == "mod.install");
    }
    CHECK((ui::ValidateModTheme(kSchema1Theme) && ui::ApplyModTheme(kSchema1Theme)));
    const auto active = ui::ActiveModTheme();
    CHECK((active != nullptr && std::fabs(active->radius_md - 8.0F) < kEps));
    CHECK((active != nullptr && active->sprite_overrides != nullptr &&
           active->sprite_overrides->panel == "custom_panel" &&
           active->sprite_overrides->card == "custom_card"));
    CHECK(ui::ApplyModTheme(""));
}

} // namespace
} // namespace ui_test_suite

TEST_CASE("ui_components_markdown_test: markdown, ui state, layout, and schema1 theme")
{
    ui_test_suite::TestMarkdownParsingAndCache();
    ui_test_suite::TestUIDataStoreAndFsm();
    ui_test_suite::TestUINodeResponsiveLayoutAndScroll();
    ui_test_suite::TestUIDocumentAndSchema1Theme();
}
