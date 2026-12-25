#include "console/cdrom/disc.h"
#include "console/gpu/video.h"
#include "console/pad_bits.h"
#include "console/psyq/libetc.h"

#include "../test_util.h"
#include "base/memory/raii.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feature_flags.h"
#include "engine/input/keybindings.h"
#include "engine/localization.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "overlay_ui_test_common.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "platform/window/sdl_convert.h"
#include "runtime/dev_room.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/machine.h"
#include "runtime/ui_skin.h"
#include "ui/menu/mod_menu_contributor.h"
#include "ui/menu/setting_row.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/console.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/overlay.h"
#include "ui/screens/settings_internal.h"
#include "ui/screens/views.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/components.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/font_atlas.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/skin_atlas.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime::test
{
void TestSaveThumbnailBackendLifetime()
{
    OverlayState ov;
    Settings settings{};
    ov.cfg.host.settings = &settings;
    ov.slots.front().summary = {
        .slot = 1, .occupied = true, .thumb_w = 1U, .thumb_h = 1U, .thumb_rgb = {12U, 34U, 56U}};
    ov.slot_dirty.front() = true;

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        ui::detail::RefreshDirtyThumbnails(ov);
        CHECK(ov.slot_dirty.front());

        Gui gui;
        ov.active_backend = gui.backend.get();
        ui::detail::RefreshDirtyThumbnails(ov);
        CHECK(!ov.slot_dirty.front());
        ui::MenuContext ctx;
        ctx.settings = &settings;
        ctx.overlay = &ov;
        ctx.conditions.save_states = true;
        ui::PageBuilder builder(ctx, ui::PageLayoutKind::Grid);
        ui::detail::BuildSaveStatesPage(builder, ctx);
        const auto thumbnail = builder.Grid().cards.front().thumbnail;
        CHECK(thumbnail != ui::kInvalidTexture);

        const ui::UIFrame frame;
        gui.Begin(frame.size);
        ui::Canvas(ov.active_backend, frame).Image(thumbnail, frame.Window());
        gui.End();
        const auto draw = gui.backend->CaptureDrawData();
        CHECK(draw.textures.size() == 2U);
        if (draw.textures.size() == 2U)
        {
            constexpr std::array<std::uint8_t, 4> kExpected = {12U, 34U, 56U, 255U};
            CHECK(std::ranges::equal(kExpected,
                                     std::span(draw.textures.back().pixels, kExpected.size())));
        }

        ui::detail::ReleaseSlotTextures(ov);
        CHECK(ov.slots.front().texture == ui::kInvalidTexture);
        CHECK(gui.backend->CaptureDrawData().textures.size() == 1U);
        ov.active_backend = nullptr;
    }
}

void CheckDeferredSlotCancellation(OverlayState& ov)
{
    CHECK(ov.cfg.host.machine->RunVBlank({}).running);
    CHECK((ov.cfg.host.machine->RunVBlank({}).running && !ov.cfg.host.machine->CanSnapshot()));
    ui::detail::DoLoadSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 5U));
    CHECK(ov.slot_operation.has_value());
    if (ov.slot_operation)
    {
        CHECK(!ui::detail::ProcessPendingSlot(ov, ov.slot_operation->deadline_ns));
        CHECK((!ov.slot_operation && ov.toasts.back().text.find("timed out") != std::string::npos));
    }
    ui::detail::DoSaveSlot(ov, 2);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 6U));
    ui::detail::SetMode(ov, OverlayMode::MainMenu);
    CHECK((!ov.slot_operation && ov.toasts.back().text == "Save Slot 2 canceled"));
}

void CheckCrossSessionSlotLoad(runtime::Machine& machine, const std::filesystem::path& folder,
                               OverlayState& ov)
{
    // Cross-session load: a snapshot carrying legacy/different rules still loads cleanly in an
    // interactive session with empty snapshot rules, and updates active_slot + reapplies settings.
    constexpr int kCrossSessionSlot = 3;
    constexpr int kInitialActiveSlot = 1;
    constexpr std::uint64_t kCrossSaveNowNs = 10U;
    constexpr std::uint64_t kCrossLoadNowNs = 11U;
    machine.SetSnapshotRules("vanilla=false fast_cd=false text=1 leveling=100");
    if (!machine.CanSnapshot())
    {
        CHECK((machine.RunVBlank({}).running && machine.CanSnapshot()));
    }
    const auto cross_vsync = machine.VSync();
    ui::detail::DoSaveSlot(ov, kCrossSessionSlot);
    CHECK(!ui::detail::ProcessPendingSlot(ov, kCrossSaveNowNs));
    CHECK(
        (!ov.slot_operation && std::filesystem::exists(SaveStatePath(folder, kCrossSessionSlot))));

    Settings session_settings;
    int reapplied = 0;
    ov.cfg.host.settings = &session_settings;
    ov.cfg.host.on_settings_changed = [&] { ++reapplied; };
    machine.SetSnapshotRules({});
    CHECK(machine.RunVBlank({}).running);
    if (!machine.CanSnapshot())
    {
        CHECK((machine.RunVBlank({}).running && machine.CanSnapshot()));
    }
    ov.active_slot = kInitialActiveSlot;
    ui::detail::DoLoadSlot(ov, kCrossSessionSlot);
    CHECK(ui::detail::ProcessPendingSlot(ov, kCrossLoadNowNs));
    CHECK((!ov.slot_operation && machine.VSync() == cross_vsync &&
           ov.active_slot == kCrossSessionSlot && reapplied == 1));
    ov.cfg.host.settings = nullptr;
    ov.cfg.host.on_settings_changed = {};
}

void CheckDeferredSlotSaveAndLoad(runtime::Machine& machine, const std::filesystem::path& folder)
{
    const auto path = SaveStatePath(folder, 1);
    OverlayState ov;
    ov.cfg.host.machine = &machine;
    ov.cfg.host.data_dir = folder;
    ov.mode = OverlayMode::MainMenu;

    CHECK((machine.RunVBlank({}).running && !machine.CanSnapshot()));
    ui::detail::DoSaveSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 1U));
    CHECK((ov.slot_operation && ov.slot_operation->deadline_ns != 0U));
    CHECK((ov.mode == OverlayMode::Hidden && !std::filesystem::exists(path)));
    CHECK((machine.RunVBlank({}).running && machine.CanSnapshot()));
    const auto saved_vsync = machine.VSync();
    CHECK(!ui::detail::ProcessPendingSlot(ov, 2U));
    CHECK_MSG(!ov.slot_operation && std::filesystem::exists(path), ov.toasts.back().text);

    CHECK(machine.RunVBlank({}).running);
    CHECK((machine.RunVBlank({}).running && !machine.CanSnapshot()));
    ui::detail::DoLoadSlot(ov, 1);
    CHECK(!ui::detail::ProcessPendingSlot(ov, 3U));
    CHECK((ov.slot_operation && ov.slot_operation->deadline_ns != 0U));
    CHECK((machine.RunVBlank({}).running && machine.CanSnapshot()));
    CHECK(ui::detail::ProcessPendingSlot(ov, 4U));
    CHECK((!ov.slot_operation && machine.VSync() == saved_vsync));

    CheckDeferredSlotCancellation(ov);
    CheckCrossSessionSlotLoad(machine, folder, ov);
}

void TestSaveRequestsWaitForSnapshotBoundary()
{
    class CEmptyDisc final : public psx::IDiscSource
    {
    public:
        std::optional<psx::DiscFile> Find(std::string_view /*path*/) override
        {
            return std::nullopt;
        }

        bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

        [[nodiscard]] std::string Describe() const override { return {}; }
    };

    CEmptyDisc disc;
    const bool was_headless = platform::IsHeadlessMode();
    platform::SetHeadlessMode(true);
    const auto restore_video = core::memory::MakeScopeExit(
        [was_headless]()
        {
            platform::ShutdownPlatform();
            platform::SetHeadlessMode(was_headless);
        });
    if (!platform::InitHostPlatform())
    {
        std::puts("deferred save-state test skipped (no GPU)");
        return;
    }
    runtime::Game game{};
    game.main = []()
    {
        while (true)
        {
            (void)VSync(0);
            (void)VSync(2);
        }
    };
    const auto machine = runtime::Machine::Create(
        disc, game,
        psx::ActiveVideo() != nullptr ? *psx::ActiveVideo() : platform::gfx::DefaultVideo());
    CHECK(machine != nullptr);
    if (!machine)
    {
        return;
    }

    const auto folder = test_util::MakeTempDir("bof3-deferred-save");
    CheckDeferredSlotSaveAndLoad(*machine, folder);
    std::filesystem::remove_all(folder);
}

void TestFrameTargetFollowsRegion()
{
    RuntimeMetrics metrics;
    CHECK(std::fabs(metrics.TargetFrameMs() - (1000.0F / 59.94F)) < 0.01F);
    metrics.is_pal = true;
    CHECK(std::fabs(metrics.TargetFrameMs() - 20.0F) < 0.01F);
    CHECK(metrics.VBlankHz() == 50.0F);
}

void TestRewindSecondsReadLiveBuffer()
{
    Settings settings;
    settings.metrics_hud_mode = 0;
    std::unique_ptr<runtime::RewindBuffer> buffer;
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    const OverlayState& ov = controller.State();
    CHECK(ui::detail::ActiveRewind(ov) == nullptr);
    CHECK(ui::detail::RewindFrameCount(ov) == 0U);
    CHECK(ui::detail::RewindBufferedSeconds(ov) == 0.0F);
    buffer = std::make_unique<runtime::RewindBuffer>();
    CHECK(ui::detail::ActiveRewind(ov) == buffer.get());
    const std::vector<std::uint8_t> snap(4096U, 0x5AU);
    for (std::uint64_t vsync : {600U, 780U, 960U})
    {
        CHECK(buffer->Push(vsync, snap));
    }
    CHECK(ui::detail::RewindFrameCount(ov) == 3U);
    CHECK(std::fabs(ui::detail::RewindBufferedSeconds(ov) - (360.0F / 59.94F)) < 0.01F);
    CHECK(ui::detail::VBlankSpanSeconds(960U, 600U) == 0.0F);
    CHECK(std::fabs(ui::detail::VBlankSpanSeconds(0U, 5994U) - 100.0F) < 0.01F);
    controller.Close();
    buffer.reset();
}

void CheckSaveAlwaysDeferredFlows(OverlayController& controller, OverlayState& ov,
                                  runtime::CardSaveReadiness& readiness, int& open_calls,
                                  int& suspend_calls)
{
    readiness = runtime::CardSaveReadiness::DeferredBattle;
    ui::detail::RequestCardSave(ov);
    CHECK((ov.card_save.phase == CardSavePhase::Queued && suspend_calls == 1 &&
           ov.card_save.status_label == "Card save queued"));
    controller.StepPendingCardSave();
    CHECK((open_calls == 3 && ov.card_save.phase == CardSavePhase::Queued));
    readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK((open_calls == 4 && ov.card_save.phase == CardSavePhase::Idle &&
           ov.card_save.status_label.empty()));

    readiness = runtime::CardSaveReadiness::DeferredWorldMap;
    ui::detail::RequestCardSave(ov);
    CHECK((ov.card_save.phase == CardSavePhase::Queued && suspend_calls == 2));
    ui::detail::RequestCardSave(ov);
    CHECK((ov.card_save.phase == CardSavePhase::Idle && ov.card_save.status_label.empty()));
}

void TestSaveAlwaysSettleQueueAndCancel()
{
    static runtime::CardSaveReadiness s_readiness = runtime::CardSaveReadiness::Ready;
    runtime::Game game{};
    game.card_save_readiness = []() { return s_readiness; };

    Settings settings;
    int open_calls = 0;
    int suspend_calls = 0;
    OverlayController controller;
    OverlayConfig config;
    config.host.game = &game;
    config.host.settings = &settings;
    config.host.open_card_save = [&open_calls]()
    {
        ++open_calls;
        return s_readiness == runtime::CardSaveReadiness::Ready;
    };
    config.host.save_suspend = [&suspend_calls]()
    {
        ++suspend_calls;
        return true;
    };
    controller.Install(config);
    OverlayState& ov = controller.State();

    s_readiness = runtime::CardSaveReadiness::Ready;
    ui::detail::RequestCardSave(ov);
    CHECK((open_calls == 1 && ov.card_save.phase == CardSavePhase::Idle));

    s_readiness = runtime::CardSaveReadiness::SettleNeutral;
    ui::detail::RequestCardSave(ov);
    CHECK((ov.card_save.phase == CardSavePhase::Settling && !ov.card_save.close_field_menu));
    std::uint16_t pad = psx::detail::kUp | psx::detail::kCross;
    CHECK((controller.ApplyCardSavePadOverride(pad) && pad == 0U));
    s_readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK((open_calls == 2 && ov.card_save.phase == CardSavePhase::Idle));

    s_readiness = runtime::CardSaveReadiness::CloseFieldMenu;
    ui::detail::RequestCardSave(ov);
    CHECK((ov.card_save.phase == CardSavePhase::Settling && ov.card_save.close_field_menu));
    pad = psx::detail::kUp;
    CHECK((controller.ApplyCardSavePadOverride(pad) && pad == psx::detail::kCircle));
    s_readiness = runtime::CardSaveReadiness::Ready;
    controller.StepPendingCardSave();
    CHECK((open_calls == 3 && ov.card_save.phase == CardSavePhase::Idle));

    CheckSaveAlwaysDeferredFlows(controller, ov, s_readiness, open_calls, suspend_calls);
    controller.Close();
}

void TestRewindResetCancelAndLiveOffset()
{
    Settings settings;
    settings.rewind_enabled = true;
    auto buffer = std::make_unique<runtime::RewindBuffer>();
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    OverlayState& ov = controller.State();
    const std::vector<std::uint8_t> snap(4096U, 0x5AU);
    CHECK(buffer->Push(180U, snap));
    CHECK(buffer->Push(360U, snap));
    ov.last_rewind_vsync = 360U;
    controller.ResetRewindHistory(2242U);
    CHECK((buffer->Size() == 0U && ov.last_rewind_vsync == 2242U));

    CHECK(buffer->Push(2422U, snap));
    ov.mode = OverlayMode::RewindBar;
    ov.rewind_cursor = 0U;
    ov.rewind_cancel = ui::RewindCancelPreview{.vsync = 2542U, .snap = {1U, 2U, 3U}};
    const RewindBarViewData view = ui::detail::RewindView(ov);
    CHECK(view.frame_count == 1U);
    CHECK(std::fabs(view.offset_seconds - (120.0F / 59.94F)) < 0.02F);
    CHECK(std::fabs(view.buffered_seconds - (120.0F / 59.94F)) < 0.02F);

    ui::detail::CancelRewindBar(ov);
    CHECK((ov.mode == OverlayMode::Hidden && !ov.rewind_cancel.has_value()));
    controller.Close();
}

void CheckRewindMenuEntries(OverlayState& ov)
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        return;
    }
    // 1. Single-frame buffer reports "<1s" instead of "Empty" in Play menu.
    {
        ui::Model model;
        InitManualTabs(model);
        ui::detail::BuildMenuModel(ov, model);
        bool found_rewind = false;
        for (const ui::Row& row : model.tabs[0].rows)
        {
            if (row.label == "Rewind Timeline" && row.detail != nullptr)
            {
                found_rewind = true;
                CHECK(row.detail() == "<1s");
            }
        }
        CHECK(found_rewind);
    }

    // 2. gameplay.async_rewind is grouped in Autosave & Rewind (RecoverySettings).
    ui::detail::NavigateMenuPage(ov, "gameplay.recovery");
    ov.menu.expanders["gameplay.recovery:advanced"] = true;
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    bool has_enabled = false;
    bool has_mem = false;
    bool has_async = false;
    for (const ui::Row& row : model.sub_rows)
    {
        has_enabled = has_enabled || row.label == "Rewind History";
        has_mem = has_mem || row.label == "Rewind Memory";
        has_async = has_async || row.label == "Async Rewind Compression";
    }
    CHECK((has_enabled && has_mem && has_async));
    RootPage(ov.menu);
}

void CheckRewindBarRouting(OverlayState& ov, runtime::RewindBuffer& buffer,
                           std::span<const std::uint8_t> snap)
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        return;
    }
    // 3. SetMode(RewindBar) clears stale nav_fired Confirm so opening from Menu/Radial
    // does not immediately confirm and close the rewind bar on the same frame.
    CHECK(buffer.Push(360U, snap));
    ov.nav_fired = ui::Bit(ui::NavKey::Confirm);
    ui::detail::SetMode(ov, OverlayMode::RewindBar);
    CHECK((ov.nav_fired == 0U && ov.mode == OverlayMode::RewindBar));

    // 4. Out-of-range cursor is clamped to valid bounds in RewindView.
    ov.rewind_cursor = 99U;
    ov.rewind_cancel = ui::RewindCancelPreview{.vsync = 540U, .snap = {}};
    const RewindBarViewData clamped = ui::detail::RewindView(ov);
    CHECK((ov.mode == OverlayMode::RewindBar && clamped.frame_count == 2U && clamped.cursor == 1U));

    // 5. Hotkeys are restricted while RewindBar is open: Pause/QuickSave are blocked,
    // while Rewind/Menu cleanly cancel the rewind bar.
    RouterOutput router{};
    router.shell_triggers = ActionBit(InputAction::Pause) | ActionBit(InputAction::QuickSave);
    ui::detail::HandleHotkeys(ov, router);
    CHECK((ov.mode == OverlayMode::RewindBar && !ov.slot_operation.has_value()));

    router.shell_triggers = ActionBit(InputAction::Rewind);
    ui::detail::HandleHotkeys(ov, router);
    CHECK(ov.mode == OverlayMode::Hidden);

    // 6. Empty buffer auto-cancels RewindBar in RewindView.
    ui::detail::SetMode(ov, OverlayMode::RewindBar);
    buffer.Clear();
    (void)ui::detail::RewindView(ov);
    CHECK(ov.mode == OverlayMode::Hidden);
}

ui::Rect ProbeRewindHUDRect(Gui& gui, const ui::UIFrame& frame, const Keybindings& bindings)
{
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.6F;
    metrics.rewind_budget_mb = 32.0F;
    metrics.rewind_used_mb = 12.5F;
    metrics.rewind_seconds = 18.0F;
    metrics.rewind_frames = 6U;

    ui::Rect rewind_rect{};
    bool found_hud_rewind = false;
    gui.Begin({1280.0F, 720.0F});
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    RewindBarViewData rewind;
    rewind.frame_count = 20U;
    rewind.cursor = 10U;
    rewind.buffered_seconds = 20.0F;
    rewind.offset_seconds = 10.0F;
    HUDScene scene;
    scene.metrics = &metrics;
    scene.level = 2;
    scene.rewind = &rewind;
    scene.bindings = &bindings;
    DrawHUDScene(canvas, scene);
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Region && item.name == "rewind")
        {
            rewind_rect = item.rect;
        }
        found_hud_rewind =
            found_hud_rewind || (item.kind == ui::ProbeKind::Label && item.name == "Rewind");
    }
    gui.End();
    CHECK((!rewind_rect.Empty() && found_hud_rewind));
    return rewind_rect;
}

RewindBarViewData DrawRewindPass(Gui& gui, const ui::UIFrame& frame, const Keybindings& bindings,
                                 bool accept_input)
{
    gui.Begin({1280.0F, 720.0F});
    RewindBarViewData data;
    data.frame_count = 20U;
    data.cursor = 10U;
    data.accept_input = accept_input;
    HUDScene scene;
    scene.rewind = &data;
    scene.bindings = &bindings;
    DrawHUDScene(ui::Canvas(gui.backend.get(), frame), scene);
    gui.End();
    return data;
}

void CheckRewindBarPointerInput()
{
    // 7. DrawRewindBar: accept_input=false suppresses clicks, mouse drag scrubs track,
    // mouse wheel steps cursor, and Detailed Metrics HUD displays Rewind row.
    Gui gui;
    const ui::UIFrame frame = ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {});
    const Keybindings bindings = DefaultKeybindings();
    const ui::Rect rewind_rect = ProbeRewindHUDRect(gui, frame, bindings);

    // Track is near y0 + pad + 1.8*f; test left-side drag with mouse_left_down (no UP yet).
    const float track_y = rewind_rect.y0 + 10.5F + (15.0F * 2.15F);
    const float track_left_x = rewind_rect.x0 + 30.0F;
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = track_left_x;
    down.button.y = track_y;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(down)));

    const RewindBarViewData suppressed = DrawRewindPass(gui, frame, bindings, false);
    CHECK((!suppressed.changed && suppressed.cursor == 10U));
    const RewindBarViewData dragged = DrawRewindPass(gui, frame, bindings, true);
    CHECK((dragged.changed && dragged.cursor < 5U));

    SDL_Event up{};
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.button = SDL_BUTTON_LEFT;
    up.button.x = track_left_x;
    up.button.y = track_y;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(up)));
    gui.Begin({1280.0F, 720.0F});
    gui.End();

    // Mouse wheel steps cursor backward (wheel.y < 0) and forward (wheel.y > 0).
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.mouse_x = rewind_rect.x0 + 40.0F;
    wheel.wheel.mouse_y = rewind_rect.y0 + 10.0F;
    wheel.wheel.y = -1.0F;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(wheel)));
    const RewindBarViewData back = DrawRewindPass(gui, frame, bindings, true);
    CHECK((back.changed && back.cursor == 9U));

    wheel.wheel.y = 1.0F;
    gui.backend->ProcessEvent(platform::detail::TranslateEvent(&(wheel)));
    const RewindBarViewData fwd = DrawRewindPass(gui, frame, bindings, true);
    CHECK((fwd.changed && fwd.cursor == 11U));
}

void TestRewindUIScrubHUDAndRouting()
{
    Settings settings;
    settings.rewind_enabled = true;
    auto buffer = std::make_unique<runtime::RewindBuffer>();
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    OverlayState& ov = controller.State();

    const std::vector<std::uint8_t> snap(4096U, 0x3CU);
    CHECK(buffer->Push(180U, snap));
    CheckRewindMenuEntries(ov);
    CheckRewindBarRouting(ov, *buffer, snap);
    CheckRewindBarPointerInput();
    controller.Close();
}

struct FakePartyEditorRoster
{
    std::array<runtime::CharacterSnapshot, 2> chars{};
    std::uint32_t currency = 500U;
    int set_level_calls = 0;
    int reset_all_calls = 0;
    int reset_defaults_calls = 0;
    int reset_all_defaults_calls = 0;
    int reset_defaults_rc = 1;
    int last_set_level_idx = -1;
    int last_set_level_val = -1;
    int stash_calls = 0;
    int write_calls = 0;
};

FakePartyEditorRoster s_fake_party_roster{};

void SeedFakeHero()
{
    s_fake_party_roster.chars[0] = {
        .valid = true,
        .joined = true,
        .name = "Hero",
        .level = 16,
        .exp = 5505U,
        .hp = 82,
        .max_hp = 82,
        .ap = 56,
        .max_ap = 56,
        .base_hp = 82,
        .base_ap = 56,
        .base_power = 44,
        .base_defense = 39,
        .base_agility = 21,
        .base_intelligence = 54,
        .live_power = 50,
        .live_defense = 48,
        .live_agility = 16,
        .live_intelligence = 54,
        .mentor_id = -1,
        .skill_count = 2,
    };
}

void SeedFakeAlly()
{
    s_fake_party_roster.chars[1] = {
        .valid = true,
        .joined = true,
        .name = "Ally",
        .level = 15,
        .exp = 4373U,
        .hp = 84,
        .max_hp = 84,
        .ap = 40,
        .max_ap = 40,
        .base_hp = 84,
        .base_ap = 40,
        .base_power = 38,
        .base_defense = 30,
        .base_agility = 25,
        .base_intelligence = 45,
        .live_power = 42,
        .live_defense = 34,
        .live_agility = 23,
        .live_intelligence = 45,
        .mentor_id = 0,
        .skill_count = 0,
    };
}

runtime::CharacterSnapshot* FakeCharacter(int idx)
{
    return idx >= 0 && idx < 2 ? &s_fake_party_roster.chars[static_cast<std::size_t>(idx)]
                               : nullptr;
}

bool FakeReadCharacter(int idx, runtime::CharacterSnapshot& out)
{
    const runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    out = *c;
    return out.valid;
}

bool FakeWriteCharacter(int idx, const runtime::CharacterEdit& edit)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    c->base_hp = edit.base_hp;
    c->base_ap = edit.base_ap;
    c->base_power = edit.base_power;
    c->base_defense = edit.base_defense;
    c->base_agility = edit.base_agility;
    c->base_intelligence = edit.base_intelligence;
    c->mentor_id = edit.mentor_id;
    c->mentor_level = edit.mentor_level;
    ++s_fake_party_roster.write_calls;
    return true;
}

bool FakeSetLevel(int idx, int level)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return false;
    }
    c->level = level;
    ++s_fake_party_roster.set_level_calls;
    s_fake_party_roster.last_set_level_idx = idx;
    s_fake_party_roster.last_set_level_val = level;
    return true;
}

int FakeResetAll()
{
    for (auto& c : s_fake_party_roster.chars)
    {
        c.level = 1;
    }
    ++s_fake_party_roster.reset_all_calls;
    return static_cast<int>(s_fake_party_roster.chars.size());
}

int FakeStashSkills(int idx)
{
    runtime::CharacterSnapshot* c = FakeCharacter(idx);
    if (c == nullptr)
    {
        return 0;
    }
    ++s_fake_party_roster.stash_calls;
    return std::exchange(c->skill_count, 0);
}

std::string_view FakeMentorName(int id)
{
    static constexpr std::array<std::string_view, 2> kMentors = {"Mentor A", "Mentor B"};
    return id >= 0 && std::cmp_less(id, kMentors.size()) ? kMentors[static_cast<std::size_t>(id)]
                                                         : std::string_view{};
}

int FakeResetDefaults(int idx)
{
    ++s_fake_party_roster.reset_defaults_calls;
    if (s_fake_party_roster.reset_defaults_rc < 0)
    {
        return -1;
    }
    if (runtime::CharacterSnapshot* c = FakeCharacter(idx); c != nullptr)
    {
        c->level = 1;
        c->skill_count = 0;
        return 1;
    }
    return 0;
}

int FakeResetAllDefaults()
{
    ++s_fake_party_roster.reset_all_defaults_calls;
    if (s_fake_party_roster.reset_defaults_rc < 0)
    {
        return -1;
    }
    return static_cast<int>(s_fake_party_roster.chars.size());
}

runtime::PartyEditor MakeFakePartyEditor()
{
    s_fake_party_roster = FakePartyEditorRoster{};
    SeedFakeHero();
    SeedFakeAlly();
    return {
        .character_count = []() { return 2; },
        .read_character = &FakeReadCharacter,
        .write_character = &FakeWriteCharacter,
        .set_character_level = &FakeSetLevel,
        .reset_all_to_level_1 = &FakeResetAll,
        .reset_character_to_defaults = &FakeResetDefaults,
        .reset_all_to_defaults = &FakeResetAllDefaults,
        .stash_character_skills = &FakeStashSkills,
        .mentor_count = []() { return 2; },
        .mentor_name = &FakeMentorName,
        .read_currency = []() { return s_fake_party_roster.currency; },
        .write_currency = [](std::uint32_t v) { s_fake_party_roster.currency = v; },
    };
}

const ui::Row* FindSubRowByLabel(const ui::Model& model, std::string_view label)
{
    const auto it =
        std::ranges::find_if(model.sub_rows, [&](const ui::Row& r) { return r.label == label; });
    return it == model.sub_rows.end() ? nullptr : &*it;
}

void CheckPartyLevelRows(const ui::Model& model)
{
    CHECK(FindSubRowByLabel(model, "Reset to Level 1") == nullptr);
    CHECK(FindSubRowByLabel(model, "Reset All Characters to Level 1") == nullptr);

    const ui::Row* stash_row = FindSubRowByLabel(model, "Move Skills to Skill Note");
    CHECK((stash_row != nullptr && stash_row->detail() == "2 equipped"));
    stash_row->run();
    CHECK((s_fake_party_roster.stash_calls == 1 && s_fake_party_roster.chars[0].skill_count == 0));

    const ui::Row* reset_def_row = FindSubRowByLabel(model, "Reset to Defaults");
    CHECK((reset_def_row != nullptr && !reset_def_row->confirm.empty()));
    s_fake_party_roster.reset_defaults_rc = -1;
    reset_def_row->run();
    s_fake_party_roster.reset_defaults_rc = 1;
    reset_def_row->run();
    CHECK(s_fake_party_roster.reset_defaults_calls == 2);
}

void CheckPartyStatRows(const ui::Model& model)
{
    const ui::Row* master_row = FindSubRowByLabel(model, "Current Master");
    CHECK((master_row != nullptr && master_row->options.size() == 3U && master_row->get() == 0));
    master_row->set(2);
    CHECK((s_fake_party_roster.chars[0].mentor_id == 1 && s_fake_party_roster.write_calls == 1));

    const ui::Row* power_row = FindSubRowByLabel(model, "Base Power");
    CHECK((power_row != nullptr && power_row->get() == 44));
    power_row->set(99);
    CHECK(s_fake_party_roster.chars[0].base_power == 99);

    const ui::Row* reset_all_def_row = FindSubRowByLabel(model, "Reset All Characters to Defaults");
    CHECK((reset_all_def_row != nullptr && !reset_all_def_row->confirm.empty()));
    reset_all_def_row->run();
    CHECK(s_fake_party_roster.reset_all_defaults_calls == 1);
}

void CheckPartyEditorBack(OverlayState& ov)
{
    ui::Model model{};
    InitManualTabs(model);
    Gui gui;
    const ui::Vec2 size{640.0F, 360.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));
    ov.menu.tab_id = "gameplay";
    RootPage(ov.menu);
    ui::detail::BuildMenuModel(ov, model);
    const auto pe_it = std::ranges::find(model[kTabGameplay].rows, "Party Editor", &ui::Row::label);
    CHECK(pe_it != model[kTabGameplay].rows.end());
    const int pe_idx = static_cast<int>(pe_it - model[kTabGameplay].rows.begin());
    SetTabFocus(ov.menu, kTabGameplay, pe_idx);
    pe_it->run();
    CHECK((OnPage(ov.menu, "gameplay.party_editor") && ov.menu.FocusIndex() == 0));
    ui::detail::BuildMenuModel(ov, model);
    ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Back), ui::Mouse{});
    CHECK((!ov.menu.HasSubPage() && TabFocus(ov.menu, kTabGameplay) == pe_idx));
    gui.End();
}

void CheckPartyEditorLayoutNoTruncate(const ui::Model& model, const ui::MenuState& menu)
{
    Gui gui;
    const ui::Vec2 size{1024.0F, 768.0F};
    gui.Begin(size);
    const auto frame = ui::MakeFrame(size, 1.0F, {});
    const ui::Canvas canvas(gui.backend.get(), frame);
    const ui::Layout lay = ui::ComputeLayout(canvas, model, menu);
    CHECK((!lay.rows.empty() && lay.footer.y1 <= frame.Safe().y1));
    const ui::RowBox& char_box = lay.rows.front();
    const float inner_w = char_box.arrow_r.x0 - char_box.arrow_l.x1;
    CHECK(ui::FitUIText(canvas, "Garr (Lv.13)", lay.font, inner_w, ui::MakeNeutralTheme(), true) ==
          "Garr (Lv.13)");
    gui.End();
}

void CheckLevelLockAllSubView(OverlayState& ov, Settings& settings, ui::Model& model)
{
    CHECK(OnPage(ov.menu, "gameplay.party_tools"));
    const ui::Row* lock_all_row = FindSubRowByLabel(model, "Level Lock (All)");
    CHECK((lock_all_row != nullptr && lock_all_row->get() == 0));
    lock_all_row->set(1);
    CHECK(settings.cheats.level_lock == 0xFF);
    lock_all_row->set(0);
    CHECK(settings.cheats.level_lock == 0);
}

void TestPartyEditorSubView()
{
    runtime::Game game{};
    game.gameplay.party_editor = MakeFakePartyEditor();

    Settings settings{};
    OverlayState ov{};
    ov.cfg.host.game = &game;
    ov.cfg.host.settings = &settings;
    ui::detail::NavigateMenuPage(ov, "gameplay.party_tools");

    ui::Model model{};

    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CheckLevelLockAllSubView(ov, settings, model);
    RootPage(ov.menu);
    ov.menu.tab_id = "gameplay";
    ui::detail::BuildMenuModel(ov, model);
    const auto pe_it = std::ranges::find(model[kTabGameplay].rows, "Party Editor", &ui::Row::label);
    CHECK((pe_it != model[kTabGameplay].rows.end() && pe_it->kind == ui::Row::Kind::Link));
    pe_it->run();
    CHECK(OnPage(ov.menu, "gameplay.party_editor"));

    ui::detail::BuildMenuModel(ov, model);
    CHECK(model.sub_title == "Party Editor");
    const ui::Row* lock_char_row = FindSubRowByLabel(model, "Lock Level (0 EXP)");
    CHECK((lock_char_row != nullptr && lock_char_row->get() == 0));
    lock_char_row->set(1);
    CHECK(settings.cheats.level_lock == 1);
    lock_char_row->set(0);
    CHECK(settings.cheats.level_lock == 0);

    CheckPartyLevelRows(model);
    CheckPartyStatRows(model);
    CheckPartyEditorLayoutNoTruncate(model, ov.menu);
    CheckPartyEditorBack(ov);
}

[[maybe_unused]] void CheckSaveGridErgonomics(const ui::Canvas& canvas, OverlayState& ov)
{
    constexpr int kActiveSlot = 2;
    constexpr int kFirstSlotIndex = 0;
    constexpr int kEmptySlotIndex = 1;
    constexpr int kLoadAction = 0;
    constexpr int kSaveAction = 1;
    constexpr std::int64_t kSampleTimestampSec = 1000;

    // 1. Save States grid: empty slot load is a safe no-op; occupied slot Save opens overwrite
    // confirmation; active quick slot is marked.
    ov.active_slot = kActiveSlot;
    ov.slots[kFirstSlotIndex].summary.occupied = true;
    ov.slots[kFirstSlotIndex].summary.timestamp_sec = kSampleTimestampSec;
    ov.slots[kEmptySlotIndex].summary.occupied = false;
    ui::detail::NavigateMenuPage(ov, "play.save_states");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((!model.grid.cards[kFirstSlotIndex].active && model.grid.cards[kEmptySlotIndex].active));
    int ran_slot = 0;
    int ran_action = -1;
    model.grid.run = [&](int s, int a)
    {
        ran_slot = s;
        ran_action = a;
    };
    SetFocus(ov.menu, kEmptySlotIndex);
    ov.menu.grid_action = kLoadAction;
    CHECK(ui::Update(canvas, model, ov.menu, kOk, {}) == ui::Result::None);
    CHECK((ran_slot == 0 && !ov.menu.dialog));
    // Secondary (West, the Delete key) removes, never saves; Search saves after confirming.
    SetFocus(ov.menu, kFirstSlotIndex);
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Secondary), {}) ==
          ui::Result::None);
    CHECK((ov.menu.dialog && ov.menu.dialog_text.find("Delete") != std::string::npos));
    CHECK(ui::Update(canvas, model, ov.menu, kBack, {}) != ui::Result::Changed);
    CHECK((ran_slot == 0 && !ov.menu.dialog));
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Search), {}) == ui::Result::None);
    CHECK((ov.menu.dialog && ov.menu.dialog_text.find("Overwrite") != std::string::npos));
    CHECK(ui::Update(canvas, model, ov.menu, kR, {}) == ui::Result::None);
    CHECK(ui::Update(canvas, model, ov.menu, kOk, {}) == ui::Result::Changed);
    CHECK((ran_slot == kFirstSlotIndex && ran_action == kSaveAction && !ov.menu.dialog));
}

void CheckBindingsErgonomics(const ui::Canvas& canvas, OverlayState& ov)
{
    constexpr int kFirstBindingRow = 1;

    // 2. Bindings subview: grouped headers + Secondary unbinds.
    ui::detail::NavigateMenuPage(ov, "controls.keyboard");
    ui::Model model;
    InitManualTabs(model);
    ui::detail::BuildMenuModel(ov, model);
    CHECK((model.sub_rows.front().kind == ui::Row::Kind::Header &&
           model.sub_rows.front().label == "PS1 Controller"));
    CHECK(std::ranges::any_of(
        model.sub_rows, [](const ui::Row& r)
        { return r.kind == ui::Row::Kind::Header && r.label == "Overlay & Shortcuts"; }));
    constexpr auto kFirstPadActionIndex = static_cast<std::size_t>(InputAction::Up);
    SetFocus(ov.menu, kFirstBindingRow);
    CHECK(!ov.bindings.keys[kFirstPadActionIndex].empty());
    CHECK(ui::Update(canvas, model, ov.menu, ui::Bit(ui::NavKey::Secondary), {}) ==
          ui::Result::Changed);
    CHECK(ov.bindings.keys[kFirstPadActionIndex].empty());

    ui::detail::NavigateMenuPage(ov, "controls.gamepad");
    ui::Model pad_model;
    InitManualTabs(pad_model);
    ui::detail::BuildMenuModel(ov, pad_model);
    const auto up_row = std::ranges::find_if(pad_model.sub_rows, [](const ui::Row& r)
                                             { return r.id == "binding:pad:up"; });
    CHECK((up_row != pad_model.sub_rows.end() && up_row->detail));
    if (up_row != pad_model.sub_rows.end() && up_row->detail)
    {
        const std::string value = up_row->detail();
        CHECK(value.find(ui::PadChip(ov.pad_device, PadToken::DpadUp).text) != std::string::npos);
        CHECK(value.find(ui::PadChip(ov.pad_device, PadToken::LeftStickUp).text) !=
              std::string::npos);
        CHECK(value.find("dpad_up") == std::string::npos);
    }
}

void TestGamerOverlayErgonomics()
{
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    gui.Begin(size);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}));

    Settings settings;
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ov.active_backend = gui.backend.get();
    ov.menu_alpha = 1.0F;

    if constexpr (runtime::kSaveStatesEnabled)
    {
        CheckSaveGridErgonomics(canvas, ov);
    }
    CheckBindingsErgonomics(canvas, ov);

    if constexpr (runtime::kSaveStatesEnabled)
    {
        constexpr int kPlayTabIndex = kTabPlay;
        settings.rewind_enabled = false;
        ui::detail::OpenMenuOnTab(ov, "play");
        FocusRowByPad(canvas, ov, kPlayTabIndex, "Rewind Timeline");
        StepMenuPad(canvas, ov, kOk);
        CHECK((ov.mode == OverlayMode::MainMenu && ov.menu.dialog));
        StepMenuPad(canvas, ov, kR);
        StepMenuPad(canvas, ov, kOk);
        CHECK((settings.rewind_enabled && !ov.menu.dialog));
    }

    // 4. Radial-assignable Soft Reset & Return to Title open safe confirmation dialogs.
    ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::PromptReturnToTitle);
    CHECK((ov.mode == OverlayMode::MainMenu && ov.menu.dialog &&
           ov.menu.dialog_text.find("title") != std::string::npos));
    ui::detail::CloseAllMenus(ov);
    gui.End();
}

void TestRebindKeys()
{
    const auto press =
        [](SDL_Scancode scancode, SDL_Keymod mod = SDL_KMOD_NONE, bool repeat = false)
    {
        SDL_Event ev{};
        ev.type = SDL_EVENT_KEY_DOWN;
        ev.key.scancode = scancode;
        ev.key.mod = mod;
        ev.key.repeat = repeat;
        return ui::detail::ToRebindKey(platform::detail::TranslateEvent(&(ev)).key);
    };
    const auto index = static_cast<std::size_t>(InputAction::Count) - 1;
    Keybindings bindings;
    RebindState rebind;
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_A, SDL_KMOD_NONE, true), bindings));
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL), bindings));
    CHECK(rebind.active);
    CHECK(rebind.HandleKeyDown(press(SDL_SCANCODE_A, SDL_KMOD_LCTRL), bindings));
    CHECK(bindings.keys[index] == std::vector<std::string>{"Ctrl+A"});
    CHECK(!rebind.active);
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(!rebind.HandleKeyDown(press(SDL_SCANCODE_ESCAPE), bindings));
    CHECK(!rebind.active);
    CHECK(bindings.keys[index] == std::vector<std::string>{"Ctrl+A"});
    rebind.Begin(static_cast<InputAction>(index), false);
    CHECK(rebind.HandleKeyDown(press(SDL_SCANCODE_BACKSPACE), bindings));
    CHECK(bindings.keys[index].empty());
}

void TestPrintableAsciiFallbackAndTabularDigits()
{
    Gui gui;
    gui.Begin({1280.0F, 720.0F});
    const ui::Canvas c(gui.backend.get(), ui::MakeFrame({1280.0F, 720.0F}, 1.0F, {}));
    ui::UITheme th = ui::MakeNeutralTheme();
    th.game_skin = true;
    th.game_style = true;
    th.skin_tex = 1U;
    th.window_frame.tl = {0.0F, 0.0F, 0.1F, 0.1F, 16, 16};
    for (std::size_t i = 0U; i < runtime::kSkinAsciiCount; ++i)
    {
        const char ch = static_cast<char>(runtime::kSkinAsciiStart + i);
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))
        {
            th.font_ascii[i].uv = {0.0F, 0.0F, 0.1F, 0.1F, 16, 24};
            th.font_ascii[i].advance = (ch >= '0' && ch <= '9') ? 7U : 6U;
            th.font_ascii[i].ink_w = 5U;
        }
    }
    CHECK(th.HasGameFont());
    CHECK(!th.font_ascii[static_cast<std::size_t>('~') - runtime::kSkinAsciiStart].Valid());
    for (int code = 0x20; code <= 0x7E; ++code)
    {
        const char buf[2] = {static_cast<char>(code), '\0'};
        CHECK(ui::MeasureUIText(c, buf, 12.0F, th).x > 0.0F);
    }
    const float w1 = ui::MeasureUIText(c, "111.1 fps", 12.0F, th).x;
    const float w8 = ui::MeasureUIText(c, "888.8 fps", 12.0F, th).x;
    CHECK(std::fabs(w1 - w8) < 0.01F);
    CHECK(ui::MeasureUIText(c, "~170 MB", 12.0F, th).x >
          ui::MeasureUIText(c, "170 MB", 12.0F, th).x);
    gui.End();
}

ui::Rect ProbeHUDRect(ui::Backend* backend, const ui::UIFrame& frame, const RuntimeMetrics& m,
                      const Keybindings& bindings, int corner, const ui::UITheme& th)
{
    backend->BeginFrame(frame.size);
    ui::Probe probe;
    const ui::Canvas c(backend, frame, &probe);
    HUDScene scene;
    scene.metrics = &m;
    scene.level = 2;
    scene.corner = corner;
    scene.bindings = &bindings;
    scene.ui_theme = &th;
    DrawHUDScene(c, scene);
    backend->EndFrame();
    const auto it = std::ranges::find(probe.items, "hud", &ui::ProbeItem::name);
    CHECK(it != probe.items.end());
    if (it == probe.items.end())
    {
        return {};
    }
    CHECK(it->rect.Inside(frame.Safe()));
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.kind == ui::ProbeKind::Label || item.kind == ui::ProbeKind::Value)
        {
            CHECK(item.rect.Inside(it->rect));
        }
    }
    return it->rect;
}

void TestHUDDetailedBoundsAndTabularStability()
{
    Gui gui;
    const Keybindings bindings = DefaultKeybindings();
    const ui::UITheme th = ui::MakeNeutralTheme();
    RuntimeMetrics m;
    m.summary.display_fps = 111.1F;
    m.summary.avg_ms = 9.0F;
    m.summary.one_pct_low_fps = 101.2F;
    m.summary.sim_avg_ms = 1.8F;
    m.summary.gpu_avg_ms = 0.2F;
    m.cpu_valid = true;
    m.process_cpu_pct = 26.0F;
    m.ram_used_mb = 312.0F;
    m.vram_used_mb = 170.0F;
    m.audio.total_latency_ms = 35.0F;
    m.audio.underruns = 2U;
    constexpr std::array<ui::Vec2, 4> kSizes = {
        ui::Vec2{960.0F, 720.0F},
        ui::Vec2{1280.0F, 720.0F},
        ui::Vec2{2560.0F, 1080.0F},
        ui::Vec2{3440.0F, 1440.0F},
    };
    for (const ui::Vec2 sz : kSizes)
    {
        const ui::UIFrame fr = ui::MakeFrame(sz, 1.0F, {0.0F, 0.0F, sz.x, sz.y});
        for (int corner = 0; corner < 4; ++corner)
        {
            const ui::Rect r1 = ProbeHUDRect(gui.backend.get(), fr, m, bindings, corner, th);
            RuntimeMetrics m2 = m;
            m2.summary.display_fps = 888.8F;
            const ui::Rect r2 = ProbeHUDRect(gui.backend.get(), fr, m2, bindings, corner, th);
            CHECK(std::fabs(r1.W() - r2.W()) < 0.01F);
        }
    }
}

void RunHUDAndFontTests()
{
    TestPrintableAsciiFallbackAndTabularDigits();
    TestHUDDetailedBoundsAndTabularStability();
}

ui::MenuContext MakeTestMenuContext(OverlayState& ov, Settings& settings)
{
    ui::MenuContext ctx;
    ctx.settings = &settings;
    ctx.localization = &ov.localization;
    ctx.choices = &ov.dynamic_choices;
    ctx.overlay = &ov;
    ctx.conditions.vanilla = ov.cfg.host.vanilla;
    ctx.conditions.assists_locked = ui::detail::AssistsLocked(ov);
    ctx.conditions.developer = settings.developer_mode;
    ctx.conditions.save_states = runtime::kSaveStatesEnabled;
    ctx.conditions.mods_manageable = ui::detail::CanManageMods(ov);
    ctx.conditions.mod_store = (ov.cfg.mods.store_refresh || ov.cfg.mods.store_refresh_async) &&
                               (ov.cfg.mods.store_install || ov.cfg.mods.store_install_async);
    ctx.conditions.party_editor = ui::detail::HasPartyEditor(ov);
    ctx.conditions.language = !ov.cfg.host.vanilla && !ov.cfg.host.languages.empty() &&
                              ov.cfg.host.language_index && ov.cfg.host.select_language;
    ctx.conditions.open_card_save = static_cast<bool>(ov.cfg.host.open_card_save);
    ctx.expander_open = [](std::string_view, bool) { return true; };
    ctx.expander_toggle = [](std::string_view, bool) {};
    ctx.advanced_open = true;
    ctx.toggle_advanced = [] {};
    ctx.set_modified_only = [](bool) {};
    return ctx;
}

void RegisterFoundationPages(ui::PageRegistry& registry)
{
    registry.AddTab(ui::TabSpec{.id = "zeta", .title = "Zeta", .root_page = "zeta", .order = 20});
    registry.AddTab(
        ui::TabSpec{.id = "alpha", .title = "Alpha", .root_page = "alpha", .order = 10});
    registry.AddTab(ui::TabSpec{.id = "hidden",
                                .title = "Hidden",
                                .root_page = "hidden",
                                .order = 5,
                                .visible = [](const ui::MenuContext&) { return false; }});
    registry.AddPage(ui::PageSpec{
        .id = "alpha",
        .tab_id = "alpha",
        .title = "Alpha Root",
        .order = 0,
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.child",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Child Page",
        .order = 10,
        .build =
            [](ui::PageBuilder& builder, ui::MenuContext&)
        {
            builder.Header("Child", "child-header");
            builder.Action("Child Action", [] {});
        },
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.hidden",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Hidden Child",
        .order = 20,
        .visible = [](const ui::MenuContext&) { return false; },
    });
    registry.AddPage(ui::PageSpec{
        .id = "alpha.visible",
        .tab_id = "alpha",
        .parent_id = "alpha",
        .title = "Visible Child",
        .order = 30,
        .build =
            [](ui::PageBuilder& builder, ui::MenuContext&)
        {
            builder.Header("Visible", "visible-header");
            builder.Action("Visible Action", [] {});
        },
    });
    registry.AddPage(ui::PageSpec{.id = "zeta", .tab_id = "zeta", .title = "Zeta Root"});
}

void CheckFoundationTabAndPageOrder(const ui::PageRegistry& registry,
                                    const ui::MenuContext& context)
{
    const std::vector<const ui::TabSpec*> tabs = registry.Tabs(context);
    CHECK((tabs.size() == 2U && tabs[0]->id == "alpha" && tabs[1]->id == "zeta"));
    const std::vector<const ui::PageSpec*> pages = registry.Pages(context);
    int alpha_index = -1;
    int child_index = -1;
    int hidden_index = -1;
    for (std::size_t i = 0; i < pages.size(); ++i)
    {
        if (pages[i]->id == "alpha")
        {
            alpha_index = static_cast<int>(i);
        }
        if (pages[i]->id == "alpha.child")
        {
            child_index = static_cast<int>(i);
        }
        if (pages[i]->id == "alpha.hidden")
        {
            hidden_index = static_cast<int>(i);
        }
    }
    CHECK((alpha_index >= 0 && child_index > alpha_index && hidden_index < 0));
}

ui::Contribution MakeFoundationContribution(std::string id, int order, const char* label)
{
    ui::Contribution contribution;
    contribution.id = std::move(id);
    contribution.page_id = "alpha.child";
    contribution.order = order;
    const std::string text = label;
    contribution.build = [text](ui::PageBuilder& builder, ui::MenuContext&)
    { builder.Action(text, [] {}); };
    return contribution;
}

void RegisterFoundationContributions(ui::PageRegistry& registry)
{
    ui::Contribution hidden;
    hidden.id = "hidden";
    hidden.page_id = "alpha.child";
    hidden.order = 1;
    hidden.visible = [](const ui::MenuContext&) { return false; };
    hidden.build = [](ui::PageBuilder& builder, ui::MenuContext&)
    { builder.Action("Never", [] {}); };
    registry.Contribute(MakeFoundationContribution("late", 20, "Late"));
    registry.Contribute(MakeFoundationContribution("b", 10, "Early B"));
    registry.Contribute(MakeFoundationContribution("a", 10, "Early A"));
    registry.Contribute(std::move(hidden));
}

void TestPageRegistryFoundation()
{
    ui::MenuContext context;
    Settings settings{};
    context.settings = &settings;
    ui::PageRegistry registry;
    RegisterFoundationPages(registry);
    CheckFoundationTabAndPageOrder(registry, context);
    RegisterFoundationContributions(registry);
    const ui::BuiltPage built = registry.BuildPage("alpha.child", context);
    std::vector<std::string> labels;
    labels.reserve(built.rows.size());
    for (const ui::Row& row : built.rows)
    {
        labels.push_back(row.label);
    }
    const std::vector<std::string> expected = {"Child", "Child Action", "Early A", "Early B",
                                               "Late"};
    CHECK(labels == expected);
    CHECK(registry.ParentChain("alpha.child") ==
          std::vector<std::string>({"alpha", "alpha.child"}));
    CHECK(registry.Breadcrumb("alpha.child", context, true) == "Alpha > Child Page");
    CHECK(registry.FindPage("alpha.hidden") != nullptr);
    CHECK(!registry.IsPageVisible(*registry.FindPage("alpha.hidden"), context));
}

void CheckRegistryTabsAndSystemPages(const ui::PageRegistry& registry)
{
    CHECK(registry.TabCount() == 6U);
    CHECK((registry.FindTab("play") != nullptr && registry.FindTab("gameplay") != nullptr &&
           registry.FindTab("display") != nullptr && registry.FindTab("audio") != nullptr &&
           registry.FindTab("controls") != nullptr && registry.FindTab("system") != nullptr));
    CHECK((registry.FindPage("system.accessibility") != nullptr &&
           registry.FindPage("system.updates") != nullptr &&
           registry.FindPage("system.mods") != nullptr &&
           registry.FindPage("system.mod_store") != nullptr &&
           registry.FindPage("system.languages") != nullptr &&
           registry.FindPage("system.guides") != nullptr &&
           registry.FindPage("system.diagnostics") != nullptr &&
           registry.FindPage("system.developer") != nullptr));
}

std::set<std::string> CollectRenderedSettingIds(const ui::PageRegistry& registry,
                                                const ui::MenuContext& ctx)
{
    std::set<std::string> built_setting_ids;
    for (const ui::PageSpec* page : registry.Pages(ctx))
    {
        ui::MenuContext page_ctx = ctx;
        page_ctx.page_id = page->id;
        const ui::BuiltPage built = registry.BuildPage(page->id, page_ctx);
        for (const ui::Row& row : built.rows)
        {
            if (!row.setting_id.empty())
            {
                CHECK_MSG(built_setting_ids.insert(std::string(row.setting_id)).second,
                          "setting rendered on more than one page: " + std::string(row.setting_id));
            }
        }
    }
    return built_setting_ids;
}

void CheckSettingMetadataForAll(const ui::PageRegistry& registry)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None)
        {
            continue;
        }
        const SettingMetadata* meta = FindSettingMetadata(spec.id);
        CHECK_MSG(meta != nullptr, "missing UI metadata for " + std::string(spec.id));
        CHECK_MSG(!spec.menu_group.empty(), "missing menu group for " + std::string(spec.id));
        CHECK_MSG(meta != nullptr && registry.FindPage(meta->group) != nullptr,
                  "orphan setting group for " + std::string(spec.id));
        CHECK_MSG((meta != nullptr && !meta->synonyms.empty()) || spec.type == SettingType::Bool ||
                      spec.visible_when == "never",
                  "missing search synonyms for " + std::string(spec.id));
    }
}

std::set<std::string> CollectExpectedVisibleSettingIds(const ui::MenuContext& ctx,
                                                       const Settings& settings)
{
    std::set<std::string> expected;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None)
        {
            continue;
        }
        if (spec.visible_when == "never" ||
            !EvaluateSettingCondition(spec.visible_when, ctx.conditions) ||
            (ctx.conditions.vanilla && spec.vanilla_off) ||
            (spec.cheat && ctx.conditions.assists_locked) ||
            (spec.id == "video.texture_policy" && settings.texture_scale == 0) ||
            !ui::HasRealChoice(spec, settings, ctx.choices))
        {
            continue;
        }
        expected.insert(std::string(spec.id));
    }
    return expected;
}

void CheckAccessibilityPresetSpecs()
{
    for (const SettingPreset& preset : AccessibilityPresets())
    {
        CHECK((!preset.id.empty() && !preset.label.empty() && !preset.overrides.empty()));
        for (const SettingPresetOverride& override_value : preset.overrides)
        {
            CHECK_MSG(FindSetting(override_value.setting_id) != nullptr,
                      "preset references unknown setting");
        }
    }
}

void CheckSettingBadgeFlags()
{
    const std::pair<const char*, const char*> badge_cases[] = {
        {"qol.intro_fade", "Requires Restart"},
        {"video.weather", "Experimental"},
    };
    for (const auto& [id, badge] : badge_cases)
    {
        const SettingSpec* spec = FindSetting(id);
        CHECK(spec != nullptr);
        if (spec != nullptr)
        {
            const auto badges = ui::SettingBadges(*spec, false);
            CHECK(std::ranges::find(badges, badge) != badges.end());
        }
    }
    // Redundant "Cheat" badge is omitted inside cheats.* pages when assists are unlocked,
    // while "Hardcore Locked" still displays when locked.
    if (const SettingSpec* cheat_spec = FindSetting("cheats.no_random_encounters");
        cheat_spec != nullptr)
    {
        const auto unlocked = ui::SettingBadges(*cheat_spec, false);
        CHECK(std::ranges::find(unlocked, "Cheat") == unlocked.end());
        const auto locked = ui::SettingBadges(*cheat_spec, true);
        CHECK(std::ranges::find(locked, "Hardcore Locked") != locked.end());
    }
    const SettingSpec* cheat_spec = FindSetting("cheats.no_random_encounters");
    if (cheat_spec != nullptr)
    {
        const auto locked_badges = ui::SettingBadges(*cheat_spec, true);
        CHECK(std::ranges::find(locked_badges, "Hardcore Locked") != locked_badges.end());
    }
}

void CheckConditionAndPresetEvaluation()
{
    runtime::SettingConditionContext cond;
    cond.vanilla = true;
    cond.developer = true;
    CHECK(!EvaluateSettingCondition("!vanilla", cond));
    CHECK(EvaluateSettingCondition("developer", cond));
    CHECK(!EvaluateSettingCondition("!vanilla, developer", cond));
    CHECK(EvaluateSettingCondition("vanilla,developer", cond));
    const std::span<const SettingPreset> presets = AccessibilityPresets();
    CHECK((!presets.empty() && presets[0].id == "vision"));
    Settings preset_settings{};
    ui::ApplySettingPreset(presets[0], preset_settings);
    CHECK((preset_settings.flash_reduction && preset_settings.hud_opacity == 80));
}

void CheckLockedSettingRow(std::string_view setting_id, const ui::MenuContext& locked_ctx)
{
    const SettingSpec* spec = FindSetting(setting_id);
    CHECK(spec != nullptr);
    if (spec == nullptr)
    {
        return;
    }
    CHECK_MSG(!spec->cheat && spec->visible_when != "never",
              "cheat row visible while locked: " + std::string(setting_id));
    if ((locked_ctx.conditions.vanilla && spec->vanilla_off) ||
        !EvaluateSettingCondition(spec->visible_when, locked_ctx.conditions))
    {
        CHECK_MSG(false, "hidden row visible while vanilla: " + std::string(setting_id));
    }
}

void CheckLockedCheatVisibility()
{
    Settings locked_settings{};
    OverlayState locked_ov;
    locked_ov.cfg.host.settings = &locked_settings;
    locked_ov.cfg.host.vanilla = true;
    ui::MenuContext locked_ctx = MakeTestMenuContext(locked_ov, locked_settings);
    ui::PageRegistry locked_registry = ui::detail::BuildOverlayPageRegistry(locked_ov, locked_ctx);
    for (const ui::PageSpec* page : locked_registry.Pages(locked_ctx))
    {
        const ui::BuiltPage built = locked_registry.BuildPage(page->id, locked_ctx);
        for (const ui::Row& row : built.rows)
        {
            if (!row.setting_id.empty())
            {
                CheckLockedSettingRow(row.setting_id, locked_ctx);
            }
        }
    }
}

void TestSettingsSchemaCoverageAndDynamicVisibility()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.conditions.developer = true;
    ctx.conditions.save_states = true;
    ctx.conditions.language = true;
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    CheckRegistryTabsAndSystemPages(registry);
    const std::set<std::string> built_setting_ids = CollectRenderedSettingIds(registry, ctx);
    CheckSettingMetadataForAll(registry);
    const std::set<std::string> expected = CollectExpectedVisibleSettingIds(ctx, settings);
    for (const std::string& id : expected)
    {
        CHECK_MSG(built_setting_ids.contains(id), "visible setting not rendered: " + id);
    }
    CheckAccessibilityPresetSpecs();
    CheckSettingBadgeFlags();
    CheckConditionAndPresetEvaluation();
    CheckLockedCheatVisibility();
}

void CheckRegistrySearchQueries(const ui::PageRegistry& registry, const ui::MenuContext& ctx)
{
    const std::vector<ui::SearchHit> output_hits = registry.Search("output filter", ctx);
    CHECK(!output_hits.empty());
    if (!output_hits.empty())
    {
        CHECK((output_hits.front().title == "Output Filter" &&
               output_hits.front().page_id == "display.rendering" &&
               output_hits.front().row_id == "video.present_shader" &&
               output_hits.front().path.find("Rendering & Anti-Aliasing") != std::string::npos));
    }
    const std::vector<ui::SearchHit> synonym_hits = registry.Search("photosensitivity", ctx);
    CHECK(std::ranges::any_of(synonym_hits, [](const ui::SearchHit& hit)
                              { return hit.row_id == "video.flash_reduction"; }));
    const std::vector<ui::SearchHit> id_hits = registry.Search("video.present_shader", ctx);
    CHECK(std::ranges::any_of(id_hits, [](const ui::SearchHit& hit)
                              { return hit.row_id == "video.present_shader"; }));
    const std::vector<ui::SearchHit> title_hits = registry.Search("Accessibility Presets", ctx);
    CHECK(std::ranges::any_of(title_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.accessibility"; }));
    const std::vector<ui::SearchHit> page_hits = registry.Search("Guides Pocket Guide", ctx);
    CHECK(std::ranges::any_of(page_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.guides"; }));

    // Verify cached repeat queries, case-insensitive scoring, and invalidation on mutation/locale.
    const std::vector<ui::SearchHit> repeat_hits = registry.Search("output filter", ctx);
    CHECK(repeat_hits.size() == output_hits.size());
    const std::vector<ui::SearchHit> upper_hits = registry.Search("OUTPUT FILTER", ctx);
    CHECK((upper_hits.size() == output_hits.size() && !upper_hits.empty() &&
           upper_hits.front().row_id == output_hits.front().row_id &&
           upper_hits.front().score == output_hits.front().score));

    ui::PageRegistry mutated = registry;
    CHECK(mutated.Search("uniquecachetoken", ctx).empty());
    mutated.AddPage({.id = "system.cache_probe",
                     .tab_id = "system",
                     .label_key = "page.cache_probe.title",
                     .title = "UniqueCacheToken",
                     .help = "Cache invalidation probe"});
    const auto added_hits = mutated.Search("uniquecachetoken", ctx);
    CHECK((added_hits.size() == 1U && added_hits.front().page_id == "system.cache_probe"));

    ui::Localization loc;
    ui::MenuContext loc_ctx = ctx;
    loc_ctx.localization = &loc;
    CHECK(mutated.Search("localizedcachehit", loc_ctx).empty());
    CHECK(loc.LoadCatalog(
        "version = 1\n[strings]\n\"page.cache_probe.title\" = \"LocalizedCacheHit\"\n"));
    const auto loc_hits = mutated.Search("localizedcachehit", loc_ctx);
    CHECK((loc_hits.size() == 1U && loc_hits.front().title == "LocalizedCacheHit"));
}

void CheckModSearchHit()
{
    OverlayState mod_ov;
    Settings mod_settings{};
    mod_ov.cfg.host.settings = &mod_settings;
    mod_ov.cfg.mods.count = [] { return std::size_t{1}; };
    mod_ov.cfg.mods.name = [](std::size_t) { return std::string("Test Mod"); };
    mod_ov.cfg.mods.help = [](std::size_t) { return std::string("Changes speed settings."); };
    mod_ov.cfg.mods.enabled = [](std::size_t) { return true; };
    mod_ov.cfg.mods.toggle = [](std::size_t) { return true; };
    ui::MenuContext mod_ctx = MakeTestMenuContext(mod_ov, mod_settings);
    ui::PageRegistry mod_registry = ui::detail::BuildOverlayPageRegistry(mod_ov, mod_ctx);
    const std::vector<ui::SearchHit> mod_hits = mod_registry.Search("Changes speed", mod_ctx);
    CHECK(std::ranges::any_of(mod_hits, [](const ui::SearchHit& hit)
                              { return hit.page_id == "system.mods" && hit.title == "Test Mod"; }));
}

void CheckSearchNavigation(OverlayController& controller, Settings& settings)
{
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.offscreen = true;
    controller.Install(config);
    OverlayState& menu_ov = controller.State();
    ui::detail::OpenMenuOnTab(menu_ov, "play");
    ui::Model model;
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.CurrentPageID() == "play");
    model.open_search();
    CHECK(menu_ov.menu.CurrentPageID() == "ui.search");
    menu_ov.menu.SearchQuery() = "Output Filter";
    menu_ov.menu.search_typing = false;
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(model.page_layout == ui::PageLayoutKind::Search);
    const int result_index = 2;
    CHECK(model.sub_rows.size() > static_cast<std::size_t>(result_index));
    if (model.sub_rows.size() > static_cast<std::size_t>(result_index))
    {
        const ui::Row& result = model.sub_rows[static_cast<std::size_t>(result_index)];
        CHECK((result.label == "Output Filter" && result.link_page == "display.rendering"));
        result.run();
    }
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK((menu_ov.menu.CurrentPageID() == "display.rendering" && menu_ov.menu.HasSubPage()));
    CHECK(menu_ov.menu.CurrentFrame().focus_key == "video.present_shader");
    CHECK((!model.sub_rows.empty() &&
           model.sub_rows[static_cast<std::size_t>(menu_ov.menu.FocusIndex())].setting_id ==
               "video.present_shader"));
}

void CheckMemoryCardFocusPersistence(OverlayState& menu_ov)
{
    ui::Model model;
    ui::detail::OpenMenuOnTab(menu_ov, "play");
    ui::detail::NavigateMenuPage(menu_ov, "play.memory_cards");
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.CurrentPageID() == "play.memory_cards");
    menu_ov.menu.CurrentFrame().focus_index = 1;
    menu_ov.menu.CurrentFrame().focus_key = "memcard.slot2";
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK(menu_ov.menu.FocusIndex() == 1);
    CHECK(menu_ov.menu.CurrentFrame().focus_key == "memcard.slot2");
    ui::detail::NavigateMenuPage(menu_ov, "play");
    ui::detail::BuildMenuModel(menu_ov, model);
    CHECK((!menu_ov.menu.HasSubPage() && menu_ov.menu.CurrentPageID() == "play"));
}

void CheckModifiedOnlyFilterAndReset()
{
    Settings modified{};
    modified.present_shader = static_cast<int>(platform::gfx::OutputFilter::Nearest);
    OverlayState modified_ov;
    modified_ov.cfg.host.settings = &modified;
    modified_ov.menu.modified_only = true;
    ui::detail::NavigateMenuPage(modified_ov, "display.rendering");
    ui::Model model;
    ui::detail::BuildMenuModel(modified_ov, model);
    CHECK(std::ranges::any_of(model.sub_rows, [](const ui::Row& row)
                              { return row.setting_id == "video.present_shader"; }));
    CHECK(std::ranges::none_of(model.sub_rows, [](const ui::Row& row)
                               { return row.setting_id == "video.post_aa"; }));
    modified.flash_reduction = true;
    modified.fullscreen = false;
    ui::detail::ResetSettingsGroup(modified_ov, "display", "display reset");
    CHECK((modified.flash_reduction && modified.fullscreen &&
           modified.present_shader == static_cast<int>(platform::gfx::OutputFilter::PixelArtAA)));
}

void TestGlobalSearchAndNavigation()
{
    Settings settings{};
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ui::MenuContext ctx = MakeTestMenuContext(ov, settings);
    ctx.conditions.developer = true;
    ui::PageRegistry registry = ui::detail::BuildOverlayPageRegistry(ov, ctx);
    CheckRegistrySearchQueries(registry, ctx);
    CheckModSearchHit();
    OverlayController controller;
    CheckSearchNavigation(controller, settings);
    CheckMemoryCardFocusPersistence(controller.State());
    controller.Close();
    CheckModifiedOnlyFilterAndReset();
}

void DrawSharedComponentCards(const ui::Canvas& canvas, const ui::UITheme& ui_theme,
                              ui::Probe& probe)
{
    ui::DrawGridCardComponent(canvas,
                              ui::GridCardSpec{
                                  .card = {20.0F, 60.0F, 260.0F, 220.0F},
                                  .title = "Slot 1",
                                  .subtitle = "2026-01-01 12:00",
                                  .badge = "Active",
                                  .font = 16.0F,
                                  .occupied = true,
                                  .focused = true,
                                  .note_probe = true,
                              },
                              ui_theme);
    ui::DrawEmptyState(canvas,
                       {.area = {300.0F, 60.0F, 620.0F, 220.0F},
                        .title = "No mods installed",
                        .help = "Place .pk4 files in the mods folder.",
                        .font = 16.0F},
                       ui_theme);
    ui::DrawProgressBar(canvas,
                        {.bar = {20.0F, 250.0F, 420.0F, 274.0F},
                         .label = "Downloading 50%",
                         .fraction = 0.5F,
                         .probe_name = "progress"},
                        ui_theme);
    (void)probe;
}

void DrawSharedComponentPanels(const ui::Canvas& canvas, const ui::UITheme& ui_theme)
{
    ui::DrawDropZone(canvas,
                     {.zone = {20.0F, 290.0F, 420.0F, 430.0F},
                      .title = "Drop your disc here",
                      .hint = "Choose a .cue, .bin, .iso, or folder",
                      .drag_over = true,
                      .probe_name = "dropzone"},
                     ui_theme);
    ui::DrawSetupCard(canvas,
                      {.panel = {450.0F, 290.0F, 800.0F, 430.0F},
                       .title = "First-run Setup",
                       .body = "Choose a disc image to begin.",
                       .focused = true,
                       .probe_name = "setup-card"},
                      ui_theme);
    ui::DrawReaderPanel(canvas,
                        {.panel = {20.0F, 460.0F, 800.0F, 700.0F},
                         .sidebar = {32.0F, 500.0F, 232.0F, 688.0F},
                         .content = {244.0F, 500.0F, 788.0F, 688.0F},
                         .title = "Pocket Guide",
                         .breadcrumb = "Codex > Controls",
                         .probe_name = "reader-panel"},
                        ui_theme);
}

bool ProbeHasName(const ui::Probe& probe, std::string_view name)
{
    return std::ranges::any_of(probe.items,
                               [name](const ui::ProbeItem& item) { return item.name == name; });
}

void TestSharedComponentScaffolding()
{
    Gui gui;
    constexpr ui::Vec2 kSize{1280.0F, 720.0F};
    gui.Begin(kSize);
    const ui::UIFrame frame = ui::MakeFrame(kSize, 1.0F, {});
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    const std::array<std::string, 2> badges = {"Cheat", "Requires Restart"};
    CHECK(ui::MeasureBadgeList(canvas, badges, 12.0F) > 0.0F);
    ui::DrawBadgeList(canvas, {.pos = {20.0F, 20.0F}, .labels = badges, .font = 12.0F}, ui_theme);
    DrawSharedComponentCards(canvas, ui_theme, probe);
    DrawSharedComponentPanels(canvas, ui_theme);
    gui.End();
    CHECK(!gui.backend->CaptureDrawData().cmds.empty());
    CHECK(ProbeHasName(probe, "progress"));
    CHECK(ProbeHasName(probe, "dropzone"));
    CHECK(ProbeHasName(probe, "setup-card"));
    CHECK(ProbeHasName(probe, "reader-panel"));
    CHECK(ProbeHasName(probe, "No mods installed"));
}

constexpr std::array<std::string_view, 17> kLayoutProbePages = {
    "play",
    "play.memory_cards",
    "gameplay.pacing",
    "gameplay.balance",
    "gameplay.rewards",
    "gameplay.party_tools",
    "display.rendering",
    "display.color",
    "display.hud",
    "display.atmosphere",
    "audio",
    "controls",
    "system",
    "system.accessibility",
    "system.updates",
    "system.guides",
    "system.diagnostics",
};

void CheckLayoutProbeForSize(Gui& gui, OverlayState& ov, const char* name, ui::Vec2 size)
{
    gui.Begin(size);
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    for (const std::string_view page : kLayoutProbePages)
    {
        ui::detail::OpenMenuOnTab(ov, "play");
        ui::detail::NavigateMenuPage(ov, page);
        ov.menu.expanders[std::string(page) + ":advanced"] = true;
        ui::Model model;
        ui::detail::BuildMenuModel(ov, model);
        ov.menu_alpha = 1.0F;
        gui.backend->BeginFrame(size);
        ui::Probe probe;
        const ui::Canvas canvas(gui.backend.get(), frame, &probe);
        ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, DefaultKeybindings(), 1.0F,
                 "BOF III");
        gui.backend->EndFrame();
        VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                              probe, true, std::string(name) + " " + std::string(page));
    }
    gui.End();
}

void TestNewPagesLayoutProbes()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig config;
    config.host.settings = &settings;
    config.host.offscreen = true;
    controller.Install(config);
    OverlayState& ov = controller.State();
    Gui gui;
    const std::array<std::pair<const char*, ui::Vec2>, 2> sizes = {{
        {"1280x720", {1280.0F, 720.0F}},
        {"640x360", {640.0F, 360.0F}},
    }};
    for (const auto& [name, size] : sizes)
    {
        CheckLayoutProbeForSize(gui, ov, name, size);
    }
    controller.Close();
}

struct ResponsiveStressCase
{
    ui::Vec2 size;
    float dpi;
};

constexpr std::array<std::string_view, 25> kResponsiveStressPages = {
    "play",
    "play.memory_cards",
    "gameplay.pacing",
    "gameplay.balance",
    "gameplay.rewards",
    "gameplay.party_tools",
    "display.rendering",
    "display.color",
    "display.hud",
    "display.atmosphere",
    "audio",
    "controls",
    "controls.gamepad",
    "controls.keyboard",
    "controls.radial",
    "controls.sticks",
    "system",
    "system.accessibility",
    "system.updates",
    "system.guides",
    "system.diagnostics",
    "system.mods",
    "system.mod_store",
    "system.languages",
    "system.developer",
};

constexpr std::array<ResponsiveStressCase, 6> kResponsiveStressCases = {{
    {{320.0F, 180.0F}, 1.0F},
    {{480.0F, 270.0F}, 1.5F},
    {{640.0F, 360.0F}, 2.0F},
    {{1280.0F, 720.0F}, 2.0F},
    {{1920.0F, 1080.0F}, 1.5F},
    {{720.0F, 1280.0F}, 1.0F},
}};

std::string MakeStressCatalog()
{
    std::string catalog = R"(version = 1
[strings]
"tab.play.label" = "Wiedergabe & Schnellstart"
"tab.game.label" = "Spielmechanik & Speicherstände"
"tab.display.label" = "Anzeige & Bildschirmeffekte"
"tab.audio.label" = "Ton & Lautstärkeregelung"
"tab.controls.label" = "Steuerung & Tastenbelegung"
"tab.system.label" = "System & Zusatzinhalte"
"submenu.display_filters.label" = "Bildschirmfilter & Farbkorrektur"
"submenu.display_filters.help" = "Ausgabefilter, Anti-Aliasing und Bildschirmeffekte."
"submenu.display_color.label" = "Farbtiefe & Farbanpassung"
"submenu.display_atmosphere.label" = "Atmosphäre & Lichtstimmung"
"submenu.gamepad_bindings.label" = "Controller-Tastenbelegung"
"submenu.keyboard_bindings.label" = "Tastaturbelegung & Schnellzugriff"
)";
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None)
        {
            continue;
        }
        const std::string key = std::string("setting.").append(spec.id);
        catalog += '"';
        catalog += key;
        catalog += ".label\" = \"Ausführliche Bezeichnung für Einstellung ";
        catalog += key;
        catalog += "\"\n";
        catalog += '"';
        catalog += key;
        catalog += ".help\" = \"Ausführliche Hilfe und Beschreibung für ";
        catalog += key;
        catalog += " mit zusätzlichen Details.\"\n";
        for (const ChoiceOption& choice : spec.choices)
        {
            catalog += '"';
            catalog += key;
            catalog += ".choice.";
            catalog += choice.config_name;
            catalog += "\" = \"";
            catalog += choice.label;
            catalog += " mit ausführlicher Beschreibung\"\n";
        }
    }
    return catalog;
}

void CheckStressMenuPages(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                          const ResponsiveStressCase& sc)
{
    const ui::UIFrame frame = ui::MakeFrame(sc.size, sc.dpi, {});
    for (const bool game_theme : {false, true})
    {
        const ui::UITheme ui_theme =
            game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
        for (const std::string_view page : kResponsiveStressPages)
        {
            ui::detail::OpenMenuOnTab(ov, "play");
            ui::detail::NavigateMenuPage(ov, page);
            ov.menu.expanders[std::string(page) + ":advanced"] = true;
            ui::Model model;
            InitManualTabs(model);
            ui::detail::BuildMenuModel(ov, model);
            ov.menu_alpha = 1.0F;
            gui.backend->BeginFrame(sc.size);
            ui::Probe probe;
            const ui::Canvas canvas(gui.backend.get(), frame, &probe);
            ui::Draw(canvas, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III",
                     ui_theme);
            gui.backend->EndFrame();
            const std::string tag = std::format(
                "stress {}x{}@{} {} {}", static_cast<int>(sc.size.x), static_cast<int>(sc.size.y),
                sc.dpi, game_theme ? "game" : "neutral", page);
            VerifyStructuralProbe(gui.backend.get(), static_cast<int>(sc.size.x),
                                  static_cast<int>(sc.size.y), probe, true, tag);
            CheckProbeContained(probe, "menu", tag);
        }
    }
}

void CheckStressHUD(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                    const ResponsiveStressCase& sc)
{
    const ui::UIFrame frame = ui::MakeFrame(sc.size, sc.dpi, {});
    for (const bool game_theme : {false, true})
    {
        const ui::UITheme ui_theme =
            game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
        HUDScene hud;
        hud.level = 2;
        hud.corner = 0;
        hud.input_display = true;
        hud.bindings = &bindings;
        hud.ui_theme = &ui_theme;
        hud.card_save_status =
            "Saving to memory card... please wait while the card is written and verified.";
        runtime::InfoPanel panel;
        panel.line_count = 1;
        std::snprintf(panel.lines[0], runtime::kInfoPanelLineBytes,
                      "Sehr lange Statuszeile mit zusaetzlichen Details");
        hud.info_panel = &panel;
        gui.backend->BeginFrame(sc.size);
        ui::Probe hud_probe;
        const ui::Canvas hud_canvas(gui.backend.get(), frame, &hud_probe);
        DrawHUDScene(hud_canvas, hud);
        gui.backend->EndFrame();
        const std::string hud_tag =
            std::format("stress hud {}x{}@{} {}", static_cast<int>(sc.size.x),
                        static_cast<int>(sc.size.y), sc.dpi, game_theme ? "game" : "neutral");
        VerifyStructuralProbe(gui.backend.get(), static_cast<int>(sc.size.x),
                              static_cast<int>(sc.size.y), hud_probe, false, hud_tag);
        CHECK_MSG(std::ranges::count(hud_probe.items, "card-save-status", &ui::ProbeItem::name) ==
                      1,
                  hud_tag + " dropped card save banner");
        CHECK_MSG(std::ranges::count(hud_probe.items, "input", &ui::ProbeItem::name) == 1,
                  hud_tag + " dropped input display");
        CHECK_MSG(std::ranges::any_of(hud_probe.items,
                                      [](const ui::ProbeItem& item)
                                      {
                                          return item.kind == ui::ProbeKind::Label &&
                                                 item.name.starts_with("Sehr lange");
                                      }),
                  hud_tag + " dropped info panel");
    }
}

void RunResponsiveStressCase(OverlayState& ov, Gui& gui, const Keybindings& bindings,
                             const ResponsiveStressCase& sc)
{
    CheckStressMenuPages(ov, gui, bindings, sc);
    CheckStressHUD(ov, gui, bindings, sc);
}

void TestResponsiveTextAndResizeStress()
{
    Settings settings{};
    settings.developer_mode = true;
    OverlayController controller;
    OverlayConfig config{};
    config.host.settings = &settings;
    config.host.offscreen = true;
    config.mods.count = [] { return 1UZ; };
    config.mods.name = [](std::size_t)
    {
        return std::string(
            "Ein außergewöhnlich langer Name einer benutzerdefinierten Modifikation");
    };
    config.mods.help = [](std::size_t)
    {
        return std::string("Eine ausführliche Beschreibung der Modifikation mit vielen "
                           "zusätzlichen Informationen und Hinweisen.");
    };
    config.mods.enabled = [](std::size_t) { return true; };
    config.mods.toggle = [](std::size_t) { return true; };
    config.mods.store_refresh = [](std::vector<ModStoreItem>&) { return std::string{}; };
    config.mods.store_install = [](std::string_view)
    { return std::pair<bool, std::string>{false, ""}; };
    config.host.languages = {"Auto", "Deutsch"};
    config.host.language_index = [] { return 1; };
    config.host.select_language = [](int) { return false; };
    controller.Install(config);
    OverlayState& ov = controller.State();
    CHECK(ov.localization.LoadCatalog(MakeStressCatalog()));
    Gui gui;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    const Keybindings bindings = DefaultKeybindings();
    for (const ResponsiveStressCase& sc : kResponsiveStressCases)
    {
        RunResponsiveStressCase(ov, gui, bindings, sc);
    }
    ov.skin_atlas.Release(gui.backend.get());
    controller.Close();
}

void TestDiscPickerValidation()
{
    OverlayState ov;
    int check_calls = 0;
    const DiscCheck check = [&](const std::filesystem::path& path)
    {
        ++check_calls;
        if (path.filename() == "wrong.cue")
        {
            return std::string("This disc is not the supported USA release (SLUS-00422).");
        }
        return std::string{};
    };
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.check = &check;
    ov.boot.pending_path = "/games/wrong.cue";
    CHECK(!ui::detail::TryAcceptPendingBootDisc(ov));
    CHECK(check_calls == 1);
    CHECK(ov.boot.validation == BootValidationKind::Error);
    CHECK(ov.boot.validation_heading == "Could not use that disc");
    CHECK(ov.boot.validation_detail.find("SLUS-00422") != std::string::npos);
    CHECK(ov.boot.attempted_path == std::filesystem::path("/games/wrong.cue"));
    ov.boot.pending_path = "/games/good.cue";
    CHECK(!ui::detail::TryAcceptPendingBootDisc(ov));
    CHECK(ov.boot.validation == BootValidationKind::Success);
    CHECK(ov.boot.validated_path == std::filesystem::path("/games/good.cue"));
    CHECK(ov.boot.validation_detail.find("Breath of Fire III") != std::string::npos);
    CHECK((!ov.boot.IsAccepted() && ov.boot.success_deadline_ns != 0U));
    ui::detail::DismissBootPrompt(ov);
    CHECK((ov.boot.IsAccepted() && !ov.boot.IsDismissed()));
}

void TestDiscPickerRecents()
{
    OverlayState ov;
    Settings settings;
    ov.cfg.host.settings = &settings;
    const auto temp = test_util::MakeTempDir("bof3-picker-recent");
    settings.disc = temp;
    ov.boot.message.clear();
    runtime::Game game{};
    game.title = "Breath of Fire III";
    game.region = "USA";
    game.serial = "SLUS-00422";
    ui::detail::PopulateDiscPicker(ov, game, &settings);
    CHECK(!ov.boot.recent_discs.empty());
    CHECK(ov.boot.recent_discs.front().exists);
    CHECK(ov.boot.validation == BootValidationKind::None);
    settings.disc = temp / "missing.cue";
    ov.boot.message = "Last disc could not be found: " + settings.disc.string();
    ui::detail::PopulateDiscPicker(ov, game, &settings);
    CHECK(ov.boot.validation == BootValidationKind::Error);
    CHECK(ov.boot.validation_heading == "Last disc could not be found");
    CHECK(ov.boot.recent_discs.front().exists == false);
    std::filesystem::remove_all(temp);
}

void SendMouseMotion(ui::Backend* backend, ui::Vec2 pos)
{
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = pos.x;
    event.motion.y = pos.y;
    backend->ProcessEvent(platform::detail::TranslateEvent(&(event)));
}

void SendMouseClick(ui::Backend* backend, ui::Vec2 pos)
{
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.x = pos.x;
    down.button.y = pos.y;
    backend->ProcessEvent(platform::detail::TranslateEvent(&(down)));
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    backend->ProcessEvent(platform::detail::TranslateEvent(&(up)));
}

ui::Vec2 RectCenter(const ui::Rect& rect)
{
    return {(rect.x0 + rect.x1) * 0.5F, (rect.y0 + rect.y1) * 0.5F};
}

void DrawPickerGui(Gui& gui, OverlayState& ov, ui::Vec2 size, const ui::UITheme& ui_theme,
                   ui::Probe* probe = nullptr)
{
    gui.Begin(size);
    ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(size, 1.0F, {}), probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    gui.End();
    ov.nav_fired = 0U;
}

void CheckAccessibilitySheetPresets(Gui& gui, OverlayState& ov, Settings& settings, ui::Vec2 size,
                                    const ui::UITheme& ui_theme)
{
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker accessibility sheet");
    CheckProbeContained(probe, "accessibility-card", "picker accessibility sheet");
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK((settings.flash_reduction && settings.hud_opacity == 80));
    CHECK(ov.boot.accessibility_status.find("Vision Preset applied") != std::string::npos);
    CHECK(std::filesystem::exists(ov.cfg.host.settings_file));
    CHECK(ReadSettings(ov.cfg.host.settings_file).flash_reduction);
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 1);
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK((!settings.muted && std::abs(settings.music_volume - 0.4F) < 0.02F &&
           std::abs(settings.sfx_volume - 1.0F) < 0.02F));
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    ov.nav_fired = kR;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 3);
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK((!settings.flash_reduction && settings.hud_opacity == kDefaultHUDOpacity));
    CHECK(ov.boot.accessibility_status.find("reset to defaults") != std::string::npos);
    ov.nav_fired = kBack;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK((!ov.boot.IsAccessibilityOpen() && ov.boot.picker_focus == 6));
}

void CheckPickerPathAndRecovery(Gui& gui, OverlayState& ov, ui::Vec2 size,
                                const ui::UITheme& ui_theme)
{
    ui::detail::SetDiscPickerPathInput(ov, true);
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker path input");
    CheckProbeContained(probe, "boot-card", "picker path input");
    CHECK(std::ranges::any_of(probe.items, [](const ui::ProbeItem& item)
                              { return item.name == "boot-path-label"; }));
    const ui::Rect path_rect = ProbeRegion(probe, "boot-path");
    const ui::Rect focus_rect = ProbeRegion(probe, "focus");
    CHECK((!path_rect.Empty() && focus_rect.x0 == path_rect.x0 && focus_rect.y0 == path_rect.y0 &&
           focus_rect.x1 == path_rect.x1 && focus_rect.y1 == path_rect.y1));
    ui::detail::HandleDiscPickerPathPad(ov, kOk);
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        CHECK(ov.boot.pending_path == ov.boot.path_input);
        ov.boot.pending_path.clear();
    }
    ui::detail::HandleDiscPickerPathPad(ov, kBack);
    CHECK(!ov.boot.IsEditingPath());
    ov.boot.path_input.clear();

    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "Could not read that disc.";
    ov.boot.attempted_path = "/games/wrong.cue";
    ov.boot.picker_focus = 3;
    ov.nav_fired = kOk;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        CHECK(ov.boot.pending_path == std::filesystem::path("/games/wrong.cue"));
        ov.boot.pending_path.clear();
    }
}

void TestDiscPickerAccessibilityAndInput()
{
    const auto temp = test_util::MakeTempDir("bof3-picker-a11y");
    Settings settings;
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ov.cfg.host.settings_file = temp / "bof3.toml";
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail = "Could not read that disc.";
    ov.boot.log_path = "/games/bof3.log";
    ov.boot.attempted_path = "/games/wrong.cue";
    Gui gui;
    const ui::Vec2 size{1280.0F, 720.0F};
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    ui::Probe probe;
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    const ui::Rect keyboard_action = ProbeRegion(probe, "picker-action-1");
    const ui::Rect accessibility_action = ProbeRegion(probe, "picker-action-6");
    CHECK((!keyboard_action.Empty() && !accessibility_action.Empty()));
    SendMouseMotion(gui.backend.get(), RectCenter(keyboard_action));
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.picker_focus == 1);
    SendMouseMotion(gui.backend.get(), RectCenter(accessibility_action));
    SendMouseClick(gui.backend.get(), RectCenter(accessibility_action));
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    CHECK(ov.boot.IsAccessibilityOpen());
    CheckAccessibilitySheetPresets(gui, ov, settings, size, ui_theme);
    probe = {};
    DrawPickerGui(gui, ov, size, ui_theme, &probe);
    VerifyStructuralProbe(gui.backend.get(), 1280, 720, probe, true, "picker after sheet");
    CheckProbeContained(probe, "boot-card", "picker after sheet");
    CheckPickerPathAndRecovery(gui, ov, size, ui_theme);
    std::filesystem::remove_all(temp);
}

void CheckPickerResponsiveSize(Gui& gui, OverlayState& ov, ui::Vec2 size, float dpi,
                               const std::string& tag, const ui::UITheme& ui_theme)
{
    const ui::UIFrame frame = ui::MakeFrame(size, dpi, {});
    gui.backend->BeginFrame(size);
    ui::Probe probe;
    const ui::Canvas canvas(gui.backend.get(), frame, &probe);
    ui::detail::DrawDiscPickerFrame(ov, canvas, &ui_theme);
    gui.backend->EndFrame();
    VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                          probe, true, tag + "picker");
    CheckProbeContained(probe, "boot-card", tag + "picker");

    ov.boot.sub_view = ui::DiscPickerSubView::Accessibility;
    ov.boot.picker_focus = 0;
    gui.backend->BeginFrame(size);
    ui::Probe sheet_probe;
    const ui::Canvas sheet_canvas(gui.backend.get(), frame, &sheet_probe);
    ui::detail::DrawDiscPickerFrame(ov, sheet_canvas, &ui_theme);
    gui.backend->EndFrame();
    VerifyStructuralProbe(gui.backend.get(), static_cast<int>(size.x), static_cast<int>(size.y),
                          sheet_probe, true, tag + "accessibility");
    CheckProbeContained(sheet_probe, "accessibility-card", tag + "accessibility");
    ov.boot.sub_view = ui::DiscPickerSubView::PathInput;
}

void TestPickerUpdateResponsiveLayout()
{
    Gui gui;
    Settings settings;
    OverlayState ov;
    ov.cfg.host.settings = &settings;
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = "Breath of Fire III";
    ov.boot.subtitle = "USA (SLUS-00422)";
    ov.boot.validation = BootValidationKind::Error;
    ov.boot.validation_heading = "Could not use that disc";
    ov.boot.validation_detail =
        "This disc is not the supported USA release (SLUS-00422): the image is missing tracks.";
    ov.boot.attempted_path = "/games/wrong.cue";
    ov.boot.log_path = "/games/bof3.log";
    PopulateStressPickerRecents(ov);
    ov.boot.sub_view = ui::DiscPickerSubView::PathInput;
    ov.boot.path_input =
        "/games/backups/Breath of Fire III (USA)/Breath of Fire III (USA) - long path.cue";
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    const std::array<std::pair<const char*, ui::Vec2>, 5> sizes = {{
        {"640x360", {640.0F, 360.0F}},
        {"1280x720", {1280.0F, 720.0F}},
        {"1280x800", {1280.0F, 800.0F}},
        {"1920x1080", {1920.0F, 1080.0F}},
        {"2560x1440", {2560.0F, 1440.0F}},
    }};
    for (const auto& [name, size] : sizes)
    {
        for (const bool game_theme : {false, true})
        {
            const ui::UITheme ui_theme =
                game_theme ? ui::MakeGameTheme(&ov.skin_atlas) : ui::MakeNeutralTheme();
            for (const float dpi : {1.0F, 1.5F, 2.0F})
            {
                const std::string tag = std::string(name) + "@" + std::to_string(dpi) +
                                        (game_theme ? " game " : " neutral ");
                CheckPickerResponsiveSize(gui, ov, size, dpi, tag, ui_theme);
            }
        }
    }
    ov.skin_atlas.Release(gui.backend.get());
}

} // namespace runtime::test
