#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/precision.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/spu/audio.h"
#include "compat/psx/state/snapshot.h"
#include "engine/assets/asset_cache.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/asset_source.h"
#include "engine/core/build_info.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/log/log.h"
#include "engine/core/log/metrics.h"
#include "engine/core/log/trace.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/cpu.h"
#include "engine/platform/os/os.h"
#include "hosts/enhanced/session_mods.h"
#include "hosts/enhanced/session_updater.h"
#ifdef ENHANCED_PK4
  #include "engine/assets/pack_archive.h"
#endif
#include "engine/achievements/client.h"
#include "engine/achievements/probe.h"
#include "engine/assets/perf_loading.h"
#include "engine/cheats/cheats.h"
#include "engine/data/data_loaders.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/features/feature_registry.h"
#include "engine/features/registry.h"
#include "engine/feedback/mechanic_catalog.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/input/keybindings.h"
#include "engine/io/worker.h"
#include "engine/platform/api/factories.h"
#include "engine/platform/api/window_host.h"
#include "engine/platform/input/null_input.h"
#include "engine/platform/video/hdr_color.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/shader_hot_reload.h"
#include "engine/platform/video/tex_upscale.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/video/upscaler_module_abi.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/window/host.h"
#include "engine/saves/saves.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/paths.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/gameplay.h"
#ifdef BOF3_HAS_HTTP
  #include "engine/platform/net/http_client.h"
#endif
#ifdef BOF3_HAS_UPDATER
  #include "engine/platform/window/update_process.h"
  #include "engine/updater/update.h"
#endif
#include "engine/diagnostics/digest_log.h"
#include "engine/runtime/game_module_loader.h"
#include "engine/runtime/machine.h"
#include "engine/ui/screens/overlay.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/feedback.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"
#include "sdk/runtime/sim_setup_iface.h"
#include "session.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <future>
#include <initializer_list>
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
runtime::Machine* ResetMachineForOverlay(Session& app, psx::IDiscSource& disc,
                                         platform::gfx::IHostVideo& video)
{
    return CreateOrResetMachine(app, disc, video) ? app.machine.get() : nullptr;
}

runtime::Machine* ResetToTitleForOverlay(Session& app, psx::IDiscSource& disc,
                                         platform::gfx::IHostVideo& video)
{
    if (!CreateOrResetMachine(app, disc, video))
    {
        return nullptr;
    }
    app.machine->SetSkipLogo(true);
    return app.machine.get();
}

} // namespace

runtime::ProbeConfig BuildAchievementsConfig(const Session& app)
{
    runtime::ProbeConfig cfg{};
    cfg.enabled = !app.options.vanilla && app.settings.achievements_enabled;
    cfg.hardcore = cfg.enabled && app.settings.achievements_hardcore;
    cfg.notifications = app.settings.achievements_notifications;
    cfg.username = app.settings.achievements_username;
    if (!app.data_dir.empty())
    {
        cfg.credentials_path = app.data_dir / "retroachievements.cred";
    }
    return cfg;
}

void ApplyRuntimeSettings(const Session& app, bool locked, platform::audio::IAudioOutput* audio)
{
    const Settings& settings = app.settings;
    constexpr int kAudioLatencyLowMs = 32;
    constexpr int kAudioLatencyBalancedMs = 40;
    constexpr int kAudioLatencySafeMs = 60;
    constexpr std::array<int, 3> kLatencyTargetsMs = {kAudioLatencyLowMs, kAudioLatencyBalancedMs,
                                                      kAudioLatencySafeMs};
    const auto lat_idx =
        static_cast<std::size_t>(core::math::Clamp(settings.audio_latency_mode, 0, 2));

    platform::gfx::SetInternalResolution(settings.internal_res);
    platform::gfx::SetPresentLinearFilter(!locked && settings.linear_filter);
    platform::gfx::SetOutputFilter(locked ? VideoFiltersSystem::kDefaultOutputFilter
                                          : settings.present_shader);
    platform::gfx::SetPostAaMode(locked ? 0 : settings.post_aa_mode);
    platform::gfx::SetDisplayEffect(locked ? 0 : settings.display_effect);
    platform::gfx::SetPostEffects(locked ? platform::gfx::PostEffects{}
                                         : platform::gfx::PostEffects{
                                               .bloom = settings.bloom,
                                               .depth_of_field = settings.depth_of_field,
                                               .cas_sharpness = settings.cas_sharpness,
                                           });
    psx::SetPrecision(!locked && settings.precise_geometry,
                      !locked && settings.motion_interpolation > 0);
    platform::gfx::SetMotionInterpolationMode(locked ? 0 : settings.motion_interpolation);
    platform::gfx::SetGlowColors(locked ? std::array<int, kGlowColorCount>{-1, -1, -1, -1}
                                        : settings.glow_colors);
    platform::gfx::SetTextureFilter(locked ? 0 : settings.tex_3d_filter);
    platform::gfx::SetBattleOcclusionReveal(
        locked ? platform::gfx::BattleOcclusionMode::Off
               : static_cast<platform::gfx::BattleOcclusionMode>(settings.battle_occlusion_reveal));
    platform::gfx::SetTexturePolicy(locked ? 0 : settings.texture_policy);
    platform::gfx::SetDitherMode(locked ? 0 : settings.dither_mode);
    platform::gfx::SetColor24Bit(!locked && settings.color_24bit);
    platform::gfx::SetAspectMode(locked ? WidescreenController::kDefaultAspectMode
                                        : settings.aspect_mode);
    platform::gfx::SetTextureScale(locked ? 0 : settings.texture_scale);
    platform::gfx::SetHdrConfig(
        locked ? platform::gfx::HdrConfig{}
               : platform::gfx::HdrConfig{
                     .mode = static_cast<platform::gfx::HdrMode>(settings.hdr_mode),
                     .tonemap = static_cast<platform::gfx::TonemapMode>(settings.tonemap_mode),
                     .peak_nits = static_cast<float>(settings.hdr_peak_nits),
                     .paper_white_nits = static_cast<float>(settings.hdr_paper_white_nits),
                 });
    platform::SetFullscreen(settings.fullscreen);
    platform::gfx::SetFlashReduction(settings.flash_reduction);
    platform::gfx::SetVsyncMode(settings.vsync_mode);
    platform::gfx::SetDebugShowVRAM(settings.debug_vram);

    psx::SetFastCdLoad(app.options.fast_cd_load || settings.fast_cd_load || settings.loading_turbo);
    psx::SetAudioMusicVolume(settings.music_volume);
    psx::SetAudioSfxVolume(settings.sfx_volume);
    psx::SetAudioVoiceInterpolation(locked ? psx::VoiceInterpolation::Gaussian
                                           : static_cast<psx::VoiceInterpolation>(core::math::Clamp(
                                                 settings.audio_voice_interpolation, 0, 2)));
    psx::SetAudioMixQuality(
        locked ? psx::MixQuality::Hardware16
               : static_cast<psx::MixQuality>(core::math::Clamp(settings.audio_mix_quality, 0, 1)));
    psx::SetAudioStereoWidth(locked ? 1.0F : settings.audio_stereo_width);
    if (audio != nullptr)
    {
        audio->SetVolume(settings.volume);
        audio->SetLatencyTargetMs(kLatencyTargetsMs[lat_idx]);
        audio->SetFastForwardAudio(settings.fast_forward_audio);
        audio->SetMuted(settings.muted);
        audio->SetOutputMuted(settings.mute_output);
    }
    if (core::Trace::Get().Enabled())
    {
        core::Trace::Get().Event(
            "settings",
            "volume={:.2f} music={:.2f} sfx={:.2f} latency_mode={} muted={} low_pass={} "
            "character={} vsync={} motion={} fast_cd={} ff_audio={} locked={}",
            static_cast<double>(settings.volume), static_cast<double>(settings.music_volume),
            static_cast<double>(settings.sfx_volume), settings.audio_latency_mode, settings.muted,
            settings.audio_low_pass, settings.audio_character, settings.vsync_mode,
            settings.motion_interpolation, settings.fast_cd_load, settings.fast_forward_audio,
            locked);
    }
}

void OnOverlaySettingsChanged(Session& app)
{
    app.achievements.Configure(BuildAchievementsConfig(app));
    const bool locked = SessionAssistsLocked(app);
    const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
    if (app.asset_cache)
    {
        app.asset_cache->SetEnabled(perf.asset_cache);
    }
    const bool deterministic = PerfRuntimePolicy::IsDeterministicMode(app.options);
    psx::SetAssetCacheEnabled(perf.asset_cache);
    psx::SetDeterministicMode(deterministic);
    app.rewind.SetAllowAsyncCompress(!deterministic);
    app.cheats.SetHardcoreLocked(locked);
    if (app.game != nullptr && app.game->dev_room.set_enabled != nullptr)
    {
        app.game->dev_room.set_enabled(app.settings.developer_mode && !locked);
    }
    SyncModPolicy(app, locked);
    ApplyRuntimeSettings(app, locked, Windowed(app.options) ? &app.Audio() : nullptr);
    app.features.OnSettingsAll(app.settings, locked);
    ApplySessionRules(app);
    ApplyGameFixes(app);
    SyncEffectiveMotion(app);
    SyncMemCardSelection(app);
}

bool SaveSuspendNow(Session& app)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return false;
    }
    if (app.options.vanilla || !app.machine || !app.machine->CanSnapshot() || app.data_dir.empty())
    {
        return false;
    }
    const auto path = SuspendStatePath(app.data_dir);
    std::vector<std::uint8_t> bytes;
    if (app.machine->Snapshot(bytes) != psx::SnapshotError::Ok)
    {
        return false;
    }
    app.disk_worker.Flush();
    return WriteSnapshotBytes(path, std::move(bytes));
}

std::uint64_t SteadyNowMs() noexcept
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void PreviewFeedbackFromOverlay(Session& app)
{
    if (app.settings.vibration_strength <= 0)
    {
        app.overlay.ShowToast("Raise Controller Vibration above 0% to test", "info");
        return;
    }
    (void)app.feedback.Preview(SteadyNowMs());
}

std::filesystem::path ResolveShaderOverrideDir(const Session& app)
{
    if (!app.options.shader_dir.empty())
    {
        return app.options.shader_dir;
    }
    if (const char* env_dir = core::os::GetEnv("BOF3_SHADER_DIR");
        env_dir != nullptr && env_dir[0] != '\0')
    {
        return {env_dir};
    }
    return app.data_dir.empty() ? std::filesystem::path{} : (app.data_dir / "shaders");
}

ReloadOutcome ReloadModsTarget(Session& app)
{
    if (SessionAssistsLocked(app))
    {
        return {false, "mods reload blocked in vanilla or hardcore mode"};
    }
    const auto [ok, message] = ReloadSessionScriptMods(app);
    if (ok)
    {
        psx::BumpDiscAssetEpoch();
    }
    return {ok, message};
}

ReloadOutcome ReloadLocalesTarget(Session& app)
{
    const bool dir_changed = app.localization.PollDirectoryReload();
    const bool tbl_changed = app.localization.PollLanguageTablesReload();
    return {true, (dir_changed || tbl_changed) ? "localization catalogs reloaded"
                                               : "localization catalogs up to date"};
}

ReloadOutcome ReloadTexturesTarget(Session& app)
{
    platform::gfx::ReloadRenderOverrides();
    if constexpr (core::kTexturePackEnabled)
    {
        platform::gfx::SetTextureModPacks(SessionTexturePackPaths(app));
    }
    (void)app;
    return {true, "render overrides and texture cache reloaded"};
}

ReloadOutcome ReloadShadersTarget(Session& app)
{
    if (const auto dir = ResolveShaderOverrideDir(app); !dir.empty())
    {
        platform::gfx::SetShaderOverrideDirectory(dir);
    }
    const auto res = platform::gfx::ReloadShaders();
    return res.ok ? ReloadOutcome{true, std::format("reloaded {} shader override(s) (gen {})",
                                                    res.reloaded_count,
                                                    platform::gfx::ShaderReloadGeneration())}
                  : ReloadOutcome{false, res.error.empty() ? "shader reload failed" : res.error};
}

void UpdateModuleInfoFromSlot(const runtime::GameModuleSlot& slot)
{
    const runtime::LoadedGameModule* active = slot.Active();
    if (active == nullptr)
    {
        return;
    }
    auto copy_cstr = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    core::SetActiveGameModuleInfo(core::RuntimeModuleInfo{
        .id = copy_cstr(active->ModuleID()),
        .version = copy_cstr(active->ModuleVersion()),
        .git_commit = copy_cstr(active->ModuleGitCommit()),
        .git_commit_full = copy_cstr(active->ModuleGitCommitFull()),
        .decomp_git_commit = copy_cstr(active->DecompGitCommit()),
        .decomp_git_commit_full = copy_cstr(active->DecompGitCommitFull()),
        .abi_version = active->ABIVersion(),
        .edition = std::string(runtime::GameModuleEditionName(active->Edition())),
        .path = slot.SourcePath().string(),
    });
    runtime::Machine::SetResidentImagePath(active->Path());
}

bool CanReloadGameModule(const Session& app, std::string& reason)
{
    if constexpr (!core::kSupportsDynamicModuleReload)
    {
        (void)app;
        reason = "game module hot-reload is unavailable on this platform";
        return false;
    }
    else
    {
        if (SessionAssistsLocked(app))
        {
            reason = "game module reload blocked in vanilla or hardcore mode";
            return false;
        }
        if (app.game_module_slot == nullptr)
        {
            reason = "game module is statically linked";
            return false;
        }
        if (app.active_disc == nullptr || app.active_video == nullptr || !app.machine)
        {
            reason = "active runtime session is unavailable";
            return false;
        }
        return true;
    }
}

void BindFeatureCallbacks(Session& app);
ui::OverlayConfig MakeOverlayConfig(Session& app, psx::IDiscSource& disc,
                                    platform::gfx::IHostVideo& video);
void RestoreOverlayWithActiveModule(Session& app, const ui::UIHotReloadSnapshot& snapshot);

ReloadOutcome ReloadGameModuleTarget(Session& app)
{
    std::string reason;
    if (!CanReloadGameModule(app, reason))
    {
        return {false, std::move(reason)};
    }
    std::vector<std::uint8_t> snapshot;
    const bool had_snapshot =
        app.machine->CanSnapshot() && app.machine->Snapshot(snapshot) == psx::SnapshotError::Ok;
    auto candidate = app.game_module_slot->LoadReloadCandidate(reason);
    if (!candidate)
    {
        return {false, reason.empty() ? "failed to load game module candidate" : reason};
    }
    const bool had_overlay = app.overlay.IsInstalled();
    const ui::UIHotReloadSnapshot overlay_snap =
        had_overlay ? app.overlay.CaptureHotReloadState() : ui::UIHotReloadSnapshot{};
    app.overlay.Close();
    app.disk_worker.Flush();
    core::jobs::DrainSharedTaskPool();
    psx::DrainSPUWorker();
    ResetSessionScripts(app);
    app.logo_skip.BindMachine(nullptr);
    app.machine.reset();
    if (app.game != nullptr && app.game->dev_room.reset != nullptr)
    {
        app.game->dev_room.reset();
    }
    auto previous = app.game_module_slot->SwapActive(std::move(candidate));
    const auto recreate = [&app]
    {
        app.game = &app.game_module_slot->GameDescriptor();
        UpdateModuleInfoFromSlot(*app.game_module_slot);
        BindFeatureCallbacks(app);
        return CreateOrResetMachine(app, *app.active_disc, *app.active_video);
    };
    const bool swapped = recreate();
    if (!swapped)
    {
        app.game_module_slot->Rollback(std::move(previous));
        if (!recreate())
        {
            return {false, "failed to recreate machine after both module swap and rollback"};
        }
    }

    const bool restored = !had_snapshot || app.machine->Restore(snapshot) == psx::SnapshotError::Ok;
    RebindSessionMods(app);
    if (had_overlay)
    {
        RestoreOverlayWithActiveModule(app, overlay_snap);
    }
    if (!swapped)
    {
        app.overlay.ShowToast("Game module reload failed; rolled back to previous build", "error");
        return {false, "failed to recreate machine after module swap; rolled back"};
    }
    if (!restored)
    {
        return {true, std::format("reloaded game module (gen {}); state reset",
                                  app.game_module_slot->Generation())};
    }
    return {true, std::format("reloaded game module (gen {})", app.game_module_slot->Generation())};
}

[[maybe_unused]] void RestoreOverlayWithActiveModule(Session& app,
                                                     const ui::UIHotReloadSnapshot& snapshot)
{
    app.overlay.Install(MakeOverlayConfig(app, *app.active_disc, *app.active_video));
    app.overlay.RestoreHotReloadState(snapshot);
}

[[maybe_unused]] ReloadOutcome SwapAndBindUIModule(Session& app,
                                                   std::unique_ptr<UIModuleSlot::Loaded> candidate)
{
    const ui::UIHotReloadSnapshot snapshot = app.overlay.CaptureHotReloadState();
    app.overlay.Close();
    app.overlay.Destroy();
    auto previous = app.ui_module_slot->SwapActive(std::move(candidate));
    if (!app.overlay.Bind(&app.ui_module_slot->Active()))
    {
        app.ui_module_slot->Rollback(std::move(previous));
        (void)app.overlay.Bind(&app.ui_module_slot->Active());
        RestoreOverlayWithActiveModule(app, snapshot);
        app.overlay.ShowToast("UI module reload failed; rolled back to previous build", "error");
        return {false, "ui module failed to create overlay; rolled back"};
    }
    RestoreOverlayWithActiveModule(app, snapshot);
    return {true, std::format("reloaded ui module (gen {})", app.ui_module_slot->Generation())};
}

template <typename Slot, typename SwapFn>
ReloadOutcome ReloadDynamicModuleTarget(Slot* slot, std::string_view label, SwapFn swap_fn)
{
    if constexpr (!core::kSupportsDynamicModuleReload)
    {
        (void)slot;
        (void)swap_fn;
        return {false, std::format("{} module hot-reload is unavailable on this platform", label)};
    }
    else
    {
        if (slot == nullptr || !slot->IsDynamic())
        {
            return {false, std::format("{} module is statically linked", label)};
        }
        std::string reason;
        auto candidate = slot->LoadReloadCandidate(reason);
        if (!candidate)
        {
            return {false, reason.empty() ? std::format("failed to load {} module candidate", label)
                                          : reason};
        }
        return swap_fn(std::move(candidate));
    }
}

ReloadOutcome ReloadUIModuleTarget(Session& app)
{
    if constexpr (core::kSupportsDynamicModuleReload)
    {
        if (app.ui_module_slot != nullptr && app.ui_module_slot->IsDynamic() &&
            (app.active_disc == nullptr || app.active_video == nullptr))
        {
            return {false, "active runtime session is unavailable"};
        }
    }
    return ReloadDynamicModuleTarget(app.ui_module_slot, "ui", [&app](auto candidate)
                                     { return SwapAndBindUIModule(app, std::move(candidate)); });
}

[[maybe_unused]] ReloadOutcome
SwapAndRegisterUpscalerModule(Session& app, std::unique_ptr<UpscalerModuleSlot::Loaded> candidate)
{
    // Drain background upscaler jobs and flush queued video work before unloading the DSO.
    core::jobs::DrainSharedTaskPool();
    if (app.active_video != nullptr)
    {
        app.active_video->FlushBuffer();
    }
    const platform::gfx::UpscalerModuleHost host{
        .register_impl = &platform::gfx::RegisterTextureUpscalerImpl,
    };
    if (const auto& old_desc = app.upscaler_module_slot->Active();
        old_desc.unregister_upscalers != nullptr)
    {
        old_desc.unregister_upscalers(&host);
    }
    auto previous = app.upscaler_module_slot->SwapActive(std::move(candidate));
    if (const auto& new_desc = app.upscaler_module_slot->Active();
        new_desc.register_upscalers != nullptr)
    {
        new_desc.register_upscalers(&host);
        return {true, std::format("reloaded upscaler module (gen {})",
                                  app.upscaler_module_slot->Generation())};
    }
    app.upscaler_module_slot->Rollback(std::move(previous));
    if (const auto& prev_desc = app.upscaler_module_slot->Active();
        prev_desc.register_upscalers != nullptr)
    {
        prev_desc.register_upscalers(&host);
    }
    return {false, "upscaler module missing register_upscalers; rolled back"};
}

ReloadOutcome ReloadUpscalerModuleTarget(Session& app)
{
    return ReloadDynamicModuleTarget(
        app.upscaler_module_slot, "upscaler", [&app](auto candidate)
        { return SwapAndRegisterUpscalerModule(app, std::move(candidate)); });
}

void RegisterHotReloadWatches(Session& app)
{
    constexpr std::uint32_t kFastDebounceMs = 150U;
    constexpr std::uint32_t kModuleDebounceMs = 400U;
    if (!app.options.mods_dir.empty())
    {
        (void)app.hot_reload->WatchDirectory(ReloadCategory::Mods, "mods", app.options.mods_dir,
                                             {".luau", ".lua", ".toml"}, true, kFastDebounceMs);
        (void)app.hot_reload->WatchDirectory(ReloadCategory::Textures, "overrides",
                                             app.options.mods_dir, {".toml", ".png"}, true,
                                             kFastDebounceMs);
    }
    const std::filesystem::path shader_dir = ResolveShaderOverrideDir(app);
    if (!shader_dir.empty())
    {
        platform::gfx::SetShaderOverrideDirectory(shader_dir);
        (void)app.hot_reload->WatchDirectory(ReloadCategory::Shaders, "shaders", shader_dir,
                                             {".spv", ".slang"}, false, kFastDebounceMs);
    }
    if (!app.data_dir.empty())
    {
        (void)app.hot_reload->WatchDirectory(ReloadCategory::Locales, "locales",
                                             app.data_dir / "locales", {".toml"}, true,
                                             kFastDebounceMs);
    }
    if (app.game_module_slot != nullptr && !app.game_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload->WatchFile(ReloadCategory::GameModule, "game",
                                        app.game_module_slot->SourcePath(), kModuleDebounceMs);
    }
    if (app.ui_module_slot != nullptr && app.ui_module_slot->IsDynamic() &&
        !app.ui_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload->WatchFile(ReloadCategory::UIModule, "ui",
                                        app.ui_module_slot->SourcePath(), kModuleDebounceMs);
    }
    if (app.upscaler_module_slot != nullptr && app.upscaler_module_slot->IsDynamic() &&
        !app.upscaler_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload->WatchFile(ReloadCategory::UpscalerModule, "upscaler",
                                        app.upscaler_module_slot->SourcePath(), kModuleDebounceMs);
    }
}

void SetupHotReload(Session& app)
{
    app.hot_reload->RegisterHandler(ReloadCategory::Mods,
                                    [&app]() { return ReloadModsTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::Locales,
                                    [&app]() { return ReloadLocalesTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::Textures,
                                    [&app]() { return ReloadTexturesTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::Shaders,
                                    [&app]() { return ReloadShadersTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::GameModule,
                                    [&app]() { return ReloadGameModuleTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::UIModule,
                                    [&app]() { return ReloadUIModuleTarget(app); });
    app.hot_reload->RegisterHandler(ReloadCategory::UpscalerModule,
                                    [&app]() { return ReloadUpscalerModuleTarget(app); });
    const bool watch_enabled = app.settings.developer_mode || app.options.watch_mods;
    if (watch_enabled)
    {
        RegisterHotReloadWatches(app);
    }
    else if (const std::filesystem::path shader_dir = ResolveShaderOverrideDir(app);
             !shader_dir.empty())
    {
        platform::gfx::SetShaderOverrideDirectory(shader_dir);
    }
    app.hot_reload->SetWatchingEnabled(watch_enabled);
}

std::pair<bool, std::string> FormatReloadAllResult(std::span<const ReloadEvent> events)
{
    std::size_t ok_count = 0U;
    std::string summary;
    for (const auto& ev : events)
    {
        if (ev.ok)
        {
            ++ok_count;
        }
        if (!summary.empty())
        {
            summary += "; ";
        }
        summary += std::format("{}: {}", ReloadCategoryName(ev.category), ev.message);
    }
    return {ok_count == events.size(), summary.empty() ? "no reload handlers registered" : summary};
}

std::pair<bool, std::string> HandleDevReloadCommand(Session& app, std::string_view target)
{
    const std::uint64_t now_ms = SteadyNowMs();
    if (target.empty() || target == "all")
    {
        return FormatReloadAllResult(app.hot_reload->ReloadAll(now_ms));
    }
    const auto category = ParseReloadCategory(target);
    if (!category.has_value())
    {
        return {false, std::format("unknown reload target '{}'", target)};
    }
    const auto ev = app.hot_reload->Reload(*category, now_ms);
    return {ev.ok, ev.message};
}

std::string HandleDevWatchCommand(Session& app, std::string_view args)
{
    if (args == "on")
    {
        const auto status = app.hot_reload->Status();
        if (std::ranges::none_of(status, [](const auto& st) { return st.watched; }))
        {
            RegisterHotReloadWatches(app);
        }
        app.hot_reload->SetWatchingEnabled(true);
        return "hot-reload watching: ON";
    }
    if (args == "off")
    {
        app.hot_reload->SetWatchingEnabled(false);
        return "hot-reload watching: OFF";
    }
    std::string out = std::format("watch: {}", app.hot_reload->IsWatchingEnabled() ? "ON" : "OFF");
    for (const auto& st : app.hot_reload->Status())
    {
        out += std::format(" | {}={}({})", ReloadCategoryName(st.category),
                           st.watched ? "watch" : "idle", st.reload_count);
    }
    return out;
}

void PopulateInspectorEntities(const Session& app, InspectorSnapshot& out)
{
    if (app.game == nullptr || app.game->dev_room.actor_count == nullptr ||
        app.game->dev_room.actor == nullptr)
    {
        return;
    }
    constexpr int kMaxEntities = 64;
    const int count = std::min(app.game->dev_room.actor_count(), kMaxEntities);
    out.entities.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomActor actor{};
        if (!app.game->dev_room.actor(i, actor))
        {
            continue;
        }
        out.entities.push_back(InspectorEntityRow{
            .id = static_cast<std::uint32_t>(actor.index),
            .name = actor.name[0] != '\0' ? std::string(actor.name) : std::format("actor_{}", i),
            .coords = std::format("({}, {})", actor.x, actor.y),
            .state = actor.hidden ? "hidden" : "active",
            .detail = std::format("sheet {}", actor.sheet_page),
        });
    }
}

InspectorSnapshot BuildInspectorSnapshot(const Session& app)
{
    InspectorSnapshot snap;
    PopulateCoreProfilerMetrics(snap, app.hud.Metrics());
    InspectorSection session_sec{.title = "Session", .fields = {}};
    session_sec.fields.push_back({"frame", std::to_string(app.frame)});
    session_sec.fields.push_back({"vsync", std::to_string(app.vsyncs)});
    session_sec.fields.push_back(
        {"module_gen", app.game_module_slot != nullptr
                           ? std::to_string(app.game_module_slot->Generation())
                           : "static"});
    session_sec.fields.push_back(
        {"shader_gen", std::to_string(platform::gfx::ShaderReloadGeneration())});
    if (app.game != nullptr && app.game->dev_room.diagnostics != nullptr)
    {
        runtime::DevRoomDiagnostics diag{};
        if (app.game->dev_room.diagnostics(diag))
        {
            session_sec.fields.push_back({"area", std::to_string(diag.area)});
            session_sec.fields.push_back(
                {"camera_pos", std::format("({}, {})", diag.camera_x, diag.camera_y)});
        }
    }
    snap.sections.push_back(std::move(session_sec));
    PopulateInspectorEntities(app, snap);
    snap.watchers = app.hot_reload->Status();
    const auto recent = app.hot_reload->RecentEvents();
    snap.recent_reloads.assign(recent.begin(), recent.end());
    return snap;
}

void ConnectDevOverlay(ui::OverlayConfig& config, Session& app)
{
    config.dev.reload = [&app](std::string_view target)
    { return HandleDevReloadCommand(app, target); };
    config.dev.watch_cmd = [&app](std::string_view args)
    { return HandleDevWatchCommand(app, args); };
    config.dev.read_inspector = [&app]() { return BuildInspectorSnapshot(app); };
    config.dev.metrics_reset = []() { core::Metrics::Instance().Reset(); };
}

void ConnectUpdaterOverlay(ui::OverlayConfig& config, Session& app)
{
    config.updater.status = [&app]() { return app.updater.StatusSummary(); };
    config.updater.check_async = [&app]() { app.updater.CheckAsync(); };
    config.updater.stage_next_launch_async = [&app]() { app.updater.StageNextLaunchAsync(false); };
    config.updater.force_reinstall_async = [&app]() { app.updater.ForceReinstallAsync(); };
    config.updater.verify_files_async = [&app]() { app.updater.VerifyFilesAsync(); };
    config.updater.apply_now_async = [&app]() { app.updater.ApplyNowAsync(false); };
    config.updater.cancel = [&app]() { app.updater.Cancel(); };
    config.updater.skip_version = [&app](std::string_view v) { app.updater.SkipVersion(v); };
    config.updater.clear_skip_version = [&app]() { app.updater.ClearSkippedVersion(); };
    config.updater.on_channel_change = [&app](std::string_view ch) { app.updater.SetChannel(ch); };
    config.updater.poll = [&app]() { return app.updater.PollPrompt(); };
    config.updater.progress = [&app]() { return app.updater.Progress(); };
}

ui::OverlayConfig MakeOverlayConfig(Session& app, psx::IDiscSource& disc,
                                    platform::gfx::IHostVideo& video)
{
    app.active_disc = &disc;
    app.active_video = &video;
    ui::OverlayConfig config{
        .host = {
            .game = app.game,
            .machine = app.machine.get(),
            .disc = &disc,
            .settings = &app.settings,
            .cheats = &app.cheats,
            .metrics = [&app]() -> MetricsTracker* { return app.hud.Metrics(); },
            .input = app.input.get(),
            .audio = &app.Audio(),
            .disk_worker = &app.disk_worker,
            .crash_reporter = [&app]() -> CrashReporter* { return app.flight.Reporter(); },
            .localization = &app.localization,
            .reset_machine = [&app, &disc, &video]() -> runtime::Machine*
            { return ResetMachineForOverlay(app, disc, video); },
            .reset_to_title = [&app, &disc, &video]() -> runtime::Machine*
            { return ResetToTitleForOverlay(app, disc, video); },
            .open_card_save = [&app]() { return OpenCardSave(app); },
            .save_suspend = [&app]() { return SaveSuspendNow(app); },
            .rewind_buffer = [&app]() -> RewindBuffer* { return app.rewind.Buffer(); },
            .save_envelope = [&app]() { return BuildCurrentSaveEnvelope(app); },
            .on_settings_changed = [&app]() { OnOverlaySettingsChanged(app); },
            .test_feedback = [&app]() { PreviewFeedbackFromOverlay(app); },
            .push_feedback = [&app](const runtime::FeedbackEvent& event)
            { (void)app.feedback.TriggerEvent(event); },
            .settings_file = app.settings_file,
            .launch_overrides = &app.launch_overrides,
            .save_dir = app.save_dir,
            .data_dir = app.data_dir,
            .guides_dir = app.data_dir / "guides",
            .guide_bookmarks_file = app.data_dir / "guide_bookmarks.toml",
            .initial_surface = app.options.ui_open,
            .open_menu = app.options.open_menu,
            .force_fast_cd_load = app.options.fast_cd_load,
            .offscreen = app.options.offscreen,
            .vanilla = app.options.vanilla,
            .is_hardcore = [&app]() { return app.achievements.IsHardcoreActive(); },
            .achievements_status = [&app]() { return app.achievements.StatusSummary(); },
            .achievements_logout = [&app]() { app.achievements.Logout(true); },
        },
    };
    ConnectDevOverlay(config, app);
    ConnectUpdaterOverlay(config, app);
    ConnectModOverlay(config, app);
    return config;
}

void PrefetchHotVFSAssets(Session& app)
{
    if (!app.asset_cache || !app.asset_vfs || app.asset_vfs->HasStream() ||
        !PerfRuntimePolicy::Resolve(app.options, app.settings).asset_cache)
    {
        return;
    }
    constexpr std::size_t kMaxBootPrefetchEntries = 64U;
    std::size_t queued = 0U;
    for (const std::string& subdir : app.asset_vfs->Enumerate("emi"))
    {
        const std::string dir_path = "emi/" + subdir;
        for (const std::string& entry : app.asset_vfs->Enumerate(dir_path))
        {
            if (queued >= kMaxBootPrefetchEntries)
            {
                return;
            }
            if (app.asset_cache->PrefetchAsset(std::format("{}/{}", dir_path, entry), app.asset_vfs,
                                               app.disk_worker,
                                               AssetSource::kDefaultMaxEmiEntryBytes))
            {
                ++queued;
            }
        }
    }
}

void ConfigureAndStartSessionUpdater(Session& app)
{
#ifdef BOF3_HAS_UPDATER
    SessionUpdaterConfig cfg;
    cfg.data_dir = app.data_dir;
    cfg.install_dir = app.executable.empty() ? ExecutableDir() : app.executable.parent_path();
    cfg.executable = app.executable;
    if (app.game_module_slot != nullptr && app.game_module_slot->Active() != nullptr)
    {
        cfg.module_path = app.game_module_slot->Active()->Path();
    }
    cfg.launch_args = app.launch_args;
    cfg.current_version = std::string(core::GetBuildInfo().version);
    cfg.source.repository = app.settings.update_repository;
    cfg.source.channel = app.settings.update_channel;
    cfg.source.target = app.settings.update_target;
    cfg.source.feed_url = app.settings.update_feed_url;
    cfg.source.download_base = app.settings.update_download_base;
    cfg.source.allow_custom = app.settings.update_allow_custom_source;
    cfg.auto_check = app.settings.update_check_automatically;
    cfg.prompt_enabled = app.settings.update_prompt_enabled;
    cfg.auto_apply = app.settings.update_auto_apply;
    cfg.skip_version = app.settings.update_skip_version;
    cfg.on_skip_version = [&app](std::string_view version)
    {
        app.settings.update_skip_version.assign(version);
        if (!app.settings_file.empty())
        {
            (void)SaveSettings(app.settings_file, app.settings, nullptr);
        }
    };
    app.updater.Configure(std::move(cfg));
    if (!app.options.headless && !app.options.offscreen && !app.options.vanilla &&
        app.settings.update_check_automatically)
    {
        app.updater.StartStartupCheck();
    }
#else
    (void)app;
#endif
}

void InstallWindowedServices(Session& app, psx::IDiscSource& disc, platform::gfx::IHostVideo& video)
{
    app.disk_worker.Start();
    PrefetchHotVFSAssets(app);
    if (!app.save_dir.empty())
    {
        app.async_card_store.Configure(app.save_dir, &app.disk_worker);
        app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
        app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
        psx::SetMemCardStore(&app.async_card_store);
    }
    app.input->SetWorker(&app.disk_worker);
    app.input->Install(app.settings_file);
    if (app.options.vanilla)
    {
        auto bindings = app.input->CurrentBindings();
        bindings.pad[static_cast<std::size_t>(InputAction::FastForwardHold)].clear();
        app.input->ApplyBindings(bindings);
    }
    if (!app.options.offscreen && !app.options.mute_audio)
    {
        if (app.live_audio.Open())
        {
            app.active_audio = &app.live_audio;
        }
        else
        {
            core::Log::Warn("audio",
                            "audio backend failed to open; falling back to NullAudioOutput");
            (void)app.null_audio.Open();
            app.active_audio = &app.null_audio;
            app.overlay.ShowToast("Audio device unavailable; continuing muted", "error");
        }
    }
    else
    {
        (void)app.null_audio.Open();
        app.active_audio = &app.null_audio;
    }
    // The overlay draws only through SDL_GPU; installed without it, it would take input unseen.
    if (!platform::UsesSdlRendererFallback())
    {
        SetupHotReload(app);
        app.overlay.Install(MakeOverlayConfig(app, disc, video));
    }
    ConfigureAndStartSessionUpdater(app);
}

void HoldHangWatch(Session& app, bool held) noexcept
{
    if (CrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->SetPaused(held);
    }
}

bool PromptResumeBeforeCrash()
{
    return platform::ShowHostConfirmation(
        "Recover Session",
        "The previous session ended unexpectedly. Resume from the last automatic backup?",
        "Resume before crash", "Start fresh");
}

std::filesystem::path ResolveCrashRoot(const Session& app);

bool CanPromptCrashRecovery(const Options& options) noexcept
{
    return options.load_snapshot.empty() && Windowed(options) && !options.offscreen &&
           !platform::IsHeadlessMode() && !platform::IsWindowlessVideoDriver();
}

std::filesystem::path WriteCrashRecoveryZip(const Session& app,
                                            const std::filesystem::path& crash_root,
                                            const std::optional<PendingCrashInfo>& pending,
                                            const std::filesystem::path& resume_path)
{
    CrashBundleInputs inputs{
        .config_path = app.settings_file,
        .log_path = core::Log::Path(),
        .backup_state_path = resume_path,
    };
    inputs.mods_enabled_path = ModSelectionPath(app);
    std::filesystem::path resume_zip;
    const std::filesystem::path bundle_dir =
        pending ? pending->bundle_dir : std::filesystem::path{};
    (void)BuildCrashResumeZip(crash_root, bundle_dir, inputs, &resume_zip);
    return resume_zip;
}

bool AskCrashRecoveryChoice(Session& app, const std::optional<PendingCrashInfo>& pending,
                            const std::filesystem::path& crash_root,
                            const std::filesystem::path& resume_zip, bool can_resume)
{
    const std::string summary =
        pending ? pending->summary
                : std::string("The previous session ended unexpectedly. Resume from the last "
                              "automatic backup?");
    HoldHangWatch(app, true);
    const bool resume =
        app.overlay.IsInstalled()
            ? (app.overlay.RunCrashRecovery(summary, crash_root, resume_zip, can_resume) ==
               ui::CrashRecoveryChoice::Resume)
            : (can_resume && PromptResumeBeforeCrash());
    HoldHangWatch(app, false);
    return resume;
}

std::filesystem::path PickCrashResumePath(const std::optional<PendingCrashInfo>& pending,
                                          const std::filesystem::path& backup_path)
{
    return pending ? pending->resume_state : backup_path;
}

bool HasExistingFile(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    return !path.empty() && std::filesystem::exists(path, ec);
}

void MaybePromptAndRestoreCrashBackup(Session& app)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return;
    }
    const bool has_backup = app.crash_backup.HasPendingPrompt();
    const std::filesystem::path backup_path =
        has_backup ? app.crash_backup.BackupPath() : std::filesystem::path{};
    const std::filesystem::path crash_root = ResolveCrashRoot(app);
    const auto pending = (!app.options.vanilla && app.options.load_snapshot.empty())
                             ? FindLatestPendingCrash(crash_root, backup_path)
                             : std::nullopt;
    if ((!has_backup && !pending) || !app.machine)
    {
        return;
    }
    if (has_backup)
    {
        app.crash_backup.ClearPendingPrompt();
    }
    if (!CanPromptCrashRecovery(app.options))
    {
        app.crash_backup.ResolvePendingRecovery();
        return;
    }
    const std::filesystem::path resume_path = PickCrashResumePath(pending, backup_path);
    const bool can_resume = HasExistingFile(resume_path);
    const std::filesystem::path resume_zip =
        WriteCrashRecoveryZip(app, crash_root, pending, resume_path);
    const bool resume = AskCrashRecoveryChoice(app, pending, crash_root, resume_zip, can_resume);
    if (pending)
    {
        (void)DismissPendingCrash(pending->bundle_dir);
    }
    if (!resume || !can_resume)
    {
        app.crash_backup.ResolvePendingRecovery();
        return;
    }
    app.options.load_snapshot = resume_path;
    app.boot.snapshot_mode = StartSnapshotMode::CrashBackup;
    core::Log::Info("state", "scheduled crash backup restore from \"{}\"", resume_path.string());
}

void BeginCrashBackupSession(Session& app)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return;
    }
    app.crash_backup.BeginSession(Windowed(app.options), app.options.vanilla);
    if (app.crash_backup.MarkerUnwritable())
    {
        HoldHangWatch(app, true);
        platform::ShowHostWarningDialog(
            "Automatic Backups", std::format("Automatic backups are off: can't write to {}.",
                                             app.crash_backup.MarkerPath().parent_path().string()));
        HoldHangWatch(app, false);
    }
    MaybePromptAndRestoreCrashBackup(app);
}

void ApplySceneLightingFilters(const VideoFilterState& state)
{
    const VideoSettings& v = state.video;
    const bool calm = state.flash_reduction || v.reduced_motion;
    psx::SetWorldMapDepthCulling(v.diorama_details || v.radiance_cascades > 0 ||
                                 v.soft_shadows > 0);
    platform::gfx::SetSceneLighting(
        v.radiance_cascades, v.soft_shadows,
        {
            .light_intensity = v.light_intensity,
            .base_light = v.base_light,
            .light_reach = v.light_reach,
            .shadow_strength = v.shadow_strength,
            .ambient_occlusion = v.ambient_occlusion,
            .rim_lighting = v.rim_lighting,
            .radiance_all_lighting = v.radiance_all_lighting,
            .contact_shadows = v.contact_shadows,
            .hide_painted_shadows = v.hide_painted_shadows,
            .pbr_micro_relief = v.pbr_micro_relief,
            .spell_impact_fx = calm ? 0 : v.spell_impact_fx,
            .pbr_shading = v.pbr_shading,
            .battle_modern_fx = calm ? 0 : v.battle_modern_fx,
            .experimental_pbr_mode = v.experimental_pbr_mode,
            .experimental_shadow_mode = v.experimental_shadow_mode,
            .experimental_spell_aura_mode = calm ? 0 : v.experimental_spell_aura_mode,
            .modern_shadows = v.modern_shadows,
            .modern_lighting = v.modern_lighting,
            .diorama_details = v.diorama_details,
            .wide_boss_framing = v.wide_boss_framing,
            .reduced_motion = v.reduced_motion,
            .impact_motion = state.impact_motion,
        });
}

void ApplyVideoFilters(const VideoFilterState& state)
{
    const VideoSettings& v = state.video;
    const bool calm = state.flash_reduction || v.reduced_motion;
    platform::gfx::SetFlashReduction(state.flash_reduction);
    platform::gfx::SetTextureFilter(v.tex_3d_filter);
    platform::gfx::SetPixelArtSmoothing(v.pixel_art_smoothing);
    platform::gfx::SetTexturePolicy(v.texture_policy);
    platform::gfx::SetOutputFilter(v.present_shader);
    platform::gfx::SetPostAaMode(v.post_aa_mode);
    platform::gfx::SetDisplayEffect(v.display_effect);
    ApplySceneLightingFilters(state);
    platform::gfx::SetFieldEffects({
        .ambient_particles = v.ambient_particles,
        .water_effects = v.water_effects,
        .day_night_cycle = v.day_night_cycle,
        .weather = v.weather,
        .color_grade = v.color_grade,
        .scene_detail = v.scene_detail,
        .depth_fog = v.depth_fog,
        .surface_sheen = v.surface_sheen,
        .spell_particles = calm ? 0 : v.spell_particles,
        .combat_particles = v.reduced_motion ? 0 : v.combat_particles,
        .status_aura_fx = calm ? 0 : v.status_aura_fx,
    });
    platform::gfx::SetPostEffects({
        .bloom = v.bloom,
        .depth_of_field = v.depth_of_field,
        .cas_sharpness = v.cas_sharpness,
    });
    platform::gfx::SetPresentLinearFilter(v.linear_filter);
    platform::gfx::SetAntiAliasMode(v.aa_mode);
    platform::gfx::SetDitherMode(v.dither_mode);
    platform::gfx::SetColor24Bit(v.color_24bit);
    platform::gfx::SetChromaSmoothing(v.chroma_smooth);
    platform::gfx::SetBattleOcclusionReveal(
        static_cast<platform::gfx::BattleOcclusionMode>(v.battle_occlusion_reveal));
    psx::SetWideBossFraming(platform::gfx::UsesWideStage(SceneBattle));
    platform::gfx::SetGlowColors(v.glow_colors);
    platform::gfx::SetHdrConfig({
        .mode = static_cast<platform::gfx::HdrMode>(v.hdr_mode),
        .tonemap = static_cast<platform::gfx::TonemapMode>(v.tonemap_mode),
        .peak_nits = static_cast<float>(v.hdr_peak_nits),
        .paper_white_nits = static_cast<float>(v.hdr_paper_white_nits),
    });
}

void BindAudioAndRebuildCallbacks(Session& app)
{
    app.audio_filters.BindApply(
        +[](void* user, bool low_pass, int character, const std::string& device)
        {
            if (auto* audio = static_cast<platform::audio::AudioOut*>(user); audio != nullptr)
            {
                audio->SetLowPassEnabled(low_pass);
                audio->SetCharacter(character);
                psx::DrainSPUWorker();
                audio->SetDeviceName(device);
            }
        },
        &app.live_audio);
    platform::gfx::SetGPURebuildCallback(
        +[](void* user) noexcept
        {
            if (auto* audio = static_cast<platform::audio::AudioOut*>(user); audio != nullptr)
            {
                audio->RequestRefill();
            }
        },
        &app.live_audio);
}

void BindVideoAudioFeatureCallbacks(Session& app)
{
    // Keep the extra columns available before the overlay pauses native drawing.
    platform::gfx::KeepWidescreenOverscan(!app.options.headless);
    platform::gfx::SetWeatherVanillaDisabled(app.options.vanilla);
    platform::gfx::SetRenderImpulsesEnabled(!app.options.vanilla);
    platform::gfx::SetSpellRadianceCallback(
        app.options.vanilla ? nullptr : +[](std::uint16_t ability) noexcept {
            return runtime::ResolveCastResponse(runtime::LookupAbilityVisualProfile(ability)).radiance_gain;
        });
    platform::gfx::SetSustainedAuraCallback(
        app.options.vanilla ? nullptr : &runtime::EmitSustainedBattleAuras);
    if (app.options.vanilla)
    {
        platform::gfx::ClearBattleImpactPulses();
    }
    platform::gfx::SetBattleOcclusionReveal(app.options.vanilla
                                                ? platform::gfx::BattleOcclusionMode::Off
                                                : static_cast<platform::gfx::BattleOcclusionMode>(
                                                      app.settings.battle_occlusion_reveal));
    platform::gfx::SetHdrConfig(
        app.options.vanilla
            ? platform::gfx::HdrConfig{}
            : platform::gfx::HdrConfig{
                  .mode = static_cast<platform::gfx::HdrMode>(app.settings.hdr_mode),
                  .tonemap = static_cast<platform::gfx::TonemapMode>(app.settings.tonemap_mode),
                  .peak_nits = static_cast<float>(app.settings.hdr_peak_nits),
                  .paper_white_nits = static_cast<float>(app.settings.hdr_paper_white_nits),
              });
    app.widescreen.BindPresetApply(+[](int aspect_mode, int widescreen_mode)
                                   {
                                       platform::gfx::SetAspectMode(aspect_mode);
                                       platform::gfx::SetWidescreenPresetMode(widescreen_mode);
                                   });
    app.video_filters.BindApply(&ApplyVideoFilters);
    app.texture_scale.BindApply(+[](int scale, int algo)
                                {
                                    platform::gfx::SetTextureScaleAlgo(algo);
                                    platform::gfx::SetTextureScale(scale);
                                });
    BindAudioAndRebuildCallbacks(app);
}

void BindFeatureCallbacks(Session& app)
{
    const bool enabled = !app.options.vanilla && app.game != nullptr;
    app.rewind.SetAllowAsyncCompress(!PerfRuntimePolicy::IsDeterministicMode(app.options));
    app.cheats.BindApply(enabled ? app.game->gameplay.apply_cheats : nullptr);
    app.cheats.BindSortPersistence(enabled ? app.game->gameplay.load_sort_orders : nullptr,
                                   enabled ? app.game->gameplay.poll_sort_orders : nullptr,
                                   app.settings_file, &app.settings);
    app.fast_story.SetAllowRevealSkip(app.options.input_script.empty());
    app.fast_story.BindApply(enabled ? app.game->gameplay.apply_message_speed : nullptr);
    app.feedback_sink.BindInput(app.input.get());
    const bool feedback_allowed = enabled && Windowed(app.options) &&
                                  app.options.input_script.empty() && app.options.soak_seed == 0;
    app.feedback.Bind(feedback_allowed ? &app.feedback_sink : nullptr,
                      enabled ? app.game->gameplay.set_feedback_enabled : nullptr,
                      enabled ? app.game->gameplay.poll_feedback : nullptr,
                      enabled ? app.game->gameplay.reset_feedback : nullptr,
                      feedback_allowed ? &platform::IsWindowFocused : nullptr);
    app.feedback.SetAllowed(feedback_allowed);
    BindVideoAudioFeatureCallbacks(app);
    if (app.game != nullptr)
    {
        app.battle_ff.ConfigurePrefixes(app.game->battle_image_prefix, app.game->boss_image_prefix);
        if constexpr (core::kSaveStatesEnabled)
        {
            app.auto_save_area.Configure(app.data_dir, app.game->area_image_prefix);
        }
    }
}

bool RegisterFeatureList(FeatureRegistry& registry, std::initializer_list<IFeature*> features)
{
    return std::ranges::all_of(features,
                               [&registry](IFeature* feature)
                               {
                                   if (registry.Register(*feature))
                                   {
                                       return true;
                                   }
                                   core::Log::Error("feature", "duplicate feature ID {}",
                                                    feature->Name());
                                   return false;
                               });
}

bool RegisterGameplayFeatures(Session& app)
{
    const std::initializer_list<IFeature*> features = {
        &app.cheats,    &app.fast_story, &app.rewind,         &app.fast_forward, &app.crash_backup,
        &app.battle_ff, &app.logo_skip,  &app.auto_save_area, &app.feedback,
    };
    return RegisterFeatureList(app.features, features);
}

bool RegisterDisplayAndToolFeatures(Session& app)
{
    const std::initializer_list<IFeature*> features = {
        &app.hud,           &app.flight,        &app.input_display,
        &app.digest_log,    &app.screenshot,    &app.widescreen,
        &app.video_filters, &app.texture_scale, &app.audio_filters,
    };
    return RegisterFeatureList(app.features, features);
}

bool EnableRunFeatures(Session& app)
{
    const bool locked = SessionAssistsLocked(app);
    app.ra_hardcore_enforced = app.achievements.Hardcore();
    BindFeatureCallbacks(app);
    app.cheats.SetHardcoreLocked(locked);
    if (!locked && !app.features.Start(app.fast_forward))
    {
        return false;
    }
    if (!locked && !app.features.Start(app.feedback))
    {
        return false;
    }
    if ((!app.options.shots.empty() || app.options.vram_dump) &&
        !app.features.Start(app.screenshot))
    {
        return false;
    }
    app.features.OnSettingsAll(app.settings, locked);
    bool need_disk_worker = false;
    need_disk_worker = need_disk_worker || app.crash_backup.IsEnabled();
    need_disk_worker = need_disk_worker || app.auto_save_area.IsEnabled();
    if (need_disk_worker)
    {
        app.disk_worker.Start();
    }
    return true;
}

[[noreturn]] void FinishOnHang(int status, const char* reason, void* user)
{
    if (auto* observer = static_cast<SessionObserver*>(user); observer != nullptr)
    {
        observer->Finish(status, reason);
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

std::filesystem::path ResolveCrashRoot(const Session& app)
{
    if (!app.options.crash_dir.empty())
    {
        return app.options.crash_dir;
    }
    if (!app.options.out_dir.empty())
    {
        return app.options.out_dir;
    }
    return !app.data_dir.empty() ? (app.data_dir / "crashes") : std::filesystem::path("crashes");
}

std::filesystem::path ResolveBackupDir(const Session& app)
{
    if (!app.options.out_dir.empty())
    {
        return app.options.out_dir;
    }
    auto exe_dir = ExecutableDir();
    std::error_code ec;
    if (!exe_dir.empty() && std::filesystem::exists(exe_dir / CrashBackupSystem::kMarkerFile, ec))
    {
        return exe_dir;
    }
    return !app.data_dir.empty() ? app.data_dir : exe_dir;
}

bool InitialSnapshotRequested(const Options& options) noexcept
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return !options.load_snapshot.empty();
    }
    return true;
}

std::optional<std::filesystem::path> ResolveInitialSnapshotPath(Session& app, bool suspend)
{
    if (!suspend)
    {
        return app.options.load_snapshot;
    }
    if (!Windowed(app.options) || !app.settings.suspend_on_quit)
    {
        return std::nullopt;
    }
    const auto path = SuspendStatePath(app.data_dir);
    const auto status = InspectSuspendState(path);
    if (status == SuspendStateStatus::Failed)
    {
        app.boot.suspend_state = SuspendState::RestoreFailed;
        return std::nullopt;
    }
    if (status != SuspendStateStatus::Present)
    {
        return std::nullopt;
    }
    return path;
}

bool HandleMissingInitialSnapshot(Session& app, const std::filesystem::path& path, bool suspend)
{
    if (app.boot.IsCrashBackupRestore())
    {
        FailCrashBackupRestore(app, "missing or incompatible snapshot", false);
        return true;
    }
    core::Log::Error("snapshot", "missing or incompatible snapshot {}", path.string());
    if (suspend)
    {
        app.boot.suspend_state = SuspendState::RestoreFailed;
    }
    return suspend;
}

bool PrepareInitialSnapshot(Session& app)
{
    if (!InitialSnapshotRequested(app.options))
    {
        return true;
    }
    const bool suspend = core::kSaveStatesEnabled && app.options.load_snapshot.empty();
    const auto path = ResolveInitialSnapshotPath(app, suspend);
    if (!path)
    {
        return true;
    }
    if (auto bytes = core::fs::ReadFileBytes(*path))
    {
        app.start_snapshot = app.machine->PrepareStartSnapshot(std::move(*bytes));
    }
    if (!app.start_snapshot)
    {
        return HandleMissingInitialSnapshot(app, *path, suspend);
    }
    if (app.boot.snapshot_mode == StartSnapshotMode::None)
    {
        app.boot.snapshot_mode = suspend ? StartSnapshotMode::Suspend : StartSnapshotMode::Explicit;
    }
    return true;
}

} // namespace runtime
