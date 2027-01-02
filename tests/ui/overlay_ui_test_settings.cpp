#include "../test_util.h"
#include "engine/cheats/cheats.h"
#include "engine/core/feature_flags.h"
#include "engine/core/math/geometry.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/features/registry.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/platform/os/os.h"
#include "engine/platform/window/sdl_convert.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/menu/mod_menu_contributor.h"
#include "engine/ui/menu/setting_row.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/console.h"
#include "engine/ui/screens/dev_hud.h"
#include "engine/ui/screens/dev_room.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/pocket_guide.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/screens/update_prompt.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/markdown.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "overlay_ui_test_common.h"
#include "psx/pad/pad_bits.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{
bool RectMatches(const ui::Rect& a, const ui::Rect& b) noexcept
{
    constexpr float kEps = 0.01F;
    return std::fabs(a.x0 - b.x0) < kEps && std::fabs(a.y0 - b.y0) < kEps &&
           std::fabs(a.x1 - b.x1) < kEps && std::fabs(a.y1 - b.y1) < kEps;
}

bool MatchesVisibleTouchRect(const ui::Rect& rect,
                             const platform::input::TouchPadController& pad) noexcept
{
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        const auto ctrl = static_cast<platform::input::TouchControl>(i);
        if (pad.Visible(ctrl) && RectMatches(rect, pad.Layout().Rect(ctrl)))
        {
            return true;
        }
    }
    return false;
}

void CheckTouchProbeMatchesPad(const ui::Probe& probe,
                               const platform::input::TouchPadController& pad)
{
    std::size_t expected_visible = 0U;
    std::size_t found_touch = 0U;
    for (std::size_t i = 0U; i < platform::input::kTouchControlCount; ++i)
    {
        expected_visible += pad.Visible(static_cast<platform::input::TouchControl>(i)) ? 1U : 0U;
    }
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name.starts_with("touch_"))
        {
            ++found_touch;
            CHECK(MatchesVisibleTouchRect(item.rect, pad));
        }
    }
    CHECK(found_touch == expected_visible);
}

void TestTouchControlsDrawMatchesHitTest()
{
    using platform::input::TouchControl;
    using platform::input::TouchLayoutInput;
    using platform::input::TouchPadController;

    Gui gui;
    const ui::Vec2 landscape{1280.0F, 720.0F};
    gui.Begin(landscape);
    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = landscape, .shortcuts = true});
    const ui::Rect dpad_rect = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad_rect.x1 - 4.0F, dpad_rect.y0 + 4.0F}));
    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));

    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(landscape, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.touch_pad = &pad;
    DrawHUDScene(canvas, scene);
    CheckTouchProbeMatchesPad(probe, pad);

    pad.FingerUp(1U);
    pad.FingerUp(2U);
    CHECK(pad.FingerDown(3U, pad.Layout().Rect(TouchControl::Toggle).Centre()));
    CHECK(!pad.Shown());
    ui::Probe hidden_probe;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame, &hidden_probe), scene);
    CheckTouchProbeMatchesPad(hidden_probe, pad);

    pad.FingerUp(3U);
    pad.Configure(TouchLayoutInput{.size = {480.0F, 854.0F}, .shortcuts = false});
    pad.SetGamepadActive(true);
    ui::Probe pad_probe;
    DrawHUDScene(
        ui::Canvas(gui.backend.get(), ui::MakeFrame({480.0F, 854.0F}, 1.0F, {}), &pad_probe),
        scene);
    CheckTouchProbeMatchesPad(pad_probe, pad);
    gui.End();
}

std::string ReferenceFitText(ui::FontAtlas& atlas, std::string_view text, float size, float max_w,
                             bool bold)
{
    constexpr float kSlack = 0.5F;
    if (atlas.MeasureText(text, size, bold, ui::FontLayout::Default).x <= max_w + kSlack)
    {
        return std::string(text);
    }
    while (!text.empty())
    {
        std::size_t cut = text.size() - 1U;
        while (cut > 0U && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U)
        {
            --cut;
        }
        text = text.substr(0U, cut);
        std::string cand(text);
        cand += "...";
        if (atlas.MeasureText(cand, size, bold, ui::FontLayout::Default).x <= max_w)
        {
            return cand;
        }
    }
    return {};
}

void TestFontAtlasCacheFitAndDirtyRect()
{
    ui::Localization loc;
    CHECK(loc.ApplyModCatalog(
        "version = 1\n[strings]\n\"t\" = \"ok\"\n",
        "FF01:0000000001800180018001800180018001800180000001800180000000000000\n"));
    ui::FontAtlas atlas(&loc);
    CHECK(atlas.Init());
    CHECK(atlas.MeasureText("\uFF01", 16.0F, false, ui::FontLayout::Game).x == 16.0F);
    const ui::AtlasDirtyRect init_dirty = atlas.DirtyRect();
    CHECK((atlas.Dirty() && init_dirty.x == 0 && init_dirty.y == 0 &&
           init_dirty.w == atlas.Width() && init_dirty.h == atlas.Height()));
    atlas.ClearDirty();
    CHECK((!atlas.Dirty() && atlas.DirtyRect().Empty()));

    CHECK(atlas.GetGlyph(U'M', 16.0F, false, ui::FontLayout::Default) != nullptr);
    const ui::AtlasDirtyRect single_dirty = atlas.DirtyRect();
    CHECK((atlas.Dirty() && !single_dirty.Empty() && single_dirty.w < atlas.Width() &&
           single_dirty.h < atlas.Height()));

    for (const bool bold : {false, true})
    {
        const auto width = [&](std::string_view text)
        { return atlas.MeasureText(text, 17.5F, bold, ui::FontLayout::Default).x; };
        const auto* pixel = ui::LookupGamePixelGlyph(U'Ж');
        const auto* glyph = atlas.GetGlyph(U'Ж', 12.0F, bold, ui::FontLayout::Default);
        CHECK((pixel != nullptr && glyph != nullptr && glyph->visible &&
               glyph->advance_x == static_cast<float>(pixel->advance)));
        CHECK(width("AV") < width("A") + width("V"));
        CHECK(width("To") < width("T") + width("o"));
        CHECK(width("Default name\uFF1A Ryu") == width("Default name: Ryu"));
        CHECK(width("\uFF21\uFF36\uFF0C") == width("AV,"));
        CHECK(width("A\nV") == std::max(width("A"), width("V")));
        CHECK(width("\xFF") == width("\uFFFD"));
        CHECK(atlas.Kerning(U'A', U'\u21E3', 17.5F, bold) == 0.0F);
    }
    constexpr std::array<std::string_view, 6> kSamples = {
        "AVATAR Toffee",
        "Breath of Fire III Enhanced",
        "Café résumé naïve — 日本語",
        "\xEE\x80\x80 Confirm  \xEE\x80\x81 Cancel",
        "First line\nSecond much longer line",
        "",
    };
    constexpr std::array<float, 6> kWidths = {0.0F, 12.0F, 36.0F, 72.0F, 140.0F, 600.0F};
    for (const std::string_view sample : kSamples)
    {
        for (const float w : kWidths)
        {
            for (const bool bold : {false, true})
            {
                const std::string got =
                    atlas.FitText(sample, 16.0F, w, bold, ui::FontLayout::Default);
                const std::string exp = ReferenceFitText(atlas, sample, 16.0F, w, bold);
                CAPTURE(sample);
                CHECK(got == exp);
            }
        }
    }
}

void CheckHardcoreCheatsFeature(const Settings& settings, CheatSystem& cheats)
{
    static runtime::CheatFrame s_last_cheat_frame{};
    cheats.BindApply([](const runtime::CheatFrame& f) { s_last_cheat_frame = f; });
    cheats.SetSettings(settings.cheats);
    cheats.Enable();
    CHECK(cheats.IsEnabled());
    cheats.BeforeFrame();
    CHECK((s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 100 &&
           s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0x7FU));

    cheats.SetHardcoreLocked(true);
    CHECK((cheats.IsHardcoreLocked() && !cheats.IsEnabled()));
    cheats.Enable();
    CHECK(!cheats.IsEnabled());
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();
    cheats.BeforeFrame();
    CHECK((!s_last_cheat_frame.uncapped_damage && s_last_cheat_frame.magic_int_scaling == 0 &&
           !s_last_cheat_frame.desert_compass && s_last_cheat_frame.level_lock == 0U &&
           s_last_cheat_frame.rng_mode == 0 && s_last_cheat_frame.learn_rate_percent == 100 &&
           s_last_cheat_frame.steal_rate_percent == 100 &&
           s_last_cheat_frame.escape_rate_percent == 100 &&
           s_last_cheat_frame.encounter_rate_percent == 100 &&
           s_last_cheat_frame.shop_buy_percent == 100 &&
           s_last_cheat_frame.shop_sell_percent == 100 && !s_last_cheat_frame.restore_party &&
           !s_last_cheat_frame.max_currency));
}

void CheckHardcoreOverlayLockout(Settings& settings, CheatSystem& cheats)
{
    OverlayState ov{};
    ov.cfg.host.settings = &settings;
    ov.cfg.host.cheats = &cheats;
    ov.cfg.host.ra_hardcore = true;
    ov.cfg.mods.count = [] { return std::size_t{1}; };
    ov.cfg.mods.name = [](std::size_t) { return std::string("Mod"); };
    ov.cfg.mods.enabled = [](std::size_t) { return false; };
    ov.cfg.mods.toggle = [](std::size_t) { return true; };

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK(ui::detail::AssistsLocked(ov));
    CHECK(!ui::detail::BindingAvailable(ov, InputAction::QuickSave));
    CHECK(!ui::detail::BindingAvailable(ov, InputAction::FastForward));
    CHECK(ui::detail::BindingAvailable(ov, InputAction::Menu));
    CHECK((!HasRowLabel(model[kTabPlay], "Save States") &&
           !HasRowLabel(model[kTabPlay], "Rewind Timeline") &&
           !HasRowLabel(model[kTabPlay], "Mods") && !HasRowLabel(model[kTabPlay], "Pocket Guide")));
    CHECK(HasRowLabel(model[kTabSystem], "Guides & Pocket Guide"));
    CHECK((!HasRowLabel(model[kTabGameplay], "Cheats & Assists") &&
           !HasRowLabel(model[kTabGameplay], "Quality of Life") &&
           !HasRowLabel(model[kTabGameplay], "Mods")));

    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::ToggleFastForward);
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::OpenRewind);
    CHECK((!ov.fast_forward_active && ov.mode == OverlayMode::Hidden));
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::TogglePocketGuide);
    CHECK(ov.mode == OverlayMode::PocketGuide);
    ui::detail::CloseAllMenus(ov);

    ui::ConsoleState con{};
    ui::ExecuteConsoleCommand(con, "heal_party", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    settings.cheats.uncapped_damage = false;
    ui::ExecuteConsoleCommand(con, "set cheats.uncapped_damage true", ov);
    CHECK(!settings.cheats.uncapped_damage);

    ov.cfg.host.ra_hardcore = false;
    bool live_hc = false;
    ov.cfg.host.is_hardcore = [&live_hc] { return live_hc; };
    CHECK(!ui::detail::AssistsLocked(ov));
    live_hc = true;
    CHECK(ui::detail::AssistsLocked(ov));
}

void TestHardcoreAndVanillaLockout()
{
    Settings settings{};
    settings.cheats.uncapped_damage = true;
    settings.cheats.magic_int_scaling = 100;
    settings.cheats.desert_compass = true;
    settings.cheats.level_lock = 0x7F;
    settings.cheats.encounter_rate = 0;
    settings.cheats.fairy_speed = 5;
    settings.cheats.learn_rate_mode = 3;
    settings.cheats.shop_buy_percent = 300;
    settings.cheats.shop_sell_percent = 25;
    settings.rng_mode = runtime::RngMode::Modern;
    settings.allow_native_mods = true;
    settings.rewind_enabled = true;

    CheatSystem cheats;
    CheckHardcoreCheatsFeature(settings, cheats);
    CheckHardcoreOverlayLockout(settings, cheats);
}

bool SectionHasToken(const ui::CodexSection& sec, std::string_view token)
{
    return std::ranges::any_of(sec.lines,
                               [token](std::string_view line) { return line.contains(token); });
}

void CheckBuiltInCodexContent()
{
    const auto sections = ui::BuiltInCodexSections();
    CHECK(sections.size() == 19U);
    bool found_east = false;
    bool found_infinity = false;
    bool found_bunyan = false;
    bool found_advisor = false;
    bool found_formats = false;
    const ui::UITheme theme = ui::MakeNeutralTheme();
    for (const ui::CodexSection& sec : sections)
    {
        CHECK(
            (!sec.id.empty() && !sec.title.empty() && !sec.subtitle.empty() && !sec.lines.empty()));
        CHECK(!ui::CodexCategoryLabel(sec.category).empty());
        const ui::Color4 cat_col = ui::CodexCategoryColor(sec.category, theme);
        CHECK(cat_col.a > 0.0F);
        std::string full_md;
        for (std::string_view line : sec.lines)
        {
            CHECK(!line.contains("-----"));
            CHECK(!line.contains(" -- "));
            CHECK(!line.contains("\xE2\x80\x94"));
            CHECK(!line.contains("\xE2\x80\x93"));
            full_md.append(line);
            full_md.push_back('\n');
        }
        const ui::MarkdownDocument doc = ui::ParseMarkdown(full_md);
        CHECK(!doc.Empty());
        found_east = found_east || (sec.id == "desert" && SectionHasToken(sec, "EAST"));
        found_infinity = found_infinity || (sec.id == "genes" && SectionHasToken(sec, "Infinity"));
        found_bunyan = found_bunyan || (sec.id == "masters" && SectionHasToken(sec, "Bunyan"));
        found_advisor = found_advisor ||
                        (sec.id == "build_advisor" && SectionHasToken(sec, "Three Golden Rules") &&
                         SectionHasToken(sec, "Quick Summary Cheat Sheet") &&
                         SectionHasToken(sec, "Skill Mule"));
        found_formats = found_formats || (sec.id == "start" && sec.lines.front().starts_with("# "));
    }
    CHECK((found_east && found_infinity && found_bunyan && found_advisor && found_formats));
    for (const std::string_view id :
         {"start", "walkthrough", "characters", "genes", "forms", "masters", "build_advisor",
          "skills", "examine", "combat", "bosses", "equipment", "items", "shops", "desert",
          "fishing", "fairy", "secrets", "enhanced"})
    {
        CHECK(std::ranges::any_of(sections, [id](const auto& s) { return s.id == id; }));
    }
}

void CheckPocketGuideResponsiveViewports()
{
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const Keybindings bindings = DefaultKeybindings();
    constexpr std::array<ui::Vec2, 3> kViewports = {{
        {1280.0F, 720.0F},
        {1920.0F, 1080.0F},
        {480.0F, 960.0F},
    }};
    for (const ui::Vec2 size : kViewports)
    {
        Gui gui;
        gui.Begin(size);
        const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
        ui::PocketGuideState guide;
        guide.Open({}, {});
        const ui::PocketGuideLayout index_lay =
            ui::ComputePocketGuideLayout(canvas, guide, ui_theme);
        CHECK((index_lay.ui_scale >= 0.5F && index_lay.ui_scale <= 3.0F));
        CHECK(!index_lay.summary_banner.Empty());
        CHECK(index_lay.summary_banner.y0 >= index_lay.header.y1);
        CHECK(index_lay.sidebar.y0 >= index_lay.summary_banner.y1);
        CHECK(index_lay.sidebar.y1 <= index_lay.footer.y0);
        CHECK(!index_lay.sidebar_rows.empty());
        ui::DrawPocketGuide(canvas, guide, ui::Device::Keyboard, bindings, ui_theme);

        guide.SelectCodexSection(8); // Combat Mechanics & Scaling
        guide.OpenReader();
        const ui::PocketGuideLayout reader_lay =
            ui::ComputePocketGuideLayout(canvas, guide, ui_theme);
        CHECK(reader_lay.content.y0 >= reader_lay.header.y1);
        CHECK(reader_lay.content.y1 <= reader_lay.footer.y0);
        CHECK((reader_lay.content.W() > 0.0F && reader_lay.content.H() > 0.0F));
        ui::DrawPocketGuide(canvas, guide, ui::Device::Keyboard, bindings, ui_theme);
        gui.End();
    }
}

void CheckGuideWrapping()
{
    const std::string_view styled = "# Heading\n\n- bullet item\n\nBody text\n\n-----\n";
    const ui::MarkdownDocument doc = ui::ParseMarkdown(styled);
    CHECK(doc.blocks.size() == 4U);
    if (doc.blocks.size() == 4U)
    {
        CHECK((doc.blocks[0].kind == ui::MdBlockKind::Heading &&
               doc.BlockPlainText(0U) == "Heading"));
        CHECK((doc.blocks[1].kind == ui::MdBlockKind::ListItem &&
               doc.BlockPlainText(1U) == "bullet item"));
        CHECK((doc.blocks[2].kind == ui::MdBlockKind::Paragraph &&
               doc.BlockPlainText(2U) == "Body text"));
        CHECK(doc.blocks[3].kind == ui::MdBlockKind::ThematicBreak);
    }

    Gui gui;
    const ui::Vec2 size{640.0F, 480.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    ui::MarkdownLayoutCache cache;
    const ui::MarkdownLayout& lay =
        cache.EnsureLayout("One two three four five six seven eight nine ten eleven twelve\n\n"
                           "SupercalifragilisticexpialidociousTokenWithoutSpaces\n",
                           140.0F, ui::kGuideDefaultMonoFontPx, canvas, ui_theme);
    CHECK(lay.lines.size() >= 4U);
    gui.End();
}

void CheckBuiltInCodexAndWrap()
{
    CheckBuiltInCodexContent();
    CheckGuideWrapping();
    CheckPocketGuideResponsiveViewports();
}

std::filesystem::path CreateTestGuidesDir(const std::filesystem::path& temp)
{
    const auto guides_dir = temp / "guides";
    std::filesystem::create_directories(guides_dir);
    std::ofstream wt(guides_dir / "walkthrough.txt");
    for (int i = 1; i <= 40; ++i)
    {
        wt << "Step " << i << ": Explore Wyndia and check Manillo fishing spots.\n";
    }
    wt << "Secret Boss Tip: Bring Kaiser Dragon with Radiance and Trance!\n";
    std::ofstream md(guides_dir / "masters.md");
    md << "# Masters Notes\nBunyan gives +2 PWR and +2 HP.\nMeryleep gives +2 AGL.\n";
    std::ofstream png(guides_dir / "ignored.png");
    png << "not a text guide";
    return guides_dir;
}

int CheckPocketGuideSession(const ui::Canvas& canvas, const Keybindings& bindings,
                            const std::filesystem::path& guides_dir,
                            const std::filesystem::path& bookmarks_file)
{
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    auto guide = std::make_unique<ui::PocketGuideState>();
    guide->Open({guides_dir}, bookmarks_file);
    CHECK((guide->tab == ui::PocketGuideTab::Codex && !guide->in_reader &&
           guide->files.size() == 2U));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Down), {}, ui_theme) &&
           guide->codex_section == 1 && !guide->in_reader));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Confirm), {}, ui_theme) &&
           guide->in_reader));
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           !guide->in_reader && guide->codex_section == 1));

    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::LocalGuides));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabNext), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::Codex));
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::TabPrev), {}, ui_theme) &&
           guide->tab == ui::PocketGuideTab::LocalGuides));

    guide->SelectFile(1);
    guide->OpenReader();
    guide->SetSearchQuery("Kaiser", true);
    CHECK(guide->search_matches.size() == 1U);
    guide->SetSearchQuery("", false);
    const ui::PocketGuideLayout lay = ui::ComputePocketGuideLayout(canvas, *guide, ui_theme);
    const ui::Vec2 mid{(lay.content.x0 + lay.content.x1) * 0.5F,
                       (lay.content.y0 + lay.content.y1) * 0.5F};
    CHECK(!ui::UpdatePocketGuide(canvas, *guide, {}, 0U, {mid, false, false, -3.0F}, ui_theme));
    CHECK(guide->CurrentScroll() > 0);
    ui::DrawPocketGuide(canvas, *guide, ui::Device::Keyboard, bindings, ui_theme);

    guide->search_active = true;
    guide->SetSearchQuery("Kai", true);
    ui::TextInputEvent bs_ev{};
    bs_ev.backspace = true;
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, bs_ev, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           guide->search_active && guide->search_query == "Ka"));
    ui::TextInputEvent esc_ev{};
    esc_ev.escape = true;
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, esc_ev, 0U, {}, ui_theme) &&
           !guide->search_active));
    const int saved_scroll = guide->CurrentScroll();
    CHECK((!ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme) &&
           !guide->in_reader && guide->file_index == 1));
    CHECK(ui::UpdatePocketGuide(canvas, *guide, {}, ui::Bit(ui::NavKey::Back), {}, ui_theme));
    guide->FlushBookmarks();
    CHECK(std::filesystem::exists(bookmarks_file));
    return saved_scroll;
}

void CheckPocketGuideInteraction(const std::filesystem::path& guides_dir,
                                 const std::filesystem::path& bookmarks_file)
{
    Gui gui;
    const ui::Vec2 size{1024.0F, 640.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    const Keybindings bindings = DefaultKeybindings();
    const int saved_scroll = CheckPocketGuideSession(canvas, bindings, guides_dir, bookmarks_file);

    auto reopened = std::make_unique<ui::PocketGuideState>();
    reopened->Open({guides_dir}, bookmarks_file);
    CHECK((reopened->tab == ui::PocketGuideTab::LocalGuides && reopened->file_index == 1 &&
           reopened->CurrentScroll() == saved_scroll));
    gui.End();
}

void TestPocketGuideCodexAndLocalReader()
{
    CheckBuiltInCodexAndWrap();
    const auto temp = test_util::MakeTempDir("bof3-pocket-guide");
    const auto guides_dir = CreateTestGuidesDir(temp);
    const std::array<std::filesystem::path, 1> dirs{guides_dir};
    const auto scanned = ui::ScanLocalGuides(dirs);
    CHECK((scanned.size() == 2U && scanned[0].name == "masters.md" &&
           scanned[1].name == "walkthrough.txt"));
    CheckPocketGuideInteraction(guides_dir, temp / "guide_bookmarks.toml");
    std::filesystem::remove_all(temp);
}

void CheckDigitalNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kDigital{.digital = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    std::vector<float> repeats;
    float elapsed = 0.0F;
    for (int i = 0; i < 250; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kDigital, 0.01F) & kDown) != 0U)
        {
            repeats.push_back(elapsed);
        }
    }
    CHECK(repeats.size() >= 4U);
    if (repeats.size() >= 4U)
    {
        CHECK(std::fabs(repeats[0] - ui::kUIRepeatDelayDigitalSec) <= kTolerance);
        const float first_interval = repeats[1] - repeats[0];
        const float second_interval = repeats[2] - repeats[1];
        CHECK(std::fabs(first_interval - ui::kUIRepeatIntervalDigitalSec) <= kTolerance);
        CHECK(std::fabs(second_interval - (ui::kUIRepeatIntervalDigitalSec * ui::kUIRepeatDecay)) <=
              kTolerance);
        for (std::size_t i = 2U; i < repeats.size(); ++i)
        {
            CHECK_MSG(repeats[i] - repeats[i - 1U] >= ui::kUIRepeatMinIntervalSec - kTolerance,
                      "repeat interval stays above the minimum");
        }
    }
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK(nav.Update(kDigital, 0.016F) == kDown);
    CHECK(nav.Update(kDigital, 0.016F) == 0U);
}

void CheckAnalogNavRepeatCadence()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kAnalog{.analog = kDown};
    constexpr float kTolerance = 0.015F;
    ui::NavInput nav;
    CHECK(nav.Update(kAnalog, 0.016F) == kDown);
    float elapsed = 0.0F;
    bool repeated = false;
    bool fired_before_analog_delay = false;
    for (int i = 0; i < 80; ++i)
    {
        elapsed += 0.01F;
        if ((nav.Update(kAnalog, 0.01F) & kDown) != 0U)
        {
            repeated = true;
            if (elapsed < ui::kUIRepeatDelayDigitalSec)
            {
                fired_before_analog_delay = true;
            }
            break;
        }
    }
    CHECK((repeated && !fired_before_analog_delay));
    CHECK((elapsed >= ui::kUIRepeatDelayAnalogSec - kTolerance &&
           elapsed <= ui::kUIRepeatDelayAnalogSec + kTolerance));
}

void CheckNavRepeatCadence()
{
    CheckDigitalNavRepeatCadence();
    CheckAnalogNavRepeatCadence();
}

void CheckDevShortcuts()
{
    OverlayState ov{};
    Settings settings{};
    settings.developer_mode = true;
    ov.cfg.host.settings = &settings;
    platform::HostEvent ev{.type = platform::HostEventType::KeyDown};
    ev.key.key = platform::KeyCode::F9;
    CHECK_FALSE(ui::detail::HandleDevShortcut(ov, ev));
    ev.key.key = platform::KeyCode::F11;
    CHECK_FALSE(ui::detail::HandleDevShortcut(ov, ev));
    CHECK_FALSE(ov.dev_hud.inspector_visible);
    ev.key.mod = static_cast<std::uint16_t>(platform::KeyMod::Ctrl);
    CHECK(ui::detail::HandleDevShortcut(ov, ev));
    CHECK(ov.dev_hud.inspector_visible);
    std::string requested;
    ov.cfg.dev.reload = [&requested](std::string_view category)
    {
        requested = category;
        return std::pair{true, std::string{}};
    };
    ev.key.key = platform::KeyCode::F6;
    CHECK(ui::detail::HandleDevShortcut(ov, ev));
    CHECK(requested == "all");
    ev.key.key = platform::KeyCode::F7;
    CHECK(ui::detail::HandleDevShortcut(ov, ev));
    CHECK(requested == "game");
}

void CheckNavSampling()
{
    ui::NavSampler sampler;
    PadDeviceState dpad{};
    dpad.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = true;
    const ui::NavSample dpad_sample = sampler.Sample(dpad);
    CHECK((dpad_sample.digital == ui::Bit(ui::NavKey::Down) && dpad_sample.analog == 0U));

    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    keys[SDL_SCANCODE_UP] = true;
    const ui::NavSample key_sample = sampler.Sample({}, keys);
    keys[SDL_SCANCODE_UP] = false;
    keys[SDL_SCANCODE_W] = true;
    CHECK(sampler.Sample({}, keys).digital == key_sample.digital);
    keys[SDL_SCANCODE_W] = false;
    keys[SDL_SCANCODE_UP] = true;
    CHECK(((key_sample.digital & ui::Bit(ui::NavKey::Up)) != 0U && key_sample.analog == 0U));

    PadDeviceState stick{};
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == 0U);
    stick.left_x = 0.55F;
    ui::NavSample sample = sampler.Sample(stick);
    CHECK((sample.analog == ui::Bit(ui::NavKey::Right) && sample.digital == 0U));
    stick.left_x = 0.40F;
    CHECK(sampler.Sample(stick).analog == ui::Bit(ui::NavKey::Right));
    stick.left_x = 0.25F;
    CHECK(sampler.Sample(stick).analog == 0U);

    ui::NavSampler mixed;
    PadDeviceState both = stick;
    both.left_x = 0.80F;
    both.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = true;
    sample = mixed.Sample(both);
    CHECK((sample.digital == ui::Bit(ui::NavKey::Up) && sample.analog == 0U));

    PadDeviceState diagonal{};
    diagonal.left_x = 0.70F;
    diagonal.left_y = 0.70F;
    ui::NavSampler axis;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.80F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Right));
    diagonal.left_y = 0.95F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
    diagonal.left_y = 0.80F;
    diagonal.left_x = 0.70F;
    CHECK(axis.Sample(diagonal).analog == ui::Bit(ui::NavKey::Down));
}

void CheckKeyRepeatFiltering()
{
    ui::TextInputEvent event{};
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.repeat = true;
    for (const SDL_Keycode code :
         {SDLK_RETURN, SDLK_ESCAPE, SDLK_TAB, SDLK_UP, SDLK_DOWN, SDLK_PAGEUP, SDLK_PAGEDOWN})
    {
        key.key.key = code;
        ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), event);
    }
    CHECK((!event.enter && !event.escape && !event.tab && !event.up && !event.down &&
           !event.page_up && !event.page_down));
    key.key.key = SDLK_BACKSPACE;
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), event);
    CHECK(event.backspace);

    ui::TextInputEvent pressed{};
    key.key.repeat = false;
    key.key.key = SDLK_RETURN;
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(key)), pressed);
    CHECK(pressed.enter);
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "abc";
    ui::CaptureTextInputEvent(platform::detail::TranslateEvent(&(text)), pressed);
    CHECK(pressed.text == "abc");
}

void CheckTransitionBufferFiltering()
{
    constexpr ui::NavMask kDown = ui::Bit(ui::NavKey::Down);
    constexpr ui::NavSample kHeldDown{.digital = kDown};
    ui::NavInput buffered;
    buffered.RearmForTransition(kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);
    CHECK(buffered.Update(kHeldDown, 0.10F) == kDown);
    CHECK(buffered.Update(kHeldDown, 0.10F) == 0U);

    ui::NavInput released;
    released.RearmForTransition(kDown);
    CHECK(released.Update(kHeldDown, 0.016F) == 0U);
    CHECK(released.Update({}, 0.016F) == 0U);
    CHECK(released.Update(kHeldDown, 0.016F) == kDown);

    ui::NavInput hard_rearm;
    hard_rearm.Rearm(kDown);
    for (int i = 0; i < 40; ++i)
    {
        CHECK(hard_rearm.Update(kHeldDown, 0.016F) == 0U);
    }
    CHECK(hard_rearm.Update({}, 0.016F) == 0U);
    CHECK(hard_rearm.Update(kHeldDown, 0.016F) == kDown);
}

void CheckMenuInteractionStateMachine(const ui::Canvas& canvas)
{
    MenuFixture fx;
    ui::MenuState st{};
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Rows);
    st.in_tabs = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Tabs);
    st.in_tabs = false;
    st.BeginEdit(0, 0);
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::EditValue);
    st.dialog = true;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Dialog);
    st.dialog = false;
    st.ClearEdit();
    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    CHECK(ui::MenuInteractionOf(fx.model, st) == ui::MenuInteraction::Grid);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;

    int ran = 0;
    st.dialog = true;
    st.dialog_btn = 0;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    CHECK(ui::Update(canvas, fx.model, st, kD, {}) == ui::Result::None);
    CHECK((st.dialog && st.dialog_btn == 1));
    CHECK(ui::Update(canvas, fx.model, st, kU, {}) == ui::Result::None);
    CHECK((st.dialog && st.dialog_btn == 0));
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::None);
    CHECK((!st.dialog && !st.dialog_run && ran == 0));

    st.dialog = true;
    st.dialog_btn = 1;
    st.dialog_text = "Return to the title screen?";
    st.dialog_run = [&ran] { ++ran; };
    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    const ui::Mouse scrim{{lay.panel.x0 + 1.0F, lay.panel.y0 + 1.0F}, true};
    CHECK(ui::Update(canvas, fx.model, st, 0U, scrim) == ui::Result::None);
    CHECK((!st.dialog && ran == 0));

    SetFocus(st, 3);
    st.BeginEdit(3, fx.slider);
    CHECK(ui::Update(canvas, fx.model, st, kR, {}) == ui::Result::Changed);
    CHECK(fx.slider == 60);
    CHECK(ui::Update(canvas, fx.model, st, kBack, {}) == ui::Result::Changed);
    CHECK((fx.slider == 50 && !st.IsEditing()));
}

void CheckUnlockedLevelingSpeedSlider(const ui::Canvas& canvas)
{
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    const auto* leveling = FindSetting("cheats.leveling_speed");
    CHECK(leveling != nullptr);
    if (leveling == nullptr)
    {
        return;
    }
    Settings profile;
    profile.cheats.leveling_speed = 250;
    const auto row = ui::MakeSettingRow(*leveling, profile);
    CHECK((row.min == leveling->int_min && row.max == leveling->int_max));
    CHECK((row.has_hard_bounds && row.HardMin() == 0 && row.HardMax() == 500 && row.step == 25));
    ui::Model model;
    ui::Tab tab{.id = "play", .root_page = "play", .name = "Play", .help = {}, .rows = {row}};
    model.tabs.push_back(std::move(tab));
    model.tab_count = 1;
    ui::MenuState st;
    st.tab_id = "play";
    SetFocus(st, 0);
    st.BeginEdit(0, row.get());
    CHECK(ui::Update(canvas, model, st, kRight, {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250 + row.step);
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 250);
    profile.cheats.leveling_speed = 450;
    st.BeginEdit(0, row.get());
    st.step_multiplier = 25;
    CHECK(ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Left), {}) == ui::Result::Changed);
    CHECK(profile.cheats.leveling_speed == 0);
}

void CheckSliderHoldRampAndCoarseStep(const ui::Canvas& canvas)
{
    ui::NavInput nav;
    constexpr ui::NavMask kRight = ui::Bit(ui::NavKey::Right);
    constexpr ui::NavSample kDigital{.digital = kRight};
    CHECK((nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1));
    bool hit_mid = false;
    bool hit_fast = false;
    bool hit_ultra = false;
    for (int i = 0; i < 360; ++i)
    {
        if (const ui::NavMask f = nav.Update(kDigital, 0.016F); f != 0U)
        {
            const int m = nav.StepMultiplier(f);
            hit_mid = hit_mid || (m == 5);
            hit_fast = hit_fast || (m == 10);
            hit_ultra = hit_ultra || (m == 25);
        }
    }
    // Unlocked IntRange settings keep UI slider hints separate from hard bounds and never snap
    // out-of-range values back down on focus, step, or draw.
    CheckUnlockedLevelingSpeedSlider(canvas);
    CHECK((hit_mid && hit_fast && hit_ultra));
    CHECK(nav.Update({}, 0.016F) == 0U);
    CHECK((nav.Update(kDigital, 0.016F) == kRight && nav.StepMultiplier(kRight) == 1));

    ui::Model model;

    InitManualTabs(model);
    int price = 100;
    model[kTabPlay].rows.push_back(ui::Slider(
        "Shop Buy Price", 25, 300, 5, "%", [&price] { return price; },
        [&price](int v) { price = v; }));
    ui::MenuState st{};
    st.BeginEdit(0, 100);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarseNext), {});
    CHECK(price == 125);
    st.step_multiplier = 10;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::Right), {});
    CHECK(price == 175);
    st.step_multiplier = 1;
    (void)ui::Update(canvas, model, st, ui::Bit(ui::NavKey::CoarsePrev), {});
    CHECK(price == 150);
}

void TestNavigationStateMachines()
{
    CheckDevShortcuts();
    CheckNavSampling();
    CheckKeyRepeatFiltering();
    CheckTransitionBufferFiltering();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckMenuInteractionStateMachine(canvas);
    ui::detail::UpdatePromptState prompt;
    ui::UpdatePromptInfo info{.current_version = "0.14.1",
                              .latest_version = "0.15.0",
                              .title = "Release 0.15.0",
                              .summary = "Smoother Steam Deck menus.",
                              .release_notes = "## Highlights\n"
                                               "- Improved **Steam Deck** readability (`#306`).\n"
                                               "- Faster asset loading (deadbeef1234) (#412).\n"
                                               "- Better controller focus feedback.\n"
                                               "- Extra line triggering disclosure toggle.\n"
                                               "SHA256SUMS: abcdef",
                              .asset_size = 28U * 1024U * 1024U};
    prompt.Show(info);
    ui::detail::DrawUpdatePromptBanner(canvas, prompt, ui::MakeNeutralTheme());
    CHECK(prompt.button_rects.size() == 3U);
    CHECK(prompt.choices[0] == ui::detail::UpdatePromptChoice::UpdateNow);
    CHECK(prompt.choices[1] == ui::detail::UpdatePromptChoice::Later);
    CHECK(prompt.choices[2] == ui::detail::UpdatePromptChoice::SkipVersion);
    CHECK(prompt.highlights.size() <= 3U);
    CHECK(prompt.has_expandable_notes);
    CHECK_FALSE(prompt.notes_toggle_rect.Empty());
    prompt.ToggleNotes();
    CHECK(prompt.notes_expanded);
    ui::detail::DrawUpdatePromptBanner(canvas, prompt, ui::MakeNeutralTheme());

    prompt.SetProgress({.phase = "Downloading",
                        .version = "v0.15.0",
                        .error = {},
                        .downloaded_bytes = 14U * 1024U * 1024U,
                        .total_bytes = 28U * 1024U * 1024U,
                        .fraction = 0.5F,
                        .active = true});
    ui::detail::DrawUpdatePromptBanner(canvas, prompt, ui::MakeNeutralTheme());
    CHECK(prompt.choices.size() == 1U);
    CHECK(prompt.choices[0] == ui::detail::UpdatePromptChoice::Cancel);
    CHECK_FALSE(prompt.progress_bar_rect.Empty());

    prompt.SetProgress(
        {.phase = "Failed", .version = "v0.15.0", .error = "Checksum mismatch", .failed = true});
    ui::detail::DrawUpdatePromptBanner(canvas, prompt, ui::MakeNeutralTheme());
    CHECK(prompt.choices.size() == 2U);
    CHECK(prompt.choices[0] == ui::detail::UpdatePromptChoice::TryAgain);
    CHECK(prompt.choices[1] == ui::detail::UpdatePromptChoice::Later);

    prompt.Dismiss();
    CHECK(!prompt.ShouldPresent(info));
    info.pending_ready = true;
    CHECK(prompt.ShouldPresent(info));
    prompt.Show(info);
    CHECK(prompt.button_rects.empty());
    ui::detail::DrawUpdatePromptBanner(canvas, prompt, ui::MakeNeutralTheme());
    CHECK(prompt.button_rects.size() == 2U);
    CHECK((prompt.choices.front() == ui::detail::UpdatePromptChoice::UpdateNow &&
           prompt.choices.back() == ui::detail::UpdatePromptChoice::Later));
    const ui::OverlayUpdaterConfig offline;
    prompt.Show(info, &offline);
    CHECK((prompt.choices.size() == 1U &&
           prompt.choices.front() == ui::detail::UpdatePromptChoice::Later));
    gui.End();

    // Steam Deck 1280x800 typography floor, 3-tier resolution independence, and multi-aspect
    // bounds.
    const std::array<ui::Vec2, 5> aspects = {{
        {1024.0F, 768.0F}, // 4:3
        {1280.0F, 800.0F}, // 16:10 Steam Deck
        {1920.0F, 1080.0F}, // 16:9
        {2560.0F, 1080.0F}, // 21:9
        {3840.0F, 1080.0F}, // 32:9
    }};
    float deck_w = 0.0F;
    float w1080_w = 0.0F;
    ui::Rect game_low_card{};
    ui::Rect game_high_card{};
    for (const ui::Vec2 view : aspects)
    {
        Gui ag;
        ag.Begin(view);
        const ui::UITheme theme = ui::MakeNeutralTheme();
        const ui::UIFrame f = ui::MakeFrame(view, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        const ui::Canvas c(ag.backend.get(), f);
        ui::detail::UpdatePromptState p;
        ui::UpdatePromptInfo sample = info;
        sample.pending_ready = false;
        p.Show(sample);
        ui::detail::DrawUpdatePromptBanner(c, p, theme);
        CHECK(p.card_rect.Inside(f.Window()));
        const float inset = p.metrics.handheld ? 0.05F : 0.035F;
        CHECK(p.card_rect.x0 >= (view.x * inset) - 1.0F);
        CHECK(p.card_rect.x1 <= (view.x * (1.0F - inset)) + 1.0F);
        CHECK(p.card_rect.y0 >= (view.y * inset) - 1.0F);
        CHECK(p.card_rect.y1 <= (view.y * (1.0F - inset)) + 1.0F);
        for (std::size_t i = 0U; i < p.button_rects.size(); ++i)
        {
            CHECK(p.button_rects[i].Inside(p.card_rect));
            for (std::size_t j = i + 1U; j < p.button_rects.size(); ++j)
            {
                CHECK_FALSE(p.button_rects[i].Overlaps(p.button_rects[j]));
            }
        }
        if (view.x == 1280.0F && view.y == 800.0F)
        {
            CHECK(p.metrics.handheld);
            CHECK(p.metrics.title_font_px >= 26.0F);
            CHECK(p.metrics.body_font_px >= 18.0F);
            CHECK(p.metrics.button_font_px >= 16.0F);
            CHECK(p.metrics.button_height_px >= 48.0F);
            deck_w = p.card_rect.W();
            game_low_card = p.card_rect;

            const ui::UIFrame f_hi = ui::MakeFrame(view, 1.0F, {0.0F, 0.0F, 2560.0F, 1920.0F});
            const ui::Canvas c_hi(ag.backend.get(), f_hi);
            ui::detail::UpdatePromptState p_hi;
            p_hi.Show(sample);
            ui::detail::DrawUpdatePromptBanner(c_hi, p_hi, theme);
            game_high_card = p_hi.card_rect;
            CHECK(game_low_card.x0 == doctest::Approx(game_high_card.x0));
            CHECK(game_low_card.y0 == doctest::Approx(game_high_card.y0));
            CHECK(game_low_card.x1 == doctest::Approx(game_high_card.x1));
            CHECK(game_low_card.y1 == doctest::Approx(game_high_card.y1));
            CHECK(p.metrics.body_font_px == doctest::Approx(p_hi.metrics.body_font_px));
        }
        if (view.x == 1920.0F && view.y == 1080.0F)
        {
            w1080_w = p.card_rect.W();
        }
        if (view.x >= 2560.0F)
        {
            CHECK(p.card_rect.W() == doctest::Approx(w1080_w));
        }
        ag.End();
    }
    CHECK(deck_w > 0.0F);
}

void TestNavigationRepeatAndCyclicTabs()
{
    CheckNavRepeatCadence();
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    CheckSliderHoldRampAndCoarseStep(canvas);
    MenuFixture fx;
    ui::MenuState st{};
    st.tab_id = kTabIds[0];
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.tab_id == fx.model.tabs.back().id);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.tab_id == "play");

    fx.model.in_subpage = true;
    fx.model.page_layout = ui::PageLayoutKind::Grid;
    fx.model.grid.actions.resize(3U);
    fx.model.grid.cards.resize(1U);
    ShowTestPage(st, "play.save_states");
    st.grid_action = 0;
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabPrev), {});
    CHECK(st.grid_action == 2);
    (void)ui::Update(canvas, fx.model, st, ui::Bit(ui::NavKey::TabNext), {});
    CHECK(st.grid_action == 0);

    RootPage(st);
    fx.model.in_subpage = false;
    fx.model.page_layout = ui::PageLayoutKind::List;
    fx.model.grid = {};
    ui::Model tall;
    InitManualTabs(tall);
    tall[kTabPlay].rows.assign(30U, ui::Action("Item", [] {}));
    int slider_val = 50;
    tall[kTabPlay].rows[0] = ui::Slider(
        "Volume", 0, 100, 10, "%", [&slider_val] { return slider_val; },
        [&slider_val](int v) { slider_val = v; });
    SetTabFocus(st, kTabPlay, 0);
    st.BeginEdit(0, 50);
    CHECK(st.IsEditing());
    const ui::Layout lay = ui::ComputeLayout(canvas, tall, st);
    const ui::Vec2 list_mid{(lay.list_frame.x0 + lay.list_frame.x1) * 0.5F,
                            (lay.list_frame.y0 + lay.list_frame.y1) * 0.5F};
    (void)ui::Update(canvas, tall, st, 0U, {list_mid, false, false, -2.0F});
    CHECK(!st.IsEditing());
    gui.End();
}

void CheckRowsUnique(std::span<const ui::Row> rows, std::string_view where,
                     std::set<std::string>& seen_setting_ids)
{
    std::set<std::string> local_labels;
    for (const ui::Row& r : rows)
    {
        if (r.kind == ui::Row::Kind::Header)
        {
            continue;
        }
        CHECK_MSG(local_labels.insert(r.label).second,
                  "Duplicate row label '" + r.label + "' in " + std::string(where));
        if (!r.setting_id.empty())
        {
            CHECK_MSG(seen_setting_ids.insert(std::string(r.setting_id)).second,
                      "Duplicate setting_id '" + std::string(r.setting_id) + "' in " +
                          std::string(where));
        }
    }
}

void CheckRadialSlotChoicesUnique(const OverlayState& ov)
{
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec == nullptr)
    {
        return;
    }
    std::set<std::string> radial_names;
    std::set<std::string> radial_labels;
    for (const DynamicChoice& c : ov.dynamic_choices.Resolve(*slot_spec))
    {
        CHECK_MSG(radial_names.insert(c.config_name).second,
                  "Duplicate radial config_name: " + c.config_name);
        CHECK_MSG(radial_labels.insert(c.label).second, "Duplicate radial label: " + c.label);
    }
}

void CheckAllSettingsSubViewsUnique(OverlayState& ov, std::set<std::string>& seen_setting_ids)
{
    constexpr std::array<std::string_view, 11> kPages = {
        "gameplay.pacing",   "gameplay.balance",     "gameplay.rewards", "gameplay.party_tools",
        "display.rendering", "display.color",        "display.hud",      "display.atmosphere",
        "controls.sticks",   "system.accessibility", "system.mods",
    };
    ui::Model model{};
    InitManualTabs(model);
    for (const std::string_view page : kPages)
    {
        ui::detail::NavigateMenuPage(ov, page);
        ov.menu.expanders[std::string(page) + ":advanced"] = true;
        ov.menu.expanders[std::string(page) + ":section:Lighting & Shadows"] = true;
        ov.menu.expanders[std::string(page) + ":section:Time & Weather"] = true;
        ov.menu.expanders[std::string(page) + ":section:Color & Surfaces"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:" + std::string(page), seen_setting_ids);
    }
    if constexpr (core::kSaveStatesEnabled)
    {
        ui::detail::NavigateMenuPage(ov, "gameplay.recovery");
        ov.menu.expanders["gameplay.recovery:advanced"] = true;
        ui::detail::BuildMenuModel(ov, model);
        CheckRowsUnique(model.sub_rows, "page:gameplay.recovery", seen_setting_ids);
    }
}

void TestZeroDuplicateOverlayEntries()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.host.offscreen = true;
    cfg.mods.count = [] { return std::size_t{0}; };
    cfg.mods.name = [](std::size_t) { return std::string{}; };
    cfg.mods.enabled = [](std::size_t) { return false; };
    cfg.mods.toggle = [](std::size_t) { return false; };
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.menu.ResetTransientOnClose();

    std::set<std::string> seen_setting_ids;
    ui::Model model{};
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    for (int t = 0; t < model.tab_count; ++t)
    {
        CheckRowsUnique(model[static_cast<std::size_t>(t)].rows,
                        "tab:" + model[static_cast<std::size_t>(t)].name, seen_setting_ids);
    }
    CheckAllSettingsSubViewsUnique(ov, seen_setting_ids);
    CheckRadialSlotChoicesUnique(ov);
    controller.Close();
}

void QueueLeftClick(ui::Backend& backend, ui::Vec2 size, ui::Vec2 pos)
{
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = pos.x;
    down.button.y = pos.y;
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    backend.ProcessEvent(platform::detail::TranslateEvent(&(down)));
    backend.ProcessEvent(platform::detail::TranslateEvent(&(up)));
    backend.BeginFrame(size);
}

void CheckPocketGuideTitleClickGate(OverlayController& controller, OverlayState& ov,
                                    ui::Backend& backend, const ui::Vec2& size,
                                    const ui::UIFrame& frame, runtime::TitleSettingsRow& last_row)
{
    const ui::Vec2 row_pos{320.0F, 304.0F};
    QueueLeftClick(backend, size, row_pos);
    CHECK(backend.Input().mouse_left_clicked);

    ui::detail::OpenPocketGuide(ov);
    CHECK((ov.mode == OverlayMode::PocketGuide && ov.menu_alpha == 0.0F));
    CHECK(ov.title_settings.confirm_sound_vblanks == 0U);
    CHECK(!backend.Input().mouse_left_clicked);

    ui::detail::CloseAllMenus(ov);
    CHECK((ov.mode == OverlayMode::Hidden && !ov.title_settings.opened &&
           ov.title_settings.selected));
    CHECK(last_row == runtime::TitleSettingsRow::Lit);
    CHECK((ov.title_settings.last_pad == 0U && ov.title_settings.consumed_pad == 0U));
    CHECK(!backend.Input().mouse_left_clicked);

    // Drawing title settings while suppressed must not latch a click even when Hidden and ready.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, false);
    CHECK((!ov.title_settings.clicked && !ov.title_settings.hovered));

    // Re-enabling input lets a click on the title row latch normally.
    QueueLeftClick(backend, size, row_pos);
    ui::detail::DrawTitleSettings(ov, frame, true);
    CHECK((ov.title_settings.hovered && ov.title_settings.clicked));
    ov.title_settings.clicked = false;
    CHECK(
        (controller.FilterTitleSettingsPad(psx::detail::kUp) == 0U && !ov.title_settings.selected));
}

void TestPocketGuideOverlayTransitionAndTitleMenu()
{
    Gui gui;
    Settings settings;
    runtime::Game game;
    static runtime::TitleMenu s_menu;
    static runtime::TitleSettingsRow s_last_row;
    s_menu = runtime::TitleMenu{
        .ready = true,
        .first_choice_selected = true,
        .last_choice_selected = false,
        .native_sprite_active = true,
        .confirm_buttons = psx::detail::kCross,
        .cancel_buttons = psx::detail::kCircle,
        .next_choice_y = 0.633F,
        .opacity = 1.0F,
        .brightness = 0.5F,
    };
    s_last_row = runtime::TitleSettingsRow::Hidden;
    game.read_title_menu = [] { return s_menu; };
    game.title_menu_action = [](runtime::TitleMenuAction) {};
    game.show_title_settings = [](runtime::TitleSettingsRow row) { s_last_row = row; };

    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.game = &game;
    controller.Install(config);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    ov.boot_phase = BootPhase::Running;

    const ui::Vec2 size{640.0F, 480.0F};
    const auto frame = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, size.x, size.y});
    gui.backend->BeginFrame(size);
    ov.mode = OverlayMode::MainMenu;
    ov.menu_alpha = 1.0F;
    ov.title_settings.opened = true;
    ov.title_settings.confirm_sound_vblanks = 96U;
    ov.title_settings.last_pad = psx::detail::kUp;
    ov.title_settings.consumed_pad = psx::detail::kCross;
    CheckPocketGuideTitleClickGate(controller, ov, *gui.backend, size, frame, s_last_row);
    controller.Close();
}

OverlayConfig MakeReplTestConfig(Settings& settings)
{
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.dev.console_eval_lua = [](std::string_view code) -> std::pair<bool, std::string>
    { return {true, "eval:" + std::string(code)}; };
    cfg.dev.console_script_cmd = [](std::string_view name,
                                    std::string_view args) -> std::optional<std::string>
    {
        if (name == "greet")
        {
            return "hello " + std::string(args);
        }
        return std::nullopt;
    };
    cfg.dev.console_script_cmds = []() -> std::vector<std::pair<std::string, std::string>>
    { return {{"greet", "say hi"}, {"  MoDs  ", "cannot shadow built-ins"}}; };
    cfg.dev.console_mods_list = []() -> std::string { return "mods: demo@1.0"; };
    cfg.dev.console_mods_reload = []() -> std::string { return "reloaded 1 script mod(s)"; };
    return cfg;
}

void TestConsoleReplAndScriptCommands()
{
    Settings settings{};
    settings.developer_mode = false;
    OverlayController controller;
    controller.Install(MakeReplTestConfig(settings));
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};

    // Gated off without developer_mode.
    ui::ExecuteConsoleCommand(con, "lua return 1 + 1", ov);
    CHECK((!con.output.empty() && con.output.back().contains("Developer mode")));

    settings.developer_mode = true;
    ui::ExecuteConsoleCommand(con, "lua return 2 + 2", ov);
    CHECK((!con.output.empty() && con.output.back() == "eval:return 2 + 2"));
    ui::ExecuteConsoleCommand(con, "mods", ov);
    CHECK((!con.output.empty() && con.output.back() == "mods: demo@1.0"));
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK((!con.output.empty() && con.output.back() == "reloaded 1 script mod(s)"));
    ui::ExecuteConsoleCommand(con, "greet Ryu", ov);
    CHECK((!con.output.empty() && con.output.back() == "hello Ryu"));
    ui::ExecuteConsoleCommand(con, "help", ov);
    const bool saw_greet = std::ranges::any_of(con.output, [](const std::string& line)
                                               { return line.contains("greet"); });
    CHECK(saw_greet);

    // Gated off in vanilla/hardcore mode.
    ov.cfg.host.vanilla = true;
    ui::ExecuteConsoleCommand(con, "lua return 3", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    ui::ExecuteConsoleCommand(con, "mods reload", ov);
    CHECK((!con.output.empty() && con.output.back().contains("disabled")));
    controller.Close();
}

SDL_Event MakeFingerEvent(Uint32 type, SDL_FingerID id, float x, float y) noexcept
{
    SDL_Event ev{};
    ev.type = type;
    ev.tfinger.fingerID = id;
    ev.tfinger.x = x;
    ev.tfinger.y = y;
    return ev;
}

void TestTouchBackendTapDragAndCancel()
{
    const ui::Vec2 screen{1280.0F, 720.0F};
    Gui gui;
    gui.Begin(screen);
    const SDL_Event fdown = MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 42U, 0.5F, 0.5F);
    const SDL_Event fup = MakeFingerEvent(SDL_EVENT_FINGER_UP, 42U, 0.5F, 0.5F);
    SDL_Event synth_down{};
    synth_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    synth_down.button.which = SDL_TOUCH_MOUSEID;
    synth_down.button.button = SDL_BUTTON_LEFT;
    synth_down.button.x = 640.0F;
    synth_down.button.y = 360.0F;
    SDL_Event synth_up = synth_down;
    synth_up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fdown)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(synth_down)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(synth_up)));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fup)));
    gui.backend->BeginFrame(screen);
    CHECK(gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();

    const SDL_Event f_drag_down = MakeFingerEvent(SDL_EVENT_FINGER_DOWN, 99U, 0.5F, 0.6F);
    const SDL_Event f_drag_move = MakeFingerEvent(SDL_EVENT_FINGER_MOTION, 99U, 0.5F, 0.45F);
    const SDL_Event f_drag_up = MakeFingerEvent(SDL_EVENT_FINGER_UP, 99U, 0.5F, 0.45F);
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_down));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_move));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_drag_up));
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    CHECK(gui.backend->Input().mouse_wheel < -1.0F);
    CHECK(std::fabs(gui.backend->Input().touch_scroll + 108.0F) < 0.01F);
    gui.backend->EndFrame();

    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fdown)));
    const SDL_Event f_cancel = MakeFingerEvent(SDL_EVENT_FINGER_CANCELED, 42U, 0.5F, 0.5F);
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&f_cancel));
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(fup)));
    gui.backend->BeginFrame(screen);
    CHECK(!gui.backend->Input().mouse_left_clicked);
    gui.backend->EndFrame();
    gui.End();
}

void CheckTouchPadGesturesAndAutoHide(platform::input::TouchPadController& pad,
                                      const ui::Rect& safe_screen)
{
    using platform::input::TouchControl;
    const ui::Rect play_rect = ui::ComputeTouchSafePlayRect(safe_screen, pad);
    CHECK(play_rect.y0 >= pad.Layout().Rect(TouchControl::L1).y1);
    CHECK(play_rect.y0 >= pad.Layout().Rect(TouchControl::Menu).y1);
    CHECK(play_rect.y1 <= pad.Layout().Rect(TouchControl::Start).y0);
    CHECK(play_rect.y1 <= pad.Layout().Rect(TouchControl::FastHold).y0);
    CHECK(play_rect.x0 >= pad.Layout().Rect(TouchControl::DPad).x1);
    CHECK(play_rect.x1 <= pad.Layout().Rect(TouchControl::Square).x0);
    const ui::Rect dpad = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad.x1 - 6.0F, dpad.Centre().y}));
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.Latch();
    CHECK((pad.State().left_x > 0.5F && pad.StickOffset().x > 0.5F));
    CHECK((pad.TakeTactilePulse() && !pad.TakeTactilePulse()));
    pad.FingerUp(1U);
    pad.SetAutoDim(false);
    pad.TickFade(10.0F);
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.SetAutoDim(true);
    CHECK(pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Cross).Centre()));
    CHECK((pad.TakeTactilePulse() && pad.Pressed(TouchControl::Cross)));
    pad.FingerMove(2U, pad.Layout().Rect(TouchControl::Circle).Centre());
    CHECK((!pad.Pressed(TouchControl::Cross) && pad.Pressed(TouchControl::Circle)));
    CHECK(pad.TakeTactilePulse());
    pad.FingerUp(2U);
    pad.SetGamepadActive(true);
    pad.TickFade(0.125F);
    CHECK((pad.EffectiveOpacity() > 0.0F && pad.EffectiveOpacity() < pad.BaseOpacity()));
    pad.TickFade(0.25F);
    CHECK(pad.EffectiveOpacity() == 0.0F);
    const ui::Rect full_play = ui::ComputeTouchSafePlayRect(safe_screen, pad);
    CHECK((full_play.x0 == safe_screen.x0 && full_play.x1 == safe_screen.x1 &&
           full_play.y0 == safe_screen.y0 && full_play.y1 == safe_screen.y1));
    pad.SetGamepadActive(false);
    CHECK(std::fabs(pad.EffectiveOpacity() - pad.BaseOpacity()) < 0.001F);
}

void CheckTouchTargets(const platform::input::TouchLayoutInput& input)
{
    using platform::input::TouchControl;
    const ui::Rect viewport{0.0F, 0.0F, input.size.x, input.size.y};
    const ui::Rect safe = viewport.Deflate(input.safe);
    platform::input::TouchPadController pad;
    pad.Configure(input);
    const ui::Rect play = ui::ComputeTouchSafePlayRect(safe, pad);
    CHECK_FALSE(play.Empty());
    const auto& layout = pad.Layout();
    const auto& targets = layout.rects;
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
        CAPTURE(i);
        const auto control = static_cast<TouchControl>(i);
        const auto& target = targets[i];
        CHECK(target.Inside(safe));
        CHECK(layout.ButtonFace(control).Inside(target));
        CHECK_FALSE(target.Overlaps(play));
        if (input.scale == 1.0F)
        {
            constexpr float kMinimumPoints = 48.0F;
            CHECK(std::min(target.W(), target.H()) >= kMinimumPoints * input.units_per_point);
        }
        for (std::size_t j = 0; j < i; ++j)
        {
            CHECK_FALSE(target.Overlaps(targets[j]));
        }
    }
    if (input.size.x < input.size.y)
    {
        CHECK(play.W() == safe.W());
        CHECK(play.H() > safe.H() * 0.4F);
        CHECK(layout.Rect(TouchControl::Start).y1 <= play.y0);
        CHECK(layout.Rect(TouchControl::R1).y0 >= play.y1);
        CHECK(layout.Rect(TouchControl::Triangle).y0 - layout.Rect(TouchControl::R1).y1 <
              layout.size);
    }
    // A thumb landing just below the compact label still activates the shoulder.
    const auto& shoulder = layout.Rect(TouchControl::L1);
    CHECK(pad.FingerDown(1U, {shoulder.Centre().x, shoulder.y1 - 1.0F}));
    CHECK(pad.Pressed(TouchControl::L1));
}

void TestTouchGamepadFeaturesAndScroll()
{
    using platform::input::TouchControl;
    using platform::input::TouchLayout;
    using platform::input::TouchLayoutInput;
    using platform::input::TouchPadController;
    using platform::input::TouchStickMode;
    const ui::Vec2 screen{1280.0F, 720.0F};
    const TouchLayout compact =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 0});
    const TouchLayout standard =
        TouchLayout::Place(TouchLayoutInput{.size = screen, .shortcuts = true, .layout_preset = 1});
    const TouchLayout big = TouchLayout::Place(
        TouchLayoutInput{.size = screen, .shortcuts = true, .scale = 1.25F, .layout_preset = 1});
    CHECK(compact.Rect(TouchControl::DPad).y1 < standard.Rect(TouchControl::DPad).y1);
    CHECK(big.size >= standard.size);
    CheckTouchTargets({.size = {1280.0F, 720.0F},
                       .safe = {.left = 78.0F, .right = 36.0F, .bottom = 32.0F},
                       .units_per_point = 2.0F,
                       .shortcuts = true});
    CheckTouchTargets(
        {.size = {360.0F, 800.0F}, .safe = {.top = 46.0F, .bottom = 28.0F}, .shortcuts = true});
    CheckTouchTargets({.size = {1024.0F, 768.0F}, .shortcuts = true});
    CheckTouchTargets({.size = {568.0F, 320.0F}, .shortcuts = true, .scale = 1.35F});
    const ui::Rect l1 = standard.ButtonFace(TouchControl::L1);
    const ui::Rect menu = standard.ButtonFace(TouchControl::Menu);
    const ui::Rect ff = standard.ButtonFace(TouchControl::FastHold);
    CHECK((l1.H() < l1.W() * 0.5F && menu.H() < l1.H() && ff.H() < menu.H()));
    CHECK(standard.Rect(TouchControl::Cross).y1 < screen.y - 20.0F);
    TouchPadController pad;
    pad.Configure(TouchLayoutInput{.size = screen, .shortcuts = true});
    pad.SetStickMode(TouchStickMode::Analog);
    pad.SetOpacity(0.75F);
    CHECK(std::fabs(pad.BaseOpacity() - 0.75F) < 0.001F);
    CHECK((pad.AutoDim() && std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F));
    pad.TickFade(2.0F);
    CHECK(std::fabs(pad.IdleDimFactor() - 1.0F) < 0.001F);
    pad.TickFade(2.0F);
    CHECK((std::fabs(pad.IdleDimFactor() - 0.34F) < 0.02F &&
           pad.EffectiveOpacity() < pad.BaseOpacity()));
    CheckTouchPadGesturesAndAutoHide(pad, {0.0F, 0.0F, screen.x, screen.y});
    TestTouchBackendTapDragAndCancel();
}

runtime::DevRoomHUDSnapshot MakeSampleDevRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::GrandHall;
    snap.active_room_id = runtime::kDevRoomGrandHallID;
    snap.player_x = 24;
    snap.player_y = 60;
    snap.active_wing = 8;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Modder Wing");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Grand Hall");
    snap.wing_color = 0x52B5D9FFU;
    snap.nearby_station_index = 8;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Modder Wing");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Luau and native extension rows and stations.");
    snap.return_pad_x = 50;
    snap.return_pad_y = 40;
    constexpr std::array<std::pair<int, int>, 9> kCoords = {
        {{50, 36}, {50, 20}, {75, 40}, {25, 40}, {50, 61}, {25, 20}, {75, 20}, {75, 61}, {25, 61}}};
    for (int i = 0; i < 9; ++i)
    {
        auto& st = snap.stations[i];
        st.x = kCoords[static_cast<std::size_t>(i)].first;
        st.y = kCoords[static_cast<std::size_t>(i)].second;
        st.is_modder = false;
    }
    snap.stations[9].x = 19;
    snap.stations[9].y = 57;
    snap.stations[9].is_modder = true;
    snap.station_count = 10;
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kWorldEmeraldRgba = 0x47A37DFFU;
    snap.doorways[0] = {82, 40, 1, kCombatRedRgba, false, false, "Combat & Enemy Lab"};
    snap.doorways[1] = {50, 15, 9, kWorldEmeraldRgba, false, true, "Retail Area Preview"};
    snap.doorway_count = 2;
    return snap;
}

runtime::DevRoomHUDSnapshot MakeSampleSubRoomHUD()
{
    runtime::DevRoomHUDSnapshot snap{};
    snap.in_dev_room = true;
    snap.phase = runtime::DevRoomPhase::SubRoom;
    snap.active_room_id = 1;
    snap.return_wing = 2;
    snap.player_x = 50;
    snap.player_y = 50;
    snap.active_wing = 2;
    std::snprintf(snap.wing_name, sizeof(snap.wing_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_name, sizeof(snap.room_name), "Combat & Enemy Lab");
    std::snprintf(snap.room_subtitle, sizeof(snap.room_subtitle),
                  "Bosses, encounters, battle reveal & auto-return");
    constexpr std::uint32_t kCombatRedRgba = 0xC45B4BFFU;
    constexpr std::uint32_t kReturnBeaconRgba = 0xE0EBF8FFU;
    snap.wing_color = kCombatRedRgba;
    snap.has_return_doorway = true;
    snap.return_doorway_x = 50;
    snap.return_doorway_y = 53;
    snap.return_pad_x = 50;
    snap.return_pad_y = 53;
    std::snprintf(snap.nearby_label, sizeof(snap.nearby_label), "Return Doorway");
    std::snprintf(snap.nearby_detail, sizeof(snap.nearby_detail),
                  "Step on pad to return to Grand Hall");
    snap.stations[0] = {38, 32, 2, false, "Boss Encounters", "Launch scripted bosses"};
    snap.stations[1] = {50, 32, 2, false, "Enemy Catalog", "Inspect stats & drops"};
    snap.stations[2] = {62, 32, 0, false, "Battle Controls", "Toggle battle reveal"};
    snap.station_count = 3;
    snap.doorways[0] = {50, 53, 0, kReturnBeaconRgba, true, false, "Return to Grand Hall"};
    snap.doorway_count = 1;
    return snap;
}

void TestDevRoomHUDRendersProbes()
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    gui.Begin(size);
    const runtime::DevRoomHUDSnapshot snap = MakeSampleDevRoomHUD();
    ui::Probe probe;
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    HUDScene scene{};
    scene.dev_room_hud = &snap;
    DrawHUDScene(canvas, scene);
    gui.End();

    auto find_probe = [&](std::string_view name) -> const ui::ProbeItem*
    {
        for (const ui::ProbeItem& item : probe.items)
        {
            if (item.name == name)
            {
                return &item;
            }
        }
        return nullptr;
    };
    const ui::ProbeItem* minimap = find_probe("dev-room-minimap");
    const ui::ProbeItem* nameplate = find_probe("dev-room-nameplate");
    const ui::ProbeItem* quickbar = find_probe("dev-room-quickbar");
    CHECK(minimap != nullptr);
    CHECK(nameplate != nullptr);
    CHECK(quickbar != nullptr);
    if (minimap != nullptr && nameplate != nullptr)
    {
        CHECK(nameplate->rect.x1 <= minimap->rect.x0);
    }

    gui.Begin(size);
    probe.items.clear();
    scene.device = ui::Device::PlayStation;
    DrawHUDScene(canvas, scene);
    gui.End();
    CHECK(find_probe("dev-room-quickbar") == nullptr);
    CHECK(find_probe("dev-room-minimap") != nullptr);

    // Dragon Tier badge: centered inside inner content rect with accent-bar clearance.
    ui::Probe dt_probe;
    gui.Begin(size);
    HUDScene dt_scene{};
    dt_scene.dragon_tier = 4;
    dt_scene.dragon_tier_base = 3;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame, &dt_probe), dt_scene);
    gui.End();
    const ui::ProbeItem* dt_region = nullptr;
    const ui::ProbeItem* dt_label = nullptr;
    for (const ui::ProbeItem& item : dt_probe.items)
    {
        if (item.name == "dragon-tier-badge")
        {
            if (item.kind == ui::ProbeKind::Region)
            {
                dt_region = &item;
            }
            else if (item.kind == ui::ProbeKind::Label)
            {
                dt_label = &item;
            }
        }
    }
    CHECK((dt_region != nullptr && dt_label != nullptr));
    if (dt_region != nullptr && dt_label != nullptr)
    {
        const float accent_w = 3.0F * frame.scale;
        const float left_pad = dt_label->rect.x0 - (dt_region->rect.x0 + accent_w);
        const float right_pad = dt_region->rect.x1 - dt_label->rect.x1;
        const float top_pad = dt_label->rect.y0 - dt_region->rect.y0;
        const float bottom_pad = dt_region->rect.y1 - dt_label->rect.y1;
        CHECK(left_pad > 0.0F);
        CHECK(std::abs(left_pad - right_pad) <= 1.5F);
        CHECK(top_pad > 0.0F);
        CHECK(std::abs(top_pad - bottom_pad) <= 1.5F);
    }

    // Live Director tier escalation/relief toasts + pulse, without manual-edit spam.
    static int s_live_effective_tier = 2;
    Settings dt_settings{};
    dt_settings.cheats.world_tier = 2;
    dt_settings.cheats.dragon_trial_director = runtime::kDirectorStandard;
    runtime::Game dt_game{};
    dt_game.gameplay.read_effective_dragon_tier = []() -> int { return s_live_effective_tier; };
    OverlayState dt_ov{};
    dt_ov.cfg.host.settings = &dt_settings;
    dt_ov.cfg.host.game = &dt_game;

    s_live_effective_tier = 2;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.empty() && dt_ov.dragon_tier_pulse_sec == 0.0F));

    // Director escalates 2 -> 3 with baseline unchanged: emits celebration toast + 1.6s pulse.
    s_live_effective_tier = 3;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.size() == 1U && dt_ov.toasts.back().text.starts_with("Dragon Tier III!") &&
           dt_ov.dragon_tier_pulse_sec == 1.6F));

    // Director eases 3 -> 2 with baseline unchanged: emits relief toast + 1.2s pulse.
    s_live_effective_tier = 2;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK((dt_ov.toasts.size() == 2U &&
           dt_ov.toasts.back().text == "Dragon Tier II: Director eased pressure" &&
           dt_ov.dragon_tier_pulse_sec == 1.2F));

    // Manual baseline edit (2 -> 4) must NOT spam a Director toast.
    dt_settings.cheats.world_tier = 4;
    s_live_effective_tier = 4;
    ui::detail::PollDragonTierTransition(dt_ov);
    CHECK(dt_ov.toasts.size() == 2U);
    ui::detail::PushToast(dt_ov, "  ");
    ui::detail::PushToast(dt_ov, dt_ov.toasts.front().text);
    CHECK(dt_ov.toasts.size() == 2U);
    if (const char* dir = core::os::GetEnv("TEST_UI_SHOTS"))
    {
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), scene);
        Shot(dir, "dev_room_hud", gui.backend.get(), size);
        gui.End();

        const runtime::DevRoomHUDSnapshot sub_snap = MakeSampleSubRoomHUD();
        HUDScene sub_scene{};
        sub_scene.dev_room_hud = &sub_snap;
        gui.Begin(size);
        DrawHUDScene(ui::Canvas(gui.backend.get(), frame), sub_scene);
        Shot(dir, "dev_room_subroom_hud", gui.backend.get(), size);
        gui.End();
    }
}

InspectorSnapshot MakeDevInspectorFixture()
{
    InspectorSnapshot snap{};
    snap.fps = 60.0F;
    snap.frame_ms = 16.4F;
    snap.frame_index = 1234U;
    snap.gpu_batches = 42U;
    snap.gpu_tris = 1890U;
    snap.gpu_hazards = 1U;
    snap.frametime_samples_ms = {15.8F, 16.2F, 16.6F, 16.1F, 17.5F, 16.3F, 16.0F, 16.4F};
    snap.subsystems.push_back({"Frame", 12.1F, 15.8F, 16.9F, 18.2F, 120U, 0U});
    snap.subsystems.push_back({"Gpu", 3.4F, 4.9F, 5.8F, 6.4F, 42U, 65536U});
    snap.sections.push_back({"Session", {{"frame", "1234"}, {"area", "190"}, {"module_gen", "2"}}});
    snap.entities.push_back({0U, "Ryu", "(120, 84)", "active", "sheet 4"});
    snap.entities.push_back({1U, "Nina", "(136, 88)", "active", "sheet 7"});
    snap.watchers.push_back({ReloadCategory::Shaders, true, true, 1U, 3U, true, "ok", 100U});
    snap.recent_reloads.push_back({ReloadCategory::Shaders, true, 100U, 12U, "reloaded 2"});
    return snap;
}

void CaptureDevOverlayShots(OverlayState& ov, const ui::ConsoleState& con,
                            const InspectorSnapshot& snap)
{
    const char* dir = core::os::GetEnv("TEST_UI_SHOTS");
    if (dir == nullptr)
    {
        return;
    }
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    gui.Begin(size);
    const ui::Canvas c(gui.backend.get(), frame);
    ui::DrawDevProfilerHUD(c, ov.dev_hud, snap, ui_theme);
    ui::DrawDevInspectorPanel(c, ov.dev_hud, snap, ui_theme);
    Shot(dir, "dev_profiler_inspector", gui.backend.get(), size);
    gui.End();
    gui.Begin(size);
    ui::DrawConsole(ui::Canvas(gui.backend.get(), frame), con, ui::Device::Keyboard, ov.bindings,
                    ui_theme);
    Shot(dir, "dev_console", gui.backend.get(), size);
    gui.End();
}

void TestDevModeConsoleTabAndOverlays()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayConfig cfg{};
    cfg.host.settings = &settings;
    cfg.dev.reload = [](std::string_view target) -> std::pair<bool, std::string>
    { return {true, std::string("reloaded:") + std::string(target)}; };
    cfg.dev.watch_cmd = [](std::string_view args) -> std::string
    { return std::string("watch:") + std::string(args); };
    const InspectorSnapshot snap = MakeDevInspectorFixture();
    cfg.dev.read_inspector = [&snap]() { return InspectorSnapshot(snap); };

    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ui::ConsoleState con{};
    con.input = "prof";
    ui::TextInputEvent tab_ev{};
    tab_ev.tab = true;
    (void)ui::UpdateConsole(con, tab_ev, 0U, ov);
    CHECK(con.input == "profiler");
    ui::ExecuteConsoleCommand(con, "reload shaders", ov);
    CHECK((!con.output.empty() && con.output.back().contains("reloaded:shaders")));
    ui::ExecuteConsoleCommand(con, "watch status", ov);
    CHECK((!con.output.empty() && con.output.back().contains("watch:status")));
    ui::ExecuteConsoleCommand(con, "find volume", ov);
    CHECK(!con.output.empty());
    ui::ExecuteConsoleCommand(con, "profiler on", ov);
    CHECK(ov.dev_hud.profiler_visible);
    ui::ExecuteConsoleCommand(con, "inspector on", ov);
    CHECK(ov.dev_hud.inspector_visible);
    CaptureDevOverlayShots(ov, con, snap);
    controller.Close();
}

} // namespace runtime::test

TEST_CASE("overlay_ui_test: config tree reactivity and independent UI scale matrix")
{
    using namespace runtime;
    for (const SettingSpec& spec : SettingsTable())
    {
        CHECK(spec.advanced == (spec.menu_tier == SettingTier::Advanced));
    }

    Settings st{};
    ui::OverlayConfig cfg{};
    cfg.host.settings = &st;
    ui::OverlayController controller;
    controller.Install(cfg);
    ui::OverlayState& ov = controller.State();
    auto make_ctx = [&]()
    {
        ui::MenuContext ctx;
        ctx.settings = &st;
        ctx.localization = &ov.localization;
        ctx.choices = &ov.dynamic_choices;
        ctx.overlay = &ov;
        ctx.conditions.difficulty_scaling_active =
            st.cheats.difficulty_scaling_mode != kDifficultyModeOff;
        ctx.conditions.dragon_trial_mode =
            st.cheats.difficulty_scaling_mode == kDifficultyModeDragonTrial;
        ctx.conditions.enemy_level_mode =
            st.cheats.difficulty_scaling_mode == kDifficultyModeEnemyLevel;
        return ctx;
    };

    Game game{};
    ov.cfg.host.game = &game;
    ov.cfg.host.open_card_save = [] { return true; };
    game.read_scene_state = [] { return SceneState{.phase = ScenePhase::BootOrFrontend}; };
    ui::Model session;
    ui::detail::BuildMenuModel(ov, session);
    CHECK(!test::HasRowLabel(session[test::kTabPlay], "Save to Card"));
    CHECK(!test::HasRowLabel(session[test::kTabPlay], "Return to Title"));
    game.read_scene_state = [] { return SceneState{.phase = ScenePhase::Gameplay}; };
    ui::detail::BuildMenuModel(ov, session);
    CHECK(test::HasRowLabel(session[test::kTabPlay], "Save to Card"));
    CHECK(test::HasRowLabel(session[test::kTabPlay], "Return to Title"));
    ov.cfg.host.game = nullptr;

    // Verify gameplay.balance.enemies visibility toggles with difficulty scaling.
    st.cheats.difficulty_scaling_mode = kDifficultyModeOff;
    {
        ui::MenuContext ctx = make_ctx();
        const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
        const ui::PageSpec* enemies = reg.FindPage("gameplay.balance.enemies");
        CHECK(enemies != nullptr);
        CHECK(!reg.IsPageVisible(*enemies, ctx));
        const ui::PageSpec* touch = reg.FindPage("controls.touch");
        CHECK(touch != nullptr);
        ctx.conditions.touch_first = false;
        CHECK(!reg.IsPageVisible(*touch, ctx));
        ctx.conditions.touch_first = true;
        CHECK(reg.IsPageVisible(*touch, ctx));
        const auto controls = reg.BuildPage("controls", ctx);
        CHECK(std::ranges::contains(controls.rows, "controls.preset", &ui::Row::id));
        CHECK(std::ranges::contains(controls.rows, "controls.confirm_layout", &ui::Row::id));
        CHECK(std::ranges::contains(controls.rows, "controls.touch", &ui::Row::link_page));
        CHECK_FALSE(std::ranges::contains(controls.rows, "gameplay.screen_shake", &ui::Row::id));
        ctx.advanced_open = true;
        const auto details = reg.BuildPage("controls", ctx);
        CHECK(std::ranges::contains(details.rows, "gameplay.screen_shake", &ui::Row::id));
    }
    st.cheats.difficulty_scaling_mode = kDifficultyModeDragonTrial;
    {
        ui::MenuContext ctx = make_ctx();
        const ui::PageRegistry reg = ui::detail::BuildOverlayPageRegistry(ov, ctx);
        const ui::PageSpec* enemies = reg.FindPage("gameplay.balance.enemies");
        CHECK(enemies != nullptr);
        CHECK(reg.IsPageVisible(*enemies, ctx));
    }

    // Verify declarative parent->child visibility and enabled evaluation.
    {
        const ui::MenuContext ctx = make_ctx();
        st.texture_scale = 0;
        CHECK(!ui::EvaluateSettingVisibility(*FindSetting("video.texture_policy"), &st,
                                             ctx.conditions));
        st.texture_scale = 2;
        CHECK(ui::EvaluateSettingVisibility(*FindSetting("video.texture_policy"), &st,
                                            ctx.conditions));
        st.radiance_cascades = 0;
        CHECK(!ui::EvaluateSettingVisibility(*FindSetting("video.light_intensity"), &st,
                                             ctx.conditions));
        st.soft_shadows = 0;
        CHECK(!ui::EvaluateSettingVisibility(*FindSetting("video.shadow_strength"), &st,
                                             ctx.conditions));
        st.hdr_mode = 0;
        CHECK(!ui::EvaluateSettingVisibility(*FindSetting("video.hdr_peak_nits"), &st,
                                             ctx.conditions));
        st.muted = true;
        CHECK(!ui::EvaluateSettingEnabled(*FindSetting("audio.volume"), &st, ctx.conditions));
        st.muted = false;
        CHECK(ui::EvaluateSettingEnabled(*FindSetting("audio.volume"), &st, ctx.conditions));
        st.vibration_strength = 0;
        CHECK(!ui::EvaluateSettingVisibility(*FindSetting("gameplay.vibration_combat"), &st,
                                             ctx.conditions));
    }

    // Verify MakeFrame + ComputeLayout across aspect ratios and independent scale axes.
    constexpr std::array<ui::Vec2, 6> kSizes = {{
        {640.0F, 480.0F},
        {960.0F, 720.0F},
        {1280.0F, 800.0F},
        {1920.0F, 1080.0F},
        {3440.0F, 1440.0F},
        {5120.0F, 1440.0F},
    }};
    ui::Model model;
    ui::detail::BuildMenuModel(ov, model);
    ui::UITheme game_theme = ui::MakeNeutralTheme();
    game_theme.game_style = true;
    for (const ui::Vec2 sz : kSizes)
    {
        for (const float fx : {0.75F, 1.0F, 1.5F})
        {
            for (const float fy : {0.75F, 1.0F, 1.5F})
            {
                const ui::UIFrame fr =
                    ui::MakeFrame(sz, 1.0F, {}, {}, ui::UIScaleParams{fx, fy, 1.0F});
                runtime::test::Gui gui;
                gui.Begin(sz);
                const ui::Canvas c(gui.backend.get(), fr);
                const ui::Layout lay = ui::ComputeLayout(c, model, ov.menu, game_theme);
                CHECK(!lay.panel.Empty());
                CHECK(lay.panel.x0 >= fr.Safe().x0 - 1.0F);
                CHECK(lay.panel.x1 <= fr.Safe().x1 + 1.0F);
                CHECK(lay.panel.y0 >= fr.Safe().y0 - 1.0F);
                CHECK(lay.panel.y1 <= fr.Safe().y1 + 1.0F);
                gui.End();
            }
        }
    }
    // Verify Game-style font height actually changes with font_scale.
    {
        runtime::test::Gui gui;
        gui.Begin({1280.0F, 800.0F});
        const ui::Canvas c_small(
            gui.backend.get(),
            ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {}, {}, ui::UIScaleParams{1.0F, 1.0F, 0.75F}));
        const ui::Canvas c_large(
            gui.backend.get(),
            ui::MakeFrame({1280.0F, 800.0F}, 1.0F, {}, {}, ui::UIScaleParams{1.0F, 1.0F, 1.5F}));
        const ui::Layout l_small = ui::ComputeLayout(c_small, model, ov.menu, game_theme);
        const ui::Layout l_large = ui::ComputeLayout(c_large, model, ov.menu, game_theme);
        CHECK(l_large.font > l_small.font);
        gui.End();
    }
    controller.Close();
}
