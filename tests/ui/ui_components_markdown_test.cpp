#include "engine/core/math/geometry.h"
#include "engine/core/text/utf8.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/markdown.h"
#include "engine/ui/toolkit/mod_theme.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"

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

} // namespace
} // namespace ui_test_suite

TEST_CASE("ui_components_markdown_test: markdown and schema1 theme")
{
    ui_test_suite::TestMarkdownParsingAndCache();
    ui_test_suite::TestSchema1Theme();
}
