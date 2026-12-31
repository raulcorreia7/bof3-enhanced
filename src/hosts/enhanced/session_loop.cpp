#include "compat/psx/gpu/precision.h"
#include "compat/psx/pad/pad_bits.h"
#include "compat/psx/spu/audio.h"
#include "compat/psx/state/snapshot.h"
#include "engine/achievements/probe.h"
#include "engine/assets/perf_loading.h"
#include "engine/cheats/cheats.h"
#include "engine/core/clock.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/log/metrics.h"
#include "engine/core/log/profile.h"
#include "engine/core/log/trace.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/core/state_machine.h"
#include "engine/dev/hot_reload.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/digest_log.h"
#include "engine/diagnostics/metrics.h"
#include "engine/diagnostics/observe.h"
#include "engine/features/registry.h"
#include "engine/input/keybindings.h"
#include "engine/io/worker.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/frame_pacer.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/saves/saves.h"
#include "engine/settings/cli_options.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/overlay.h"
#include "hosts/enhanced/session_mods.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/sim_setup_iface.h"
#include "session.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

struct WebControlState
{
    Session* session = nullptr;
    platform::gfx::IHostVideo* video = nullptr;
    bool paused = false;
    bool reset_requested = false;
    int turbo_factor = 1;
    std::uint16_t virtual_pad = 0U;
    float smoothed_frame_ms = 16.67F;
    std::uint64_t presented_frames = 0U;
    std::vector<std::uint8_t> capture_rgba;
    int capture_w = 0;
    int capture_h = 0;
    std::string telemetry_json;
};

WebControlState s_web_ctrl{};

bool WebPaused() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return false;
    }
    return s_web_ctrl.paused;
}

bool ConsumeWebResetRequested() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return false;
    }
    return std::exchange(s_web_ctrl.reset_requested, false);
}

int WebTurboFactor() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return 1;
    }
    return s_web_ctrl.turbo_factor;
}

std::uint16_t WebVirtualPad() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return 0U;
    }
    return s_web_ctrl.virtual_pad;
}

void RecordWebFrameSample(const FrameSample& sample) noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return;
    }
    if (!sample.presented)
    {
        return;
    }
    ++s_web_ctrl.presented_frames;
    if (sample.total_ms > 0.01F && sample.total_ms < 5000.0F)
    {
        s_web_ctrl.smoothed_frame_ms =
            (s_web_ctrl.smoothed_frame_ms * 0.85F) + (sample.total_ms * 0.15F);
    }
}

std::string EscapeJsonString(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 4U);
    for (const char ch : input)
    {
        if (ch == '"' || ch == '\\')
        {
            out.push_back('\\');
            out.push_back(ch);
        }
        else if (static_cast<unsigned char>(ch) >= 0x20U)
        {
            out.push_back(ch);
        }
    }
    return out;
}

void WebSetPaused(int paused)
{
    s_web_ctrl.paused = (paused != 0);
}

int WebIsPaused()
{
    return s_web_ctrl.paused ? 1 : 0;
}

void WebReset()
{
    s_web_ctrl.paused = false;
    s_web_ctrl.reset_requested = true;
}

void WebSetTurbo(int factor)
{
    s_web_ctrl.turbo_factor = std::clamp(factor, 1, 4);
}

void WebSetMuted(int muted)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr)
    {
        return;
    }
    app->settings.muted = (muted != 0);
    app->settings.mute_output = (muted != 0);
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetVolume(float volume)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr)
    {
        return;
    }
    app->settings.volume = std::clamp(volume, 0.0F, 1.0F);
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

int WebQuickSave(int slot)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || !app->machine || slot < 0 || slot > 3)
    {
        return 0;
    }
    std::vector<std::uint8_t> bytes;
    const psx::SnapshotError err = app->machine->Snapshot(bytes);
    if (err != psx::SnapshotError::Ok || bytes.empty())
    {
        core::Log::Warn("web", "quick_save slot {} failed: err={} can_snap={} bytes={}", slot,
                        static_cast<int>(err), app->machine->CanSnapshot(), bytes.size());
        return 0;
    }
    const std::filesystem::path dir =
        app->save_dir.empty() ? std::filesystem::path("/saves") : app->save_dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / std::format("quick_slot_{}.b3s", slot);
    std::string write_err;
    if (!core::fs::WriteFileAtomic(file, bytes, &write_err))
    {
        core::Log::Warn("web", "quick_save slot {} write failed: {}", slot, write_err);
        return 0;
    }
    core::os::FlushPersistentSavesPlatform();
    return 1;
}

int WebQuickLoad(int slot)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || !app->machine || slot < 0 || slot > 3)
    {
        return -1;
    }
    const std::filesystem::path dir =
        app->save_dir.empty() ? std::filesystem::path("/saves") : app->save_dir;
    const std::filesystem::path file = dir / std::format("quick_slot_{}.b3s", slot);
    std::error_code exists_ec;
    if (!std::filesystem::exists(file, exists_ec))
    {
        return 0;
    }
    std::string read_err;
    const auto bytes = core::fs::ReadFileBytes(file, &read_err);
    if (!bytes.has_value() || bytes->empty())
    {
        core::Log::Warn("web", "quick_load slot {} read failed: {}", slot, read_err);
        return -1;
    }
    const psx::SnapshotError err = app->machine->Restore(*bytes, /*preserve_memcards=*/true);
    if (err != psx::SnapshotError::Ok)
    {
        core::Log::Warn("web", "quick_load slot {} restore failed: err={}", slot,
                        static_cast<int>(err));
        return -1;
    }
    app->vsyncs = static_cast<std::int64_t>(app->machine->VSync());
    app->frame = app->machine->FrameCount();
    return 1;
}

void WebSetPreset(const char* preset_cstr)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || preset_cstr == nullptr)
    {
        return;
    }
    const std::string_view preset(preset_cstr);
    if (preset == "vanilla")
    {
        ApplyLookPreset(app->settings, 0);
    }
    else if (preset == "enhanced")
    {
        ApplyLookPreset(app->settings, 1);
    }
    else if (preset == "smooth")
    {
        ApplyLookPreset(app->settings, 2);
    }
    else if (preset == "modern-hd")
    {
        ApplyLookPreset(app->settings, 3);
    }
    else
    {
        return;
    }
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetAspect(const char* aspect_cstr)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || aspect_cstr == nullptr)
    {
        return;
    }
    const std::string_view aspect(aspect_cstr);
    if (aspect == "4:3" || aspect == "off")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 0;
    }
    else if (aspect == "16:9")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 2;
    }
    else if (aspect == "16:10")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 3;
    }
    else if (aspect == "21:9")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 4;
    }
    else if (aspect == "auto")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 1;
    }
    else
    {
        return;
    }
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetVirtualPad(std::uint32_t buttons)
{
    s_web_ctrl.virtual_pad = static_cast<std::uint16_t>(buttons & 0xFFFFU);
}

const std::uint8_t* WebCaptureRgba()
{
    s_web_ctrl.capture_w = 0;
    s_web_ctrl.capture_h = 0;
    psx::IVideo* video = s_web_ctrl.video != nullptr ? static_cast<psx::IVideo*>(s_web_ctrl.video)
                                                     : psx::ActiveVideo();
    if (video == nullptr)
    {
        return nullptr;
    }
    const psx::FrameInfo fi = video->GetFrameInfo();
    if (!fi.display_on || fi.display_w <= 0 || fi.display_h <= 0 || fi.display_w > 1024 ||
        fi.display_h > 512)
    {
        return nullptr;
    }
    const int w = fi.display_w;
    const int h = fi.display_h;
    auto& rgba = s_web_ctrl.capture_rgba;
    rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    if (fi.color_24bit)
    {
        const int vram_w = ((w * 3) + 1) / 2;
        std::vector<std::uint32_t> raw(
            (static_cast<std::size_t>(vram_w) * static_cast<std::size_t>(h) + 1U) / 2U);
        video->StoreImage(psx::VideoRect{static_cast<std::int16_t>(fi.display_x),
                                         static_cast<std::int16_t>(fi.display_y),
                                         static_cast<std::int16_t>(vram_w),
                                         static_cast<std::int16_t>(h)},
                          raw.data());
        const auto* src = reinterpret_cast<const std::uint8_t*>(raw.data());
        const std::size_t row_bytes = static_cast<std::size_t>(vram_w) * 2U;
        for (int y = 0; y < h; ++y)
        {
            const std::uint8_t* row = src + (static_cast<std::size_t>(y) * row_bytes);
            for (int x = 0; x < w; ++x)
            {
                const std::size_t dst_i =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                     static_cast<std::size_t>(x)) *
                    4U;
                const std::size_t src_i = static_cast<std::size_t>(x) * 3U;
                rgba[dst_i + 0U] = row[src_i + 0U];
                rgba[dst_i + 1U] = row[src_i + 1U];
                rgba[dst_i + 2U] = row[src_i + 2U];
                rgba[dst_i + 3U] = 0xFFU;
            }
        }
    }
    else
    {
        std::vector<std::uint32_t> raw(
            (static_cast<std::size_t>(w) * static_cast<std::size_t>(h) + 1U) / 2U);
        video->StoreImage(psx::VideoRect{static_cast<std::int16_t>(fi.display_x),
                                         static_cast<std::int16_t>(fi.display_y),
                                         static_cast<std::int16_t>(w),
                                         static_cast<std::int16_t>(h)},
                          raw.data());
        const auto* src = reinterpret_cast<const std::uint16_t*>(raw.data());
        const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const std::uint16_t px = src[i];
            const auto r5 = static_cast<std::uint8_t>(px & 0x1FU);
            const auto g5 = static_cast<std::uint8_t>((px >> 5U) & 0x1FU);
            const auto b5 = static_cast<std::uint8_t>((px >> 10U) & 0x1FU);
            rgba[i * 4U + 0U] = static_cast<std::uint8_t>((r5 << 3U) | (r5 >> 2U));
            rgba[i * 4U + 1U] = static_cast<std::uint8_t>((g5 << 3U) | (g5 >> 2U));
            rgba[i * 4U + 2U] = static_cast<std::uint8_t>((b5 << 3U) | (b5 >> 2U));
            rgba[i * 4U + 3U] = 0xFFU;
        }
    }
    s_web_ctrl.capture_w = w;
    s_web_ctrl.capture_h = h;
    return rgba.data();
}

int WebCaptureWidth()
{
    return s_web_ctrl.capture_w;
}

int WebCaptureHeight()
{
    return s_web_ctrl.capture_h;
}

const char* WebGetTelemetry()
{
    auto* app = s_web_ctrl.session;
    const float frame_ms = s_web_ctrl.smoothed_frame_ms;
    const float fps = frame_ms > 0.01F ? (1000.0F / frame_ms) : 0.0F;
    const std::string_view renderer_sv = platform::ActiveRendererName();
    const std::string renderer = EscapeJsonString(renderer_sv.empty() ? "software" : renderer_sv);
    const std::int64_t vsyncs = app != nullptr ? app->vsyncs : 0;
    const bool muted = app != nullptr && (app->settings.muted || app->settings.mute_output);
    const float volume = app != nullptr ? app->settings.volume : 1.0F;
    s_web_ctrl.telemetry_json = std::format(
        "{{\"fps\":{:.1f},\"frameMs\":{:.2f},\"gpuName\":\"{}\",\"renderer\":\"{}\","
        "\"vsyncs\":{},\"frames\":{},\"paused\":{},\"turbo\":{},\"muted\":{},\"volume\":{:.2f}}"
        "}",
        fps, frame_ms, renderer, renderer, vsyncs, s_web_ctrl.presented_frames,
        s_web_ctrl.paused ? "true" : "false", s_web_ctrl.turbo_factor, muted ? "true" : "false",
        volume);
    return s_web_ctrl.telemetry_json.c_str();
}

constexpr core::os::WebBridgeHooks kWebBridgeHooks{
    .set_paused = &WebSetPaused,
    .is_paused = &WebIsPaused,
    .reset = &WebReset,
    .set_turbo = &WebSetTurbo,
    .set_muted = &WebSetMuted,
    .set_volume = &WebSetVolume,
    .quick_save = &WebQuickSave,
    .quick_load = &WebQuickLoad,
    .set_preset = &WebSetPreset,
    .set_aspect = &WebSetAspect,
    .set_virtual_pad = &WebSetVirtualPad,
    .capture_rgba = &WebCaptureRgba,
    .capture_width = &WebCaptureWidth,
    .capture_height = &WebCaptureHeight,
    .get_telemetry = &WebGetTelemetry,
};

struct ScopedWebSession
{
    ScopedWebSession(Session& app, platform::gfx::IHostVideo& video) noexcept
    {
        if constexpr (core::kPlatformWasm)
        {
            s_web_ctrl.session = &app;
            s_web_ctrl.video = &video;
            s_web_ctrl.paused = false;
            s_web_ctrl.reset_requested = false;
            s_web_ctrl.turbo_factor = 1;
            s_web_ctrl.virtual_pad = 0U;
            s_web_ctrl.presented_frames = 0U;
            core::os::RegisterWebBridgeHooks(&kWebBridgeHooks);
        }
    }

    ~ScopedWebSession() noexcept
    {
        if constexpr (core::kPlatformWasm)
        {
            core::os::RegisterWebBridgeHooks(nullptr);
            s_web_ctrl.session = nullptr;
            s_web_ctrl.video = nullptr;
        }
    }
};

} // namespace

namespace
{
constexpr double kAudioFactorEmaTauSeconds = 0.35;
constexpr double kMinAudioFactor = 1.0;
constexpr double kSilentAudioFactor = 0.0;
constexpr unsigned kNoAudioSpeed = 0U;

int EffectiveMotionMode(const Session& app) noexcept
{
    if (app.options.vanilla || app.achievements.Hardcore())
    {
        return 0;
    }
    return app.settings.motion_interpolation;
}

bool DumpVRAM(const Session& app, const VBlankAnchor& at)
{
    int width = 0;
    int height = 0;
    const std::string file = core::clock::FormatAnchorPath(app.options.dump_path, at);
    if (platform::SaveVRAMPpm(file, &width, &height))
    {
        core::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, file);
        return true;
    }
    core::Log::Error("video", "cannot write the VRAM image to \"{}\"", file);
    return false;
}

void DumpDueVRAM(Session& app, std::int64_t vblank)
{
    const std::vector<VBlankAnchor>& dumps = app.options.dump_at;
    app.dumped.resize(dumps.size(), false);
    for (std::size_t i = 0; i < dumps.size(); ++i)
    {
        const std::optional<std::int64_t> base = app.observer.EventVBlank(dumps[i].event);
        if (!app.dumped[i] && base && vblank >= *base + dumps[i].offset)
        {
            app.dumped[i] = true;
            app.dump_failed = !DumpVRAM(app, dumps[i]) || app.dump_failed;
        }
    }
    if (!dumps.empty() && std::ranges::all_of(app.dumped, [](bool done) { return done; }))
    {
        ShutdownSession(app, 0, "--dump-vram");
        std::_Exit(app.dump_failed ? 1 : 0);
    }
}

runtime::Pads SoakInput(Session& app)
{
    constexpr std::uint32_t kHoldMask = 0x0FU;
    constexpr unsigned kXorshiftA = 13U;
    constexpr unsigned kXorshiftB = 17U;
    constexpr unsigned kXorshiftC = 5U;
    constexpr unsigned kUpperWordShift = 16U;

    if (app.soak_hold-- <= 0)
    {
        std::uint32_t& x = app.soak_state;
        x ^= x << kXorshiftA;
        x ^= x >> kXorshiftB;
        x ^= x << kXorshiftC;
        app.soak_buttons = static_cast<std::uint16_t>(x >> kUpperWordShift);
        if ((app.soak_buttons & (psx::detail::kSelect | psx::detail::kStart)) ==
            (psx::detail::kSelect | psx::detail::kStart))
        {
            app.soak_buttons &= static_cast<std::uint16_t>(~psx::detail::kSelect);
        }
        app.soak_hold = static_cast<int>(x & kHoldMask);
    }
    return {.port1 = app.soak_buttons};
}

std::optional<std::int64_t> LookupObserverEventVBlank(std::string_view event, const void* user)
{
    const auto* observer = static_cast<const SessionObserver*>(user);
    return observer != nullptr ? observer->EventVBlank(event) : std::nullopt;
}

runtime::Pads ScriptInput(const Session& app)
{
    return {.port1 = SampleInputScript(app.script, app.vsyncs, &LookupObserverEventVBlank,
                                       &app.observer, app.game->gameplay.read_party_pos)};
}

runtime::Pads ResolveScriptOrSoakPads(Session& app, const runtime::Pads& fallback)
{
    if (app.options.soak_seed != 0)
    {
        return SoakInput(app);
    }
    if (!app.options.input_script.empty())
    {
        const auto pads = ScriptInput(app);
        if (app.options.headless && app.script.failed)
        {
            app.observer.Finish(kObserveTimeout, "input route timed out");
        }
        return pads;
    }
    return fallback;
}

bool ReadyToRestoreStartSnapshot(const runtime::StartSnapshot& pending,
                                 const runtime::Machine& machine, bool suspend, bool crash_backup)
{
    if (pending.sites)
    {
        if (machine.CanResume(pending))
        {
            return true;
        }
        // Wait at least long enough for cold boot to finish SND_Start and reach the frontend,
        // even when restoring a snapshot taken early in a previous session.
        constexpr std::uint64_t kMinBootRestoreWaitVSync = 1200U;
        constexpr std::uint64_t kMaxCrashRecoveryWaitVSync = 3600U;
        const std::uint64_t wanted = core::math::Max(pending.saved_vsync, kMinBootRestoreWaitVSync);
        const std::uint64_t deadline =
            crash_backup ? core::math::Min(wanted, kMaxCrashRecoveryWaitVSync) : wanted;
        return machine.VSync() >= deadline;
    }

    // Compatibility for builds using the older Decomp pin without resume annotations.
    constexpr std::uint64_t kPostBootSnapshotVSync = 590U;
    constexpr std::uint64_t kPostBootRestoreVSync = 620U;
    return machine.CanSnapshot() && (suspend || pending.saved_vsync < kPostBootSnapshotVSync ||
                                     (machine.Images().Installed().size() >= 2U &&
                                      machine.VSync() >= kPostBootRestoreVSync));
}

constexpr std::string_view kResumeHint =
    "Return to the game mode where the state was saved. For field slots, enter gameplay "
    "first, then use Play > Save States.";

bool SnapshotCallersMismatch(const runtime::Machine& machine, const runtime::StartSnapshot& pending)
{
    return pending.sites && machine.CanSnapshot() && !machine.CanResume(pending);
}

void FinishSuspendRestore(Session& app, psx::SnapshotError result, std::string_view detail)
{
    const auto path = SuspendStatePath(app.data_dir);
    if (result != psx::SnapshotError::Ok)
    {
        app.boot.suspend_state = SuspendState::RestoreFailed;
        core::Log::Error("state", "preserved failed suspend state \"{}\": {}", path.string(),
                         detail);
        return;
    }
    core::Log::Info("state", "resumed suspend state from \"{}\"", path.string());
    if (!DeleteSaveSlotFile(path))
    {
        core::Log::Warn("state", "could not remove consumed suspend state \"{}\"", path.string());
    }
}

void NotifyStartSnapshotRestored(Session& app, runtime::Machine& machine)
{
    if (const auto* ui = app.overlay.Descriptor();
        ui != nullptr && ui->sync_restored_rng != nullptr)
    {
        ui->sync_restored_rng(machine, &app.settings, app.options.vanilla);
    }
    app.feedback.StopAll();
    app.Audio().Flush();
    app.Audio().ArmSmoothRamp();
    app.overlay.ResetRewindHistory(machine.VSync());
    if (CrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->MarkRestoredTimeline();
    }
}

void ApplyStartSnapshot(Session& app, runtime::Machine& machine,
                        const runtime::StartSnapshot& pending)
{
    const StartSnapshotMode mode = app.boot.snapshot_mode;
    const bool preserve_memcards =
        mode == StartSnapshotMode::Suspend || mode == StartSnapshotMode::CrashBackup;
    const bool mismatch = SnapshotCallersMismatch(machine, pending);
    const auto result = mismatch ? psx::SnapshotError::NotAtBoundary
                                 : machine.Restore(pending.bytes, preserve_memcards);
    const auto detail = mismatch ? kResumeHint : psx::SnapshotErrorString(result);
    app.start_snapshot.reset();
    app.boot.snapshot_mode = StartSnapshotMode::None;
    if (result == psx::SnapshotError::Ok)
    {
        NotifyStartSnapshotRestored(app, machine);
    }
    switch (mode)
    {
    case StartSnapshotMode::Suspend:
        FinishSuspendRestore(app, result, detail);
        break;
    case StartSnapshotMode::CrashBackup:
        if (result == psx::SnapshotError::Ok)
        {
            core::Log::Info("state", R"(resumed crash backup "{}")",
                            app.options.load_snapshot.string());
            app.crash_backup.ResolvePendingRecovery();
        }
        else
        {
            FailCrashBackupRestore(
                app, mismatch ? "the game did not reach the point where it was saved" : detail,
                result != psx::SnapshotError::NotAtBoundary && !machine.CanSnapshot());
        }
        break;
    case StartSnapshotMode::Explicit:
        if (result != psx::SnapshotError::Ok)
        {
            core::Log::Error("snapshot", R"(failed to restore snapshot "{}": {})",
                             app.options.load_snapshot.string(), detail);
            ShutdownSession(app, 1, "failed to restore snapshot");
            std::_Exit(1);
        }
        break;
    case StartSnapshotMode::None:
        break;
    }
}

void MaybeApplyStartSnapshotAndSimSetup(Session& app, runtime::Machine& machine)
{
    const bool suspend = app.boot.snapshot_mode == StartSnapshotMode::Suspend;
    // Event-relative scripts need their boot history. Absolute recordings can jump directly.
    if (app.start_snapshot && !app.script.events.empty() &&
        machine.VSync() < app.start_snapshot->saved_vsync)
    {
        return;
    }
    if (app.start_snapshot && ReadyToRestoreStartSnapshot(*app.start_snapshot, machine, suspend,
                                                          app.boot.IsCrashBackupRestore()))
    {
        ApplyStartSnapshot(app, machine, *app.start_snapshot);
    }
    if (!app.start_snapshot && app.sim_setup_pending && machine.CanSnapshot())
    {
        app.sim_setup_pending = false;
        if (app.game->sim_setup == nullptr || !app.game->sim_setup->Apply())
        {
            core::Log::Error("sim", R"(failed to apply simulation setup "{}")",
                             app.options.sim_setup.string());
            ShutdownSession(app, 1, "failed to apply simulation setup");
            std::_Exit(1);
        }
    }
}

bool CaptureMachineSnapshot(const runtime::Machine& machine, SnapshotFileWriter& writer,
                            const std::filesystem::path& path, DiskWorker* worker)
{
    if (path.empty())
    {
        return false;
    }
    const core::memory::ScopedScratch scratch;
    std::span<const std::uint8_t> view;
    if (machine.SnapshotToArena(scratch.Get(), view) != psx::SnapshotError::Ok)
    {
        writer.DiscardScratch();
        return false;
    }
    return writer.Commit(path, worker, view);
}

void MaybeCaptureCrashBackup(Session& app, const runtime::Machine& machine,
                             const runtime::VBlankStep& step)
{
    if (!app.crash_backup.IsEnabled())
    {
        return;
    }
    const std::size_t img_count = machine.Images().Installed().size();
    if (app.crash_backup.ShouldCapture(step.vsync, img_count) &&
        CaptureMachineSnapshot(machine, app.crash_backup.Writer(), app.crash_backup.BackupPath(),
                               &app.disk_worker))
    {
        app.crash_backup.RecordCapture(step.vsync, img_count);
    }
}

void MaybeCaptureBackgroundSnapshots(Session& app, const runtime::Machine& machine,
                                     const runtime::VBlankStep& step)
{
    if (!step.presented || app.start_snapshot)
    {
        return;
    }
    CrashReporter* reporter = app.flight.Reporter();
    const bool want_flight = reporter != nullptr && reporter->CapturesSnapshots();
    const bool want_backup = app.crash_backup.IsEnabled();
    const bool want_autosave = app.auto_save_area.IsEnabled();
    if ((!want_flight && !want_backup && !want_autosave) || !machine.CanSnapshot())
    {
        return;
    }
    if (want_flight && step.frame >= app.next_flight_snapshot_frame)
    {
        const core::memory::ScopedScratch scratch;
        std::span<const std::uint8_t> view;
        if (machine.SnapshotToArena(scratch.Get(), view, /*skip_crc=*/true) ==
            psx::SnapshotError::Ok)
        {
            reporter->NextSnapshotBuffer().assign(view.begin(), view.end());
            reporter->PublishSnapshot(step.vsync, step.frame);
            app.next_flight_snapshot_frame = step.frame + kDefaultSnapshotIntervalFrames;
        }
    }
    MaybeCaptureCrashBackup(app, machine, step);
    if (want_autosave && app.auto_save_area.ShouldCapture(step.vsync) &&
        CaptureMachineSnapshot(machine, app.auto_save_area.Writer(), app.auto_save_area.SavePath(),
                               &app.disk_worker))
    {
        app.auto_save_area.MarkCaptured();
    }
}

void RecordVBlankDigest(Session& app, const runtime::Machine& machine,
                        const runtime::VBlankStep& step)
{
    if (DigestLogger* digest = app.digest_log.Logger(); digest != nullptr && digest->IsOpen())
    {
        digest->RecordVBlank(step.vsync, machine.Audio());
    }
}

void ObserveVBlank(Session& app, const runtime::Machine& machine, const runtime::VBlankStep& step)
{
    const auto vblank = static_cast<std::int64_t>(step.vsync);
    if (const auto& pending = app.start_snapshot; pending && !app.options.load_snapshot.empty() &&
                                                  app.options.frames > 0 &&
                                                  vblank >= app.options.frames)
    {
        if (SnapshotCallersMismatch(machine, *pending))
        {
            core::Log::Error("snapshot", R"(frame limit reached before restoring "{}": {})",
                             app.options.load_snapshot.string(), kResumeHint);
        }
        ShutdownSession(app, 1, "frame limit reached before snapshot restore");
        std::_Exit(1);
    }
    app.spu_log.Advance();
    if (!app.options.save_snapshot.empty() && app.options.frames > 0 &&
        vblank >= app.options.frames)
    {
        constexpr std::int64_t kMaxSnapshotBoundaryWaitVBlanks = 600;
        if (!machine.CanSnapshot())
        {
            if (vblank < app.options.frames + kMaxSnapshotBoundaryWaitVBlanks)
            {
                return;
            }
            core::Log::Error(
                "snapshot",
                "snapshot boundary unavailable after {} extra VBlanks beyond frame limit {}",
                vblank - app.options.frames, app.options.frames);
            ShutdownSession(app, 1, "snapshot boundary unavailable before frame limit");
            std::_Exit(1);
        }
        if (!TryWriteSaveSnapshot(app, 0))
        {
            ShutdownSession(app, 1, "failed to save snapshot");
            std::_Exit(1);
        }
    }
    app.observer.OnVBlank(vblank, machine.Frame().display_on);
    DumpDueVRAM(app, vblank);
}

unsigned TurboSpeed(const Session& app)
{
    if (app.options.vanilla || app.options.turbo < kMinFastForwardSpeed)
    {
        return 0U;
    }
    return core::math::Min(app.options.turbo, kMaxFastForwardSpeed);
}

} // namespace

namespace
{

std::string_view ToastStyleForKind(runtime::ToastKind kind) noexcept
{
    switch (kind)
    {
    case runtime::ToastKind::Success:
        return "success";
    case runtime::ToastKind::Error:
        return "error";
    default:
        return "info";
    }
}

void FlushAchievementToasts(Session& app)
{
    for (const auto& toast : app.achievements.TakePendingToasts())
    {
        app.overlay.ShowToast(toast.text, ToastStyleForKind(toast.kind));
    }
}

runtime::VBlankStep RunGameStep(Session& app, runtime::Machine& machine, const runtime::Pads& pads)
{
    CORE_ZONE_SCOPED_N("Session::RunGameStep");
    StepSessionScripts(app, pads.port1);
    SyncSessionAssistPolicy(app);
    const bool was_hardcore = app.achievements.Hardcore();
    runtime::Pads effective_pads = pads;
    effective_pads.port1 = ApplySessionScriptInputs(app, pads.port1);
    const auto step = machine.RunVBlank(effective_pads);
    if (!step.running)
    {
        return step;
    }
    app.achievements.Frame();
    FlushAchievementToasts(app);
    if (app.achievements.Hardcore() != was_hardcore)
    {
        SyncSessionAssistPolicy(app);
        ApplyGameFixes(app);
    }
    return step;
}

void SyncSessionTimeline(Session& app, const runtime::Machine& machine,
                         runtime::VBlankStep* step = nullptr) noexcept
{
    const std::uint64_t vsync = machine.VSync();
    const std::int64_t frame = machine.FrameCount();
    app.next_flight_snapshot_frame = 0;
    app.vsyncs = static_cast<std::int64_t>(vsync);
    app.frame = frame;
    if (step != nullptr)
    {
        step->vsync = vsync;
        step->frame = frame;
    }
}

void UpdateSnapshotTimeline(Session& app, runtime::Machine& machine, runtime::VBlankStep& step)
{
    // A restore replaces the state for step.vsync. Standalone sim setup still belongs
    // in the digest of the step that applies it.
    const bool restore_pending = app.start_snapshot.has_value();
    if (restore_pending)
    {
        RecordVBlankDigest(app, machine, step);
    }
    MaybeApplyStartSnapshotAndSimSetup(app, machine);
    if (restore_pending && !app.start_snapshot)
    {
        SyncSessionTimeline(app, machine, &step);
    }
    if (!restore_pending)
    {
        RecordVBlankDigest(app, machine, step);
    }
}

void TraceVBlankEvent(const Session& app, const runtime::VBlankStep& step, double audio_factor,
                      std::int64_t step_ns)
{
    constexpr double kNsPerMicrosecond = 1000.0;
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    const psx::AudioStats as = app.Audio().Stats();
    core::Trace::Get().Event(
        "vblank",
        "vblank={} frame={} sim_us={:.1f} factor={:.3f} fill_ms={:.2f} target_ms={:.2f} drc={:.5f} "
        "under={} over={} rate={} spu_us={:.1f}",
        step.vsync, step.frame, static_cast<double>(step_ns) / kNsPerMicrosecond, audio_factor,
        as.ring_fill_ms, as.target_fill_ms, as.drc_ratio, as.underruns, as.overflows,
        as.device_sample_rate, as.spu_pull_us);
}

void TracePlanEvent(unsigned speed, bool uncapped, bool loading_turbo, double audio_factor,
                    unsigned vblanks, bool should_sleep, bool cd_loading)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event(
        "plan",
        "speed={} uncapped={} loading_turbo={} factor={:.3f} vblanks={} sleep={} loading={}", speed,
        uncapped, loading_turbo, audio_factor, vblanks, should_sleep, cd_loading);
}

void TraceTickBegin(unsigned vblanks, double audio_factor)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    core::Trace::Get().Event("tick_begin", "vblanks={} factor={:.3f}", vblanks, audio_factor);
}

void PushAsyncAudio(std::span<const std::int16_t> pcm, double factor, void* user)
{
    static_cast<platform::audio::IAudioOutput*>(user)->PushVBlank(pcm, factor);
}

bool ConfigureAsyncSPU(Session& app, runtime::Machine& machine, unsigned vblanks,
                       double audio_factor)
{
    constexpr double kUnitAudioFactorEpsilon = 1e-4;
    const bool normal_pace =
        vblanks <= 1U && std::fabs(audio_factor - kMinAudioFactor) <= kUnitAudioFactorEpsilon;
    const bool live_audio = Windowed(app.options) && !app.options.offscreen &&
                            !app.options.unthrottled && !app.settings.mute_output;
    const bool use_async =
        !core::kPlatformWasm && normal_pace && live_audio && !app.audio_out.IsOpen() &&
        (app.digest_log.Logger() == nullptr || !app.digest_log.Logger()->IsOpen()) &&
        app.options.spu_log.empty();
    if (use_async)
    {
        machine.SetAsyncAudioReady(&PushAsyncAudio, &app.Audio(), audio_factor);
    }
    else
    {
        machine.SetAsyncAudioReady(nullptr);
    }
    return use_async;
}

void FinishStepAudio(Session& app, runtime::Machine& machine, runtime::VBlankStep& step,
                     bool use_async_spu, double audio_factor, float step_us)
{
    if (!use_async_spu)
    {
        app.Audio().SetStepStats(step_us, psx::ActiveSPUVoices());
        if (step.running)
        {
            const std::span<const std::int16_t> pcm = machine.Audio();
            app.Audio().PushVBlank(pcm, audio_factor);
            app.audio_out.Write(pcm);
            UpdateSnapshotTimeline(app, machine, step);
        }
        return;
    }
    if (step.running)
    {
        UpdateSnapshotTimeline(app, machine, step);
    }
}

struct VBlankStepConfig
{
    double audio_factor = 1.0;
    bool use_async_spu = false;
    bool allow_snapshots = true;
};

runtime::VBlankStep StepOneVBlank(Session& app, runtime::Machine& machine,
                                  const runtime::Pads& pads, const VBlankStepConfig& config)
{
    if (std::ranges::binary_search(app.script.card_saves,
                                   static_cast<std::int64_t>(machine.VSync())) &&
        !OpenCardSave(app))
    {
        core::Log::Error("input", "card save unavailable at VBlank {}", machine.VSync());
        ShutdownSession(app, 1, "recorded card save unavailable");
        std::_Exit(1);
    }
    CrashReporter* reporter = app.flight.Reporter();
    if (reporter != nullptr)
    {
        reporter->RecordVBlank(machine.VSync(), pads.port1);
    }
    constexpr float kNsPerUs = 1000.0F;
    const auto step_t0 = std::chrono::steady_clock::now();
    runtime::VBlankStep step = RunGameStep(app, machine, pads);
    const auto step_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - step_t0)
                             .count();
    FinishStepAudio(app, machine, step, config.use_async_spu, config.audio_factor,
                    static_cast<float>(step_ns) / kNsPerUs);
    if (reporter != nullptr)
    {
        reporter->NoteFrame(step.frame);
    }
    if (step.running)
    {
        ObserveVBlank(app, machine, step);
        if (config.allow_snapshots)
        {
            MaybeCaptureBackgroundSnapshots(app, machine, step);
        }
    }
    TraceVBlankEvent(app, step, config.audio_factor, step_ns);
    return step;
}

void LogFirstFrame(bool& first_frame, bool presented, std::chrono::steady_clock::time_point started)
{
    if (!first_frame || !presented)
    {
        return;
    }
    first_frame = false;
    const auto elapsed = std::chrono::steady_clock::now() - started;
    core::Log::Info("game", "ready in {} ms",
                    std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

[[nodiscard]] bool IsImmediateLoadingTransition(const Session& app) noexcept
{
    if (app.game == nullptr)
    {
        return false;
    }
    const bool title_loading = app.game->loading_title != nullptr && app.game->loading_title();
    const bool blocking_load =
        app.game->is_loading_transition != nullptr && app.game->is_loading_transition();
    return title_loading || blocking_load;
}

unsigned TitleLoadSpeed(const Session& app)
{
    // Accelerate only the silent archive waits. Keep every guest step and disc callback.
    constexpr unsigned kTitleLoadSpeed = 8U;
    return app.settings.quick_title && !app.options.vanilla && app.game != nullptr &&
                   app.game->loading_title && app.game->loading_title()
               ? kTitleLoadSpeed
               : 1U;
}

bool IsVictoryResultsActive(const Session& app, int* ui_step_out = nullptr,
                            int* ui_mode_out = nullptr) noexcept
{
    int step = 0;
    int mode = 0;
    const bool active = app.game != nullptr && app.game->gameplay.read_victory_stage != nullptr &&
                        app.game->gameplay.read_victory_stage(step, mode);
    if (ui_step_out != nullptr)
    {
        *ui_step_out = active ? step : 0;
    }
    if (ui_mode_out != nullptr)
    {
        *ui_mode_out = active ? mode : 0;
    }
    return active;
}

std::uint16_t ResolveGameActionMask(const Session& app, runtime::GameInputAction action,
                                    std::uint16_t fallback) noexcept
{
    if (app.game != nullptr && app.game->gameplay.read_action_mask != nullptr)
    {
        if (const std::uint16_t mask = app.game->gameplay.read_action_mask(action); mask != 0U)
        {
            return mask;
        }
    }
    return fallback;
}

unsigned FastForwardSpeed(const Session& app)
{
    if (SessionAssistsLocked(app))
    {
        return 1U;
    }
    const bool smart_throttle = !app.options.vanilla && !app.options.unthrottled &&
                                app.options.input_script.empty() && IsVictoryResultsActive(app);
    if (smart_throttle)
    {
        return 1U;
    }
    const unsigned turbo = TurboSpeed(app);
    if (turbo != 0U)
    {
        return turbo;
    }
    const unsigned battle_steps = app.battle_ff.ActiveSteps();
    return std::max({TitleLoadSpeed(app), app.overlay.FastForwardSteps(), battle_steps});
}

bool IsFastForwardUncapped(const Session& app)
{
    const bool battle_uncapped =
        app.battle_ff.IsUncapped() && (app.options.vanilla || !IsVictoryResultsActive(app));
    return !SessionAssistsLocked(app) && (app.overlay.IsUncappedFastForward() || battle_uncapped);
}

FrameSample CaptureFrameSample(const Session& app, const platform::PacedTickTiming& timing,
                               unsigned vblanks, unsigned audio_factor)
{
    const platform::gfx::FrameVideoStats vs = platform::gfx::GetFrameVideoStats();
    const psx::AudioStats as = app.Audio().Stats();
    const auto gpu_ms = timing.presented ? static_cast<float>(vs.draw_time_ms) : 0.0F;
    return FrameSample{
        .total_ms = timing.total_ms,
        .sim_ms = timing.sim_ms,
        .input_step_ms = timing.input_step_ms,
        .gpu_ms = gpu_ms,
        .present_ms =
            timing.presented ? core::math::Max(0.0F, timing.present_wall_ms - gpu_ms) : 0.0F,
        .pace_ms = timing.pace_ms,
        .audio_fill_ms = as.ring_fill_ms,
        .spu_pull_us = as.spu_pull_us,
        .vblanks = timing.presented ? timing.vblanks : vblanks,
        .gpu_batches = vs.gpu_batches,
        .gpu_tris = vs.gpu_triangles,
        .gpu_hazards = vs.gpu_hazard_flushes,
        .audio_target_ms = as.target_fill_ms,
        .audio_drc_ratio = as.drc_ratio,
        .audio_underruns = as.underruns,
        .audio_overflows = as.overflows,
        .device_sample_rate = as.device_sample_rate,
        .audio_factor = audio_factor,
        .presented = timing.presented,
    };
}

enum class TickPacingMode : std::uint8_t
{
    Normal,
    CappedFastForward,
    LoadingTurbo,
    UncappedFastForward,
};

struct TickPacingPolicy
{
    TickPacingMode mode = TickPacingMode::Normal;
    unsigned speed = 1U;
    bool uncapped_sim = false;
    bool override_vsync_limitless = false;
    bool silence_audio = false;
};

TickPacingPolicy ResolveTickPacingPolicy(const Session& app, const LoadingTurboPlan& loading_turbo)
{
    const bool explicit_uncapped = app.options.unthrottled || IsFastForwardUncapped(app) ||
                                   app.settings.vsync_mode == platform::gfx::kVsyncLimitless;
    const unsigned ff_speed = FastForwardSpeed(app);
    if (explicit_uncapped)
    {
        return {
            .mode = TickPacingMode::UncappedFastForward,
            .speed = ff_speed,
            .uncapped_sim = true,
            .override_vsync_limitless = app.options.unthrottled || IsFastForwardUncapped(app),
            .silence_audio = true,
        };
    }
    if (loading_turbo.active)
    {
        // Keep driver VSync untouched (no Vulkan swapchain recreation) and silence audio during
        // sustained loading screens so accelerated VBlanks never pitch-shift or glitch sound.
        return {
            .mode = TickPacingMode::LoadingTurbo,
            .speed = core::math::Max(ff_speed, loading_turbo.batch_vblanks),
            .uncapped_sim = true,
            .override_vsync_limitless = false,
            .silence_audio = true,
        };
    }
    if (ff_speed > 1U)
    {
        return {
            .mode = TickPacingMode::CappedFastForward,
            .speed = ff_speed,
            .uncapped_sim = false,
            .override_vsync_limitless = false,
            .silence_audio = false,
        };
    }
    return {};
}

class IHost
{
public:
    IHost(platform::gfx::IHostVideo& video, bool is_pal,
          std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started), m_loop(is_pal)
    {
    }

    virtual ~IHost() = default;

    [[nodiscard]] virtual bool ShouldQuit() const { return platform::QuitRequested(); }

    virtual bool HandlePaused(Session& /*app*/, TurboConfirm& /*turbo_confirm*/) { return false; }

    virtual unsigned PlanTicks(Session& app, bool& should_sleep) = 0;
    [[nodiscard]] virtual double AudioDecimation() const = 0;
    virtual runtime::Pads PollInput(Session& app) = 0;

    virtual void AfterStep(const runtime::VBlankStep& /*step*/) {}

    [[nodiscard]] virtual bool ShouldBreakLoadingBatch(const Session& /*app*/) const
    {
        return false;
    }

    [[nodiscard]] virtual bool ShouldApplyTurboBatchBudget(const Session& /*app*/) const
    {
        return false;
    }

    [[nodiscard]] virtual bool IsLoadingTurboActive() const { return false; }

    virtual FrameSample Present(Session& app, unsigned vblanks,
                                const runtime::VBlankStep& step) = 0;
    virtual void AfterTick(Session& app, const runtime::VBlankStep& step, unsigned vblanks,
                           const FrameSample& sample) = 0;

protected:
    FrameSample PresentWithTiming(Session& app, unsigned vblanks, bool uncapped, bool presented)
    {
        const platform::PacedTickTiming timing =
            m_loop.EndTick(m_video, m_plan, uncapped, presented);
        return CaptureFrameSample(app, timing, vblanks,
                                  static_cast<unsigned>(std::lround(AudioDecimation())));
    }

    void LogReadyIfFirst(bool presented)
    {
        if (m_first_frame && presented)
        {
            LogFirstFrame(m_first_frame, presented, m_started);
        }
    }

    static void ClearBootLockIfFirst(Session& app, bool presented)
    {
        if (presented)
        {
            app.boot.ClearBootLock();
        }
    }

    platform::gfx::IHostVideo& m_video;
    std::chrono::steady_clock::time_point m_started;
    platform::PacedLoop m_loop;
    platform::PacedPlan m_plan{};
    bool m_first_frame = true;
};

enum class HostRunState : std::uint8_t
{
    Running,
    Paused,
};

constexpr bool CanTransitionHostRunState(HostRunState from, HostRunState to) noexcept
{
    return from != to;
}

struct AudioPaceTracker
{
    double factor = kMinAudioFactor;
    std::optional<double> ema;
    unsigned speed = kNoAudioSpeed;
    std::optional<std::chrono::steady_clock::time_point> last_plan_tp;

    void Reset() noexcept
    {
        factor = kMinAudioFactor;
        ema.reset();
        speed = kNoAudioSpeed;
        last_plan_tp.reset();
    }

    void Update(const TickPacingPolicy& pacing, unsigned planned_vblanks, double vblank_hz,
                std::chrono::steady_clock::time_point now) noexcept
    {
        if (pacing.silence_audio)
        {
            Reset();
            factor = kSilentAudioFactor;
            return;
        }
        if (pacing.speed <= 1U)
        {
            // At 1x speed, resampler DRC absorbs normal clock drift without WSOLA.
            Reset();
            speed = pacing.speed;
            return;
        }
        if (planned_vblanks == 0U)
        {
            return;
        }
        const double dt =
            last_plan_tp ? std::chrono::duration<double>(now - *last_plan_tp).count() : 0.0;
        last_plan_tp = now;
        const auto max_factor = static_cast<double>(
            core::math::Min(pacing.speed, platform::PacedLoop::kMaxBatchVBlanks));
        if (!ema || pacing.speed != speed)
        {
            factor = max_factor;
            ema = factor;
            speed = pacing.speed;
            return;
        }
        constexpr double kMaxPlanDtSeconds = 0.1;
        if (dt <= 0.0 || dt > kMaxPlanDtSeconds)
        {
            return;
        }
        // Track executed console VBlanks per wall second during capped fast-forward so a slow
        // host matches actual throughput instead of starving the audio ring.
        const double measured = core::math::Clamp(
            static_cast<double>(planned_vblanks) / (vblank_hz * dt), kMinAudioFactor, max_factor);
        const double alpha = 1.0 - std::exp(-dt / kAudioFactorEmaTauSeconds);
        *ema += alpha * (measured - *ema);
        factor = core::math::Clamp(*ema, kMinAudioFactor, max_factor);
    }
};

class WindowHost final : public IHost
{
public:
    WindowHost(platform::gfx::IHostVideo& video, bool is_pal,
               std::chrono::steady_clock::time_point started)
        : IHost(video, is_pal, started)
    {
    }

    ~WindowHost() override
    {
        if (m_applied_vsync_mode && m_user_vsync_mode &&
            *m_applied_vsync_mode != *m_user_vsync_mode)
        {
            platform::gfx::SetVsyncMode(*m_user_vsync_mode);
        }
    }

    [[nodiscard]] bool ShouldQuit() const override
    {
        platform::PollHostEvents();
        return platform::QuitRequested();
    }

    bool HandlePaused(Session& app, TurboConfirm& turbo_confirm) override
    {
        const bool paused = app.overlay.IsPaused() || WebPaused();
        if (CrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
        {
            reporter->SetPaused(paused);
        }
        m_loop.SetPaused(paused);
        if (!paused)
        {
            if (m_run_state.Transition(HostRunState::Running))
            {
                m_loop.ResetClock();
                const int motion_mode = EffectiveMotionMode(app);
                platform::gfx::SetMotionInterpolationAlpha(0.0F);
                ApplyPrecision(app.settings.precise_geometry, motion_mode > 0);
                platform::gfx::SetMotionInterpolationMode(motion_mode);
            }
            return false;
        }
        if (m_run_state.Transition(HostRunState::Paused))
        {
            app.feedback.StopAll();
            m_loading_controller.Reset();
            m_loading_turbo = {};
            m_pacing = {};
            m_loop.ResetClock();
            m_audio_pace.Reset();
            m_latched_port1 = 0U;
            turbo_confirm.Reset();
        }
        const auto now_ms = static_cast<std::uint64_t>(core::clock::NowNs() / 1'000'000);
        app.feedback.StepPaused(now_ms);
        SyncEffectiveVsync(app, false);
        if (platform::IsHostInBackground())
        {
            constexpr int kBackgroundPauseWaitMs = 50;
            platform::WaitHostEventsTimeoutMs(kBackgroundPauseWaitMs);
            return true;
        }
        app.overlay.StepPaused();
        return true;
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        const int connected = app.input->ConnectedGamepadCount();
        m_router = app.input->PollRouter();
        // A partial guest frame must not retain an input from a lost device or window.
        if (app.input->ConnectedGamepadCount() < connected || !platform::IsWindowFocused() ||
            platform::IsHostInBackground())
        {
            m_latched_port1 = 0U;
        }
        const auto input_done = std::chrono::steady_clock::now();
        if (!SessionAssistsLocked(app))
        {
            const runtime::ActionMask ff_bit =
                runtime::ActionBit(runtime::InputAction::FastForward);
            if (!app.battle_ff.IsInBattle() || (m_router.shell_active & ff_bit) == 0U)
            {
                m_battle_ff_suppress_hold = false;
            }
            if (app.battle_ff.IsInBattle() && !app.overlay.IsPaused() &&
                (m_router.shell_triggers & ff_bit) != 0U)
            {
                app.battle_ff.TogglePauseForBattle();
                if (app.battle_ff.IsPausedForBattle())
                {
                    m_battle_ff_suppress_hold = true;
                }
            }
            runtime::RouterOutput ff_router = m_router;
            if (m_battle_ff_suppress_hold)
            {
                ff_router.shell_active &= ~ff_bit;
                ff_router.shell_triggers &= ~ff_bit;
            }
            app.overlay.PollFastForward(ff_router);
        }
        const bool trace_loading = UpdateLoadingTurbo(app);
        if (ConsumeWebResetRequested() && app.active_disc != nullptr && app.active_video != nullptr)
        {
            (void)CreateOrResetMachine(app, *app.active_disc, *app.active_video);
            m_loop.ResetClock();
        }
        m_pacing = ResolveTickPacingPolicy(app, m_loading_turbo);
        if (const int web_turbo = WebTurboFactor(); web_turbo > 1)
        {
            m_pacing.speed = std::max(m_pacing.speed, static_cast<unsigned>(web_turbo));
            m_pacing.uncapped_sim = false;
        }
        SyncEffectiveVsync(app, true);
        const int motion_mode = EffectiveMotionMode(app);
        const bool needs_depth_tracking =
            motion_mode > 0 ||
            (!app.options.vanilla &&
             (app.settings.radiance_cascades > 0 || app.settings.soft_shadows > 0 ||
              app.settings.ambient_occlusion > 0 || app.settings.depth_fog > 0 ||
              app.settings.depth_of_field > 0 || app.settings.diorama_details));
        ApplyPrecision(app.settings.precise_geometry, needs_depth_tracking);
        platform::gfx::SetMotionInterpolationMode(motion_mode);
        int effective_frame_limit = app.settings.frame_limit;
        if (!m_pacing.uncapped_sim)
        {
            const std::uint64_t disp_gen = platform::gfx::DisplayConfigGeneration();
            if (disp_gen != m_cached_disp_gen)
            {
                m_cached_disp_gen = disp_gen;
                const auto gpu_caps = platform::gfx::QueryGpuFeatureCapabilities();
                const bool cap_handheld = platform::gfx::IsGamescopeOrHandheldSession();
                const bool cap_low_power = gpu_caps.is_low_power_igpu ||
                                           gpu_caps.tier == platform::gfx::GpuFeatureTier::Basic;
                if (cap_handheld || cap_low_power)
                {
                    const int display_hz =
                        static_cast<int>(std::lround(platform::gfx::DisplayRefreshHz()));
                    m_cached_ceiling = cap_handheld ? display_hz : core::math::Min(display_hz, 60);
                }
                else
                {
                    m_cached_ceiling = 0;
                }
            }
            if (m_cached_ceiling >= 30 &&
                (effective_frame_limit == core::clock::kFrameLimitUnlimited ||
                 effective_frame_limit > m_cached_ceiling))
            {
                effective_frame_limit = m_cached_ceiling;
            }
        }
        m_loop.SetFrameLimit(effective_frame_limit);
        m_loop.SetDecoupledRender(!app.options.vanilla && app.settings.decoupled_render);
        m_plan = m_loop.BeginTick(m_pacing.speed, m_pacing.uncapped_sim, true);
        m_plan.input_done = input_done;
        m_plan.input_polled = true;
        should_sleep = m_plan.slept;
        m_audio_pace.Update(m_pacing, m_plan.vblanks, m_loop.VBlankHz(),
                            std::chrono::steady_clock::now());
        TracePlanEvent(m_pacing.speed, m_pacing.uncapped_sim,
                       m_pacing.mode == TickPacingMode::LoadingTurbo, m_audio_pace.factor,
                       m_plan.vblanks, should_sleep, trace_loading);
        return m_plan.vblanks;
    }

    [[nodiscard]] bool ShouldBreakLoadingBatch(const Session& app) const override
    {
        return m_loading_turbo.active && !IsImmediateLoadingTransition(app);
    }

    [[nodiscard]] bool ShouldApplyTurboBatchBudget(const Session& app) const override
    {
        return !PerfRuntimePolicy::IsDeterministicMode(app.options) && Windowed(app.options) &&
               (m_loading_turbo.active || m_pacing.mode == TickPacingMode::UncappedFastForward);
    }

    [[nodiscard]] bool IsLoadingTurboActive() const override { return m_loading_turbo.active; }

    runtime::Pads PollInput(Session& app) override
    {
        runtime::Pads pads{};
        if (app.options.soak_seed != 0 || !app.options.input_script.empty())
        {
            pads = ResolveScriptOrSoakPads(app, runtime::Pads{.port1 = m_router.game_pad});
        }
        else
        {
            m_latched_port1 =
                static_cast<std::uint16_t>(m_latched_port1 | m_router.game_pad | WebVirtualPad());
            pads = runtime::Pads{.port1 = m_latched_port1};
        }
        return pads;
    }

    void AfterStep(const runtime::VBlankStep& step) override
    {
        m_latched_port1 = step.presented ? 0U : m_latched_port1;
    }

    FrameSample Present(Session& app, unsigned vblanks, const runtime::VBlankStep& step) override
    {
        const FrameSample sample =
            PresentWithTiming(app, vblanks, m_pacing.uncapped_sim, step.presented);
        CORE_FRAME_MARK();
        return sample;
    }

    void AfterTick(Session& app, const runtime::VBlankStep& step, unsigned vblanks,
                   const FrameSample& sample) override
    {
        if (vblanks > 0U)
        {
            app.vsyncs = static_cast<std::int64_t>(step.vsync);
            app.frame = step.frame;
            LogReadyIfFirst(step.presented);
            ClearBootLockIfFirst(app, step.presented);
        }
        if (sample.presented)
        {
            app.observer.OnTick(sample, step.presented);
            RecordWebFrameSample(sample);
        }
        PollHotReload(app);
        app.overlay.AfterVBlank(m_router, true, sample, !app.start_snapshot.has_value(),
                                ui::FastForwardPoll::AlreadyPolled);
    }

    [[nodiscard]] double AudioDecimation() const override { return m_audio_pace.factor; }

private:
    void PollHotReload(Session& app)
    {
        if (!app.hot_reload->IsWatchingEnabled() ||
            (!app.settings.developer_mode && !app.options.watch_mods))
        {
            return;
        }
        constexpr std::uint64_t kHotReloadPollIntervalMs = 500U;
        const auto now_ms = static_cast<std::uint64_t>(core::clock::NowNs() / 1'000'000);
        if (m_last_hot_reload_poll_ms != 0U && now_ms >= m_last_hot_reload_poll_ms &&
            (now_ms - m_last_hot_reload_poll_ms) < kHotReloadPollIntervalMs)
        {
            return;
        }
        m_last_hot_reload_poll_ms = now_ms;
        for (const auto& ev : app.hot_reload->Poll(now_ms))
        {
            const std::string text =
                std::format("[reload:{}] {}", ReloadCategoryName(ev.category), ev.message);
            const std::string_view style = ev.ok ? "info" : "error";
            app.overlay.ShowToast(text, style);
        }
    }

    bool UpdateLoadingTurbo(const Session& app)
    {
        const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
        const bool blocking_load = IsImmediateLoadingTransition(app);
        m_loading_turbo = m_loading_controller.Plan(perf.loading_turbo, blocking_load, false);
        return blocking_load;
    }

    [[nodiscard]] int ResolveEffectiveVsyncMode(const Session& app,
                                                bool allow_override) const noexcept
    {
        if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty() ||
            (allow_override && m_pacing.override_vsync_limitless))
        {
            return platform::gfx::kVsyncLimitless;
        }
        return app.settings.vsync_mode;
    }

    void SyncEffectiveVsync(const Session& app, bool allow_override)
    {
        m_user_vsync_mode = app.settings.vsync_mode;
        const int target = ResolveEffectiveVsyncMode(app, allow_override);
        // Settings can update the GPU while a pacing override is active. The GPU
        // compares against its effective mode, including pending changes.
        m_applied_vsync_mode = target;
        platform::gfx::SetVsyncMode(target);
    }

    LoadingTurboController m_loading_controller;
    LoadingTurboPlan m_loading_turbo{};
    TickPacingPolicy m_pacing{};
    RouterOutput m_router{};
    AudioPaceTracker m_audio_pace{};
    core::StateMachine<HostRunState, CanTransitionHostRunState> m_run_state{HostRunState::Running};

    void ApplyPrecision(bool precise_geometry, bool track_depth)
    {
        if (m_applied_precise_geometry == precise_geometry && m_applied_track_depth == track_depth)
        {
            return;
        }
        m_applied_precise_geometry = precise_geometry;
        m_applied_track_depth = track_depth;
        psx::SetPrecision(precise_geometry, track_depth);
    }

    std::optional<int> m_applied_vsync_mode;
    std::optional<int> m_user_vsync_mode;
    std::optional<bool> m_applied_precise_geometry;
    std::optional<bool> m_applied_track_depth;
    std::uint16_t m_latched_port1 = 0U;
    std::uint64_t m_last_hot_reload_poll_ms = 0U;
    std::uint64_t m_cached_disp_gen = std::numeric_limits<std::uint64_t>::max();
    int m_cached_ceiling = 0;
    bool m_battle_ff_suppress_hold = false;
};

class HeadlessHost final : public IHost
{
public:
    HeadlessHost(platform::gfx::IHostVideo& video, std::chrono::steady_clock::time_point started)
        : IHost(video, false, started)
    {
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        should_sleep = false;
        m_turbo = core::math::Max(1U, TurboSpeed(app));
        m_plan = {.vblanks = m_turbo, .sim_start = std::chrono::steady_clock::now()};
        return m_turbo;
    }

    [[nodiscard]] double AudioDecimation() const override { return kSilentAudioFactor; }

    runtime::Pads PollInput(Session& app) override { return ResolveScriptOrSoakPads(app, m_pads); }

    FrameSample Present(Session& app, unsigned vblanks,
                        const runtime::VBlankStep& /*step*/) override
    {
        return PresentWithTiming(app, vblanks, true, true);
    }

    void AfterTick(Session& app, const runtime::VBlankStep& step, unsigned /*vblanks*/,
                   const FrameSample& sample) override
    {
        app.vsyncs = static_cast<std::int64_t>(step.vsync);
        app.frame = step.frame;
        const RouterOutput router = app.input->PollRouter();
        app.overlay.AfterVBlank(router, step.presented, sample);
        app.observer.OnTick(sample, step.presented);
        m_pads = {.port1 = router.game_pad};
        LogReadyIfFirst(step.presented);
    }

private:
    runtime::Pads m_pads{};
    unsigned m_turbo = 1U;
};

class EngineApplication
{
public:
    EngineApplication(Session& app, IHost& host) : m_app(app), m_host(host) {}

    void Run()
    {
        core::os::RunMainLoopPlatform(
            [](void* ctx) -> bool { return static_cast<EngineApplication*>(ctx)->Tick(); }, this);
    }

    bool Tick()
    {
        if (m_host.ShouldQuit() || m_app.updater.QuitRequested())
        {
            return false;
        }
        if (m_host.HandlePaused(m_app, m_turbo_confirm))
        {
            return true;
        }
        if (!m_app.machine)
        {
            return false;
        }
        if (!std::cmp_equal(m_app.vsyncs, m_app.machine->VSync()))
        {
            // Paused slot loads and rewind can change the timeline between host ticks.
            SyncSessionTimeline(m_app, *m_app.machine);
        }
        bool should_sleep = false;
        const unsigned vblanks = m_host.PlanTicks(m_app, should_sleep);
        if (should_sleep)
        {
            return true;
        }
        core::Metrics& metrics = core::Metrics::Instance();
        metrics.BeginFrame();
        runtime::VBlankStep step{
            .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
            .frame = m_app.frame,
            .presented = false,
            .running = true,
        };
        const bool running = RunTickSteps(step, vblanks);
        metrics.EndFrame();
        return running;
    }

private:
    bool RunTickSteps(runtime::VBlankStep& step, unsigned vblanks)
    {
        if (vblanks > 0U)
        {
            CORE_METRICS_SCOPE(core::Subsystem::Emulation);
            if (!StepVBlanks(vblanks, step))
            {
                return false;
            }
        }
        {
            CORE_METRICS_SCOPE(core::Subsystem::Present);
            const FrameSample sample = m_host.Present(m_app, vblanks, step);
            m_host.AfterTick(m_app, step, vblanks, sample);
        }
        return true;
    }

    runtime::Pads PollStepInput()
    {
        runtime::Pads step_pads = m_host.PollInput(m_app);
        const bool live_input = m_app.options.input_script.empty() && m_app.options.soak_seed == 0;
        if (live_input && !m_app.options.vanilla)
        {
            if (m_app.overlay.ApplyCardSavePadOverride(step_pads.port1))
            {
                return step_pads;
            }
            step_pads.port1 = m_app.overlay.FilterTitleSettingsPad(step_pads.port1);
        }
        int victory_step = 0;
        int victory_mode = 0;
        const bool in_victory = live_input && !m_app.options.vanilla &&
                                IsVictoryResultsActive(m_app, &victory_step, &victory_mode);
        const std::uint16_t confirm_mask =
            ResolveGameActionMask(m_app, runtime::GameInputAction::Confirm, psx::detail::kCross);
        step_pads.port1 = m_victory_guard.Apply(step_pads.port1, in_victory, victory_step,
                                                victory_mode, confirm_mask);
        step_pads.port1 =
            m_turbo_confirm.Apply(step_pads.port1,
                                  !SessionAssistsLocked(m_app) && live_input && !in_victory &&
                                      Windowed(m_app.options) && m_app.settings.turbo_confirm,
                                  m_app.frame, confirm_mask);
        return step_pads;
    }

    bool FinishVBlankStep(runtime::VBlankStep& step, bool& any_presented)
    {
        if (m_app.overlay.ProcessPendingSaveState())
        {
            SyncSessionTimeline(m_app, *m_app.machine, &step);
            any_presented = true;
            return true;
        }
        if (m_host.ShouldBreakLoadingBatch(m_app))
        {
            // Ensure the ready frame renders immediately after leaving loading turbo.
            any_presented = true;
            return true;
        }
        return false;
    }

    runtime::VBlankStep RunSingleVBlank(const runtime::Pads& step_pads, double audio_factor,
                                        bool use_async_spu, bool allow_snapshots)
    {
        m_app.features.OnVBlankAll(FeatureVBlankContext{
            .frame = m_app.frame,
            .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
            .presented = false,
            .before_step = true,
        });
        const runtime::VBlankStep step =
            StepOneVBlank(m_app, *m_app.machine, step_pads,
                          VBlankStepConfig{.audio_factor = audio_factor,
                                           .use_async_spu = use_async_spu,
                                           .allow_snapshots = allow_snapshots});
        m_app.features.OnVBlankAll(FeatureVBlankContext{
            .frame = step.frame,
            .vsync = step.vsync,
            .presented = step.presented,
            .before_step = false,
        });
        return step;
    }

    bool StepVBlanks(unsigned vblanks, runtime::VBlankStep& step)
    {
        CORE_ZONE_SCOPED_N("Session::StepVBlanks");
        const bool apply_budget = m_host.ShouldApplyTurboBatchBudget(m_app);
        const bool allow_snapshots = !m_host.IsLoadingTurboActive();
        const auto batch_start = std::chrono::steady_clock::now();
        bool any_presented = false;
        const double audio_factor = m_host.AudioDecimation();
        UpdateFlightRuntimeSettings(m_app);
        const bool use_async_spu = ConfigureAsyncSPU(m_app, *m_app.machine, vblanks, audio_factor);
        TraceTickBegin(vblanks, audio_factor);
        for (unsigned s = 0; s < vblanks; ++s)
        {
            step = RunSingleVBlank(PollStepInput(), audio_factor, use_async_spu, allow_snapshots);
            any_presented = any_presented || step.presented;
            m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
            m_app.frame = step.frame;
            if (!step.running)
            {
                step.presented = any_presented;
                return false;
            }
            if (FinishVBlankStep(step, any_presented) ||
                (apply_budget &&
                 ShouldBreakTurboBatch(s, vblanks, batch_start, std::chrono::steady_clock::now())))
            {
                break;
            }
        }
        m_app.overlay.StepPendingCardSave();
        step.presented = any_presented;
        m_host.AfterStep(step);
        return true;
    }

    Session& m_app;
    IHost& m_host;
    TurboConfirm m_turbo_confirm{};
    VictoryInputGuard m_victory_guard{};
};

} // namespace

DigestLogSystem::~DigestLogSystem() = default;

bool DigestLogSystem::IsEnabled() const noexcept
{
    return m_logger != nullptr && m_logger->IsOpen();
}

std::size_t DigestLogSystem::HeapBytes() const noexcept
{
    return m_logger ? sizeof(DigestLogger) : 0U;
}

void ApplyGameFixes(const Session& app)
{
    if (app.game != nullptr && app.game->apply_text_fixes && !SessionAssistsLocked(app))
    {
        app.game->apply_text_fixes(app.settings.fix_desert_notes);
    }
}

void RunGameLoop(Session& app, platform::gfx::IHostVideo& video,
                 std::chrono::steady_clock::time_point started)
{
    if (app.game == nullptr)
    {
        return;
    }
    const ScopedWebSession web_guard(app, video);
    if (Windowed(app.options))
    {
        WindowHost host(video, app.game->is_pal, started);
        EngineApplication(app, host).Run();
    }
    else
    {
        HeadlessHost host(video, started);
        EngineApplication(app, host).Run();
    }
}

} // namespace runtime
