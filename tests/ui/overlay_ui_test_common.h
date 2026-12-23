#pragma once

#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "features/mods/script/manifest.h"
#include "runtime/ui_skin.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/nav_input.h"

#include <array>
#include <memory>
#include <string>
#include <string_view>

#define CHECK(expr) ::runtime::test::CheckMsg((expr), #expr, __FILE__, __LINE__)
#define CHECK_MSG(expr, msg) ::runtime::test::CheckMsg((expr), (msg), __FILE__, __LINE__)

namespace runtime::test
{

extern int g_failures;

void CheckMsg(bool ok, const std::string& what, const char* file, int line);

struct Gui
{
    Gui() : backend(std::make_unique<ui::Backend>()) { backend->InitHeadless(); }

    ~Gui()
    {
        if (backend)
        {
            backend->Shutdown();
        }
    }

    Gui(const Gui&) = delete;
    Gui& operator=(const Gui&) = delete;

    void Begin(ui::Vec2 size) const { backend->BeginFrame(size); }

    void End() const { backend->EndFrame(); }

    std::unique_ptr<ui::Backend> backend;
};

struct Size
{
    float w;
    float h;
    float dpi;
};

inline constexpr ui::NavMask kU = 1U << static_cast<unsigned>(ui::NavKey::Up);
inline constexpr ui::NavMask kD = 1U << static_cast<unsigned>(ui::NavKey::Down);
inline constexpr ui::NavMask kL = 1U << static_cast<unsigned>(ui::NavKey::Left);
inline constexpr ui::NavMask kR = 1U << static_cast<unsigned>(ui::NavKey::Right);
inline constexpr ui::NavMask kOk = 1U << static_cast<unsigned>(ui::NavKey::Confirm);
inline constexpr ui::NavMask kBack = 1U << static_cast<unsigned>(ui::NavKey::Back);
inline constexpr int kTabPlay = 0;
inline constexpr int kTabGameplay = 1;
inline constexpr int kTabDisplay = 2;
inline constexpr int kTabAudio = 3;
inline constexpr int kTabSound = kTabAudio;
inline constexpr int kTabControls = 4;
inline constexpr int kTabSystem = 5;
inline constexpr std::array<std::string_view, 6> kTabIds = {"play",  "gameplay", "display",
                                                            "audio", "controls", "system"};

ui::PageFrame& RootFrameFor(ui::MenuState& st, int tab);
int& TabFocus(ui::MenuState& st, int tab);
float& TabScroll(ui::MenuState& st, int tab);
void SetTabFocus(ui::MenuState& st, int tab, int index);
void SetFocus(ui::MenuState& st, int index);
bool OnPage(const ui::MenuState& st, std::string_view page_id);
int TabIndexOf(const ui::MenuState& st);
void RootPage(ui::MenuState& st);
void ShowTestPage(ui::MenuState& st, std::string_view page_id);
void ResetTabFocus(ui::MenuState& st);
void InitManualTabs(ui::Model& model);

struct MenuFixture
{
    bool flag = false;
    int slider = 50;
    int choice = 0;
    int ran = 0;
    ui::Model model;

    MenuFixture()
    {
        InitManualTabs(model);
        model[kTabPlay].name = "Game";
        model[kTabPlay].rows.push_back(ui::Header("Common"));
        model[kTabPlay].rows.push_back(ui::Action("Run", [this] { ++ran; }));
        model[kTabPlay].rows.push_back(ui::Toggle("Flag", flag));
        model[kTabPlay].rows.push_back(ui::Slider(
            "Level", 0, 100, 10, "%", [this] { return slider; }, [this](int v) { slider = v; }));
        model[kTabPlay].rows.push_back(ui::Header("Advanced"));
        model[kTabPlay].rows.push_back(ui::Choice(
            "Mode", {"A", "B", "C"}, [this] { return choice; }, [this](int v) { choice = v; }));
        model[kTabPlay].rows.push_back(ui::Action("Last", [this] { ran += 10; }));
        for (std::size_t t = 1; std::cmp_less(t, model.tab_count); ++t)
        {
            model[t].name = "Tab" + std::to_string(t);
            model[t].rows.push_back(ui::Action("Only", [] {}));
            model[t].rows.push_back(ui::Action("Second", [] {}));
        }
    }
};

struct NavStep
{
    ui::NavMask keys;
    int times;
    int tab;
    int row;
    bool in_tabs;
    int slider;
    int choice;
    bool flag;
    ui::Result result;
};

void RunNavStep(const ui::Canvas& canvas, MenuFixture& fx, ui::MenuState& st, const NavStep& step,
                int index);

std::string Describe(const ui::ProbeItem& it);
void CheckProbe(const ui::Probe& probe, const ui::Rect& window, const std::string& tag,
                bool regions_disjoint);
void Shot(const std::string& dir, const std::string& name, ui::Backend* backend, ui::Vec2 size);
void TakeScreenshots(const std::string& dir);
runtime::BakedUISkin MakeTestBakedSkin();
int CountBasicFocusableRows(const ui::Tab& tab);
void StepMenuPad(const ui::Canvas& canvas, OverlayState& ov, ui::NavMask keys);
void CheckMenuPadChanges(const ui::Canvas& canvas, OverlayState& ov, Settings& settings);
void CheckRadialPad(OverlayState& ov, Settings& settings);
void CheckVanillaPad(OverlayState& ov, Settings& settings);
bool HasRowLabel(const ui::Tab& tab, std::string_view label);
void FocusRowByPad(const ui::Canvas& canvas, OverlayState& ov, int tab_idx, std::string_view label);
void FocusSubRowByPad(const ui::Canvas& canvas, OverlayState& ov, std::string_view prefix);
#ifdef ENGINE_MOD_MANAGER
void InnSettings(modding::Manifest& info);
#endif
void VerifyStructuralProbe(ui::Backend* backend, int w, int h, const ui::Probe& probe,
                           bool expect_focus, const std::string& tag);
void CheckProbeContained(const ui::Probe& probe, std::string_view region_name,
                         const std::string& tag);
const ui::Row* FindSubRowByLabel(const ui::Model& model, std::string_view label);
ui::Rect ProbeRegion(const ui::Probe& probe, std::string_view name);
void PopulateStressPickerRecents(OverlayState& ov);
ui::MenuContext MakeTestMenuContext(OverlayState& ov, Settings& settings);

// Entrypoints from overlay_ui_test.cpp
void TestRasterBlendsSharedEdgesOnce();
void TestAtlasGrowthKeepsEarlierGlyphs();
void TestMouseHover();
void TestSelectBeforeChangeAndFooterLayout();
void TestMixedMenuInput();
void TestDialogActionSurvivesMenuReset();
void TestPointerEvents();
void TestNavigation();
void TestFocusAfterResize();
void TestKeyboardAndWheelScrolling();
void TestLayoutMatrix();
void TestHintsAndGlyphs();
void TestHeldFastForward();
void TestStickMenuPriority();
void TestRadialSequence();
void TestMetricsHUDCycleFollowsLiveTracker();
void TestTitleLabel();
void TestTitleSettingsArtSprite();
void TestTitleSettingsNativeSpriteAndWrap();
void TestLazySkinAtlas();
void TestModsMenuNavigation();

// Entrypoints from overlay_ui_test_menus.cpp
#ifdef ENGINE_MOD_MANAGER
void TestModSettingsPage();
void TestModPlacementContributions();
#endif
void TestInternalsModDisclosure();
void TestModsMenuAvailability();
void TestEmptyPaneNavigation();
void TestModsRuntimeSettings();
void TestAtmosphereDisplay();
void TestLocalizedSubmenus();
void TestLanguageRow();
void TestGameFixes();
void TestVibrationControl();
void TestSearchInput();
void TestSubviewBackRearmsHeldNavigation();
void TestPadOnlySimulation();
void TestRadialCheatsWithoutToasts();
void TestFastRunControls();
void TestRadialSettingsAndBounds();
void TestStructuralThemes();

// Entrypoints from overlay_ui_test_presets.cpp
void TestSaveThumbnailBackendLifetime();
void TestSaveRequestsWaitForSnapshotBoundary();
void TestFrameTargetFollowsRegion();
void TestRewindSecondsReadLiveBuffer();
void TestSaveAlwaysSettleQueueAndCancel();
void TestRewindResetCancelAndLiveOffset();
void TestRewindUIScrubHUDAndRouting();
void TestPartyEditorSubView();
void TestGamerOverlayErgonomics();
void TestRebindKeys();
void RunHUDAndFontTests();
void TestPageRegistryFoundation();
void TestSettingsSchemaCoverageAndDynamicVisibility();
void TestGlobalSearchAndNavigation();
void TestSharedComponentScaffolding();
void TestNewPagesLayoutProbes();
void TestResponsiveTextAndResizeStress();
void TestDiscPickerValidation();
void TestDiscPickerRecents();
void TestDiscPickerAccessibilityAndInput();
void TestPickerUpdateResponsiveLayout();

// Entrypoints from overlay_ui_test_settings.cpp
void TestTouchControlsDrawMatchesHitTest();
void TestFontAtlasCacheFitAndDirtyRect();
void TestPerCharLevelLockAndQolToggles();
void TestHardcoreAndVanillaLockout();
void TestPocketGuideCodexAndLocalReader();
void TestNavigationStateMachines();
void TestNavigationRepeatAndCyclicTabs();
void TestZeroDuplicateOverlayEntries();
void TestPocketGuideOverlayTransitionAndTitleMenu();
void TestConsoleReplAndScriptCommands();
void TestTouchBackendTapDragAndCancel();
void TestTouchGamepadFeaturesAndScroll();
void TestDevRoomHUDRendersProbes();
void TestDevModeConsoleTabAndOverlays();
void TestMenuGamerUXPolish();
void TestDevUpdateModMenusUXRework();

} // namespace runtime::test
