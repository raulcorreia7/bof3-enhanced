#include "ui/screens/overlay.h"

#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/precision.h"
#include "console/kernel/vsync.h"
#include "console/spu/audio.h"

#include "api/runtime/dev_room.h"
#include "base/log/sys_stats.h"
#include "base/log/trace.h"
#include "base/math/geometry.h"
#include "base/math/math.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feature_flags.h"
#include "engine/hud_layout.h"
#include "engine/input/actions.h"
#include "engine/settings/options.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "platform/api/events.h"
#include "platform/api/host_os.h"
#include "platform/api/host_video.h"
#include "platform/audio/audio_out.h"
#include "platform/input/touch_pad.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/machine.h"
#include "runtime/scaling_math.h"
#include "runtime/ui_skin.h"
#include "ui/menu/menu_contracts.h"
#include "ui/screens/internal.h"
#include "ui/screens/settings_internal.h"
#include "ui/screens/text_layer.h"
#include "ui/screens/widescreen_gap.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/prompts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

OverlayState::OverlayState() = default;
OverlayState::~OverlayState() = default;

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
constexpr float kGameWindowStepSpeedPerSec = 12.0F;
constexpr float kToastDurationSec = 2.55F;
constexpr std::size_t kMaxToasts = 3U;
constexpr unsigned kUncappedFastForwardSubsteps = 4U;
constexpr float kBytesPerMb = 1024.0F * 1024.0F;
constexpr float kDefaultFrameDtSec = 1.0F / 60.0F;
constexpr float kMaxFrameDtSec = 0.1F;
constexpr float kNsToSec = 1.0e-9F;
constexpr std::uint64_t kSettingsDebounceNs = 300000000ULL;
constexpr std::uint64_t kMetricsRefreshNs = 250000000ULL;
constexpr float kIntroHoldSec = 0.25F;
constexpr float kIntroFadeSec = 0.40F;

void FlushPendingSettingsSave(OverlayState& ov, bool force, std::uint64_t now_ns)
{
    if (!ov.settings_save_deadline_ns || ov.cfg.host.settings == nullptr)
    {
        return;
    }
    if (!force && now_ns < *ov.settings_save_deadline_ns)
    {
        return;
    }
    ov.settings_save_deadline_ns.reset();
    (void)SaveSettings(ov.cfg.host.settings_file, *ov.cfg.host.settings,
                       ov.cfg.host.launch_overrides);
}

std::string_view CurrentActiveOverlayName(const OverlayState& ov)
{
    if (ov.cfg.host.machine == nullptr)
    {
        return {};
    }
    const auto installed = ov.cfg.host.machine->Images().Installed();
    return (!installed.empty() && installed.back()->name != nullptr) ? installed.back()->name
                                                                     : std::string_view{};
}

MetricsTracker* LiveMetricsTracker(const OverlayState& ov)
{
    return ov.cfg.host.metrics ? ov.cfg.host.metrics() : nullptr;
}

void UpdateWarnings(OverlayState& ov, std::uint64_t now_ns)
{
    constexpr std::uint64_t kXrunHoldNs = 5000000000ULL;
    constexpr int kSpikesToWarn = 3;
    constexpr std::size_t kWindow = 120U;
    constexpr float kRewindWarnThreshold = 0.98F;
    RuntimeMetrics& m = ov.metrics;
    const std::uint32_t xruns = m.audio.underruns + m.audio.overflows;
    if (xruns > ov.last_xruns)
    {
        ov.xrun_until_ns = now_ns + kXrunHoldNs;
    }
    ov.last_xruns = xruns;
    m.warn_audio = now_ns < ov.xrun_until_ns;
    const float spike_ms = m.TargetFrameMs() * kFrameSpikeFactor;
    int spikes = 0;
    if (m.tracker != nullptr)
    {
        const std::size_t n = m.tracker->Count();
        for (std::size_t i = n > kWindow ? n - kWindow : 0U; i < n; ++i)
        {
            spikes += m.tracker->SampleAt(i).total_ms > spike_ms ? 1 : 0;
        }
    }
    m.warn_frames = spikes >= kSpikesToWarn;
    m.warn_rewind = ov.cfg.host.settings != nullptr && ov.cfg.host.settings->rewind_enabled &&
                    m.rewind_budget_mb > 0.0F &&
                    m.rewind_used_mb >= m.rewind_budget_mb * kRewindWarnThreshold;
}

void RefreshRewindMetrics(OverlayState& ov) noexcept
{
    const runtime::RewindBuffer* rewind = ui::detail::ActiveRewind(ov);
    if (rewind == nullptr)
    {
        ov.metrics.rewind_budget_mb = 0.0F;
        ov.metrics.rewind_used_mb = 0.0F;
        ov.metrics.rewind_frames = 0U;
        ov.metrics.rewind_seconds = 0.0F;
        return;
    }
    const runtime::RewindStats stats = rewind->SnapshotStatsNonBlocking();
    ov.metrics.rewind_budget_mb = static_cast<float>(rewind->MemoryBudgetBytes()) / kBytesPerMb;
    ov.metrics.rewind_used_mb = static_cast<float>(stats.memory_bytes) / kBytesPerMb;
    ov.metrics.rewind_frames = stats.frame_count;
    if (stats.frame_count == 0U)
    {
        ov.metrics.rewind_seconds = 0.0F;
    }
    else if (stats.frame_count == 1U)
    {
        ov.metrics.rewind_seconds =
            ov.cfg.host.machine != nullptr
                ? ui::detail::VBlankSpanSeconds(
                      stats.oldest_vsync,
                      std::max(stats.oldest_vsync, ov.cfg.host.machine->VSync()))
                : 0.0F;
    }
    else
    {
        ov.metrics.rewind_seconds =
            ui::detail::VBlankSpanSeconds(stats.oldest_vsync, stats.newest_vsync);
    }
}

void RefreshLiveMetrics(OverlayState& ov, std::uint64_t now_ns)
{
    ov.metrics.tracker = LiveMetricsTracker(ov);
    const bool visible = ov.cfg.host.settings != nullptr &&
                         ov.cfg.host.settings->metrics_hud_mode > 0 &&
                         ov.mode != OverlayMode::MainMenu && ov.mode != OverlayMode::Radial;
    if (!visible || (ov.last_metrics_refresh_ns != 0U &&
                     (now_ns - ov.last_metrics_refresh_ns) < kMetricsRefreshNs))
    {
        return;
    }
    ov.last_metrics_refresh_ns = now_ns;
    const platform::gfx::VideoStats vs = platform::gfx::GetVideoStats();
    const platform::gfx::DisplayViewport vp = platform::gfx::GetDisplayViewport();
    const core::ProcessSystemStats sys = core::SampleProcessSystemStats();
    RuntimeMetrics& m = ov.metrics;
    m.audio = ov.cfg.host.audio != nullptr ? ov.cfg.host.audio->Stats() : psx::AudioStats{};
    m.internal_res = vs.internal_res;
    m.display_w = static_cast<std::uint32_t>(std::max(1, vp.disp_w));
    m.display_h = static_cast<std::uint32_t>(std::max(1, vp.disp_h));
    m.gpu_batches = vs.gpu_batches;
    m.gpu_triangles = vs.gpu_triangles;
    m.gpu_hazard_flushes = vs.gpu_hazard_flushes;
    m.driver_vsync = vs.driver_vsync;
    m.is_pal = psx::IsPalVideoMode();
    m.ram_used_mb = static_cast<float>(sys.rss_bytes) / kBytesPerMb;
    m.vram_used_mb = static_cast<float>(vs.vram_used_bytes) / kBytesPerMb;
    m.process_cpu_pct = sys.cpu_usage_pct;
    m.cpu_valid = sys.cpu_valid;
    m.gpu_busy = ov.cfg.host.settings->metrics_hud_mode > kMetricsHUDSimple
                     ? platform::gfx::SampleGPUBusy()
                     : std::nullopt;
    m.cd_cache_hit_pct = ov.cfg.host.disc != nullptr
                             ? static_cast<float>(ov.cfg.host.disc->CacheStats().HitRatePct())
                             : 0.0F;
    m.input_gamepad = ov.last_input_gamepad;
    m.connected_gamepads =
        ov.cfg.host.input != nullptr ? ov.cfg.host.input->ConnectedGamepadCount() : 0;
    m.gamepad_poll_us =
        ov.cfg.host.input != nullptr ? ov.cfg.host.input->LastGamepadPollUs() : 0.0F;
    if (MetricsTracker* tracker = LiveMetricsTracker(ov); tracker != nullptr)
    {
        tracker->SetInputPollUs(m.gamepad_poll_us);
        tracker->SetActiveOverlay(CurrentActiveOverlayName(ov));
        m.summary = tracker->ComputeSummary();
    }
    RefreshRewindMetrics(ov);
    UpdateWarnings(ov, now_ns);
}

const platform::input::TouchPadController* ActiveTouchPad(const OverlayState& ov) noexcept
{
    if (ov.mode != OverlayMode::Hidden || ov.update_prompt.IsVisible())
    {
        return nullptr;
    }
    return ov.cfg.host.input != nullptr ? ov.cfg.host.input->TouchPad() : nullptr;
}

bool ReadDevRoomHUD(const OverlayState& ov, runtime::DevRoomHUDSnapshot& out) noexcept
{
    out = runtime::DevRoomHUDSnapshot{};
    if (ov.mode != OverlayMode::Hidden || ov.cfg.host.game == nullptr ||
        ov.cfg.host.game->dev_room.hud_snapshot == nullptr)
    {
        return false;
    }
    return ov.cfg.host.game->dev_room.hud_snapshot(out) && out.in_dev_room;
}

bool NeedsOverlayUI(const OverlayState& ov) noexcept
{
    if (ov.cfg.mods.script_hud_visible && ov.cfg.mods.script_hud_visible())
    {
        return true;
    }
    if (runtime::DevRoomHUDSnapshot snap{}; ReadDevRoomHUD(ov, snap))
    {
        return true;
    }
    const OverlayScreenState screen = ui::detail::ResolveOverlayScreenState(ov);
    if (screen != OverlayScreenState::Playing || !ov.cfg.host.initial_surface.empty() ||
        !ov.toasts.empty() || ov.intro_fade_active || !ov.card_save.status_label.empty() ||
        ov.dev_hud.profiler_visible || ov.dev_hud.inspector_visible ||
        ui::detail::ReadTitleMenu(ov).opacity > 0.0F)
    {
        return true;
    }
    const Settings* st = ov.cfg.host.settings;
    return ActiveTouchPad(ov) != nullptr ||
           (st != nullptr &&
            (st->metrics_hud_mode > 0 || st->input_display || st->info_panel ||
             (!ui::detail::AssistsLocked(ov) && st->cheats.desert_compass) || st->flash_reduction));
}

platform::TextureFormat QuerySwapchainFormat(const OverlayState& ov) noexcept
{
    if (!ov.device || !ov.window)
    {
        return platform::kTextureFormatInvalid;
    }
    return platform::HostOs().SwapchainTextureFormat(ov.device, ov.window);
}

bool EnsureOverlayBackend(OverlayState& ov)
{
    if (ov.IsGpuReady())
    {
        return true;
    }
    if (!ov.device)
    {
        return false;
    }
    if (const auto fmt = QuerySwapchainFormat(ov); fmt != platform::kTextureFormatInvalid)
    {
        ov.target_format = fmt;
    }
    ov.backend = std::make_unique<ui::Backend>(&ov.localization);
    ov.active_backend = ov.backend.get();
    if (ov.backend && ov.backend->InitGPU(ov.window, ov.device, ov.target_format))
    {
        ov.backend_phase = OverlayBackendPhase::Ready;
        ui::detail::RefreshSlotSummaries(ov);
        return true;
    }
    ov.backend.reset();
    ov.active_backend = nullptr;
    return false;
}

void RefreshText(OverlayState& ov)
{
    const auto* game = ov.cfg.host.game;
    if (game == nullptr || game->connect_text == nullptr || ov.cfg.host.vanilla ||
        ov.cfg.host.disc == nullptr)
    {
        return;
    }
    const auto revision = ov.localization.FontRevision();
    if (ov.text_layer && ov.text_revision == revision)
    {
        return;
    }
    if (!ov.text_layer)
    {
        ov.text_layer = std::make_unique<TextLayer>(ov);
    }
    if (game->has_text != nullptr && game->has_text(*ov.text_layer) && !EnsureOverlayBackend(ov))
    {
        return;
    }
    ov.text_revision = revision;
    game->connect_text(ov.cfg.host.disc, game->catalog, ov.text_layer.get());
}

void OnGPUInit(OverlayState& ov, platform::WindowHandle window, platform::GpuDeviceHandle device)
{
    if (!device)
    {
        return;
    }
    ov.window = window;
    ov.device = device;
    ov.target_format = QuerySwapchainFormat(ov);
    if (window && ov.cfg.host.settings != nullptr && ov.cfg.host.settings->window_width > 0U &&
        ov.cfg.host.settings->window_height > 0U && !platform::IsFullscreen())
    {
        platform::HostOs().SetWindowSize(window,
                                         static_cast<int>(ov.cfg.host.settings->window_width),
                                         static_cast<int>(ov.cfg.host.settings->window_height));
    }
    ui::detail::ApplyOverlayRuntimeSettings(ov);
}

void HandleWindowFocusOrScale(OverlayState& ov, const platform::HostEvent& event)
{
    if (event.type == platform::HostEventType::WindowFocusLost)
    {
        ov.window_focused = false;
        ov.focus_paused =
            ov.cfg.host.settings != nullptr && ov.cfg.host.settings->pause_on_focus_loss;
        ui::detail::SyncEffectiveAudio(ov);
    }
    else if (event.type == platform::HostEventType::WindowFocusGained)
    {
        ov.window_focused = true;
        ov.focus_paused = false;
        ui::detail::SyncEffectiveAudio(ov);
    }
    else if (event.type == platform::HostEventType::WindowResized &&
             ov.cfg.host.settings != nullptr && !platform::IsFullscreen() && event.data1 > 0 &&
             event.data2 > 0)
    {
        ov.cfg.host.settings->window_width = static_cast<unsigned>(event.data1);
        ov.cfg.host.settings->window_height = static_cast<unsigned>(event.data2);
        ui::detail::SaveCurrentSettings(ov);
    }
}

bool IsInteractiveInputEvent(platform::HostEventType type) noexcept
{
    return type == platform::HostEventType::KeyDown || type == platform::HostEventType::KeyUp ||
           type == platform::HostEventType::TextInput ||
           type == platform::HostEventType::GamepadButtonDown ||
           type == platform::HostEventType::GamepadButtonUp ||
           type == platform::HostEventType::GamepadAxisMotion;
}

bool HandleDevOverlayToggleKey(OverlayState& ov, const platform::HostEvent& event,
                               platform::KeyCode key, OverlayMode target_mode,
                               void (*open_fn)(OverlayState&))
{
    if (event.type != platform::HostEventType::KeyDown || event.key.repeat ||
        event.key.key != key || ov.cfg.host.settings == nullptr ||
        !ov.cfg.host.settings->developer_mode)
    {
        return false;
    }
    if (ov.mode == target_mode)
    {
        ui::detail::CloseAllMenus(ov);
    }
    else if (ov.mode == OverlayMode::Hidden || ov.mode == OverlayMode::MainMenu)
    {
        open_fn(ov);
    }
    return true;
}

bool HandleDevRoomQuickJumpKey(OverlayState& ov, const platform::HostEvent& event)
{
    if (event.type != platform::HostEventType::KeyDown || event.key.repeat ||
        ov.mode != OverlayMode::Hidden || ov.cfg.host.game == nullptr ||
        ov.cfg.host.settings == nullptr || !ov.cfg.host.settings->developer_mode)
    {
        return false;
    }
    if (platform::HasKeyMod(event.key.mod, platform::KeyMod::Ctrl) ||
        platform::HasKeyMod(event.key.mod, platform::KeyMod::Alt) ||
        platform::HasKeyMod(event.key.mod, platform::KeyMod::Gui))
    {
        return false;
    }
    runtime::DevRoomHUDSnapshot snap{};
    if (!ReadDevRoomHUD(ov, snap))
    {
        return false;
    }
    const runtime::DevRoom& svc = ov.cfg.host.game->dev_room;
    if (event.key.key == platform::KeyCode::R && svc.exit_world_room != nullptr)
    {
        (void)svc.exit_world_room();
        return true;
    }
    if (event.key.raw_key >= static_cast<std::uint32_t>('1') &&
        event.key.raw_key <= static_cast<std::uint32_t>('9') && svc.hall_station != nullptr &&
        svc.warp_area_at != nullptr && svc.diagnostics != nullptr)
    {
        const int idx = static_cast<int>(event.key.raw_key - static_cast<std::uint32_t>('1'));
        runtime::DevRoomWorldStation st{};
        runtime::DevRoomDiagnostics diag{};
        if (svc.hall_station(idx, st) && svc.diagnostics(diag))
        {
            (void)svc.warp_area_at(diag.area, st.x, st.y + 1);
            return true;
        }
    }
    return false;
}

bool HandleDevHUDToggleKey(OverlayState& ov, const platform::HostEvent& event)
{
    if (event.type != platform::HostEventType::KeyDown || event.key.repeat ||
        ov.cfg.host.settings == nullptr || !ov.cfg.host.settings->developer_mode)
    {
        return false;
    }
    if (event.key.key == platform::KeyCode::F10)
    {
        ov.dev_hud.profiler_visible = !ov.dev_hud.profiler_visible;
        return true;
    }
    if (event.key.key == platform::KeyCode::F11)
    {
        ov.dev_hud.inspector_visible = !ov.dev_hud.inspector_visible;
        return true;
    }
    return false;
}

void UpdateLastInputDevice(OverlayState& ov, const platform::HostEvent& event) noexcept
{
    constexpr int kAxisThreshold =
        static_cast<int>(platform::kJoystickAxisMax * ui::kUIStickReleaseDeadzone);
    const auto type = event.type;
    if (type == platform::HostEventType::GamepadButtonDown ||
        (type == platform::HostEventType::GamepadAxisMotion &&
         std::abs(event.gamepad.value) > kAxisThreshold))
    {
        ov.last_input_gamepad = true;
    }
    else if (type == platform::HostEventType::KeyDown ||
             type == platform::HostEventType::MouseButtonDown)
    {
        ov.last_input_gamepad = false;
    }
}

bool IsModifierScancode(platform::ScanCode sc)
{
    return sc == platform::ScanCode::LeftCtrl || sc == platform::ScanCode::RightCtrl ||
           sc == platform::ScanCode::LeftAlt || sc == platform::ScanCode::RightAlt ||
           sc == platform::ScanCode::LeftShift || sc == platform::ScanCode::RightShift ||
           sc == platform::ScanCode::LeftGui || sc == platform::ScanCode::RightGui;
}

std::string FormatKeyChord(const platform::KeyEventData& key)
{
    std::string out;
    if (platform::HasKeyMod(key.mod, platform::KeyMod::Ctrl))
    {
        out += "Ctrl+";
    }
    if (platform::HasKeyMod(key.mod, platform::KeyMod::Alt))
    {
        out += "Alt+";
    }
    if (platform::HasKeyMod(key.mod, platform::KeyMod::Shift))
    {
        out += "Shift+";
    }
    const std::string name = platform::HostOs().ScanCodeName(key.raw_scancode);
    if (name.empty())
    {
        return {};
    }
    out += name;
    return out;
}

void OnSDLEvent(OverlayState& ov, const platform::HostEvent& event)
{
    HandleWindowFocusOrScale(ov, event);
    UpdateLastInputDevice(ov, event);
    if (ov.boot_phase != BootPhase::Running)
    {
        ui::detail::HandleBootSDLEvent(ov, event);
        return;
    }
    if (ov.rebind.active)
    {
        if (event.type == platform::HostEventType::KeyDown &&
            ov.rebind.HandleKeyDown(ui::detail::ToRebindKey(event.key), ov.bindings))
        {
            ui::detail::SaveCurrentKeybindings(ov);
        }
        return;
    }
    if (ui::detail::HandleUpdatePromptEvent(ov, event))
    {
        return;
    }
    if (HandleDevOverlayToggleKey(ov, event, platform::KeyCode::Grave, OverlayMode::Console,
                                  &ui::detail::OpenConsole) ||
        HandleDevOverlayToggleKey(ov, event, platform::KeyCode::F9, OverlayMode::DevRoom,
                                  [](OverlayState& s) { ui::detail::OpenDevRoom(s); }) ||
        HandleDevHUDToggleKey(ov, event) || ui::detail::HandleDevRoomNpcDialogEvent(ov, event) ||
        HandleDevRoomQuickJumpKey(ov, event) ||
        event.type == platform::HostEventType::GamepadAdded ||
        event.type == platform::HostEventType::GamepadRemoved)
    {
        return;
    }
    if (ov.IsGpuReady() && ov.active_backend != nullptr &&
        (!IsInteractiveInputEvent(event.type) || event.type == platform::HostEventType::KeyUp ||
         event.type == platform::HostEventType::MouseButtonUp ||
         ui::detail::IsInteractiveMode(ov.mode)))
    {
        ov.active_backend->ProcessEvent(event);
    }
}

void TickTimersAndToasts(OverlayState& ov, float dt_sec)
{
    ov.ui_anim_sec += dt_sec;
    const float target = ov.mode == OverlayMode::MainMenu ? 1.0F : 0.0F;
    const float step = kGameWindowStepSpeedPerSec * dt_sec;
    ov.menu_alpha = core::MoveTowards(ov.menu_alpha, target, step);
    if (ov.intro_fade_active)
    {
        ov.intro_fade_elapsed_sec += dt_sec;
        ov.intro_fade_active = ov.intro_fade_elapsed_sec < (kIntroHoldSec + kIntroFadeSec);
    }
    for (OsdToast& toast : ov.toasts)
    {
        toast.remaining_sec -= dt_sec;
    }
    std::erase_if(ov.toasts, [](const OsdToast& t) { return t.remaining_sec <= 0.0F; });
    ov.dragon_tier_pulse_sec = std::max(0.0F, ov.dragon_tier_pulse_sec - dt_sec);
    ui::detail::TickSkinIdleEviction(ov, dt_sec);
    if (!ov.cfg.host.vanilla && ov.cfg.host.settings != nullptr &&
        ov.cfg.host.settings->developer_mode)
    {
        constexpr float kLocalizationPollIntervalSec = 0.5F;
        ov.localization_poll_sec += dt_sec;
        if (ov.localization_poll_sec >= kLocalizationPollIntervalSec)
        {
            ov.localization_poll_sec = 0.0F;
            const bool local_changed = ov.localization.PollDirectoryReload();
            const bool lang_changed = ov.localization.PollLanguageTablesReload();
            if (local_changed || lang_changed)
            {
                RefreshText(ov);
            }
        }
    }
}

void DrawIntroFade(const OverlayState& ov)
{
    if (!ov.intro_fade_active || ov.active_backend == nullptr)
    {
        return;
    }
    float alpha = 1.0F;
    if (ov.intro_fade_elapsed_sec > kIntroHoldSec)
    {
        const float t =
            core::Clamp((ov.intro_fade_elapsed_sec - kIntroHoldSec) / kIntroFadeSec, 0.0F, 1.0F);
        alpha = (1.0F - t) * (1.0F - t);
    }
    const ui::Canvas c(ov.active_backend, ui::detail::CurrentFrame(ov));
    c.Fill(c.Frame().Window(), ui::Color(ui::Color4(0.0F, 0.0F, 0.0F, alpha)));
}

void DrawFlashDamp(const OverlayState& ov, const ui::UIFrame& frame, const Settings* st)
{
    if (st == nullptr || !st->flash_reduction)
    {
        return;
    }
    const float flash_damp = platform::gfx::GetFlashDampAlpha();
    if (flash_damp <= 0.0F)
    {
        return;
    }
    constexpr float kFlashDampScale = 0.55F;
    const platform::gfx::DisplayViewport vp = platform::gfx::GetDisplayViewport();
    const ui::Canvas bg(ov.active_backend, frame, nullptr, ui::Layer::Background);
    bg.Fill(ui::Rect{static_cast<float>(vp.x), static_cast<float>(vp.y),
                     static_cast<float>(vp.x + vp.w), static_cast<float>(vp.y + vp.h)},
            ui::Color(ui::Color4(0.0F, 0.0F, 0.0F,
                                 core::Clamp(flash_damp * kFlashDampScale, 0.0F, 1.0F))));
}

int ReadEffectiveDragonTier(const OverlayState& ov, const Settings* st) noexcept
{
    if (st == nullptr || ui::detail::AssistsLocked(ov))
    {
        return 0;
    }
    const auto* game = ov.cfg.host.game;
    if (game != nullptr && game->gameplay.read_effective_dragon_tier != nullptr)
    {
        return game->gameplay.read_effective_dragon_tier();
    }
    return st->cheats.world_tier;
}

bool HasActiveHUD(const OverlayState& ov, const Settings* st) noexcept
{
    const bool covered = ov.mode == OverlayMode::MainMenu || ov.mode == OverlayMode::Radial ||
                         ov.mode == OverlayMode::Console || ov.mode == OverlayMode::PocketGuide ||
                         ov.mode == OverlayMode::DevRoom;
    runtime::DevRoomHUDSnapshot dev_hud{};
    const bool has_dev_hud = ReadDevRoomHUD(ov, dev_hud);
    const bool has_hud =
        has_dev_hud || ov.dev_hud.profiler_visible || ov.dev_hud.inspector_visible ||
        (st != nullptr && (st->metrics_hud_mode > 0 || st->input_display || st->info_panel ||
                           (!ui::detail::AssistsLocked(ov) && st->cheats.desert_compass))) ||
        ReadEffectiveDragonTier(ov, st) > 0 || ov.mode == OverlayMode::QuickPause ||
        ov.mode == OverlayMode::RewindBar || !ov.card_save.status_label.empty() ||
        !ov.toasts.empty() || ActiveTouchPad(ov) != nullptr;
    return !covered && has_hud;
}

bool FilterDesertCompassLines(runtime::InfoPanel& out) noexcept
{
    std::size_t kept = 0U;
    for (std::size_t i = 0U; i < out.line_count && i < runtime::kInfoPanelLines; ++i)
    {
        const std::string_view line(out.lines[i]);
        if (line.starts_with("Water ") || line.starts_with("Compass:") ||
            line.starts_with("Route:"))
        {
            if (kept != i)
            {
                std::ranges::copy(out.lines[i], out.lines[kept]);
            }
            ++kept;
        }
    }
    out.line_count = kept;
    return kept > 0U;
}

bool ReadInfoPanel(const OverlayState& ov, const Settings* st, runtime::InfoPanel& out)
{
    const auto* game = ov.cfg.host.game;
    const bool want_panel = st != nullptr && (st->info_panel || st->cheats.desert_compass) &&
                            !ui::detail::AssistsLocked(ov) && game != nullptr &&
                            game->gameplay.read_info_panel != nullptr;
    if (!want_panel || !game->gameplay.read_info_panel(out))
    {
        return false;
    }
    return st->info_panel ? true : FilterDesertCompassLines(out);
}

void PollGameNotices(OverlayState& ov)
{
    const auto* game = ov.cfg.host.game;
    const Settings* st = ov.cfg.host.settings;
    if (st == nullptr || !st->master_alert || ui::detail::AssistsLocked(ov) ||
        ov.boot_phase != BootPhase::Running || game == nullptr ||
        game->gameplay.poll_notice == nullptr)
    {
        return;
    }
    runtime::Notice notice;
    while (game->gameplay.poll_notice(notice))
    {
        ui::detail::PushToast(ov, notice.text, ui::detail::ActiveTheme(ov).accent);
    }
}

void DrawScriptHUD(OverlayState& ov, const ui::UIFrame& frame)
{
    if (ov.mode == OverlayMode::Hidden && ov.cfg.mods.script_hud &&
        ov.cfg.mods.script_hud_visible && ov.cfg.mods.script_hud_visible())
    {
        ov.cfg.mods.script_hud(ui::Canvas(ov.active_backend, frame));
    }
}

void DrawDevOverlays(OverlayState& ov, const ui::UIFrame& frame, const ui::UITheme& ui_theme)
{
    if (!ov.dev_hud.profiler_visible && !ov.dev_hud.inspector_visible)
    {
        return;
    }
    InspectorSnapshot snap{};
    if (ov.cfg.dev.read_inspector)
    {
        snap = ov.cfg.dev.read_inspector();
    }
    else
    {
        PopulateCoreProfilerMetrics(snap, ov.metrics.tracker);
    }
    const ui::Canvas dev_canvas(ov.active_backend, frame);
    ui::DrawDevProfilerHUD(dev_canvas, ov.dev_hud, snap, ui_theme);
    ui::DrawDevInspectorPanel(dev_canvas, ov.dev_hud, snap, ui_theme);
}

HUDScene BuildHUDScene(OverlayState& ov, const Settings* st, const ui::UITheme& ui_theme,
                       RewindBarViewData* rewind, const runtime::InfoPanel* panel,
                       const runtime::DevRoomHUDSnapshot* dev_hud)
{
    return HUDScene{
        .metrics = &ov.metrics,
        .level = st != nullptr ? st->metrics_hud_mode : 0,
        .opacity = st != nullptr ? st->hud_opacity : kDefaultHUDOpacity,
        .corner = st != nullptr ? st->hud_corner : 0,
        .fast_forward = ov.fast_forward_active,
        .ff_speed = st != nullptr ? st->fast_forward_speed : 0U,
        .banner = ov.mode == OverlayMode::QuickPause,
        .input_display = st != nullptr && st->input_display,
        .pad_mask = ov.last_game_pad,
        .toasts = ov.toasts,
        .rewind = rewind,
        .device = ui::detail::ActiveDevice(ov),
        .bindings = &ov.bindings,
        .ui_theme = &ui_theme,
        .info_panel = panel,
        .card_save_status = ov.card_save.status_label,
        .touch_pad = ActiveTouchPad(ov),
        .dev_room_hud = dev_hud,
        .dragon_tier = ReadEffectiveDragonTier(ov, st),
        .dragon_tier_base = st != nullptr ? st->cheats.world_tier : -1,
        .dragon_tier_pulse = std::clamp(ov.dragon_tier_pulse_sec / 1.6F, 0.0F, 1.0F),
    };
}

void DrawGameOverlays(OverlayState& ov, bool suppress_rewind_input = false,
                      bool suppress_title_input = false)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UIFrame frame = ui::detail::CurrentFrame(ov);
    const Settings* st = ov.cfg.host.settings;
    DrawFlashDamp(ov, frame, st);
    DrawIntroFade(ov);
    ui::detail::DrawTitleSettings(ov, frame, !suppress_title_input);
    DrawScriptHUD(ov, frame);
    if (!HasActiveHUD(ov, st))
    {
        return;
    }
    ui::detail::EnsureSkinAtlasLoaded(ov);
    const ui::UITheme ui_theme = ui::detail::ActiveTheme(ov);
    RewindBarViewData rewind{};
    const bool in_rewind = ov.mode == OverlayMode::RewindBar;
    if (in_rewind)
    {
        rewind = ui::detail::RewindView(ov);
        rewind.accept_input = !suppress_rewind_input;
    }
    runtime::InfoPanel panel;
    const bool has_panel = ReadInfoPanel(ov, st, panel);
    runtime::DevRoomHUDSnapshot dev_hud{};
    const bool has_dev_hud = ReadDevRoomHUD(ov, dev_hud);
    DrawHUDScene(ui::Canvas(ov.active_backend, frame),
                 BuildHUDScene(ov, st, ui_theme, in_rewind ? &rewind : nullptr,
                               has_panel ? &panel : nullptr, has_dev_hud ? &dev_hud : nullptr));
    ui::detail::DrawDevRoomNpcDialog(ov, frame, ui_theme);
    ui::detail::DrawUpdatePromptBanner(ov, frame, ui_theme);
    DrawDevOverlays(ov, frame, ui_theme);
    if (in_rewind && !suppress_rewind_input)
    {
        ui::detail::ApplyRewindView(ov, rewind);
    }
}

std::vector<DynamicChoice> RadialSlotChoices()
{
    std::vector<DynamicChoice> out;
    for (const ui::detail::OverlayCommandInfo& info : ui::detail::OverlayCommandCatalog())
    {
        if (info.radial_assignable)
        {
            out.push_back({std::string(info.name), std::string(info.label)});
        }
    }
    for (const SettingSpec& spec : SettingsTable())
    {
        if (!ui::detail::IsRadialSetting(spec))
        {
            continue;
        }
        // Avoid duplicating settings that already have a dedicated radial command.
        const bool dup_cmd = std::ranges::any_of(out, [&spec](const DynamicChoice& c)
                                                 { return c.label == spec.label; });
        if (!dup_cmd)
        {
            out.push_back(
                {std::string("setting:") + std::string(spec.id), std::string(spec.label)});
        }
    }
    return out;
}

void RegisterOverlayDynamicChoices(DynamicChoicesRegistry& registry)
{
    registry.Register("audio.device",
                      []()
                      {
                          std::vector<DynamicChoice> out{{"", "Default"}};
                          for (std::string& name : platform::audio::AudioOut::PlaybackDevices())
                          {
                              out.push_back({name, name});
                          }
                          return out;
                      });
    constexpr std::array<std::string_view, 6> kRadialIds = {
        "radial.slot_1", "radial.slot_2", "radial.slot_3",
        "radial.slot_4", "radial.slot_5", "radial.slot_6",
    };
    for (const std::string_view id : kRadialIds)
    {
        registry.Register(id, &RadialSlotChoices);
    }
}

bool SaveStatesRouteBlocked(std::string_view route) noexcept
{
    return !runtime::kSaveStatesEnabled && route == "saves";
}

struct CaptureRoute
{
    std::string_view name;
    std::string_view tab;
    std::string_view page;
    bool adv;
};

constexpr std::array<CaptureRoute, 17> kCaptureRoutes = {{
    {"gameplay", "gameplay", "gameplay", false},
    {"display", "display", "display", false},
    {"experimental", "display", "display.atmosphere", false},
    {"display_adv", "display", "display.rendering", false},
    {"sound", "audio", "audio", false},
    {"sound_adv", "audio", "audio", false},
    {"controls", "controls", "controls", false},
    {"developer", "system", "system.developer", false},
    {"saves", "play", "play.save_states", false},
    {"boosters", "gameplay", "gameplay.balance", false},
    {"cheats_battle", "gameplay", "gameplay.balance", false},
    {"cheats_level_lock", "gameplay", "gameplay.party_tools", false},
    {"qol", "gameplay", "gameplay.pacing", false},
    {"party_editor", "gameplay", "gameplay.party_tools", false},
    {"memcards", "play", "play.memory_cards", false},
    {"mods", "system", "system.mods", false},
    {"radial_slots", "controls", "controls.radial", false},
}};

const CaptureRoute* FindCaptureRoute(std::string_view name)
{
    const std::span routes(kCaptureRoutes);
    const auto it = std::ranges::find(routes, name, &CaptureRoute::name);
    return it == routes.end() ? nullptr : &*it;
}

void ApplyCaptureRoute(OverlayState& ov, const CaptureRoute& route)
{
    if (route.name == "developer" && ov.cfg.host.settings != nullptr)
    {
        ov.cfg.host.settings->developer_mode = true;
    }
    if (route.page != route.tab)
    {
        ui::detail::NavigateMenuPage(ov, route.page);
    }
    else
    {
        ov.menu.SetTab(route.tab, route.tab);
    }
    if (route.adv)
    {
        ov.menu.expanders[std::string(route.page) + ":advanced"] = true;
    }
}

void ConfigureForcedMenuCapture(OverlayState& ov, std::string_view s)
{
    if (SaveStatesRouteBlocked(s))
    {
        return;
    }
    ov.menu_alpha = 1.0F;
    ov.menu.ResetTransientOnClose();
    ov.menu.ClearHistory();
    if (const CaptureRoute* route = FindCaptureRoute(s); route != nullptr)
    {
        ApplyCaptureRoute(ov, *route);
    }
}

void DrawForcedConsoleCapture(OverlayState& ov)
{
    ui::detail::EnsureSkinAtlasLoaded(ov);
    if (ov.console.output.empty())
    {
        ui::ExecuteConsoleCommand(ov.console, "status", ov);
    }
    const ui::Canvas c(ov.active_backend, ui::detail::CurrentFrame(ov));
    ui::DrawConsole(c, ov.console, ui::detail::ActiveDevice(ov), ov.bindings,
                    ui::detail::ActiveTheme(ov));
}

void DrawForcedPocketGuideCapture(OverlayState& ov, bool open_reader)
{
    ui::detail::EnsureSkinAtlasLoaded(ov);
    if (!ov.pocket_guide.initialized)
    {
        std::vector<std::filesystem::path> dirs;
        if (!ov.cfg.host.guides_dir.empty())
        {
            dirs.push_back(ov.cfg.host.guides_dir);
        }
        ov.pocket_guide.Open(std::move(dirs), {});
    }
    if (open_reader && !ov.pocket_guide.in_reader)
    {
        ov.pocket_guide.OpenReader();
    }
    const ui::Canvas c(ov.active_backend, ui::detail::CurrentFrame(ov));
    ui::DrawPocketGuide(c, ov.pocket_guide, ui::detail::ActiveDevice(ov), ov.bindings,
                        ui::detail::ActiveTheme(ov));
}

void DrawForcedCrashRecoveryCapture(OverlayState& ov)
{
    const BootPhase prev_phase = ov.boot_phase;
    const bool prev_resume = ov.boot.crash_can_resume;
    ov.boot_phase = BootPhase::CrashRecovery;
    ov.boot.crash_can_resume = true;
    ui::detail::DrawBootCardFrame(
        ov, "Crash Detected", "Bundle saved: crash-20261215-210000.zip",
        "The previous session ended unexpectedly.\nYou can resume from the last automatic "
        "backup or open the crash folder to share the diagnostic bundle.",
        false);
    ov.boot_phase = prev_phase;
    ov.boot.crash_can_resume = prev_resume;
}

void DrawForcedBootCapture(OverlayState& ov, std::string_view s)
{
    const BootPhase prev_phase = ov.boot_phase;
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = ov.cfg.host.game != nullptr ? ov.cfg.host.game->title : "Breath of Fire III";
    ov.boot.subtitle =
        ov.cfg.host.game != nullptr
            ? std::format("{} ({})", ov.cfg.host.game->region, ov.cfg.host.game->serial)
            : std::string("USA (SLUS-00422)");
    ov.boot.drag_over = s == "boot_drag";
    if (s == "boot_error")
    {
        ov.boot.validation = BootValidationKind::Error;
        ov.boot.validation_heading = "Last disc could not be found";
        ov.boot.validation_detail = "Last disc could not be found: /games/bof3/old.cue";
    }
    else if (s == "boot_success")
    {
        ov.boot.validation = BootValidationKind::Success;
        ov.boot.validation_heading = "Disc verified";
        ov.boot.validation_detail = "Breath of Fire III (USA, SLUS-00422)";
    }
    else
    {
        ov.boot.validation = BootValidationKind::Warning;
        ov.boot.validation_heading = "Disc needed";
        ov.boot.validation_detail = "No Breath of Fire III disc was found.";
    }
    if (ov.boot.recent_discs.empty())
    {
        ov.boot.recent_discs.push_back({.path = "/games/bof3/Breath of Fire III (USA).cue",
                                        .label = "Remembered disc",
                                        .detail = "/games/bof3/Breath of Fire III (USA).cue",
                                        .exists = s != "boot_error"});
    }
    ui::detail::DrawDiscPickerFrame(ov);
    ov.boot_phase = prev_phase;
}

void DrawForcedDevRoomCapture(OverlayState& ov)
{
    ov.dev_room.localization = &ov.localization;
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->dev_room.area_count != nullptr)
    {
        ui::DevRoomInitState(ov.dev_room, ov.cfg.host.game->dev_room);
    }
    ui::detail::EnsureSkinAtlasLoaded(ov);
    const ui::Canvas c(ov.active_backend, ui::detail::CurrentFrame(ov));
    ui::DrawDevRoom(c, ov.dev_room, ui::detail::ActiveDevice(ov), ov.bindings,
                    ui::detail::ActiveTheme(ov));
}

void DrawForcedTouchHUDCapture(OverlayState& ov, bool analog)
{
    platform::input::TouchPadController demo_pad;
    const ui::UIFrame frame = ui::detail::CurrentFrame(ov);
    const auto* st = ov.cfg.host.settings;
    const float scale = st != nullptr ? static_cast<float>(st->touch_scale) / 100.0F : 1.0F;
    const int layout = st != nullptr ? st->touch_layout : 1;
    const float opacity = st != nullptr ? static_cast<float>(st->touch_opacity) / 100.0F : 0.65F;
    demo_pad.Configure(platform::input::TouchLayoutInput{
        .size = frame.size,
        .safe = {},
        .units_per_point = frame.dpi,
        .shortcuts = true,
        .scale = scale,
        .layout_preset = layout,
    });
    demo_pad.SetOpacity(opacity);
    demo_pad.SetAutoDim(st != nullptr ? st->touch_auto_dim : true);
    demo_pad.SetStickMode(analog ? platform::input::TouchStickMode::Analog
                                 : platform::input::TouchStickMode::DPad);
    const core::Rect dpad = demo_pad.Layout().Rect(platform::input::TouchControl::DPad);
    const core::Rect cross = demo_pad.Layout().Rect(platform::input::TouchControl::Cross);
    const core::Vec2 dpad_pt =
        analog ? core::Vec2{dpad.x1 - (dpad.W() * 0.16F), dpad.y0 + (dpad.H() * 0.24F)}
               : core::Vec2{dpad.Centre().x, dpad.y0 + (dpad.H() * 0.16F)};
    (void)demo_pad.FingerDown(1U, dpad_pt);
    (void)demo_pad.FingerDown(2U, cross.Centre());
    demo_pad.Latch();
    ui::detail::EnsureSkinAtlasLoaded(ov);
    const ui::UITheme ui_theme = ui::detail::ActiveTheme(ov);
    HUDScene scene{};
    scene.fast_forward = analog;
    scene.ui_theme = &ui_theme;
    scene.touch_pad = &demo_pad;
    DrawHUDScene(ui::Canvas(ov.active_backend, frame), scene);
}

bool TryDrawForcedOverlaySurface(OverlayState& ov, std::string_view s)
{
    if (s == "pocket_guide" || s == "pocket_guide_reader")
    {
        DrawForcedPocketGuideCapture(ov, s == "pocket_guide_reader");
        return true;
    }
    if (s == "touch_hud" || s == "touch_hud_analog")
    {
        DrawForcedTouchHUDCapture(ov, s == "touch_hud_analog");
        return true;
    }
    if (s == "toast")
    {
        if (ov.toasts.empty())
        {
            ui::detail::PushToast(ov, "Saved State: Slot 1", ui::detail::ActiveTheme(ov).accent);
            constexpr float kToastMidLifeFrac = 0.5F;
            ov.toasts.back().remaining_sec = ov.toasts.back().total_sec * kToastMidLifeFrac;
        }
        DrawGameOverlays(ov);
        return true;
    }
    return false;
}

bool TryDrawForcedModeSurface(OverlayState& ov, std::string_view s)
{
    if (s == "crash-recovery")
    {
        DrawForcedCrashRecoveryCapture(ov);
        return true;
    }
    if (s == "radial" || s == "radial_speed")
    {
        constexpr int kBottomWedge = 3;
        ov.radial.hovered = s == "radial_speed" ? kBottomWedge : 0;
        ui::detail::DrawRadialMode(ov);
        return true;
    }
    if (s == "console")
    {
        DrawForcedConsoleCapture(ov);
        return true;
    }
    if (s == "dev_room")
    {
        DrawForcedDevRoomCapture(ov);
        return true;
    }
    return TryDrawForcedOverlaySurface(ov, s);
}

bool TryDrawForcedSpecialSurface(OverlayState& ov, std::string_view s)
{
    if (s == "boot" || s == "boot_drag" || s == "boot_error" || s == "boot_success")
    {
        DrawForcedBootCapture(ov, s);
        return true;
    }
    return TryDrawForcedModeSurface(ov, s);
}

void DrawForcedCaptureSurface(OverlayState& ov)
{
    std::string_view s = ov.cfg.host.initial_surface;
    constexpr std::string_view kPadSuffix = "_pad";
    if (s.ends_with(kPadSuffix))
    {
        ov.last_input_gamepad = true;
        ov.pad_device = ui::Device::PlayStation;
        s.remove_suffix(kPadSuffix.size());
    }
    if (TryDrawForcedSpecialSurface(ov, s))
    {
        return;
    }
    ConfigureForcedMenuCapture(ov, s);
    ui::detail::DrawMainMenuShell(ov);
}

ui::NavMask CoarseNavMask(ui::NavMask held)
{
    const auto mask = static_cast<unsigned>(held);
    const auto left_bit = static_cast<unsigned>(ui::Bit(ui::NavKey::Left));
    const auto right_bit = static_cast<unsigned>(ui::Bit(ui::NavKey::Right));
    unsigned out = mask;
    if ((mask & left_bit) != 0U)
    {
        out = (out & ~left_bit) | static_cast<unsigned>(ui::Bit(ui::NavKey::CoarsePrev));
    }
    if ((mask & right_bit) != 0U)
    {
        out = (out & ~right_bit) | static_cast<unsigned>(ui::Bit(ui::NavKey::CoarseNext));
    }
    return static_cast<ui::NavMask>(out);
}

ui::NavSample SampleHeldNav(OverlayState& ov)
{
    const auto key_state = platform::HostOs().KeyboardState();
    ui::NavSample held = ov.nav_sampler.Sample(ui::detail::ActivePadState(ov), key_state);
    const bool shift =
        platform::HasKeyMod(platform::HostOs().CurrentKeyMod(), platform::KeyMod::Shift);
    const bool tab_nav_mode =
        ov.mode == OverlayMode::MainMenu || ov.mode == OverlayMode::DevRoom ||
        (ov.mode == OverlayMode::PocketGuide && !ov.pocket_guide.search_active);
    if (tab_nav_mode && platform::HostOs().IsKeyDown(platform::ScanCode::Tab))
    {
        const auto direction = shift ? ui::NavKey::TabPrev : ui::NavKey::TabNext;
        held.digital = static_cast<ui::NavMask>(held.digital | ui::Bit(direction));
    }
    if (ov.mode == OverlayMode::MainMenu && ov.menu.IsEditing() && shift)
    {
        held.digital = CoarseNavMask(held.digital);
        held.analog = CoarseNavMask(held.analog);
    }
    return held;
}

void HandleOverlayHotkeys(OverlayState& ov, RouterOutput router)
{
    // Escape also defaults to the menu toggle. Let navigation unwind one level.
    constexpr ActionMask kMenu = ActionBit(InputAction::Menu);
    if ((ov.mode == OverlayMode::MainMenu || ov.mode == OverlayMode::PocketGuide) &&
        (router.shell_triggers & kMenu) != 0U &&
        platform::HostOs().IsKeyDown(platform::ScanCode::Escape))
    {
        router.shell_triggers &= ~kMenu;
    }
    ui::detail::HandleHotkeys(ov, router);
}

ui::Device PadDeviceForKind(PadKind k) noexcept
{
    if (k == PadKind::PlayStation)
    {
        return ui::Device::PlayStation;
    }
    return k == PadKind::Switch ? ui::Device::Switch : ui::Device::Xbox;
}

void UpdateNav(OverlayState& ov, float dt)
{
    ov.nav_fired = 0;
    ov.menu.step_multiplier = 1;
    if (ov.cfg.host.input != nullptr)
    {
        ov.pad_device = PadDeviceForKind(ov.cfg.host.input->ActivePadKind());
    }
    if (!ui::detail::IsInteractiveMode(ov.mode) && !ov.dev_hud.inspector_visible &&
        ov.boot_phase == BootPhase::Running)
    {
        return;
    }
    const ui::NavSample held = SampleHeldNav(ov);
    if (ov.rebind.active)
    {
        ov.nav.Rearm(held.Held());
        return;
    }
    ov.nav_fired = ov.nav.Update(held, dt);
    ov.menu.step_multiplier = ov.nav.StepMultiplier(ov.nav_fired);
    if (!ui::detail::IsInteractiveMode(ov.mode) && ov.dev_hud.inspector_visible)
    {
        ui::UpdateDevInspector(ov.dev_hud, ov.nav_fired);
    }
}

bool IsTitleOrLoadingScene(const runtime::Game& game)
{
    if (game.loading_title != nullptr && game.loading_title())
    {
        return true;
    }
    if (game.is_loading_transition != nullptr && game.is_loading_transition())
    {
        return true;
    }
    return game.read_title_menu != nullptr && game.read_title_menu().opacity > 0.0F;
}

bool ShouldDrawWidescreenGap(const OverlayState& ov)
{
    if (ov.mode == OverlayMode::MainMenu || platform::gfx::ShouldSuppressWidescreenBackdrop())
    {
        return false;
    }
    const runtime::Game* game = ov.cfg.host.game;
    if (game == nullptr)
    {
        return true;
    }
    if (IsTitleOrLoadingScene(*game))
    {
        return false;
    }
    if (game->read_scene_state == nullptr)
    {
        return true;
    }
    constexpr std::int32_t kOpeningScenarioId = 16;
    const runtime::SceneState world = game->read_scene_state();
    return world.scenario_id != kOpeningScenarioId && (world.has_position || world.has_battle);
}

void DrawActiveOverlayLayers(OverlayState& ov)
{
    if (ov.boot_phase != BootPhase::Running)
    {
        ui::detail::DrawBootCardFrame(ov, ov.boot.title, ov.boot.subtitle, ov.boot.message,
                                      ov.boot_phase == BootPhase::Fatal);
        return;
    }
    if (!ov.cfg.host.initial_surface.empty())
    {
        DrawForcedCaptureSurface(ov);
        return;
    }
    if (ov.active_backend != nullptr && !ov.cfg.host.vanilla && ShouldDrawWidescreenGap(ov))
    {
        ui::detail::EnsureSkinAtlasLoaded(ov);
        const ui::UIFrame gap_frame = ui::detail::CurrentFrame(ov);
        const ui::UITheme gap_theme = ui::detail::ActiveTheme(ov);
        ui::DrawWidescreenGapFrame(ui::Canvas(ov.active_backend, gap_frame), gap_frame, gap_theme,
                                   nullptr);
    }
    if (ov.text_layer)
    {
        ov.text_layer->Render();
    }
    const OverlayMode mode_before_menus = ov.mode;
    if (mode_before_menus == OverlayMode::MainMenu ||
        (mode_before_menus == OverlayMode::Hidden && ov.menu_alpha > ui::detail::kMinVisibleAlpha))
    {
        ui::detail::DrawMainMenuShell(ov);
    }
    else if (mode_before_menus == OverlayMode::Radial)
    {
        ui::detail::DrawRadialMode(ov);
    }
    else if (mode_before_menus == OverlayMode::Console)
    {
        ui::detail::DrawConsoleMode(ov);
    }
    else if (mode_before_menus == OverlayMode::PocketGuide)
    {
        ui::detail::DrawPocketGuideMode(ov);
    }
    else if (mode_before_menus == OverlayMode::DevRoom)
    {
        ui::detail::DrawDevRoomMode(ov);
    }
    DrawGameOverlays(ov, mode_before_menus != OverlayMode::RewindBar,
                     mode_before_menus != OverlayMode::Hidden);
}

void ConsumePendingOpenMenu(OverlayState& ov)
{
    if (ov.boot_phase != BootPhase::Running || ov.pending_open_menu.empty() ||
        ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const std::string target = std::exchange(ov.pending_open_menu, {});
    if (const CaptureRoute* route = FindCaptureRoute(target); route != nullptr)
    {
        ApplyCaptureRoute(ov, *route);
        ui::detail::SetMode(ov, OverlayMode::MainMenu);
    }
    else if (target == "settings")
    {
        ui::detail::OpenMenuOnTab(ov, "display");
    }
}

void OnOverlayFrame(OverlayState& ov)
{
    if (!ov.device)
    {
        return;
    }
    const std::uint64_t now_ns = platform::HostOs().TicksNs();
    const float dt = ov.last_tick_ns == 0U
                         ? kDefaultFrameDtSec
                         : core::Clamp(static_cast<float>(now_ns - ov.last_tick_ns) * kNsToSec,
                                       0.0F, kMaxFrameDtSec);
    ov.last_tick_ns = now_ns;
    if (ov.cfg.host.input != nullptr)
    {
        ov.cfg.host.input->TickTouchFade(dt);
    }
    ConsumePendingOpenMenu(ov);
    RefreshText(ov);
    TickTimersAndToasts(ov, dt);
    PollGameNotices(ov);
    ui::detail::PollDragonTierTransition(ov);
    FlushPendingSettingsSave(ov, false, now_ns);
    RefreshLiveMetrics(ov, now_ns);
    if (ov.rebind.active &&
        ov.rebind.PollGamepadCapture(ui::detail::ActivePadState(ov), ov.bindings))
    {
        ui::detail::SaveCurrentKeybindings(ov);
    }
    if ((!ov.IsGpuReady() && (!NeedsOverlayUI(ov) || !EnsureOverlayBackend(ov))) ||
        ov.active_backend == nullptr)
    {
        return;
    }
    UpdateNav(ov, dt);
    ui::detail::RefreshDirtyThumbnails(ov);
    ov.active_backend->BeginFrame({});
    DrawActiveOverlayLayers(ov);
    ov.active_backend->EndFrame();
}

void ReleaseGPUResources(OverlayState& ov)
{
    if (!ov.IsGpuReady())
    {
        return;
    }
    ov.skin_atlas.Release(ov.active_backend);
    ui::detail::ReleaseSlotTextures(ov);
    ui::detail::ReleaseTitleSettingsTexture(ov);
    if (ov.backend)
    {
        ov.backend->Shutdown();
        ov.backend.reset();
    }
    ov.active_backend = nullptr;
    if (ov.IsInstalled())
    {
        ov.backend_phase = OverlayBackendPhase::InstalledPendingGpu;
    }
}

}

class OverlayBridge final : public platform::gfx::IOverlayHooks, public platform::IEventListener
{
public:
    explicit OverlayBridge(OverlayState& ov) noexcept : m_ov(ov) {}

    void OnInit(platform::WindowHandle window, platform::GpuDeviceHandle device) override
    {
        OnGPUInit(m_ov, window, device);
    }

    void OnPrepare(platform::CommandBufferHandle cmd) override
    {
        if (m_ov.IsGpuReady() && m_ov.active_backend != nullptr)
        {
            if (const auto fmt = QuerySwapchainFormat(m_ov);
                fmt != platform::kTextureFormatInvalid && fmt != m_ov.target_format)
            {
                if (m_ov.active_backend->EnsureSwapchainFormat(fmt))
                {
                    m_ov.target_format = fmt;
                }
            }
            m_ov.active_backend->PrepareGPU(cmd);
        }
    }

    [[nodiscard]] bool HasRenderWork() const noexcept override
    {
        return m_ov.IsGpuReady() && m_ov.active_backend != nullptr &&
               m_ov.active_backend->HasGPUDrawCommands();
    }

    void OnRender(platform::CommandBufferHandle cmd, platform::RenderPassHandle pass) override
    {
        if (m_ov.IsGpuReady() && m_ov.active_backend != nullptr)
        {
            m_ov.active_backend->RenderGPU(cmd, pass);
        }
    }

    void OnFrame() override { OnOverlayFrame(m_ov); }

    void OnDestroy() override
    {
        ReleaseGPUResources(m_ov);
        m_ov.window = {};
        m_ov.device = {};
    }

    void OnEvent(const platform::HostEvent& event) override { OnSDLEvent(m_ov, event); }

private:
    OverlayState& m_ov;
};

} // namespace ui

namespace ui::detail
{
using namespace runtime;

RebindKey ToRebindKey(const platform::KeyEventData& key)
{
    if (key.repeat)
    {
        return {};
    }
    if (key.scancode == platform::ScanCode::Escape)
    {
        return {.kind = RebindKind::Cancel};
    }
    if (key.scancode == platform::ScanCode::Backspace)
    {
        return {.kind = RebindKind::Clear};
    }
    const std::string chord =
        IsModifierScancode(key.scancode) ? std::string{} : FormatKeyChord(key);
    if (chord.empty())
    {
        return {};
    }
    return {.kind = RebindKind::Bind, .chord = chord};
}

OverlayFocusOwner ResolveOverlayFocusOwner(const OverlayState& ov) noexcept
{
    if (ov.focus_owner == OverlayFocusOwner::UpdateBanner && ov.update_prompt.IsVisible())
    {
        return OverlayFocusOwner::UpdateBanner;
    }
    return ov.mode == OverlayMode::Hidden ? OverlayFocusOwner::Game : OverlayFocusOwner::Menu;
}

OverlayScreenState ResolveOverlayScreenState(const OverlayState& ov) noexcept
{
    if (ov.boot_phase != BootPhase::Running)
    {
        return OverlayScreenState::BootPrompt;
    }
    switch (ov.mode)
    {
    case OverlayMode::MainMenu:
        return OverlayScreenState::MenuOpen;
    case OverlayMode::RewindBar:
        return OverlayScreenState::RewindActive;
    case OverlayMode::Radial:
        return OverlayScreenState::RadialActive;
    case OverlayMode::QuickPause:
        return OverlayScreenState::QuickPauseActive;
    case OverlayMode::Console:
        return OverlayScreenState::ConsoleOpen;
    case OverlayMode::PocketGuide:
        return OverlayScreenState::PocketGuideOpen;
    case OverlayMode::DevRoom:
        return OverlayScreenState::DevRoomOpen;
    case OverlayMode::Hidden:
        break;
    }
    if (ov.focus_paused)
    {
        return OverlayScreenState::FocusPaused;
    }
    return ov.fast_forward_active ? OverlayScreenState::PlayingFastForward
                                  : OverlayScreenState::Playing;
}

bool OverlayIsPaused(const OverlayState& ov) noexcept
{
    const OverlayScreenState screen = ui::detail::ResolveOverlayScreenState(ov);
    const bool menu_pauses =
        ov.mode != OverlayMode::Hidden && ov.title_settings.confirm_sound_vblanks == 0U;
    return ov.IsInstalled() && (menu_pauses || screen == OverlayScreenState::FocusPaused);
}

bool IsInteractiveMode(OverlayMode mode) noexcept
{
    return mode == OverlayMode::MainMenu || mode == OverlayMode::RewindBar ||
           mode == OverlayMode::Radial || mode == OverlayMode::Console ||
           mode == OverlayMode::PocketGuide || mode == OverlayMode::DevRoom;
}

const std::filesystem::path& OverlayDataDir(const OverlayState& ov) noexcept
{
    return !ov.cfg.host.data_dir.empty() ? ov.cfg.host.data_dir : ov.cfg.host.save_dir;
}

PadDeviceState ActivePadState(const OverlayState& ov)
{
    return ov.cfg.host.input != nullptr ? ov.cfg.host.input->GamepadState() : PadDeviceState{};
}

void PushToast(OverlayState& ov, std::string text, ui::Color4 accent)
{
    ov.toasts.push_back(OsdToast{
        .text = std::move(text),
        .accent = accent,
        .remaining_sec = kToastDurationSec,
        .total_sec = kToastDurationSec,
    });
    if (ov.toasts.size() > kMaxToasts)
    {
        ov.toasts.erase(ov.toasts.begin());
    }
}

void PollDragonTierTransition(OverlayState& ov)
{
    const Settings* st = ov.cfg.host.settings;
    if (st == nullptr || ui::detail::AssistsLocked(ov))
    {
        return;
    }
    const int baseline_tier = st->cheats.world_tier;
    const int effective_tier = ReadEffectiveDragonTier(ov, st);
    if (ov.last_effective_dragon_tier >= 0 &&
        st->cheats.dragon_trial_director > runtime::kDirectorOff &&
        baseline_tier == ov.last_baseline_dragon_tier &&
        effective_tier != ov.last_effective_dragon_tier)
    {
        constexpr std::array<std::string_view, 10> kRomans = {
            "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X",
        };
        const int clamped = std::clamp(effective_tier, 1, 10);
        const std::string_view roman = kRomans[static_cast<std::size_t>(clamped - 1)];
        const ui::Color4 tint = (effective_tier >= 10)  ? ui::Color4{0.78F, 0.56F, 1.00F, 1.0F}
                                : (effective_tier >= 7) ? ui::Color4{0.96F, 0.42F, 0.34F, 1.0F}
                                : (effective_tier >= 4) ? ui::Color4{0.95F, 0.78F, 0.36F, 1.0F}
                                                        : ui::Color4{0.80F, 0.62F, 0.42F, 1.0F};
        if (effective_tier > ov.last_effective_dragon_tier)
        {
            const runtime::detail::WorldTierProfile wt =
                runtime::detail::EvalWorldTierProfile(clamped);
            const int exp_pct = static_cast<int>(std::llround((wt.exp_mult - 1.0) * 100.0));
            const int drop_pct = wt.rate_bonus_pct;
            PushToast(ov,
                      std::format("Dragon Tier {}! +{}% EXP  +{}% DROP", roman, exp_pct, drop_pct),
                      tint);
            ov.dragon_tier_pulse_sec = 1.6F;
        }
        else
        {
            std::string msg = effective_tier > 0
                                  ? std::format("Dragon Tier {}: Director eased pressure", roman)
                                  : std::string("Dragon Tier Off: Director eased pressure");
            PushToast(ov, std::move(msg), ui::detail::ActiveTheme(ov).accent);
            ov.dragon_tier_pulse_sec = 1.2F;
        }
    }
    ov.last_effective_dragon_tier = effective_tier;
    ov.last_baseline_dragon_tier = baseline_tier;
}

void SyncEffectiveAudio(const OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr || ov.cfg.host.audio == nullptr)
    {
        return;
    }
    const Settings& st = *ov.cfg.host.settings;
    const bool muted = st.muted || (!ov.window_focused && st.mute_on_focus_loss);
    ov.cfg.host.audio->SetVolume(st.volume);
    ov.cfg.host.audio->SetFastForwardAudio(st.fast_forward_audio);
    ov.cfg.host.audio->SetMuted(muted);
    ov.cfg.host.audio->SetPaused(OverlayIsPaused(ov));
}

void SyncEffectiveVsync(const OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    const bool uncapped_ff = ov.fast_forward_active &&
                             ov.cfg.host.settings->fast_forward_speed == kUncappedFastForwardSpeed;
    platform::gfx::SetVsyncMode(uncapped_ff ? platform::gfx::kVsyncLimitless
                                            : ov.cfg.host.settings->vsync_mode);
}

void SaveCurrentSettings(OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    ApplyOverlayRuntimeSettings(ov);
    if (!ov.cfg.host.settings->rewind_enabled)
    {
        ov.rewind_cancel.reset();
        ov.last_rewind_sites.reset();
    }
    ov.settings_save_deadline_ns = platform::HostOs().TicksNs() + kSettingsDebounceNs;
}

void ApplyOverlayRuntimeSettings(const OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    ApplyRuntimeSettings(*ov.cfg.host.settings, ov.cfg.host.audio);
    if (ov.cfg.host.input != nullptr)
    {
        ov.cfg.host.input->ApplyTouchSettings(
            static_cast<float>(ov.cfg.host.settings->touch_scale) / 100.0F,
            ov.cfg.host.settings->touch_layout,
            static_cast<float>(ov.cfg.host.settings->touch_opacity) / 100.0F,
            ov.cfg.host.settings->touch_stick_mode, ov.cfg.host.settings->touch_haptics,
            ov.cfg.host.settings->touch_auto_dim);
    }
    SyncEffectiveAudio(ov);
    psx::SetFastCdLoad(ov.cfg.host.force_fast_cd_load || ov.cfg.host.settings->fast_cd_load ||
                       ov.cfg.host.settings->loading_turbo);
    if (ov.cfg.host.on_settings_changed)
    {
        ov.cfg.host.on_settings_changed();
    }
    SyncEffectiveVsync(ov);
}

void SaveCurrentKeybindings(OverlayState& ov)
{
    if (ov.cfg.host.input != nullptr)
    {
        ov.cfg.host.input->ApplyBindings(ov.bindings);
    }
    (void)SaveKeybindingsFile(ov.cfg.host.settings_file, ov.bindings);
}

void ClearModeTransitionState(OverlayState& ov, OverlayMode next)
{
    if (next != OverlayMode::MainMenu && next != OverlayMode::Hidden)
    {
        ov.menu_alpha = 0.0F;
        ov.title_settings.confirm_sound_vblanks = 0U;
    }
    if (next == OverlayMode::Hidden)
    {
        ov.title_settings.last_pad = 0U;
        ov.title_settings.consumed_pad = 0U;
    }
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->ClearTransientInput();
    }
}

void ResetModeTransientState(OverlayState& ov, OverlayMode prev, OverlayMode next)
{
    if (prev == OverlayMode::RewindBar && next != OverlayMode::RewindBar && ov.rewind_cancel)
    {
        DiscardRewindCancelPreview(ov);
    }
    CancelWaitingSlotOperation(ov, next);
    ov.mode = next;
    ov.focus_owner =
        next == OverlayMode::Hidden ? OverlayFocusOwner::Game : OverlayFocusOwner::Menu;
    ov.title_settings.selected = false;
    ov.title_settings.hovered = false;
    ov.title_settings.clicked = false;
    if (prev != next)
    {
        ClearModeTransitionState(ov, next);
    }
    ov.radial.open = next == OverlayMode::Radial;
    if (next == OverlayMode::Radial)
    {
        ov.radial = RadialMenuState{.open = true};
    }
    if (prev == OverlayMode::PocketGuide && next != OverlayMode::PocketGuide)
    {
        ov.pocket_guide.FlushBookmarks();
        ov.pocket_guide.search_active = false;
    }
    if (next != OverlayMode::Console && next != OverlayMode::PocketGuide &&
        next != OverlayMode::DevRoom && ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(false);
    }
    if (next != OverlayMode::MainMenu)
    {
        ov.rebind.Cancel();
        ov.menu.ResetTransientOnClose();
    }
}

void SyncOverlayInputLayer(const OverlayState& ov)
{
    if (ov.cfg.host.input != nullptr)
    {
        const bool overlay_active = IsInteractiveMode(ov.mode) || ov.update_prompt.IsVisible();
        ov.cfg.host.input->SetLayer(overlay_active ? InputLayer::Overlay : InputLayer::Game);
    }
}

void SetMode(OverlayState& ov, OverlayMode next)
{
    const OverlayMode prev = ov.mode;
    ResetModeTransientState(ov, prev, next);
    ov.nav_fired = 0;
    ov.nav.Rearm(SampleHeldNav(ov).Held());
    SyncOverlayInputLayer(ov);
    SyncEffectiveAudio(ov);
    if (HandleTitleSettingsModeChange(ov, prev))
    {
        return;
    }
    if (prev == OverlayMode::Hidden && next != OverlayMode::Hidden)
    {
        EnsureSkinAtlasLoaded(ov);
        PlayUISfx(ov, runtime::SkinSfxID::Open);
    }
    else if (prev != OverlayMode::Hidden && next == OverlayMode::Hidden)
    {
        PlayUISfx(ov, runtime::SkinSfxID::Cancel);
    }
}

void OpenMenuOnTab(OverlayState& ov, std::string_view tab_id)
{
    EnsureSkinAtlasLoaded(ov);
    ov.menu.ResetTransientOnClose();
    if (ov.active_backend != nullptr)
    {
        ov.menu.last_mouse = ov.active_backend->Input().mouse_pos;
    }
    ov.menu.SetTab(tab_id, tab_id);
    if (ov.cfg.host.input != nullptr)
    {
        ov.bindings = ov.cfg.host.input->CurrentBindings();
    }
    RefreshSlotSummaries(ov);
    SetMode(ov, OverlayMode::MainMenu);
}

void CloseAllMenus(OverlayState& ov)
{
    ov.menu.ResetTransientOnClose();
    SetMode(ov, OverlayMode::Hidden);
}

} // namespace ui::detail

namespace ui
{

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
    ov.bindings =
        config.host.input != nullptr ? config.host.input->CurrentBindings() : DefaultKeybindings();
    ov.metrics.tracker = LiveMetricsTracker(ov);

    ov.dynamic_choices.Clear();
    RegisterOverlayDynamicChoices(ov.dynamic_choices);
    m_bridge = std::make_unique<OverlayBridge>(ov);
    platform::gfx::SetOverlayHooks(m_bridge.get());
    platform::SetHostEventListener(platform::HostEventPriority::Overlay, m_bridge.get());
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
    ov.pocket_guide.FlushBookmarks();
    FlushPendingSettingsSave(ov, true, 0U);
    platform::gfx::SetOverlayHooks(nullptr);
    platform::SetHostEventListener(platform::HostEventPriority::Overlay, nullptr);
    m_bridge.reset();
    ReleaseGPUResources(ov);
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
    return core::Clamp(m_state->cfg.host.settings->fast_forward_speed, kMinFastForwardSpeed,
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
    constexpr ui::Color4 kWarnColor{0.898F, 0.753F, 0.482F, 1.0F};
    constexpr ui::Color4 kSuccessColor{0.596F, 0.765F, 0.475F, 1.0F};
    ui::Color4 accent = ui::detail::ActiveTheme(*m_state).accent;
    if (style == "danger" || style == "error")
    {
        accent = ui::detail::ActiveTheme(*m_state).danger;
    }
    else if (style == "warn" || style == "warning")
    {
        accent = kWarnColor;
    }
    else if (style == "success")
    {
        accent = kSuccessColor;
    }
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

    struct CueEntry
    {
        std::string_view name;
        runtime::SkinSfxID id;
    };

    constexpr std::array kCues = {
        CueEntry{"confirm", runtime::SkinSfxID::Confirm},
        CueEntry{"cancel", runtime::SkinSfxID::Cancel},
        CueEntry{"move", runtime::SkinSfxID::Move},
    };
    for (const CueEntry& entry : kCues)
    {
        if (entry.name != cue)
        {
            continue;
        }
        if (EnsureOverlayBackend(ov))
        {
            ui::detail::EnsureSkinAtlasLoaded(ov);
            ui::detail::PlayUISfx(ov, entry.id);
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
    ov.ff_polled_this_tick = false;
    const RouterOutput router =
        ov.cfg.host.input != nullptr ? ov.cfg.host.input->PollRouter() : RouterOutput{};
    HandleOverlayHotkeys(ov, router);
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
    m_state->ff_polled_this_tick = true;
}

namespace
{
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

void OverlayController::AfterVBlank(const RouterOutput& router, bool presented,
                                    const FrameSample& sample, bool allow_rewind_capture)
{
    if (!m_state || !m_state->IsInstalled())
    {
        return;
    }
    OverlayState& ov = *m_state;
    ov.last_game_pad = router.game_pad;
    ui::detail::PollModStore(ov);
    ui::detail::PollUpdatePrompt(ov);
    HandleOverlayHotkeys(ov, router);
    SyncDevRoomRequests(ov);
    if (ov.ff_polled_this_tick)
    {
        ov.ff_polled_this_tick = false;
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
        if (MetricsTracker* tracker = LiveMetricsTracker(ov); tracker != nullptr)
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

namespace
{
void ApplyRuntimeVideoSettings(const Settings& settings)
{
    platform::gfx::SetInternalResolution(settings.internal_res);
    platform::gfx::SetPresentLinearFilter(settings.linear_filter);
    platform::gfx::SetOutputFilter(settings.present_shader);
    platform::gfx::SetPostAaMode(settings.post_aa_mode);
    platform::gfx::SetDisplayEffect(settings.display_effect);
    platform::gfx::SetPostEffects({
        .bloom = settings.bloom,
        .depth_of_field = settings.depth_of_field,
        .cas_sharpness = settings.cas_sharpness,
    });
    psx::SetPrecision(settings.precise_geometry, settings.motion_interpolation > 0);
    platform::gfx::SetMotionInterpolationMode(settings.motion_interpolation);
    platform::gfx::SetGlowColors(settings.glow_colors);
    platform::gfx::SetTextureFilter(settings.tex_3d_filter);
    platform::gfx::SetBattleOcclusionReveal(
        static_cast<platform::gfx::BattleOcclusionMode>(settings.battle_occlusion_reveal));
    platform::gfx::SetTexturePolicy(settings.texture_policy);
    platform::gfx::SetDitherMode(settings.dither_mode);
    platform::gfx::SetColor24Bit(settings.color_24bit);
    platform::gfx::SetAspectMode(settings.aspect_mode);
    platform::gfx::SetTextureScale(settings.texture_scale);
    platform::SetFullscreen(settings.fullscreen);
    platform::gfx::SetFlashReduction(settings.flash_reduction);
    platform::gfx::SetVsyncMode(settings.vsync_mode);
    platform::gfx::SetDebugShowVRAM(settings.debug_vram);
}
}

namespace
{
void TraceRuntimeSettings(const Settings& settings)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "settings",
        "volume={:.2f} music={:.2f} sfx={:.2f} latency_mode={} muted={} low_pass={} character={} "
        "vsync={} motion={} fast_cd={} ff_audio={}",
        static_cast<double>(settings.volume), static_cast<double>(settings.music_volume),
        static_cast<double>(settings.sfx_volume), settings.audio_latency_mode, settings.muted,
        settings.audio_low_pass, settings.audio_character, settings.vsync_mode,
        settings.motion_interpolation, settings.fast_cd_load, settings.fast_forward_audio);
}
} // namespace

void ApplyRuntimeSettings(const Settings& settings, platform::audio::IAudioOutput* audio)
{
    constexpr int kAudioLatencyLowMs = 32;
    constexpr int kAudioLatencyBalancedMs = 40;
    constexpr int kAudioLatencySafeMs = 60;
    constexpr std::array<int, 3> kLatencyTargetsMs = {kAudioLatencyLowMs, kAudioLatencyBalancedMs,
                                                      kAudioLatencySafeMs};
    const auto lat_idx = static_cast<std::size_t>(core::Clamp(settings.audio_latency_mode, 0, 2));
    ApplyRuntimeVideoSettings(settings);
    psx::SetFastCdLoad(settings.fast_cd_load || settings.loading_turbo);
    psx::SetAudioMusicVolume(settings.music_volume);
    psx::SetAudioSfxVolume(settings.sfx_volume);
    if (audio != nullptr)
    {
        audio->SetVolume(settings.volume);
        audio->SetLatencyTargetMs(kLatencyTargetsMs[lat_idx]);
        audio->SetFastForwardAudio(settings.fast_forward_audio);
        audio->SetMuted(settings.muted);
        audio->SetOutputMuted(settings.mute_output);
    }
    TraceRuntimeSettings(settings);
}

UIHotReloadSnapshot OverlayController::CaptureHotReloadState() const noexcept
{
    if (!m_state)
    {
        return {};
    }
    return UIHotReloadSnapshot{
        .menu_open = m_state->mode == OverlayMode::MainMenu,
        .console_open = m_state->mode == OverlayMode::Console,
        .ff_steps = FastForwardSteps(),
        .ff_uncapped = IsUncappedFastForward(),
    };
}

void OverlayController::RestoreHotReloadState(const UIHotReloadSnapshot& state) noexcept
{
    if (!m_state)
    {
        return;
    }
    if (state.menu_open)
    {
        m_state->mode = OverlayMode::MainMenu;
    }
    else if (state.console_open)
    {
        m_state->mode = OverlayMode::Console;
    }
    m_state->fast_forward_toggled = state.ff_steps > 1U;
    m_state->fast_forward_active = state.ff_uncapped;
}

} // namespace ui
