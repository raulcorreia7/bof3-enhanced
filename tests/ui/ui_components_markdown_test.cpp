#include "../test_util.h"
#include "base/geometry.h"
#include "engine/input/keybindings.h"
#include "ui/screens/mod_theme.h"
#include "ui/screens/overlay.h"
#include "ui/screens/pocket_guide.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/ui_document.h"
#include "ui/toolkit/ui_node.h"
#include "ui/toolkit/ui_state.h"
#include "ui_raster.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr) ::ui_test_suite::CheckMsg((expr), #expr, __FILE__, __LINE__)

namespace ui_test_suite
{
namespace
{

constexpr float kHalf = 0.5F;
constexpr float kEps = 1e-3F;
constexpr float kEpsTight = 1e-4F;
constexpr std::uint8_t kEdgeR = 215U;
constexpr std::uint8_t kEdgeG = 185U;
constexpr std::uint8_t kEdgeB = 105U;
constexpr std::uint8_t kFullA = 255U;
constexpr int kEdgePx = 3;

int s_failures = 0;

void CheckMsg(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++s_failures;
    }
}

struct HeadlessGui
{
    HeadlessGui() : backend(std::make_unique<engine::ui::Backend>()) { backend->InitHeadless(); }

    ~HeadlessGui()
    {
        if (backend)
        {
            backend->Shutdown();
        }
    }

    HeadlessGui(const HeadlessGui&) = delete;
    HeadlessGui& operator=(const HeadlessGui&) = delete;

    std::unique_ptr<engine::ui::Backend> backend;
};

struct GradientSpec
{
    int w = 0;
    int h = 0;
    std::uint8_t r0 = 0U;
    std::uint8_t g0 = 0U;
    std::uint8_t b0 = 0U;
    std::uint8_t r1 = 0U;
    std::uint8_t g1 = 0U;
    std::uint8_t b1 = 0U;
    bool border = false;
};

std::uint8_t LerpByte(std::uint8_t a, std::uint8_t b, float t) noexcept
{
    const auto fa = static_cast<float>(a);
    const auto fb = static_cast<float>(b);
    return static_cast<std::uint8_t>(fa + ((fb - fa) * t));
}

std::vector<std::uint8_t> MakeSolidGradientRgba(const GradientSpec& s)
{
    constexpr std::size_t kRgba = 4UZ;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(s.w) * static_cast<std::size_t>(s.h) *
                                 kRgba);
    for (int y = 0; y < s.h; ++y)
    {
        const float ty = s.h > 1 ? static_cast<float>(y) / static_cast<float>(s.h - 1) : 0.0F;
        for (int x = 0; x < s.w; ++x)
        {
            const float tx = s.w > 1 ? static_cast<float>(x) / static_cast<float>(s.w - 1) : 0.0F;
            const bool edge = s.border && (x < kEdgePx || y < kEdgePx || x >= s.w - kEdgePx ||
                                           y >= s.h - kEdgePx);
            const float t = kHalf * (tx + ty);
            const std::size_t idx = ((static_cast<std::size_t>(y) * static_cast<std::size_t>(s.w)) +
                                     static_cast<std::size_t>(x)) *
                                    kRgba;
            px[idx] = edge ? kEdgeR : LerpByte(s.r0, s.r1, t);
            px[idx + 1U] = edge ? kEdgeG : LerpByte(s.g0, s.g1, t);
            px[idx + 2U] = edge ? kEdgeB : LerpByte(s.b0, s.b1, t);
            px[idx + 3U] = kFullA;
        }
    }
    return px;
}

std::vector<std::uint8_t> MakeTestPanelPngBytes()
{
    constexpr int kDim = 32;
    const auto temp = test_util::MakeTempDir("ui-tex-bank-png");
    const auto path = temp / "panel.png";
    const auto rgba = MakeSolidGradientRgba({kDim, kDim, 34U, 42U, 58U, 54U, 64U, 88U, true});
    (void)engine::ui_test::Raster::SaveRgba(path.string(), kDim, kDim, rgba);
    std::ifstream ifs(path, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                                    std::istreambuf_iterator<char>());
    std::filesystem::remove_all(temp);
    return bytes;
}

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
    CHECK(has_h1 && has_quote && has_task_done && has_task_todo && has_ordered);
    CHECK(has_code_lua && has_table && has_hr && !has_script_text);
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
    CHECK(has_strong && has_em && has_strike && has_code && has_link && has_img);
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
    const engine::ui::Canvas canvas(gui.backend.get(), engine::ui::MakeFrame({kW, kH}, 1.0F, {}));
    const engine::theme::UITheme theme = engine::theme::MakeNeutralTheme();
    ui::MarkdownLayoutCache cache;
    const auto& l1 = cache.EnsureLayout(kSampleMarkdown, kWrapA, kFontPx, canvas, theme);
    CHECK(cache.ParseCount() == 1U && cache.LayoutBuildCount() == 1U && !l1.lines.empty());
    (void)cache.EnsureLayout(kSampleMarkdown, kWrapA, kFontPx, canvas, theme);
    CHECK(cache.ParseCount() == 1U && cache.LayoutBuildCount() == 1U);
    (void)cache.EnsureLayout(kSampleMarkdown, kWrapB, kFontPx, canvas, theme);
    CHECK(cache.ParseCount() == 1U && cache.LayoutBuildCount() == 2U);
    CHECK(!ui::FindMarkdownMatches(cache.Layout(), "kaiser").empty());
    CHECK(ui::FindMarkdownMatches(cache.Layout(), "nonexistent-xyz").empty());
    gui.backend->EndFrame();
}

void TestTextureBankMath()
{
    constexpr std::size_t kRgba8x8 = 8UZ * 8UZ * 4UZ;
    constexpr int kDim32 = 32;
    std::size_t bytes = 0U;
    CHECK(!ui::ValidateRgbaSize(0, 16, 1024UZ, bytes));
    CHECK(!ui::ValidateRgbaSize(-4, 16, 1024UZ, bytes));
    CHECK(!ui::ValidateRgbaSize(std::numeric_limits<int>::max(), 1024, 1024UZ, bytes));
    CHECK(!ui::ValidateRgbaSize(8, 8, kRgba8x8 - 1UZ, bytes));
    CHECK(ui::ValidateRgbaSize(8, 8, kRgba8x8, bytes) && bytes == kRgba8x8);
    CHECK(ui::ValidateUvRect({0.0F, 0.0F}, {1.0F, 1.0F}));
    CHECK(!ui::ValidateUvRect({kHalf, 0.0F}, {kHalf, 1.0F}));
    CHECK(!ui::ValidateUvRect({-0.1F, 0.0F}, {1.0F, 1.0F}));
    CHECK(!ui::ValidateUvRect({0.0F, 0.0F}, {std::numeric_limits<float>::quiet_NaN(), 1.0F}));
    const auto ns = ui::MakeNineSliceFromPixels(kDim32, kDim32, {0.0F, 0.0F}, {1.0F, 1.0F},
                                                ui::BorderInsets::All(8.0F));
    CHECK(std::fabs(ns.uv_inner_min.x - 0.25F) < kEpsTight);
    CHECK(std::fabs(ns.uv_inner_max.x - 0.75F) < kEpsTight);
    const core::Rect fit_c =
        ui::ComputeFittedRect({0.0F, 0.0F, 100.0F, 100.0F}, 200, 100, ui::ImageFit::Contain);
    CHECK(std::fabs(fit_c.W() - 100.0F) < kEps && std::fabs(fit_c.H() - 50.0F) < kEps);
    const core::Rect fit_cov =
        ui::ComputeFittedRect({0.0F, 0.0F, 100.0F, 100.0F}, 200, 100, ui::ImageFit::Cover);
    CHECK(std::fabs(fit_cov.W() - 200.0F) < kEps && std::fabs(fit_cov.H() - 100.0F) < kEps);
}

void TestTextureBankLifecycle()
{
    TestTextureBankMath();
    constexpr std::size_t kRgba16 = 16UZ * 16UZ * 4UZ;
    constexpr std::size_t kRgba8 = 8UZ * 8UZ * 4UZ;
    HeadlessGui gui;
    ui::UITextureBank bank;
    const std::uint64_t rev0 = bank.Revision();
    const auto rgba = MakeSolidGradientRgba({16, 16, 10U, 20U, 30U, 80U, 90U, 100U, true});
    CHECK(bank.RegisterRgba(gui.backend.get(), "card", 16, 16, rgba, ui::SpriteFilter::Nearest,
                            ui::BorderInsets::All(4.0F)));
    CHECK(bank.Count() == 1U && bank.TotalGpuBytes() == kRgba16 && bank.Revision() > rev0);
    const ui::SpriteSpec* sp = bank.Find("card");
    CHECK(sp != nullptr && sp->Valid() && sp->has_nine_slice);
    const std::uint64_t rev1 = bank.Revision();
    CHECK(bank.RegisterRgba(gui.backend.get(), "card", 8, 8,
                            std::span<const std::uint8_t>(rgba.data(), kRgba8)));
    CHECK(bank.Revision() > rev1 && bank.TotalGpuBytes() == kRgba8);
    const auto png = MakeTestPanelPngBytes();
    CHECK(!png.empty() &&
          bank.RegisterEncoded(gui.backend.get(), "panel_png", png, ui::SpriteFilter::Linear,
                               ui::BorderInsets::All(6.0F)));
    CHECK(bank.Find("panel_png") != nullptr && bank.Find("panel_png")->width == 32);
    CHECK(bank.Remove(gui.backend.get(), "card") && bank.Find("card") == nullptr);
    bank.ReleaseAll(gui.backend.get());
    CHECK(bank.Count() == 0U && bank.TotalGpuBytes() == 0U);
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
    CHECK(store.EvalCondition("has_kaiser") && !store.EvalCondition("!has_kaiser"));
    CHECK(store.EvalCondition("hero == \"Ryu\" && level == 42"));
    CHECK(store.EvalCondition("hero != 'Nina'") && store.EvalCondition("missing || has_kaiser"));
    CHECK(!store.EvalCondition("missing && has_kaiser") && store.EvalCondition(""));

    ui::ViewStateMachine fsm;
    CHECK(fsm.IsIdle() && fsm.TransitionTo(ui::ViewState::Loading) && fsm.IsLoading());
    CHECK(fsm.TransitionTo(ui::ViewState::Error, "Network timeout") && fsm.IsError());
    CHECK(!fsm.TransitionTo(ui::ViewState::Ready) && fsm.IsError());
    CHECK(fsm.TransitionTo(ui::ViewState::Loading) && fsm.error_message.empty());
    CHECK(fsm.TransitionTo(ui::ViewState::Ready) && fsm.IsReady());
}

void TestResponsiveBreakpoints()
{
    const auto m43 =
        ui::ComputeResponsiveMetrics(engine::ui::MakeFrame({640.0F, 480.0F}, 1.0F, {}));
    const auto m169 =
        ui::ComputeResponsiveMetrics(engine::ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    const auto m219 =
        ui::ComputeResponsiveMetrics(engine::ui::MakeFrame({2560.0F, 1080.0F}, 1.0F, {}));
    const auto m329 =
        ui::ComputeResponsiveMetrics(engine::ui::MakeFrame({5120.0F, 1440.0F}, 1.0F, {}));
    const auto mport = ui::ComputeResponsiveMetrics(
        engine::ui::MakeFrame({412.0F, 915.0F}, 1.0F, {}, {12.0F, 48.0F, 400.0F, 880.0F}));
    CHECK(m43.breakpoint == ui::Breakpoint::Standard && m43.recommended_columns == 2);
    CHECK(m169.breakpoint == ui::Breakpoint::Standard && m169.recommended_columns == 3);
    CHECK(m219.breakpoint == ui::Breakpoint::Wide && m219.recommended_columns == 3);
    CHECK(m329.breakpoint == ui::Breakpoint::Ultrawide && m329.recommended_columns == 4);
    CHECK(mport.portrait && mport.breakpoint == ui::Breakpoint::Compact &&
          mport.recommended_columns == 1 && mport.safe.y0 == 48.0F);
}

void TestUINodeResponsiveLayoutAndScroll()
{
    TestResponsiveBreakpoints();
    ui::UIDataStore store;
    store.SetBool("show_secret", false);
    const ui::UINode root = ui::VStack(
        {
            ui::HStack(
                {ui::Card("Left").Id("left").Flex(1.0F), ui::Card("Right").Id("right").Flex(3.0F)},
                10.0F),
            ui::Text("Hidden").Id("secret").VisibleWhen("show_secret"),
            ui::ScrollView({ui::Card("Top").Id("s0").Size(-1.0F, 100.0F),
                            ui::Card("Mid").Id("s1").Size(-1.0F, 100.0F),
                            ui::Card("Bot").Id("s2").Size(-1.0F, 100.0F),
                            ui::Card("Far").Id("s3").Size(-1.0F, 100.0F)},
                           0.0F, 10.0F)
                .Id("scroll")
                .Size(-1.0F, 150.0F),
        },
        12.0F);
    ui::LayoutContext ctx{};
    ctx.store = &store;
    ui::LayoutResult res;
    ui::ComputeLayout(root, {0.0F, 0.0F, 810.0F, 400.0F}, ctx, res);
    const auto* left = res.FindById("left");
    const auto* right = res.FindById("right");
    CHECK(left != nullptr && right != nullptr);
    if (left != nullptr && right != nullptr)
    {
        CHECK(right->rect.W() > left->rect.W() * 2.0F);
    }
    CHECK(res.FindById("secret") == nullptr);
    const auto* s0 = res.FindById("s0");
    const auto* s3 = res.FindById("s3");
    CHECK(s0 != nullptr && !s0->clipped_out && s3 != nullptr && s3->clipped_out);
    const std::size_t cap_boxes = res.boxes.capacity();
    const std::size_t cap_nodes = res.scratch_nodes.capacity();
    const std::size_t cap_sizes = res.scratch_sizes.capacity();
    ui::ComputeLayout(root, {0.0F, 0.0F, 810.0F, 400.0F}, ctx, res);
    CHECK(res.boxes.capacity() == cap_boxes && res.scratch_nodes.capacity() == cap_nodes &&
          res.scratch_sizes.capacity() == cap_sizes);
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
    CHECK(engine::ValidateModTheme(kSchema1Theme) && engine::ApplyModTheme(kSchema1Theme));
    const auto active = engine::theme::ActiveModTheme();
    CHECK(active != nullptr && std::fabs(active->radius_md - 8.0F) < kEps);
    CHECK(active != nullptr && active->sprite_overrides != nullptr &&
          active->sprite_overrides->panel == "custom_panel" &&
          active->sprite_overrides->card == "custom_card");
    CHECK(engine::ApplyModTheme(""));
}

void TestPocketGuideMarkdownAndModCard()
{
    const auto temp = test_util::MakeTempDir("ui-md-guide");
    const auto guides_dir = temp / "guides";
    std::filesystem::create_directories(guides_dir);
    std::ofstream(guides_dir / "codex_extra.md")
        << "# Extra Tips\n\n| Item | Note |\n| :--- | :--- |\n| Ivory Charm | Blocks status |\n";
    std::ofstream(guides_dir / "plain.txt") << "Plain fallback text line.\n";

    HeadlessGui gui;
    gui.backend->BeginFrame({1280.0F, 720.0F});
    const engine::ui::Canvas canvas(gui.backend.get(),
                                    engine::ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    const engine::Keybindings bindings = engine::DefaultKeybindings();
    const engine::theme::UITheme theme = engine::theme::MakeNeutralTheme();
    engine::ui::PocketGuideState guide;
    guide.Open({guides_dir}, temp / "bm.toml");
    guide.SelectTab(engine::ui::PocketGuideTab::LocalGuides);
    guide.SelectFile(0);
    guide.OpenReader();
    CHECK(guide.use_markdown);
    engine::ui::DrawPocketGuide(canvas, guide, engine::ui::Device::Keyboard, bindings, theme);
    CHECK(guide.md_cache.ParseCount() == 1U);
    guide.SetSearchQuery("Ivory", true);
    CHECK(!guide.search_matches.empty());
    engine::ui::DrawPocketGuide(canvas, guide, engine::ui::Device::Keyboard, bindings, theme);
    CHECK(guide.md_cache.ParseCount() == 1U);
    guide.SelectFile(1);
    guide.OpenReader();
    CHECK(!guide.use_markdown);
    engine::ui::DrawPocketGuide(canvas, guide, engine::ui::Device::Keyboard, bindings, theme);
    gui.backend->EndFrame();
    std::filesystem::remove_all(temp);

    constexpr std::uint64_t kFourMiB = 4ULL * 1024ULL * 1024ULL;
    engine::ModStoreItem item{};
    item.id = "hd_ui";
    item.name = "HD Interface Pack";
    item.version = "1.2.0";
    item.bytes = kFourMiB;
    item.installed = true;
    item.banner_sprite = "banner_art";
    item.description = "Crisp **4x** window frames and `glyphs`.";
    const ui::UINode card =
        engine::overlay_detail::BuildModDetailCardNode(item, ui::ViewState::Ready);
    CHECK(card.kind == ui::NodeKind::Card && card.children.size() == 3U);
}

ui::UINode BuildShowcaseScreen()
{
    return ui::Panel(
        {
            ui::TabStrip({"Installed", "Browse Catalog", "Themes", "Docs"}, 1).Id("tabs"),
            ui::Banner("${title}", "Breath of Fire III Overlay Kit v${version}", "banner_art",
                       ui::Tone::Accent)
                .Elevated(true),
            ui::HStack(
                {ui::Card("${pack_name}", "v1.2.0 / 4.2 MB",
                          {ui::HStack({ui::Badge("Installed", ui::Tone::Success),
                                       ui::Badge("UI Skin", ui::Tone::Info),
                                       ui::Badge("${state}", ui::Tone::Accent)},
                                      6.0F),
                           ui::Image("banner_art", ui::ImageFit::Contain, 2.8F),
                           ui::Markdown("Crisp **9-slice** window frames, *warm gold* trim, and "
                                        "`md4c` guide tables.\n\n- [x] Neutral & Game-Skin themes\n"
                                        "- [x] Zero per-frame layout allocs"),
                           ui::ProgressBar(0.78F, "Cache Warm: 78%", ui::Tone::Success)},
                          ui::Tone::Accent)
                     .Elevated(true)
                     .Flex(1.3F),
                 ui::VStack(
                     {ui::Card(
                          "Quick Status", "Reactive UIDataStore",
                          {ui::HStack({ui::Text("Catalog:", 0.0F, true), ui::Spacer(),
                                       ui::Badge("Ready", ui::Tone::Success)},
                                      8.0F),
                           ui::Divider(),
                           ui::Text("Schema: v1 TOML document", 14.0F, false, ui::Tone::Neutral),
                           ui::ProgressBar(0.42F, "Syncing 42%", ui::Tone::Info)})
                          .Elevated(true),
                      ui::Card("Actions", "Gamepad / Keyboard / Touch",
                               {ui::HStack(
                                   {ui::Button("Apply Theme", "theme.apply", ui::Tone::Accent, true)
                                        .Flex(1.0F),
                                    ui::Button("Refresh", "store.refresh", ui::Tone::Info, false)
                                        .Flex(1.0F)},
                                   10.0F)})},
                     12.0F)
                     .Flex(1.0F)},
                14.0F)
                .Flex(1.0F),
        },
        ui::Insets::All(18.0F), 14.0F);
}

engine::theme::UITheme MakeStyledGameSkinPreview()
{
    engine::theme::UITheme t = engine::theme::MakeNeutralTheme();
    t.game_skin = true;
    t.game_style = true;
    t.backdrop = engine::theme::kGameNativeBackdrop;
    t.rail = engine::theme::kGameNativeRail;
    t.card = engine::theme::kGameNativeCard;
    t.card_active = engine::theme::kGameNativeCardActive;
    t.border = engine::theme::kGameNativeBorder;
    t.accent = engine::theme::kGameNativeGold;
    t.surface_top = engine::theme::kGameSurfaceTop;
    t.surface_bottom = engine::theme::kGameSurfaceBottom;
    t.code_bg = engine::theme::kGameCodeBg;
    t.quote_rail = engine::theme::kGameNativeGold;
    t.table_stripe = engine::theme::kGameTableStripe;
    auto overrides = std::make_shared<engine::theme::ThemeSpriteOverrides>();
    overrides->panel = "gold_panel";
    t.sprite_overrides = overrides;
    return t;
}

void DumpMarkdownGuideShot(HeadlessGui& gui, const ui::UITextureBank& bank,
                           const engine::theme::UITheme& neutral,
                           const std::filesystem::path& out_dir)
{
    constexpr int kW = 1280;
    constexpr int kH = 720;
    const engine::ui::Vec2 sz{static_cast<float>(kW), static_cast<float>(kH)};
    const auto temp = test_util::MakeTempDir("ui-md-dump");
    const auto guides_dir = temp / "guides";
    std::filesystem::create_directories(guides_dir);
    std::ofstream(guides_dir / "dragon_handbook.md")
        << "# Dragon Gene Handbook\n\nA quick **Breath of Fire III** reference.\n\n"
        << "> Camp at dusk and travel at **night**! Day drains `3 water/step`.\n\n"
        << "| Form | Core Genes | AP |\n| :--- | :--- | ---: |\n"
        << "| **Kaiser** | Infinity + Trance + Radiance | 20 AP |\n"
        << "| **Pygmy** | Failure + Any | 2 AP |\n\n"
        << "- [x] Collect Flame gene\n- [ ] Cross Desert of Death\n\n"
        << "```lua\nreturn 240\n```\n";
    gui.backend->BeginFrame(sz);
    const engine::ui::Canvas md_canvas(gui.backend.get(), engine::ui::MakeFrame(sz, 1.0F, {}));
    engine::ui::PocketGuideState guide;
    guide.textures = &bank;
    guide.Open({guides_dir}, temp / "bm.toml");
    guide.SelectTab(engine::ui::PocketGuideTab::LocalGuides);
    guide.SelectFile(0);
    guide.OpenReader();
    guide.SetSearchQuery("Kaiser", false);
    engine::ui::DrawPocketGuide(md_canvas, guide, engine::ui::Device::Keyboard,
                                engine::DefaultKeybindings(), neutral);
    gui.backend->EndFrame();
    engine::ui_test::Raster md_raster(kW, kH, true);
    md_raster.Draw(gui.backend->CaptureDrawData());
    CHECK(md_raster.Save((out_dir / "pocket_guide_markdown.png").string()));
    std::filesystem::remove_all(temp);
}

void DumpScreenshots(const std::filesystem::path& out_dir)
{
    std::filesystem::create_directories(out_dir);
    constexpr int kW = 1280;
    constexpr int kH = 720;
    constexpr float kPad = 24.0F;
    const engine::ui::Vec2 sz{static_cast<float>(kW), static_cast<float>(kH)};
    HeadlessGui gui;
    ui::UITextureBank bank;
    (void)bank.RegisterRgba(gui.backend.get(), "banner_art", 128, 64,
                            MakeSolidGradientRgba({128, 64, 38U, 52U, 78U, 118U, 96U, 52U, true}));
    (void)bank.RegisterRgba(gui.backend.get(), "gold_panel", 32, 32,
                            MakeSolidGradientRgba({32, 32, 36U, 34U, 26U, 22U, 22U, 18U, true}),
                            ui::SpriteFilter::Nearest, ui::BorderInsets::All(4.0F));
    const engine::theme::UITheme neutral = engine::theme::MakeNeutralTheme();
    DumpMarkdownGuideShot(gui, bank, neutral, out_dir);
    ui::UIDataStore store;
    store.SetString("title", "Enhanced Mod Browser");
    store.SetString("version", "0.6.4");
    store.SetString("pack_name", "HD Interface & Portraits");
    store.SetString("state", "Ready");
    const ui::UINode screen = BuildShowcaseScreen();
    auto render_screen = [&](const engine::theme::UITheme& th, std::string_view name)
    {
        gui.backend->BeginFrame(sz);
        const engine::ui::Canvas c(gui.backend.get(), engine::ui::MakeFrame(sz, 1.0F, {}));
        ui::MarkdownLayoutCache md_cache;
        const ui::LayoutContext ctx{&c, &th, &store, &md_cache, 15.0F, 1.0F};
        const ui::LayoutResult lay =
            ui::ComputeLayout(screen, {kPad, kPad, sz.x - kPad, sz.y - kPad}, ctx);
        ui::RenderUITree(c, screen, lay, th, &bank, &store, &md_cache);
        gui.backend->EndFrame();
        engine::ui_test::Raster r(kW, kH, true);
        r.Draw(gui.backend->CaptureDrawData());
        CHECK(r.Save((out_dir / name).string()));
    };
    render_screen(neutral, "ui_components_neutral.png");
    render_screen(MakeStyledGameSkinPreview(), "ui_components_game_skin.png");
    bank.ReleaseAll(gui.backend.get());
}

} // namespace
} // namespace ui_test_suite

int main(int argc, char** argv)
{
    ui_test_suite::TestMarkdownParsingAndCache();
    ui_test_suite::TestTextureBankLifecycle();
    ui_test_suite::TestUIDataStoreAndFsm();
    ui_test_suite::TestUINodeResponsiveLayoutAndScroll();
    ui_test_suite::TestUIDocumentAndSchema1Theme();
    ui_test_suite::TestPocketGuideMarkdownAndModCard();
    if (argc >= 3 && std::string_view(argv[1]) == "--dump-screenshots")
    {
        ui_test_suite::DumpScreenshots(argv[2]);
    }
    if (ui_test_suite::s_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s) in ui_components_markdown_test\n",
                     ui_test_suite::s_failures);
        return 1;
    }
    std::printf("ui_components_markdown_test: PASS\n");
    return 0;
}
