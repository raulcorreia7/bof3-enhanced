#include "app/enhanced/session_mods.h"
#include "console/gpu/precision.h"
#include "console/pad_bits.h"
#include "console/snapshot.h"
#include "console/spu/audio.h"

#include "base/arena.h"
#include "base/clock.h"
#include "base/log.h"
#include "base/math.h"
#include "base/metrics.h"
#include "base/os.h"
#include "base/profile.h"
#include "base/scratch_arena.h"
#include "base/trace.h"
#include "engine/dev/hot_reload.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/diagnostics/observe.h"
#include "engine/input/keybindings.h"
#include "engine/perf_loading.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/worker.h"
#include "features/achievements/probe.h"
#include "features/cheats/cheats.h"
#include "features/feature_registry.h"
#include "features/registry.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/machine.h"
#include "runtime/sim_setup_iface.h"
#include "session.h"
#include "ui/screens/overlay.h"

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
#include <ratio>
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
constexpr double kAudioFactorEmaTauSeconds = 0.35;
constexpr double kMinAudioFactor = 1.0;
constexpr double kSilentAudioFactor = 0.0;
constexpr unsigned kNoAudioSpeed = 0U;

struct ScopedHostPresentSkip
{
    explicit ScopedHostPresentSkip(bool skip) noexcept : active(skip)
    {
        if (active)
        {
            platform::SetHostPresentSkip(true);
        }
    }

    ScopedHostPresentSkip(const ScopedHostPresentSkip&) = delete;
    ScopedHostPresentSkip& operator=(const ScopedHostPresentSkip&) = delete;

    ~ScopedHostPresentSkip() noexcept
    {
        if (active)
        {
            platform::SetHostPresentSkip(false);
        }
    }

    bool active = false;
};

int EffectiveMotionMode(const Session& app, bool turbo_active) noexcept
{
    if (app.options.vanilla || app.achievements.Hardcore() || turbo_active)
    {
        return 0;
    }
    return app.settings.motion_interpolation;
}

bool DumpVRAM(const Session& app, const VBlankAnchor& at)
{
    int width = 0;
    int height = 0;
    const std::string file = core::FormatAnchorPath(app.options.dump_path, at);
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
        const std::uint64_t wanted = std::max(pending.saved_vsync, kMinBootRestoreWaitVSync);
        const std::uint64_t deadline =
            crash_backup ? std::min(wanted, kMaxCrashRecoveryWaitVSync) : wanted;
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
        app.suspend_restore_failed = true;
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
    SyncRestoredRng(machine, &app.settings, app.options.vanilla);
    app.live_audio.Flush();
    app.live_audio.ArmSmoothRamp();
    app.overlay.ResetRewindHistory(machine.VSync());
    if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->MarkRestoredTimeline();
    }
}

void ApplyStartSnapshot(Session& app, runtime::Machine& machine,
                        const runtime::StartSnapshot& pending, bool suspend)
{
    const bool mismatch = SnapshotCallersMismatch(machine, pending);
    const auto result =
        mismatch ? psx::SnapshotError::NotAtBoundary : machine.Restore(pending.bytes);
    const auto detail = mismatch ? kResumeHint : psx::SnapshotErrorString(result);
    app.start_snapshot.reset();
    if (result == psx::SnapshotError::Ok)
    {
        NotifyStartSnapshotRestored(app, machine);
    }
    if (suspend)
    {
        FinishSuspendRestore(app, result, detail);
    }
    else if (result == psx::SnapshotError::Ok && app.crash_backup_restore)
    {
        app.crash_backup_restore = false;
        core::Log::Info("state", R"(resumed crash backup "{}")",
                        app.options.load_snapshot.string());
        app.crash_backup.ResolvePendingRecovery();
    }
    else if (result != psx::SnapshotError::Ok && app.crash_backup_restore)
    {
        FailCrashBackupRestore(
            app, mismatch ? "the game did not reach the point where it was saved" : detail,
            result != psx::SnapshotError::NotAtBoundary && !machine.CanSnapshot());
    }
    else if (result != psx::SnapshotError::Ok)
    {
        core::Log::Error("snapshot", R"(failed to restore snapshot "{}": {})",
                         app.options.load_snapshot.string(), detail);
        ShutdownSession(app, 1, "failed to restore snapshot");
        std::_Exit(1);
    }
}

void MaybeApplyStartSnapshotAndSimSetup(Session& app, runtime::Machine& machine)
{
    const bool suspend = app.options.load_snapshot.empty();
    // Event-relative scripts need their boot history. Absolute recordings can jump directly.
    if (app.start_snapshot && !app.script.events.empty() &&
        machine.VSync() < app.start_snapshot->saved_vsync)
    {
        return;
    }
    if (app.start_snapshot && ReadyToRestoreStartSnapshot(*app.start_snapshot, machine, suspend,
                                                          app.crash_backup_restore))
    {
        ApplyStartSnapshot(app, machine, *app.start_snapshot, suspend);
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
    core::ScratchLease lease;
    lease.Acquire();
    core::ArenaScope scope(core::SharedScratchArena());
    std::span<const std::uint8_t> view;
    if (machine.SnapshotToArena(core::SharedScratchArena(), view) != psx::SnapshotError::Ok)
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
    CCrashReporter* reporter = app.flight.Reporter();
    const bool want_flight = reporter != nullptr && reporter->CapturesSnapshots();
    const bool want_backup = app.crash_backup.IsEnabled();
    const bool want_autosave = app.auto_save_area.IsEnabled();
    if ((!want_flight && !want_backup && !want_autosave) || !machine.CanSnapshot())
    {
        return;
    }
    if (want_flight && step.frame >= app.next_flight_snapshot_frame &&
        machine.Snapshot(reporter->NextSnapshotBuffer()) == psx::SnapshotError::Ok)
    {
        reporter->PublishSnapshot(step.vsync, step.frame);
        app.next_flight_snapshot_frame = step.frame + kDefaultSnapshotIntervalFrames;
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
    if (platform::DigestLogger* digest = app.digest_log.Logger();
        digest != nullptr && digest->IsOpen())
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
        if (!machine.CanSnapshot())
        {
            return;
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
    return std::min(app.options.turbo, kMaxFastForwardSpeed);
}

} // namespace

namespace
{

runtime::VBlankStep RunGameStep(Session& app, runtime::Machine& machine, const runtime::Pads& pads)
{
    CORE_ZONE_SCOPED_N("Session::RunGameStep");
    StepSessionScripts(app, pads.port1);
    SyncSessionAssistPolicy(app);
    const bool was_hardcore = app.achievements.Hardcore();
    runtime::Pads effective_pads = pads;
    effective_pads.port1 = ApplySessionScriptInputs(app, pads.port1);
    const auto step = machine.RunVBlank(effective_pads);
    if (step.running)
    {
        app.achievements.Frame();
        for (const auto& toast : app.achievements.TakePendingToasts())
        {
            std::string_view style = "info";
            if (toast.kind == runtime::ToastKind::Success)
            {
                style = "success";
            }
            else if (toast.kind == runtime::ToastKind::Error)
            {
                style = "error";
            }
            app.overlay.ShowToast(toast.text, style);
        }
        if (app.achievements.Hardcore() != was_hardcore)
        {
            SyncSessionAssistPolicy(app);
            ApplyGameFixes(app);
        }
    }
    return step;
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
        step.vsync = machine.VSync();
        step.frame = machine.FrameCount();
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
    const psx::AudioStats as = app.live_audio.Stats();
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
    static_cast<platform::AudioOut*>(user)->PushVBlank(pcm, factor);
}

bool ConfigureAsyncSPU(Session& app, runtime::Machine& machine, double audio_factor)
{
    const bool use_async = !app.audio_out.IsOpen() && (app.digest_log.Logger() == nullptr ||
                                                       !app.digest_log.Logger()->IsOpen());
    if (use_async)
    {
        machine.SetAsyncAudioReady(&PushAsyncAudio, &app.live_audio, audio_factor);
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
        app.live_audio.SetStepStats(step_us, psx::ActiveSPUVoices());
        if (step.running)
        {
            const std::span<const std::int16_t> pcm = machine.Audio();
            app.live_audio.PushVBlank(pcm, audio_factor);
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

runtime::VBlankStep StepOneVBlank(Session& app, runtime::Machine& machine,
                                  const runtime::Pads& pads, double audio_factor)
{
    if (std::ranges::binary_search(app.script.card_saves,
                                   static_cast<std::int64_t>(machine.VSync())) &&
        !OpenCardSave(app))
    {
        core::Log::Error("input", "card save unavailable at VBlank {}", machine.VSync());
        ShutdownSession(app, 1, "recorded card save unavailable");
        std::_Exit(1);
    }
    UpdateFlightRuntimeSettings(app);
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter != nullptr)
    {
        reporter->RecordVBlank(machine.VSync(), pads.port1);
    }
    const bool use_async_spu = ConfigureAsyncSPU(app, machine, audio_factor);
    constexpr float kNsPerUs = 1000.0F;
    const auto step_t0 = std::chrono::steady_clock::now();
    runtime::VBlankStep step = RunGameStep(app, machine, pads);
    const auto step_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - step_t0)
                             .count();
    FinishStepAudio(app, machine, step, use_async_spu, audio_factor,
                    static_cast<float>(step_ns) / kNsPerUs);
    if (reporter != nullptr)
    {
        reporter->NoteFrame(step.frame);
    }
    if (step.running)
    {
        ObserveVBlank(app, machine, step);
        MaybeCaptureBackgroundSnapshots(app, machine, step);
    }
    TraceVBlankEvent(app, step, audio_factor, step_ns);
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

unsigned FastForwardSpeed(const Session& app)
{
    if (SessionAssistsLocked(app))
    {
        return 1U;
    }
    const unsigned turbo = TurboSpeed(app);
    if (turbo != 0U)
    {
        return turbo;
    }
    return std::max(
        {TitleLoadSpeed(app), app.overlay.FastForwardSteps(), app.battle_ff.ActiveSteps()});
}

bool IsFastForwardUncapped(const Session& app)
{
    return !SessionAssistsLocked(app) &&
           (app.overlay.IsUncappedFastForward() || app.battle_ff.IsUncapped());
}

FrameSample CaptureFrameSample(const Session& app, const platform::PacedTickTiming& timing,
                               unsigned vblanks, unsigned audio_factor)
{
    const platform::FrameVideoStats vs = platform::GetFrameVideoStats();
    const psx::AudioStats as = app.live_audio.Stats();
    const auto gpu_ms = timing.presented ? static_cast<float>(vs.draw_time_ms) : 0.0F;
    return FrameSample{
        .total_ms = timing.total_ms,
        .sim_ms = timing.sim_ms,
        .input_step_ms = timing.input_step_ms,
        .gpu_ms = gpu_ms,
        .present_ms = timing.presented ? std::max(0.0F, timing.present_wall_ms - gpu_ms) : 0.0F,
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

    [[nodiscard]] bool IsGameplayTurbo() const noexcept
    {
        return mode == TickPacingMode::CappedFastForward ||
               mode == TickPacingMode::UncappedFastForward;
    }
};

TickPacingPolicy ResolveTickPacingPolicy(const Session& app, const LoadingTurboPlan& loading_turbo)
{
    const bool explicit_uncapped = app.options.unthrottled || IsFastForwardUncapped(app) ||
                                   app.settings.vsync_mode == platform::kVsyncLimitless;
    const unsigned ff_speed = FastForwardSpeed(app);
    if (explicit_uncapped)
    {
        return {
            .mode = TickPacingMode::UncappedFastForward,
            .speed = ff_speed,
            .uncapped_sim = true,
            .override_vsync_limitless = app.options.unthrottled,
            .silence_audio = true,
        };
    }
    if (loading_turbo.active)
    {
        // Keep driver VSync untouched (no Vulkan swapchain recreation) and silence audio during
        // sustained loading screens so accelerated VBlanks never pitch-shift or glitch sound.
        return {
            .mode = TickPacingMode::LoadingTurbo,
            .speed = std::max(ff_speed, loading_turbo.batch_vblanks),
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
    IHost(platform::IHostVideo& video, bool is_pal, std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started), m_loop(is_pal)
    {
    }

    virtual ~IHost() = default;

    [[nodiscard]] virtual bool ShouldQuit() const { return platform::QuitRequested(); }

    virtual bool HandlePaused(Session& /*app*/) { return false; }

    virtual unsigned PlanTicks(Session& app, bool& should_sleep) = 0;
    [[nodiscard]] virtual double AudioDecimation() const = 0;
    virtual runtime::Pads PollInput(Session& app) = 0;

    virtual void AfterStep(const runtime::VBlankStep& /*step*/) {}

    [[nodiscard]] virtual bool ShouldBreakLoadingBatch(const Session& /*app*/) const
    {
        return false;
    }

    virtual void OnLoadingBatchExited() {}

    [[nodiscard]] virtual GameplayTurboPlan BeginGameplayTurboBatch(const Session& /*app*/) const
    {
        return {};
    }

    virtual void EndGameplayTurboBatch(const GameplayTurboPlan& /*plan*/,
                                       bool /*any_host_presented*/)
    {
    }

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
        if (!presented || app.boot_lock_cleared || app.boot_lock_path.empty())
        {
            return;
        }
        app.boot_lock_cleared = true;
        std::error_code ec;
        std::filesystem::remove(app.boot_lock_path, ec);
    }

    platform::IHostVideo& m_video;
    std::chrono::steady_clock::time_point m_started;
    platform::PacedLoop m_loop;
    platform::PacedPlan m_plan{};
    bool m_first_frame = true;
};

class CWindowHost final : public IHost
{
public:
    CWindowHost(platform::IHostVideo& video, bool is_pal,
                std::chrono::steady_clock::time_point started)
        : IHost(video, is_pal, started)
    {
    }

    ~CWindowHost() override
    {
        if (m_ff_vsync_overridden)
        {
            platform::SetVsyncMode(m_saved_vsync_mode);
        }
    }

    [[nodiscard]] bool ShouldQuit() const override
    {
        platform::PollHostEvents();
        return platform::QuitRequested();
    }

    bool HandlePaused(Session& app) override
    {
        const bool paused = app.overlay.IsPaused();
        if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
        {
            reporter->SetPaused(paused);
        }
        m_loop.SetPaused(paused);
        if (!paused)
        {
            if (m_was_paused)
            {
                m_was_paused = false;
                m_loop.ResetClock();
                const int motion_mode = EffectiveMotionMode(app, IsTurboActive());
                platform::SetMotionInterpolationAlpha(0.0F);
                psx::SetPrecision(app.settings.precise_geometry, motion_mode > 0);
                platform::SetMotionInterpolationMode(motion_mode);
            }
            return false;
        }
        if (!m_was_paused)
        {
            app.feedback.StopAll();
        }
        m_was_paused = true;
        const auto now_ms =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        app.feedback.StepPaused(now_ms);
        SyncFastForwardVsync(app, false);
        m_loading_controller.Reset();
        m_loading_turbo = {};
        m_gameplay_turbo.Reset();
        m_pacing = {};
        m_loop.ResetClock();
        m_audio_factor = kMinAudioFactor;
        m_audio_ema = kMinAudioFactor;
        m_audio_ema_valid = false;
        m_has_plan_time = false;
        m_latched_port1 = 0U;
        app.overlay.StepPaused();
        return true;
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        const std::uint64_t input_source_ns = platform::TakePendingInputTimestampNs();
        if (input_source_ns != 0U)
        {
            if (m_pending_interaction != 0U)
            {
                (void)core::Metrics::Instance().MarkInteractionPresented(m_pending_interaction);
            }
            m_pending_interaction = core::Metrics::Instance().BeginInteraction(input_source_ns);
        }
        m_router = app.input.PollRouter();
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionMapped(m_pending_interaction);
        }
        const auto input_done = std::chrono::steady_clock::now();
        if (!SessionAssistsLocked(app))
        {
            app.overlay.PollFastForward(m_router);
        }
        const bool trace_loading = UpdateLoadingTurbo(app, input_done);
        m_pacing = ResolveTickPacingPolicy(app, m_loading_turbo);
        SyncFastForwardVsync(app, true);
        const bool turbo_active = IsTurboActive();
        if (turbo_active != m_was_turbo)
        {
            m_was_turbo = turbo_active;
            platform::ResetFieldMotion();
        }
        const int motion_mode = EffectiveMotionMode(app, turbo_active);
        psx::SetPrecision(app.settings.precise_geometry, motion_mode > 0);
        platform::SetMotionInterpolationMode(motion_mode);
        m_loop.SetFrameLimit(app.settings.frame_limit);
        m_loop.SetDecoupledRender(!app.options.vanilla && app.settings.decoupled_render);
        m_plan = m_loop.BeginTick(m_pacing.speed, m_pacing.uncapped_sim, true);
        m_plan.input_done = input_done;
        m_plan.input_polled = true;
        should_sleep = m_plan.slept;
        UpdateAudioFactor(std::chrono::steady_clock::now());
        TracePlanEvent(m_pacing.speed, m_pacing.uncapped_sim,
                       m_pacing.mode == TickPacingMode::LoadingTurbo, m_audio_factor,
                       m_plan.vblanks, should_sleep, trace_loading);
        return m_plan.vblanks;
    }

    [[nodiscard]] bool ShouldBreakLoadingBatch(const Session& app) const override
    {
        return m_loading_turbo.active && !IsImmediateLoadingTransition(app);
    }

    void OnLoadingBatchExited() override { m_loading_turbo.skip_present = false; }

    [[nodiscard]] GameplayTurboPlan BeginGameplayTurboBatch(const Session& app) const override
    {
        GameplayTurboPlan plan = m_gameplay_turbo.Plan(IsGameplayTurboActive(app));
        if (m_pacing.mode == TickPacingMode::CappedFastForward)
        {
            plan.force_render_all = true;
        }
        return plan;
    }

    void EndGameplayTurboBatch(const GameplayTurboPlan& plan, bool any_host_presented) override
    {
        m_gameplay_turbo.RecordBatch(plan.active, any_host_presented);
    }

    runtime::Pads PollInput(Session& app) override
    {
        runtime::Pads pads{};
        if (app.options.soak_seed != 0 || !app.options.input_script.empty())
        {
            pads = ResolveScriptOrSoakPads(app, runtime::Pads{.port1 = m_router.game_pad});
        }
        else
        {
            m_latched_port1 = static_cast<std::uint16_t>(m_latched_port1 | m_router.game_pad);
            pads = runtime::Pads{.port1 = m_latched_port1};
        }
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionConsumed(m_pending_interaction);
        }
        return pads;
    }

    void AfterStep(const runtime::VBlankStep& step) override
    {
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionSimulated(m_pending_interaction);
        }
        m_latched_port1 = step.presented ? 0U : m_latched_port1;
    }

    FrameSample Present(Session& app, unsigned vblanks, const runtime::VBlankStep& step) override
    {
        if (m_loading_turbo.active && m_loading_turbo.skip_present)
        {
            const auto now = std::chrono::steady_clock::now();
            const auto sim_ms = static_cast<float>(
                std::chrono::duration<double, std::milli>(now - m_plan.sim_start).count());
            const psx::AudioStats as = app.live_audio.Stats();
            return FrameSample{.total_ms = sim_ms,
                               .sim_ms = sim_ms,
                               .audio_fill_ms = as.ring_fill_ms,
                               .vblanks = vblanks,
                               .audio_target_ms = as.target_fill_ms,
                               .audio_drc_ratio = as.drc_ratio,
                               .audio_underruns = as.underruns,
                               .audio_overflows = as.overflows,
                               .device_sample_rate = as.device_sample_rate,
                               .audio_factor = static_cast<unsigned>(std::lround(m_audio_factor))};
        }
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionPresented(m_pending_interaction);
            m_pending_interaction = 0U;
        }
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
        if (sample.presented && sample.vblanks > 0U)
        {
            app.observer.OnTick(sample, step.presented);
        }
        PollHotReload(app);
        app.overlay.AfterVBlank(m_router, true, sample, !app.start_snapshot.has_value());
    }

    [[nodiscard]] double AudioDecimation() const override { return m_audio_factor; }

private:
    void PollHotReload(Session& app)
    {
        if (!app.hot_reload.IsWatchingEnabled() ||
            (!app.settings.developer_mode && !app.options.watch_mods))
        {
            return;
        }
        constexpr std::uint64_t kHotReloadPollIntervalMs = 500U;
        const auto now_ms =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
        if (m_last_hot_reload_poll_ms != 0U && now_ms >= m_last_hot_reload_poll_ms &&
            (now_ms - m_last_hot_reload_poll_ms) < kHotReloadPollIntervalMs)
        {
            return;
        }
        m_last_hot_reload_poll_ms = now_ms;
        for (const auto& ev : app.hot_reload.Poll(now_ms))
        {
            const std::string text =
                std::format("[reload:{}] {}", ReloadCategoryName(ev.category), ev.message);
            app.overlay.ShowToast(text, ev.ok ? "info" : "error");
        }
    }

    [[nodiscard]] bool IsTurboActive() const noexcept
    {
        return m_pacing.speed > 1U || m_loading_turbo.active;
    }

    [[nodiscard]] bool IsGameplayTurboActive(const Session& app) const noexcept
    {
        return !m_loading_turbo.active && !PerfRuntimePolicy::IsDeterministicMode(app.options) &&
               Windowed(app.options) && m_pacing.mode == TickPacingMode::UncappedFastForward;
    }

    bool UpdateLoadingTurbo(const Session& app, std::chrono::steady_clock::time_point input_done)
    {
        const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
        const bool blocking_load = IsImmediateLoadingTransition(app);
        m_loading_turbo =
            m_loading_controller.Plan(perf.loading_turbo, blocking_load, false, input_done);
        return blocking_load;
    }

    void UpdateAudioFactor(std::chrono::steady_clock::time_point now)
    {
        if (m_pacing.silence_audio)
        {
            m_audio_factor = kSilentAudioFactor;
            m_audio_ema_valid = false;
            m_audio_speed = kNoAudioSpeed;
            m_has_plan_time = false;
            return;
        }
        const unsigned speed = m_pacing.speed;
        if (speed <= 1U)
        {
            // At 1x speed, resampler DRC absorbs normal clock drift without WSOLA.
            m_audio_factor = m_audio_ema = kMinAudioFactor;
            m_audio_ema_valid = m_has_plan_time = false;
            m_audio_speed = speed;
            return;
        }
        if (m_plan.vblanks == 0U)
        {
            return;
        }
        const double dt =
            m_has_plan_time ? std::chrono::duration<double>(now - m_last_plan_tp).count() : 0.0;
        m_last_plan_tp = now;
        m_has_plan_time = true;
        const auto max_factor =
            static_cast<double>(std::min(speed, platform::PacedLoop::kMaxBatchVBlanks));
        if (!m_audio_ema_valid || speed != m_audio_speed)
        {
            m_audio_factor = max_factor;
            m_audio_ema = m_audio_factor;
            m_audio_ema_valid = true;
            m_audio_speed = speed;
            return;
        }
        if (dt <= 0.0)
        {
            return;
        }
        // Track executed console VBlanks per wall second during capped fast-forward so a slow
        // host matches actual throughput instead of starving the audio ring.
        const double vblank_hz = m_loop.VBlankHz();
        const double measured = core::Clamp(static_cast<double>(m_plan.vblanks) / (vblank_hz * dt),
                                            kMinAudioFactor, max_factor);
        const double alpha = 1.0 - std::exp(-dt / kAudioFactorEmaTauSeconds);
        m_audio_ema += alpha * (measured - m_audio_ema);
        m_audio_factor = core::Clamp(m_audio_ema, kMinAudioFactor, max_factor);
    }

    void SyncFastForwardVsync(const Session& app, bool allow_override)
    {
        const bool want =
            app.options.unthrottled || (allow_override && m_pacing.override_vsync_limitless);
        if (want)
        {
            if (!m_ff_vsync_overridden)
            {
                m_saved_vsync_mode = app.settings.vsync_mode;
            }
            platform::SetVsyncMode(platform::kVsyncLimitless);
            m_ff_vsync_overridden = true;
            return;
        }
        if (!m_ff_vsync_overridden)
        {
            return;
        }
        m_ff_vsync_overridden = false;
        platform::SetVsyncMode(allow_override ? app.settings.vsync_mode : m_saved_vsync_mode);
    }

    LoadingTurboController m_loading_controller;
    LoadingTurboPlan m_loading_turbo{};
    GameplayTurboController m_gameplay_turbo;
    TickPacingPolicy m_pacing{};
    RouterOutput m_router{};
    std::uint16_t m_latched_port1 = 0U;
    bool m_ff_vsync_overridden = false;
    bool m_was_paused = false;
    bool m_was_turbo = false;
    double m_audio_factor = kMinAudioFactor;
    double m_audio_ema = kMinAudioFactor;
    bool m_audio_ema_valid = false;
    unsigned m_audio_speed = kNoAudioSpeed;
    std::chrono::steady_clock::time_point m_last_plan_tp{};
    bool m_has_plan_time = false;
    int m_saved_vsync_mode = platform::kVsyncOff;
    std::uint64_t m_last_hot_reload_poll_ms = 0U;
    core::InteractionToken m_pending_interaction = 0U;
};

class CHeadlessHost final : public IHost
{
public:
    CHeadlessHost(platform::IHostVideo& video, std::chrono::steady_clock::time_point started)
        : IHost(video, false, started)
    {
    }

    unsigned PlanTicks(Session& app, bool& should_sleep) override
    {
        should_sleep = false;
        m_turbo = std::max(1U, TurboSpeed(app));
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
        const RouterOutput router = app.input.PollRouter();
        app.overlay.AfterVBlank(router, step.presented, sample);
        app.observer.OnTick(sample, step.presented);
        m_pads = {.port1 = router.game_pad};
        LogReadyIfFirst(step.presented);
    }

private:
    runtime::Pads m_pads{};
    unsigned m_turbo = 1U;
};

class CApp
{
public:
    CApp(Session& app, IHost& host) : m_app(app), m_host(host) {}

    void Run()
    {
        core::RunMainLoopPlatform([](void* ctx) -> bool { return static_cast<CApp*>(ctx)->Tick(); },
                                  this);
    }

    bool Tick()
    {
        if (m_host.ShouldQuit() || m_app.updater.QuitRequested())
        {
            return false;
        }
        if (m_host.HandlePaused(m_app))
        {
            m_turbo_confirm.Reset();
            return true;
        }
        if (!m_app.machine)
        {
            return false;
        }
        SyncTimelineFromMachine();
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
    void SyncTimelineFromMachine()
    {
        // Paused slot loads and rewind can change the timeline between host ticks.
        if (std::cmp_equal(m_app.vsyncs, m_app.machine->VSync()))
        {
            return;
        }
        m_app.next_flight_snapshot_frame = 0;
        m_app.vsyncs = static_cast<std::int64_t>(m_app.machine->VSync());
        m_app.frame = m_app.machine->FrameCount();
    }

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
        step_pads.port1 =
            m_turbo_confirm.Apply(step_pads.port1,
                                  !SessionAssistsLocked(m_app) && live_input &&
                                      Windowed(m_app.options) && m_app.settings.turbo_confirm,
                                  m_app.frame, psx::detail::kCross);
        return step_pads;
    }

    bool FinishVBlankStep(runtime::VBlankStep& step, bool& any_presented)
    {
        if (m_app.overlay.ProcessPendingSaveState())
        {
            m_app.next_flight_snapshot_frame = 0;
            step.vsync = m_app.machine->VSync();
            step.frame = m_app.machine->FrameCount();
            m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
            m_app.frame = step.frame;
            any_presented = true;
            return true;
        }
        m_app.overlay.StepPendingCardSave();
        if (m_host.ShouldBreakLoadingBatch(m_app))
        {
            m_host.OnLoadingBatchExited();
            // Ensure the ready frame renders immediately after leaving loading turbo.
            any_presented = true;
            return true;
        }
        return false;
    }

    runtime::VBlankStep RunSingleVBlank(const runtime::Pads& step_pads, double audio_factor)
    {
        m_app.features.OnVBlankAll(FeatureVBlankContext{
            .frame = m_app.frame,
            .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
            .presented = false,
            .before_step = true,
        });
        const runtime::VBlankStep step =
            StepOneVBlank(m_app, *m_app.machine, step_pads, audio_factor);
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
        const GameplayTurboPlan turbo_plan = m_host.BeginGameplayTurboBatch(m_app);
        const auto batch_start = std::chrono::steady_clock::now();
        bool any_presented = false;
        bool any_host_presented = false;
        const double audio_factor = m_host.AudioDecimation();
        TraceTickBegin(vblanks, audio_factor);
        for (unsigned s = 0; s < vblanks; ++s)
        {
            const bool skip_host_this = turbo_plan.ShouldSkipHostPresent(s, vblanks);
            // Keep canonical PS1 VRAM/state exact on skipped VBlanks while preserving host
            // rendering across the trailing cadence window during live gameplay turbo.
            const ScopedHostPresentSkip skip_host(skip_host_this);
            step = RunSingleVBlank(PollStepInput(), audio_factor);
            any_presented = any_presented || step.presented;
            any_host_presented = any_host_presented || (step.presented && !skip_host_this);
            m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
            m_app.frame = step.frame;
            if (!step.running)
            {
                m_host.EndGameplayTurboBatch(turbo_plan, any_host_presented);
                step.presented = any_presented;
                return false;
            }
            if (FinishVBlankStep(step, any_presented) ||
                (turbo_plan.active &&
                 turbo_plan.ShouldBreakBatch(s, vblanks, batch_start,
                                             std::chrono::steady_clock::now())))
            {
                break;
            }
        }
        m_host.EndGameplayTurboBatch(turbo_plan, any_host_presented);
        step.presented = any_presented;
        m_host.AfterStep(step);
        return true;
    }

    Session& m_app;
    IHost& m_host;
    TurboConfirm m_turbo_confirm{};
};

} // namespace

void ApplyGameFixes(const Session& app)
{
    if (app.game->apply_text_fixes && !SessionAssistsLocked(app))
    {
        app.game->apply_text_fixes(app.settings.fix_desert_notes);
    }
}

void RunGameLoop(Session& app, platform::IHostVideo& video,
                 std::chrono::steady_clock::time_point started)
{
    if (Windowed(app.options))
    {
        CWindowHost host(video, app.game->is_pal, started);
        CApp(app, host).Run();
    }
    else
    {
        CHeadlessHost host(video, started);
        CApp(app, host).Run();
    }
}

} // namespace runtime
