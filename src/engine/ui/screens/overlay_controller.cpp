#include "engine/core/math/math.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/video/video.h"
#include "engine/runtime/machine.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/menu_contracts.h"
#include "engine/ui/provider/game_ui_texture_bridge.h"
#include "engine/ui/provider/overlay_provider.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/pocket_guide.h"
#include "engine/ui/screens/text_layer.h"
#include "engine/ui/screens/update_prompt.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/ui_skin.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace ui
{
using namespace runtime;

namespace detail
{
void ReleaseModStoreView(const OverlayState& ov) noexcept;
}

OverlayState::OverlayState()
    : pocket_guide(std::make_unique<PocketGuideState>()),
      update_prompt(std::make_unique<detail::UpdatePromptState>())
{
}

OverlayState::~OverlayState()
{
    if (rml_overlay_host)
    {
        rml_overlay_host->Shutdown();
    }
    if (rml_texture_bridge)
    {
        rml_texture_bridge->SetBakedSkin(nullptr);
    }
    rml_bound_skin = nullptr;
    rml_settings_loaded = false;
    detail::ReleaseModStoreView(*this);
}

void SyncRestoredRng(runtime::Machine& machine, Settings* settings, bool vanilla)
{
    if (vanilla)
    {
        machine.SetRngMode(runtime::RngMode::Original);
    }
    if (settings)
    {
        settings->rng_mode = machine.GetRngMode();
    }
}

namespace
{
constexpr unsigned kUncappedFastForwardSubsteps = 4U;

void SyncDevRoomRequests(OverlayState& ov)
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->dev_room.set_enabled != nullptr &&
        ov.cfg.host.settings != nullptr)
    {
        ov.cfg.host.game->dev_room.set_enabled(ov.cfg.host.settings->developer_mode &&
                                               !ui::detail::AssistsLocked(ov));
    }
    if ((ov.mode != OverlayMode::Hidden && ov.mode != OverlayMode::MainMenu) ||
        ov.cfg.host.game == nullptr || ov.cfg.host.game->dev_room.take_open_request == nullptr)
    {
        return;
    }
    const int requested_room = ov.cfg.host.game->dev_room.take_open_request();
    const int requested_tab = ov.cfg.host.game->dev_room.take_open_tab_request != nullptr
                                  ? ov.cfg.host.game->dev_room.take_open_tab_request()
                                  : -1;
    if (requested_room >= 0)
    {
        ui::detail::OpenDevRoom(ov, requested_room, requested_tab);
    }
}
} // namespace

OverlayController::OverlayController() : m_state(std::make_unique<OverlayState>()) {}

OverlayController::~OverlayController()
{
    Close();
}

void OverlayController::Install(const OverlayConfig& config)
{
    Close();
    if (!m_state)
    {
        m_state = std::make_unique<OverlayState>();
    }
    OverlayState& ov = *m_state;
    ov.cfg = config;
    ov.localization = {};
    if (config.host.localization != nullptr)
    {
        ov.localization.BindLayers(config.host.localization->Layers());
    }
    if (!config.host.vanilla && !config.host.settings_file.empty())
    {
        ov.localization.LoadFromDirectory(config.host.settings_file.parent_path());
    }
    ov.pending_screenshot = false;
    ov.pending_open_menu = config.host.open_menu;
    ov.backend_phase = OverlayBackendPhase::InstalledPendingGpu;
    ov.mode = OverlayMode::Hidden;
    ov.title_settings = {};
    ov.nav_sampler.Reset();
    ov.nav = {};
    ov.nav_fired = 0;
    ov.menu = ui::MenuState{};
    ov.menu.ClearHistory();
    ov.active_slot = 1;
    ov.menu_alpha = 0.0F;
    ov.ui_anim_sec = 0.0F;
    ov.skin_idle_sec = 0.0F;
    ov.localization_poll_sec = 0.0F;
    ov.intro_fade_elapsed_sec = 0.0F;
    ov.intro_fade_active = !config.host.offscreen && config.host.settings != nullptr &&
                           config.host.settings->intro_fade;
    ov.previous_message_speed = 1;
    ov.fast_forward_toggled = false;
    ov.fast_forward_active = false;
    ov.fast_forward_suppress_hold = false;
    ov.bindings =
        config.host.input != nullptr ? config.host.input->CurrentBindings() : DefaultKeybindings();
    ov.metrics.tracker = ui::detail::LiveMetricsTracker(ov);

    ov.dynamic_choices.Clear();
    ui::detail::RegisterOverlayDynamicChoices(ov.dynamic_choices);
    m_bridge = ui::detail::InstallOverlayBridge(ov);
    ui::detail::ApplyOverlayRuntimeSettings(ov);
}

void OverlayController::Close()
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    OverlayState& ov = *m_state;
    if (ov.text_layer && ov.cfg.host.game != nullptr && ov.cfg.host.game->connect_text != nullptr)
    {
        ov.cfg.host.game->connect_text(nullptr, {}, nullptr);
    }
    ov.text_layer.reset();
    ov.text_revision = 0;
    ov.slot_operation.reset();
    ov.card_save = {};
    ui::detail::FinishLivePreview(ov, false);
    ov.pocket_guide->FlushBookmarks();
    ui::detail::FlushPendingSettingsSave(ov, true, 0U);
    ui::detail::UninstallOverlayBridge(m_bridge);
    ui::detail::ReleaseGPUResources(ov);
    ov.rewind_cancel.reset();
    ov.last_rewind_sites.reset();
    ov.backend_phase = OverlayBackendPhase::Uninstalled;
}

bool OverlayController::IsInstalled() const noexcept
{
    return m_state && m_state->IsInstalled();
}

bool OverlayController::IsPaused() const
{
    return m_state && ui::detail::OverlayIsPaused(*m_state);
}

unsigned OverlayController::FastForwardSteps() const
{
    if (!m_state || !m_state->IsInstalled() || !m_state->fast_forward_active ||
        m_state->cfg.host.settings == nullptr || IsPaused())
    {
        return 1U;
    }
    if (m_state->cfg.host.settings->fast_forward_speed == kUncappedFastForwardSpeed)
    {
        return kUncappedFastForwardSubsteps;
    }
    return core::math::Clamp(m_state->cfg.host.settings->fast_forward_speed, kMinFastForwardSpeed,
                             kMaxFastForwardSpeed);
}

bool OverlayController::IsUncappedFastForward() const
{
    return m_state && m_state->IsInstalled() && m_state->fast_forward_active &&
           m_state->cfg.host.settings != nullptr && !IsPaused() &&
           m_state->cfg.host.settings->fast_forward_speed == kUncappedFastForwardSpeed;
}

void OverlayController::ShowMessage(std::string_view message)
{
    if (m_state && m_state->IsInstalled())
    {
        ui::detail::PushToast(*m_state, std::string(message));
    }
}

void OverlayController::ShowToast(std::string_view message, std::string_view style)
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    constexpr ui::Color4 kWarnColor{0.898F, 0.753F, 0.482F, 1.0F},
        kSuccessColor{0.596F, 0.765F, 0.475F, 1.0F};
    const auto& theme = ui::detail::ActiveTheme(*m_state);
    const ui::Color4 accent = (style == "danger" || style == "error")   ? theme.danger
                              : (style == "warn" || style == "warning") ? kWarnColor
                              : (style == "success")                    ? kSuccessColor
                                                                        : theme.accent;
    ui::detail::PushToast(*m_state, std::string(message), accent);
}

void OverlayController::PlayCue(std::string_view cue)
{
    if (!m_state || !m_state->IsInstalled() || m_state->cfg.host.vanilla ||
        m_state->cfg.host.offscreen || m_state->cfg.host.audio == nullptr)
    {
        return;
    }
    OverlayState& ov = *m_state;
    const Settings* st = ov.cfg.host.settings;
    if (st != nullptr && (st->muted || st->mute_output))
    {
        return;
    }

    constexpr std::array<std::pair<std::string_view, runtime::SkinSfxID>, 3> kCues = {{
        {"confirm", runtime::SkinSfxID::Confirm},
        {"cancel", runtime::SkinSfxID::Cancel},
        {"move", runtime::SkinSfxID::Move},
    }};
    for (const auto& [name, id] : kCues)
    {
        if (name != cue)
        {
            continue;
        }
        if (ui::detail::EnsureOverlayBackend(ov))
        {
            ui::detail::EnsureSkinAtlasLoaded(ov);
            ui::detail::PlayUISfx(ov, id);
        }
        return;
    }
}

void OverlayController::StepPaused()
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    OverlayState& ov = *m_state;
    ui::detail::PollModStore(ov);
    const RouterOutput router =
        ov.cfg.host.input != nullptr ? ov.cfg.host.input->PollRouter() : RouterOutput{};
    ui::detail::HandleOverlayHotkeys(ov, router);
    ui::detail::UpdateFastForwardAndRadial(ov, router);
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        ui::detail::DoScreenshot(ov);
    }
    if (ui::detail::OverlayIsPaused(ov))
    {
        platform::gfx::PresentPausedFrame();
    }
    (void)ProcessPendingSaveState();
}

bool OverlayController::ProcessPendingSaveState()
{
    return m_state && m_state->IsInstalled() && m_state->slot_operation &&
           ui::detail::ProcessPendingSlot(*m_state, platform::HostOs().TicksNs());
}

void OverlayController::StepPendingCardSave()
{
    if (m_state && m_state->IsInstalled() && m_state->card_save.phase != CardSavePhase::Idle)
    {
        ui::detail::StepPendingCardSave(*m_state);
    }
}

bool OverlayController::ApplyCardSavePadOverride(std::uint16_t& pad_port1) noexcept
{
    return m_state && m_state->IsInstalled() && ui::detail::ApplyCardSavePad(*m_state, pad_port1);
}

void OverlayController::PollFastForward(const RouterOutput& router)
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    ui::detail::UpdateFastForward(*m_state, router);
}

void OverlayController::AfterVBlank(const RouterOutput& router, bool presented,
                                    const FrameSample& sample, bool allow_rewind_capture,
                                    FastForwardPoll ff_poll)
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    OverlayState& ov = *m_state;
    ov.last_game_pad = router.game_pad;
    ui::detail::PollModStore(ov);
    ui::detail::PollUpdatePrompt(ov);
    ui::detail::HandleOverlayHotkeys(ov, router);
    SyncDevRoomRequests(ov);
    if (ff_poll == FastForwardPoll::AlreadyPolled)
    {
        ui::detail::UpdateRadial(ov, router);
    }
    else
    {
        ui::detail::UpdateFastForwardAndRadial(ov, router);
    }
    if (ov.pending_screenshot)
    {
        ov.pending_screenshot = false;
        ui::detail::DoScreenshot(ov);
    }
    if (sample.presented)
    {
        if (MetricsTracker* tracker = ui::detail::LiveMetricsTracker(ov); tracker != nullptr)
        {
            tracker->PushSample(sample);
        }
    }
    if (presented && allow_rewind_capture)
    {
        ui::detail::MaybeCaptureRewindSnapshot(ov);
    }
}

void OverlayController::ResetRewindHistory(std::uint64_t current_vsync)
{
    if (m_state && m_state->IsInstalled())
    {
        ui::detail::ClearRewindHistory(*m_state, current_vsync);
    }
}

UIHotReloadSnapshot OverlayController::CaptureHotReloadState() const noexcept
{
    if (!m_state)
    {
        return {};
    }
    const ui::PageFrame& f = m_state->menu.CurrentFrame();
    UIHotReloadSnapshot snap{
        .menu_open = m_state->mode == OverlayMode::MainMenu,
        .console_open = m_state->mode == OverlayMode::Console,
        .ff_steps = FastForwardSteps(),
        .ff_uncapped = IsUncappedFastForward(),
        .active_tab = m_state->menu.tab_id,
        .active_page = f.page_id,
        .scroll = f.scroll,
        .focus_index = f.focus_index,
        .focus_key = f.focus_key,
        .search_query = f.search_query,
    };
    for (const OsdToast& t : m_state->toasts)
    {
        snap.toasts.emplace_back(t.text, "info");
    }
    return snap;
}

void OverlayController::RestoreHotReloadState(const UIHotReloadSnapshot& state) noexcept
{
    if (!m_state)
    {
        return;
    }
    if (state.menu_open || state.console_open)
    {
        ui::detail::SetMode(*m_state,
                            state.menu_open ? OverlayMode::MainMenu : OverlayMode::Console);
    }
    if (!state.active_tab.empty())
    {
        m_state->menu.SetTab(state.active_tab, state.active_page);
    }
    ui::PageFrame& frame = m_state->menu.CurrentFrame();
    if (!state.active_page.empty())
    {
        frame.page_id = state.active_page;
    }
    frame.scroll = state.scroll;
    frame.focus_index = state.focus_index;
    frame.focus_key = state.focus_key;
    frame.search_query = state.search_query;
    for (const auto& [text, style] : state.toasts)
    {
        ShowToast(text, style);
    }
    const bool has_ff = state.ff_uncapped || state.ff_steps > 1U;
    m_state->fast_forward_toggled = m_state->fast_forward_active = has_ff;
    m_state->fast_forward_suppress_hold = false;
}

} // namespace ui
