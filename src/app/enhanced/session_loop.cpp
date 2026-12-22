#ifdef ENGINE_MOD_MANAGER
  #include "console/gpu/scene.h"

  #include "base/build_info.h"
  #include "base/strings.h"
  #include "engine/settings/settings_table.h"
  #include "features/mods/script_session.h"
  #include "features/mods/v1/vm.h"
#endif
#include "console/cdrom/cd.h"
#include "console/gpu/precision.h"
#include "console/pad_bits.h"
#include "console/snapshot.h"
#include "console/spu/audio.h"

#include "base/arena.h"
#include "base/clock.h"
#include "base/log.h"
#include "base/math.h"
#include "base/metrics.h"
#include "base/profile.h"
#include "base/trace.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/diagnostics/observe.h"
#include "engine/input/keybindings.h"
#include "engine/perf_loading.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/worker.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#include "platform/video/render_overrides.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/machine.h"
#include "session.h"
#include "ui/screens/overlay.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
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

bool DumpVram(const Session& app, const VBlankAnchor& at)
{
    int width = 0;
    int height = 0;
    const std::string file = core::FormatAnchorPath(app.options.dump_path, at);
    if (frontend::SaveVramPpm(file, &width, &height))
    {
        core::Log::Info("video", "wrote the {}x{} px VRAM image to \"{}\"", width, height, file);
        return true;
    }
    core::Log::Error("video", "cannot write the VRAM image to \"{}\"", file);
    return false;
}

void DumpDueVram(Session& app, std::int64_t vblank)
{
    const std::vector<VBlankAnchor>& dumps = app.options.dump_at;
    app.dumped.resize(dumps.size(), false);
    for (std::size_t i = 0; i < dumps.size(); ++i)
    {
        const std::optional<std::int64_t> base = app.observer.EventVBlank(dumps[i].event);
        if (!app.dumped[i] && base && vblank >= *base + dumps[i].offset)
        {
            app.dumped[i] = true;
            app.dump_failed = !DumpVram(app, dumps[i]) || app.dump_failed;
        }
    }
    if (!dumps.empty() && std::ranges::all_of(app.dumped, [](bool done) { return done; }))
    {
        ShutdownSession(app, 0, "--dump-vram");
        std::_Exit(app.dump_failed ? 1 : 0);
    }
}

machine::Pads SoakInput(Session& app)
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
        if ((app.soak_buttons & (psx::PadBit::kSelect | psx::PadBit::kStart)) ==
            (psx::PadBit::kSelect | psx::PadBit::kStart))
        {
            app.soak_buttons &= static_cast<std::uint16_t>(~psx::PadBit::kSelect);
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

machine::Pads ScriptInput(const Session& app)
{
    return {.port1 = SampleInputScript(app.script, app.vsyncs, &LookupObserverEventVBlank,
                                       &app.observer, app.game->gameplay.read_party_pos)};
}

machine::Pads ResolveScriptOrSoakPads(Session& app, const machine::Pads& fallback)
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

bool ReadyToRestoreStartSnapshot(const machine::StartSnapshot& pending,
                                 const machine::Machine& machine, bool suspend, bool crash_backup)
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

bool SnapshotCallersMismatch(const machine::Machine& machine, const machine::StartSnapshot& pending)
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

void NotifyStartSnapshotRestored(Session& app, machine::Machine& machine)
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

void ApplyStartSnapshot(Session& app, machine::Machine& machine,
                        const machine::StartSnapshot& pending, bool suspend)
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

void MaybeApplyStartSnapshotAndSimSetup(Session& app, machine::Machine& machine)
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

bool CaptureMachineSnapshot(const machine::Machine& machine, SnapshotFileWriter& writer,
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

void MaybeCaptureBackgroundSnapshots(Session& app, const machine::Machine& machine,
                                     const machine::VBlankStep& step)
{
    if (!step.presented || !machine.CanSnapshot() || app.start_snapshot)
    {
        return;
    }
    if (CCrashReporter* reporter = app.flight.Reporter();
        reporter != nullptr && reporter->CapturesSnapshots() &&
        step.frame >= app.next_flight_snapshot_frame)
    {
        if (machine.Snapshot(reporter->NextSnapshotBuffer()) == psx::SnapshotError::Ok)
        {
            reporter->PublishSnapshot(step.vsync, step.frame);
            app.next_flight_snapshot_frame = step.frame + kDefaultSnapshotIntervalFrames;
        }
    }
    const std::size_t img_count = machine.Images().Installed().size();
    if (app.crash_backup.ShouldCapture(step.vsync, img_count) &&
        CaptureMachineSnapshot(machine, app.crash_backup.Writer(), app.crash_backup.BackupPath(),
                               &app.disk_worker))
    {
        app.crash_backup.RecordCapture(step.vsync, img_count);
    }
    if (app.auto_save_area.ShouldCapture(step.vsync) &&
        CaptureMachineSnapshot(machine, app.auto_save_area.Writer(), app.auto_save_area.SavePath(),
                               &app.disk_worker))
    {
        app.auto_save_area.MarkCaptured();
    }
}

void RecordVBlankDigest(Session& app, const machine::Machine& machine,
                        const machine::VBlankStep& step)
{
    if (frontend::DigestLogger* digest = app.digest_log.Logger();
        digest != nullptr && digest->IsOpen())
    {
        digest->RecordVBlank(step.vsync, machine.Audio());
    }
}

void ObserveVBlank(Session& app, const machine::Machine& machine, const machine::VBlankStep& step)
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
    DumpDueVram(app, vblank);
}

unsigned TurboSpeed(const Session& app)
{
    if (app.options.vanilla || app.options.turbo < kMinFastForwardSpeed)
    {
        return 0U;
    }
    return std::min(app.options.turbo, kMaxFastForwardSpeed);
}

#ifdef ENGINE_MOD_MANAGER
constexpr int kMaxRumbleStrength = 100;

std::string FormatScriptSettingValue(const SettingSpec& spec, const Settings& s)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        return spec.get_bool(s) ? "true" : "false";
    }
    if (spec.type == SettingType::Choice && spec.get_int != nullptr)
    {
        return std::string(ChoiceConfigName(spec, spec.get_int(s)));
    }
    if (spec.type == SettingType::IntRange && spec.get_int != nullptr)
    {
        return std::to_string(spec.get_int(s));
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        return std::to_string(spec.get_float(s));
    }
    return spec.get_string != nullptr ? spec.get_string(s) : std::string{};
}

bool ApplyScriptSettingValue(const SettingSpec& spec, Settings& s, std::string_view val)
{
    const std::string lower = core::LowerAscii(val);
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(s, lower == "1" || lower == "true" || lower == "on");
        return true;
    }
    if (spec.type == SettingType::Choice && spec.set_int != nullptr)
    {
        for (const ChoiceOption& opt : spec.choices)
        {
            if (opt.config_name == lower || core::LowerAscii(opt.label) == lower)
            {
                spec.set_int(s, opt.value);
                return true;
            }
        }
        return false;
    }
    if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        const long parsed = std::strtol(std::string(val).c_str(), nullptr, 10);
        spec.set_int(s, static_cast<int>(core::Clamp<long>(parsed, spec.int_min, spec.int_max)));
        return true;
    }
    if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        const float parsed = std::strtof(std::string(val).c_str(), nullptr);
        spec.set_float(s, core::Clamp(parsed, spec.float_min, spec.float_max));
        return true;
    }
    if (spec.set_string != nullptr)
    {
        spec.set_string(s, val);
        return true;
    }
    return false;
}

#endif

} // namespace

#ifdef ENGINE_MOD_MANAGER
namespace
{
frontend::RenderAtmosphereOverride ToFrontendAtmosphere(const modding::v1::RenderAtmosphereSpec& s)
{
    frontend::RenderAtmosphereOverride out;
    if (s.region.has_value())
    {
        out.region = static_cast<SceneEnvironment>(*s.region);
    }
    out.day_phase = s.day_phase;
    out.sun_azimuth = s.sun_azimuth;
    out.radiance_gain = s.radiance_gain;
    out.radiance_reach = s.radiance_reach;
    out.shadow_strength = s.shadow_strength;
    out.ao_strength = s.ao_strength;
    out.rim_strength = s.rim_strength;
    out.shaft_strength = s.shaft_strength;
    out.fog_density = s.fog_density;
    out.fog_color = s.fog_color;
    out.weather = s.weather;
    out.color_grade = s.color_grade;
    out.ambient_particles = s.ambient_particles;
    out.environment_light = s.environment_light;
    out.water_effects = s.water_effects;
    out.mist = s.mist;
    out.scene_detail = s.scene_detail;
    out.glow_colors = s.glow_colors;
    return out;
}

modding::v1::RenderAtmosphereSpec ToModAtmosphere(const frontend::RenderAtmosphereOverride& a)
{
    modding::v1::RenderAtmosphereSpec out;
    if (a.region.has_value())
    {
        out.region = static_cast<int>(*a.region);
    }
    out.day_phase = a.day_phase;
    out.sun_azimuth = a.sun_azimuth;
    out.radiance_gain = a.radiance_gain;
    out.radiance_reach = a.radiance_reach;
    out.shadow_strength = a.shadow_strength;
    out.ao_strength = a.ao_strength;
    out.rim_strength = a.rim_strength;
    out.shaft_strength = a.shaft_strength;
    out.fog_density = a.fog_density;
    out.fog_color = a.fog_color;
    out.weather = a.weather;
    out.color_grade = a.color_grade;
    out.ambient_particles = a.ambient_particles;
    out.environment_light = a.environment_light;
    out.water_effects = a.water_effects;
    out.mist = a.mist;
    out.scene_detail = a.scene_detail;
    out.glow_colors = a.glow_colors;
    return out;
}

constexpr std::size_t kGlowColorSlots = 4U;

void WireRenderCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_set_spell_rule =
        [&app](std::uint16_t module_id, const modding::v1::RenderSpellRuleSpec& spec)
    {
        if (!app.options.vanilla)
        {
            frontend::SetRenderSpellRule(
                module_id,
                {.suppress = spec.suppress, .gain = spec.gain, .color_tint = spec.color_tint});
        }
    };
    cb.render_clear_spell_rule = [&app](std::uint16_t module_id)
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderSpellRule(module_id);
        }
    };
    cb.render_clear_spell_rules = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderSpellRules();
        }
    };
    cb.render_set_glow_colors = [&app](const std::array<int, kGlowColorSlots>& colors)
    {
        if (!app.options.vanilla)
        {
            frontend::RenderAtmosphereOverride patch;
            patch.glow_colors = colors;
            frontend::SetRenderAtmosphereOverride(patch);
        }
    };
    cb.render_get_atmosphere = []() -> modding::v1::RenderAtmosphereSpec
    { return ToModAtmosphere(frontend::GetEffectiveRenderAtmosphere()); };
    cb.render_set_atmosphere = [&app](const modding::v1::RenderAtmosphereSpec& spec)
    {
        if (!app.options.vanilla)
        {
            frontend::SetRenderAtmosphereOverride(ToFrontendAtmosphere(spec));
        }
    };
    cb.render_clear_atmosphere = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderAtmosphereOverride();
        }
    };
    cb.render_set_area_atmosphere =
        [&app](std::uint16_t area_id, const modding::v1::RenderAtmosphereSpec& spec)
    {
        if (!app.options.vanilla)
        {
            frontend::SetRenderAreaAtmosphere(area_id, ToFrontendAtmosphere(spec));
        }
    };
    cb.render_clear_area_atmosphere = [&app](std::uint16_t area_id)
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderAreaAtmosphere(area_id);
        }
    };
}

void WireRenderSceneCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_upsert_light =
        [&app](const modding::v1::RenderDynamicLightSpec& spec) -> std::uint32_t
    {
        if (app.options.vanilla)
        {
            return 0U;
        }
        return frontend::UpsertRenderDynamicLight({
            .id = spec.id,
            .space = static_cast<frontend::LightSpace>(std::clamp(spec.space, 0, 2)),
            .x = spec.x,
            .y = spec.y,
            .radius = spec.radius,
            .intensity = spec.intensity,
            .color_rgb = spec.color_rgb,
            .flicker_amp = spec.flicker_amp,
            .flicker_hz = spec.flicker_hz,
            .enabled = spec.enabled,
        });
    };
    cb.render_remove_light = [&app](std::uint32_t id) -> bool
    { return !app.options.vanilla && frontend::RemoveRenderDynamicLight(id); };
    cb.render_clear_lights = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderDynamicLights();
        }
    };
    cb.render_add_vram_rule =
        [&app](const modding::v1::RenderVramLightRuleSpec& spec) -> std::uint32_t
    {
        if (app.options.vanilla)
        {
            return 0U;
        }
        return frontend::AddRenderVramLightRule({
            .id = spec.id,
            .page = spec.page,
            .clut = spec.clut,
            .u0 = spec.u0,
            .v0 = spec.v0,
            .u1 = spec.u1,
            .v1 = spec.v1,
            .color_rgb = spec.color_rgb,
            .gain = spec.gain,
            .threshold = spec.threshold,
            .battle_only = spec.battle_only,
            .field_only = spec.field_only,
        });
    };
    cb.render_clear_vram_rules = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderVramLightRules();
        }
    };
    cb.render_set_material =
        [&app](std::string_view key, const modding::v1::RenderMaterialSpec& spec)
    {
        if (!app.options.vanilla)
        {
            frontend::SetRenderMaterialProfile(key, {
                                                        .roughness = spec.roughness,
                                                        .metallic = spec.metallic,
                                                        .normal_strength = spec.normal_strength,
                                                        .specular_strength = spec.specular_strength,
                                                        .emissive_gain = spec.emissive_gain,
                                                        .rim_gain = spec.rim_gain,
                                                        .ao_gain = spec.ao_gain,
                                                        .albedo_tint = spec.albedo_tint,
                                                        .active = true,
                                                    });
        }
    };
    cb.render_clear_material = [&app](std::string_view key)
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderMaterialProfile(key);
        }
    };
    cb.render_clear_materials = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ClearRenderMaterialProfiles();
        }
    };
    cb.render_reload = [&app]()
    {
        if (!app.options.vanilla)
        {
            frontend::ReloadRenderOverrides();
        }
    };
    cb.render_clear_all = []() { frontend::ClearRenderModOverrides(); };
}
} // namespace

ScriptHostCallbacks MakeScriptHostCallbacks(Session& app)
{
    ScriptHostCallbacks cb{
        .rumble =
            [&app](std::uint16_t low, std::uint16_t high, std::uint32_t ms)
        {
            if (Windowed(app.options) && app.options.input_script.empty() &&
                app.options.soak_seed == 0 && frontend::IsWindowFocused() &&
                !SessionAssistsLocked(app))
            {
                const auto now_ms = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
                (void)app.feedback.TriggerModRumble(low, high, ms, now_ms);
            }
        },
        // Scale once inside CFeedbackMixer; ScriptSession only needs the on/off gate.
        .rumble_strength = [&app]()
        { return app.settings.vibration_strength > 0 ? kMaxRumbleStrength : 0; },
        .assists_locked = [&app]() { return SessionAssistsLocked(app); },
        .toast = [&app](std::string_view text, std::string_view style)
        { app.overlay.ShowToast(text, style); },
        .viewport = {},
        .measure_text = {},
        .host_setting_get = [&app](std::string_view id) -> std::optional<std::string>
        {
            const SettingSpec* spec = FindSetting(id);
            return spec != nullptr
                       ? std::optional<std::string>(FormatScriptSettingValue(*spec, app.settings))
                       : std::nullopt;
        },
        .host_setting_set = [&app](std::string_view id, std::string_view value) -> bool
        {
            const SettingSpec* spec = FindSetting(id);
            if (spec == nullptr || (SessionAssistsLocked(app) && spec->vanilla_off))
            {
                return false;
            }
            if (!ApplyScriptSettingValue(*spec, app.settings, value))
            {
                return false;
            }
            ApplySessionRules(app);
            ApplyGameFixes(app);
            return true;
        },
        .host_setting_list = []() -> std::vector<std::string>
        {
            std::vector<std::string> ids;
            const auto table = SettingsTable();
            ids.reserve(table.size());
            for (const SettingSpec& spec : table)
            {
                ids.emplace_back(spec.id);
            }
            return ids;
        },
        .host_info = [&app]() -> modding::v1::HostInfo
        {
            return modding::v1::HostInfo{
                .version = std::string(GetBuildInfo().version),
                .region = app.game != nullptr ? std::string(app.game->region) : std::string{},
                .serial = app.game != nullptr ? std::string(app.game->serial) : std::string{},
                .developer_mode = app.settings.developer_mode,
                .vanilla = app.options.vanilla,
                .hardcore = app.achievements.Hardcore(),
            };
        },
        .dev_room_register_ext = [&app](const machine::DevRoomExtension* ext) -> bool
        {
            return app.game != nullptr && app.game->dev_room.register_extension != nullptr &&
                   app.game->dev_room.register_extension(ext);
        },
        .dev_room_unregister_ext =
            [&app](const machine::DevRoomExtension* ext)
        {
            if (app.game != nullptr && app.game->dev_room.unregister_extension != nullptr)
            {
                app.game->dev_room.unregister_extension(ext);
            }
        },
        .dev_room_register_world_ext = [&app](const machine::DevRoomWorldExtension* ext) -> bool
        {
            return app.game != nullptr && app.game->dev_room.register_world_extension != nullptr &&
                   app.game->dev_room.register_world_extension(ext);
        },
        .dev_room_unregister_world_ext =
            [&app](const machine::DevRoomWorldExtension* ext)
        {
            if (app.game != nullptr && app.game->dev_room.unregister_world_extension != nullptr)
            {
                app.game->dev_room.unregister_world_extension(ext);
            }
        },
    };
    WireRenderCallbacks(app, cb);
    WireRenderSceneCallbacks(app, cb);
    return cb;
}
#endif

namespace
{

machine::VBlankStep RunGameStep(Session& app, machine::Machine& machine, const machine::Pads& pads)
{
    CORE_ZONE_SCOPED_N("Session::RunGameStep");
#ifdef ENGINE_MOD_MANAGER
    if (app.mods.TakeStartPending()) [[unlikely]]
    {
        if (!app.mods.HasScripts())
        {
            app.scripts.reset();
        }
        else if (app.game->scripts)
        {
            if (!app.scripts)
            {
                app.scripts =
                    std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
                app.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
            }
            app.scripts->Load(app.mods, app.options.victory_seed);
        }
    }
    if (app.scripts) [[unlikely]]
    {
        app.scripts->Step(app.mods, pads.port1,
                          app.options.watch_mods && !app.options.mods_dir.empty(),
                          app.options.victory_seed);
    }
#endif
    SyncSessionAssistPolicy(app);
    ApplyGameFixes(app);
    machine::Pads effective_pads = pads;
#ifdef ENGINE_MOD_MANAGER
    if (app.scripts && !SessionAssistsLocked(app)) [[unlikely]]
    {
        effective_pads.port1 = app.scripts->ApplyInputOverrides(pads.port1);
    }
#endif
    const auto step = machine.RunVBlank(effective_pads);
    if (step.running)
    {
        app.achievements.Frame();
        SyncSessionAssistPolicy(app);
    }
    return step;
}

void UpdateSnapshotTimeline(Session& app, machine::Machine& machine, machine::VBlankStep& step)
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

void TraceVBlankEvent(const Session& app, const machine::VBlankStep& step, double audio_factor,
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
    static_cast<frontend::AudioOut*>(user)->PushVBlank(pcm, factor);
}

bool ConfigureAsyncSpu(Session& app, machine::Machine& machine, double audio_factor)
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

void FinishStepAudio(Session& app, machine::Machine& machine, machine::VBlankStep& step,
                     bool use_async_spu, double audio_factor, float step_us)
{
    if (!use_async_spu)
    {
        app.live_audio.SetStepStats(step_us, psx::ActiveSpuVoices());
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

machine::VBlankStep StepOneVBlank(Session& app, machine::Machine& machine,
                                  const machine::Pads& pads, double audio_factor)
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
    const bool use_async_spu = ConfigureAsyncSpu(app, machine, audio_factor);
    constexpr float kNsPerUs = 1000.0F;
    const auto step_t0 = std::chrono::steady_clock::now();
    machine::VBlankStep step = RunGameStep(app, machine, pads);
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

unsigned TitleLoadSpeed(const Session& app)
{
    // Accelerate only the silent archive waits. Keep every guest step and disc callback.
    constexpr unsigned kTitleLoadSpeed = 8U;
    return app.settings.quick_title && !app.options.vanilla && app.game->loading_title &&
                   app.game->loading_title()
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

FrameSample CaptureFrameSample(const Session& app, const frontend::PacedTickTiming& timing,
                               unsigned vblanks, unsigned audio_factor)
{
    const frontend::FrameVideoStats vs = frontend::GetFrameVideoStats();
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
};

TickPacingPolicy ResolveTickPacingPolicy(const Session& app, const LoadingTurboPlan& loading_turbo)
{
    const bool explicit_uncapped = app.options.unthrottled || IsFastForwardUncapped(app) ||
                                   app.settings.vsync_mode == frontend::kVsyncLimitless;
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
    IHost(frontend::IHostVideo& video, bool is_pal, std::chrono::steady_clock::time_point started)
        : m_video(video), m_started(started), m_loop(is_pal)
    {
    }

    virtual ~IHost() = default;

    [[nodiscard]] virtual bool ShouldQuit() const { return frontend::QuitRequested(); }

    virtual bool HandlePaused(Session& /*app*/) { return false; }

    virtual unsigned PlanTicks(Session& app, bool& should_sleep) = 0;
    [[nodiscard]] virtual double AudioDecimation() const = 0;
    virtual machine::Pads PollInput(Session& app) = 0;

    virtual void AfterStep(const machine::VBlankStep& /*step*/) {}

    virtual FrameSample Present(Session& app, unsigned vblanks,
                                const machine::VBlankStep& step) = 0;
    virtual void AfterTick(Session& app, const machine::VBlankStep& step, unsigned vblanks,
                           const FrameSample& sample) = 0;

protected:
    FrameSample PresentWithTiming(Session& app, unsigned vblanks, bool uncapped, bool presented)
    {
        const frontend::PacedTickTiming timing =
            m_loop.EndTick(m_video, m_plan, uncapped, presented);
        return CaptureFrameSample(app, timing, vblanks,
                                  static_cast<unsigned>(std::lround(AudioDecimation())));
    }

    void LogReadyIfFirst(bool presented) { LogFirstFrame(m_first_frame, presented, m_started); }

    frontend::IHostVideo& m_video;
    std::chrono::steady_clock::time_point m_started;
    frontend::PacedLoop m_loop;
    frontend::PacedPlan m_plan{};
    bool m_first_frame = true;
};

class CWindowHost final : public IHost
{
public:
    CWindowHost(frontend::IHostVideo& video, bool is_pal,
                std::chrono::steady_clock::time_point started)
        : IHost(video, is_pal, started)
    {
    }

    ~CWindowHost() override
    {
        if (m_ff_vsync_overridden)
        {
            frontend::SetVsyncMode(m_saved_vsync_mode);
        }
    }

    [[nodiscard]] bool ShouldQuit() const override
    {
        frontend::PollHostEvents();
        return frontend::QuitRequested();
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
                const int motion_mode = EffectiveMotionMode(app);
                frontend::SetMotionInterpolationAlpha(0.0F);
                psx::SetPrecision(app.settings.precise_geometry, motion_mode > 0);
                frontend::SetMotionInterpolationMode(motion_mode);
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
        m_cd_loading_streak = 0U;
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
        const std::uint64_t input_source_ns = frontend::TakePendingInputTimestampNs();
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
        const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
        const bool cd_loading =
            psx::IsCdDataLoading() || (app.game != nullptr && app.game->loading_title != nullptr &&
                                       app.game->loading_title());
        // Debounce transient battle/spell CD reads (<8 ticks) so short asset loads never trigger
        // loading_turbo speedups or audio hiccups.
        constexpr unsigned kLoadingTurboDebounceTicks = 8U;
        m_cd_loading_streak =
            cd_loading ? std::min(m_cd_loading_streak + 1U, kLoadingTurboDebounceTicks) : 0U;
        const bool sustained_load = m_cd_loading_streak >= kLoadingTurboDebounceTicks;
        m_loading_turbo =
            m_loading_controller.Plan(perf.loading_turbo, sustained_load, false, input_done);
        m_pacing = ResolveTickPacingPolicy(app, m_loading_turbo);
        SyncFastForwardVsync(app, true);
        const int motion_mode = EffectiveMotionMode(app);
        psx::SetPrecision(app.settings.precise_geometry, motion_mode > 0);
        frontend::SetMotionInterpolationMode(motion_mode);
        m_loop.SetFrameLimit(app.settings.frame_limit);
        m_plan = m_loop.BeginTick(m_pacing.speed, m_pacing.uncapped_sim, true);
        m_plan.input_done = input_done;
        m_plan.input_polled = true;
        should_sleep = m_plan.slept;
        UpdateAudioFactor(std::chrono::steady_clock::now());
        TracePlanEvent(m_pacing.speed, m_pacing.uncapped_sim,
                       m_pacing.mode == TickPacingMode::LoadingTurbo, m_audio_factor,
                       m_plan.vblanks, should_sleep, cd_loading);
        return m_plan.vblanks;
    }

    machine::Pads PollInput(Session& app) override
    {
        machine::Pads pads{};
        if (app.options.soak_seed != 0 || !app.options.input_script.empty())
        {
            pads = ResolveScriptOrSoakPads(app, machine::Pads{.port1 = m_router.game_pad});
        }
        else
        {
            m_latched_port1 = static_cast<std::uint16_t>(m_latched_port1 | m_router.game_pad);
            pads = machine::Pads{.port1 = m_latched_port1};
        }
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionConsumed(m_pending_interaction);
        }
        return pads;
    }

    void AfterStep(const machine::VBlankStep& step) override
    {
        if (m_pending_interaction != 0U)
        {
            (void)core::Metrics::Instance().MarkInteractionSimulated(m_pending_interaction);
        }
        m_latched_port1 = step.presented ? 0U : m_latched_port1;
    }

    FrameSample Present(Session& app, unsigned vblanks, const machine::VBlankStep& step) override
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

    void AfterTick(Session& app, const machine::VBlankStep& step, unsigned vblanks,
                   const FrameSample& sample) override
    {
        if (vblanks > 0U)
        {
            app.vsyncs = static_cast<std::int64_t>(step.vsync);
            app.frame = step.frame;
            LogReadyIfFirst(step.presented);
        }
        if (sample.presented && sample.vblanks > 0U)
        {
            app.observer.OnTick(sample, step.presented);
        }
        app.overlay.AfterVBlank(m_router, true, sample, !app.start_snapshot.has_value());
    }

    [[nodiscard]] double AudioDecimation() const override { return m_audio_factor; }

private:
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
            static_cast<double>(std::min(speed, frontend::PacedLoop::kMaxBatchVBlanks));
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
            frontend::SetVsyncMode(frontend::kVsyncLimitless);
            m_ff_vsync_overridden = true;
            return;
        }
        if (!m_ff_vsync_overridden)
        {
            return;
        }
        m_ff_vsync_overridden = false;
        frontend::SetVsyncMode(allow_override ? app.settings.vsync_mode : m_saved_vsync_mode);
    }

    LoadingTurboController m_loading_controller;
    LoadingTurboPlan m_loading_turbo{};
    unsigned m_cd_loading_streak = 0U;
    TickPacingPolicy m_pacing{};
    RouterOutput m_router{};
    std::uint16_t m_latched_port1 = 0U;
    bool m_ff_vsync_overridden = false;
    bool m_was_paused = false;
    double m_audio_factor = kMinAudioFactor;
    double m_audio_ema = kMinAudioFactor;
    bool m_audio_ema_valid = false;
    unsigned m_audio_speed = kNoAudioSpeed;
    std::chrono::steady_clock::time_point m_last_plan_tp{};
    bool m_has_plan_time = false;
    int m_saved_vsync_mode = frontend::kVsyncOff;
    core::InteractionToken m_pending_interaction = 0U;
};

class CHeadlessHost final : public IHost
{
public:
    CHeadlessHost(frontend::IHostVideo& video, std::chrono::steady_clock::time_point started)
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

    machine::Pads PollInput(Session& app) override { return ResolveScriptOrSoakPads(app, m_pads); }

    FrameSample Present(Session& app, unsigned vblanks,
                        const machine::VBlankStep& /*step*/) override
    {
        return PresentWithTiming(app, vblanks, true, true);
    }

    void AfterTick(Session& app, const machine::VBlankStep& step, unsigned /*vblanks*/,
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
    machine::Pads m_pads{};
    unsigned m_turbo = 1U;
};

class CApp
{
public:
    CApp(Session& app, IHost& host) : m_app(app), m_host(host) {}

    void Run()
    {
        while (Tick())
        {
        }
    }

    bool Tick()
    {
        if (m_host.ShouldQuit())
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
        machine::VBlankStep step{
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

    bool RunTickSteps(machine::VBlankStep& step, unsigned vblanks)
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

    machine::Pads PollStepInput()
    {
        machine::Pads step_pads = m_host.PollInput(m_app);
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
                                  m_app.frame, psx::PadBit::kCross);
        return step_pads;
    }

    bool StepVBlanks(unsigned vblanks, machine::VBlankStep& step)
    {
        CORE_ZONE_SCOPED_N("Session::StepVBlanks");
        bool any_presented = false;
        const double audio_factor = m_host.AudioDecimation();
        TraceTickBegin(vblanks, audio_factor);
        for (unsigned s = 0; s < vblanks; ++s)
        {
            const auto step_pads = PollStepInput();
            m_app.features.OnVBlankAll(FeatureVBlankContext{
                .frame = m_app.frame,
                .vsync = static_cast<std::uint64_t>(m_app.vsyncs),
                .presented = false,
                .before_step = true,
            });
            step = StepOneVBlank(m_app, *m_app.machine, step_pads, audio_factor);
            m_app.features.OnVBlankAll(FeatureVBlankContext{
                .frame = step.frame,
                .vsync = step.vsync,
                .presented = step.presented,
                .before_step = false,
            });
            any_presented = any_presented || step.presented;
            m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
            m_app.frame = step.frame;
            if (!step.running)
            {
                step.presented = any_presented;
                return false;
            }
            if (m_app.overlay.ProcessPendingSaveState())
            {
                m_app.next_flight_snapshot_frame = 0;
                step.vsync = m_app.machine->VSync();
                step.frame = m_app.machine->FrameCount();
                m_app.vsyncs = static_cast<std::int64_t>(step.vsync);
                m_app.frame = step.frame;
                any_presented = true;
                break;
            }
            m_app.overlay.StepPendingCardSave();
        }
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

void RunGameLoop(Session& app, frontend::IHostVideo& video,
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

} // namespace engine
