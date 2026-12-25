#include "app/enhanced/session_mods.h"
#include "app/enhanced/session_updater.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/precision.h"
#include "console/memcard.h"
#include "console/snapshot.h"
#include "console/spu/audio.h"

#include "base/build_info.h"
#include "base/feature_flags.h"
#include "base/fs/fs.h"
#include "base/jobs/task_pool.h"
#include "base/log/log.h"
#include "base/log/metrics.h"
#include "base/os/cpu.h"
#include "base/os/os.h"
#include "base/text/strings.h"
#include "engine/assets/asset_cache.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/asset_source.h"
#ifdef ENHANCED_PK4
  #include "engine/assets/pack_archive.h"
#endif
#include "engine/assets/perf_loading.h"
#include "engine/data/data_loaders.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feature_flags.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/paths.h"
#include "engine/settings/settings_table.h"
#include "engine/worker.h"
#include "features/achievements/client.h"
#include "features/achievements/probe.h"
#include "features/cheats/cheats.h"
#include "features/feature_registry.h"
#include "features/registry.h"
#include "platform/api/factories.h"
#include "platform/api/window_host.h"
#include "platform/input/null_input.h"
#include "platform/video/hdr_color.h"
#include "platform/video/render_overrides.h"
#include "platform/video/shader_hot_reload.h"
#include "platform/video/tex_upscale.h"
#include "platform/video/texture_source.h"
#include "platform/video/upscaler_module_abi.h"
#include "platform/video/video.h"
#include "platform/video/weather_particles.h"
#include "platform/window/host.h"
#include "runtime/gameplay.h"
#ifdef BOF3_HAS_HTTP
  #include "platform/net/http_client.h"
#endif
#ifdef BOF3_HAS_UPDATER
  #include "platform/window/update_process.h"
  #include "updater/update.h"
#endif
#include "runtime/dev_room.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/feedback.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
#include "runtime/sim_setup_iface.h"
#include "session.h"
#include "ui/screens/overlay.h"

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

Session::Session() noexcept
{
    services.events = &event_bus;
    services.audio = &live_audio;
    services.disk = &disk_worker;
}

Session::~Session() = default;

namespace
{
struct LoggedRngState
{
    const runtime::Machine* machine = nullptr;
    runtime::RngMode mode = runtime::RngMode::Original;
};

LoggedRngState s_logged_rng{};

void SyncEffectiveMotion(const Session& app) noexcept
{
    const bool blocked = app.options.vanilla || app.achievements.Hardcore();
    const int mode = blocked ? 0 : app.settings.motion_interpolation;
    psx::SetPrecision(app.settings.precise_geometry, mode > 0);
    platform::gfx::SetMotionInterpolationMode(mode);
}

std::string VerifyDiscOrSentence(psx::IDiscSource& disc, const runtime::Game& game,
                                 const ui::UIModuleDescriptor* ui)
{
    const psx::DiscVerifyResult res = psx::VerifyDisc(disc, game.serial, game.boot_exe);
    if (res.ok)
    {
        return {};
    }
    if (ui != nullptr && ui->wrong_disc_sentence != nullptr)
    {
        return ui->wrong_disc_sentence(res.found_serial, game, res.reason);
    }
    return res.reason;
}

std::unique_ptr<psx::IDiscSource> OpenChosen(const std::filesystem::path& path,
                                             const runtime::Game& game,
                                             const ui::UIModuleDescriptor* ui, std::string& problem)
{
    const std::array one = {path};
    auto disc = psx::LocateDisc(one, game.boot_exe, game.catalog);
    if (!disc)
    {
        problem = std::format(
            R"("{}" holds no {} disc. Drop a .cue, a .bin or .iso image, an extracted folder or its BIN directory.)",
            path.string(), game.title);
        return nullptr;
    }
    problem = VerifyDiscOrSentence(*disc, game, ui);
    return problem.empty() ? std::move(disc) : nullptr;
}

void OpenLogSink(const Session& app, const std::filesystem::path& exe_dir,
                 const std::filesystem::path& settings_dir)
{
    if (!app.options.log_file.empty())
    {
        core::Log::Open(app.options.log_file);
        return;
    }
    if (!Windowed(app.options))
    {
        return;
    }
    const std::string log_name = std::format("{}.log", app.game->config_name);
    if (!exe_dir.empty() && core::Log::Open(exe_dir / log_name))
    {
        return;
    }
    if (!settings_dir.empty())
    {
        core::Log::Open(settings_dir / log_name);
    }
}

void ConfigureLogging(const Session& app, const std::filesystem::path& exe_dir,
                      const std::filesystem::path& settings_dir)
{
    auto level = core::Log::Level::Info;
    for (const std::string& name : {app.settings.log_level, app.options.log_level})
    {
        if (name.empty())
        {
            continue;
        }
        if (const auto parsed = core::Log::ParseChannelLevel(name))
        {
            level = *parsed;
        }
        else
        {
            core::Log::Warn(
                "settings",
                R"("{}" is not a log level (off, error, warn, info, debug, trace); using "info")",
                name);
        }
    }
    core::Log::SetLevel(core::Log::Shift(level, app.options.verbosity));
    core::Log::ClearChannelLevels();
    for (const std::string& spec : {app.settings.log_channels, app.options.log_channels})
    {
        std::string err;
        if (!spec.empty() && !core::Log::ApplyChannelSpec(spec, &err))
        {
            core::Log::Warn("settings", R"(invalid log channel filter "{}": {})", spec, err);
        }
    }
    OpenLogSink(app, exe_dir, settings_dir);
}

std::unique_ptr<psx::IDiscSource> LocateVerifiedDisc(const Session& app,
                                                     const std::filesystem::path& exe_dir,
                                                     const std::filesystem::path& settings_dir,
                                                     const runtime::Game& game,
                                                     std::string& problem)
{
    std::error_code cwd_error;
    const auto candidates =
        DiscCandidates(app.settings, exe_dir, std::filesystem::current_path(cwd_error));
    auto disc = psx::LocateDisc(app.options.disc, candidates, game.boot_exe, game.catalog);
    if (!disc)
    {
        if (!app.options.disc.empty())
        {
            problem =
                std::format(R"(No {} disc found at "{}".)", game.title, app.options.disc.string());
            core::Log::Error("disc", "{}", problem);
            return nullptr;
        }
        std::error_code disc_ec;
        if (!app.settings.disc.empty())
        {
            problem =
                std::filesystem::exists(app.settings.disc, disc_ec)
                    ? std::format("The remembered disc could not be used: {}",
                                  app.settings.disc.string())
                    : std::format("Last disc could not be found: {}", app.settings.disc.string());
        }
        else
        {
            problem = std::format("No {} disc was found.", game.title);
        }
        const std::string command = app.CommandName();
        const auto cfg_path = settings_dir / std::format("{}.toml", game.config_name);
        core::Log::Error(
            "disc",
            R"(no {} disc found; pass a .cue, .bin or .iso image, extracted folder or BIN directory as "{} DISC", put {} beside the extracted files, or set path under [disc] in "{}" (supported: serial {}))",
            game.title, command, command, cfg_path.string(), game.serial);
        return nullptr;
    }
    problem = VerifyDiscOrSentence(*disc, game, app.overlay.Descriptor());
    if (!problem.empty())
    {
        core::Log::Error("disc", R"("{}" is not the supported disc: {})", disc->Describe(),
                         problem);
        return nullptr;
    }
    return disc;
}

Settings VanillaSettings()
{
    Settings settings;
    ApplyVanillaSettings(settings);
    return settings;
}

std::filesystem::path WritableSettingsFile(const Options& options, const runtime::Game& game,
                                           const std::filesystem::path& settings_path,
                                           const std::filesystem::path& preferred_dir)
{
    if (options.vanilla)
    {
        return {};
    }
    std::error_code ec;
    return std::filesystem::exists(settings_path, ec)
               ? settings_path
               : ResolveConfigPath(options, preferred_dir, game.config_name);
}

bool OpenTelemetryOutputs(Session& app)
{
    if (!app.options.audio_out.empty() && !app.audio_out.Open(app.options.audio_out))
    {
        return false;
    }
    if (!app.options.spu_log.empty() && !app.spu_log.Open(app.options.spu_log))
    {
        return false;
    }
    if (!app.options.digest_log.empty())
    {
        app.digest_log.SetPath(app.options.digest_log);
        if (!app.features.Start(app.digest_log))
        {
            return false;
        }
        app.observer.SetDigestLogger(app.digest_log.Logger());
    }
    return true;
}

void ApplyRuntimeCliHints(Session& app)
{
    if (app.options.offscreen)
    {
        platform::PreferOffscreenVideo();
    }
    if (app.options.renderer.empty())
    {
        platform::SetPreferredRenderer(std::nullopt);
    }
    else
    {
        platform::SetPreferredRenderer(platform::ParseRendererMode(app.options.renderer));
    }
    if (app.options.dev_mode)
    {
        app.settings.developer_mode = true;
    }
}

void OnSessionImagesChanged(const runtime::OverlayRegistry& registry, void* user)
{
    if (auto* app = static_cast<Session*>(user); app != nullptr)
    {
        app->observer.OnImagesChanged(registry);
        app->battle_ff.OnImagesChanged(registry);
        app->auto_save_area.OnImagesChanged(registry);
    }
}

void SyncMemCardSelection(Session& app)
{
    if (!app.async_card_store.Active())
    {
        return;
    }
    const std::array<std::string_view, 2> names = {app.settings.memcard_slot1,
                                                   app.settings.memcard_slot2};
    for (int port = 0; port < 2; ++port)
    {
        const std::string_view raw = names[static_cast<std::size_t>(port)];
        const std::string normalized = psx::DiskCardStore::NormalizeCardName(port, raw);
        if (app.async_card_store.CardName(port) == normalized)
        {
            continue;
        }
        app.disk_worker.Flush();
        app.async_card_store.SetCardName(port, raw);
        psx::SetMemCardName(port, raw);
    }
}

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

const char* RngModeLogName(runtime::RngMode mode)
{
    switch (mode)
    {
    case runtime::RngMode::Modern:
        return "modern";
    case runtime::RngMode::Lucky:
        return "lucky";
    case runtime::RngMode::RawModern:
        return "raw_modern";
    default:
        return "original";
    }
}

void LogRngModeIfChanged(const runtime::Machine* machine, runtime::RngMode mode)
{
    if (s_logged_rng.machine != machine || s_logged_rng.mode != mode)
    {
        s_logged_rng = {machine, mode};
        core::Log::Info("game", "random rolls: {}", RngModeLogName(mode));
    }
}

// Only inputs to the simulation belong here. The kernel saves the RNG stream
// and backend in snapshots, while a recording also needs its initial mode.
void AppendQolFlags(std::string& rules, const CheatSettings& c)
{
    const std::pair<std::string_view, bool CheatSettings::*> flags[] = {
        {"master_learn_all", &CheatSettings::master_learn_all},
        {"always_run", &CheatSettings::always_run},
        {"always_sort", &CheatSettings::always_sort},
        {"uncapped_damage", &CheatSettings::uncapped_damage},
        {"desert_compass", &CheatSettings::desert_compass},
        {"debug_noclip", &CheatSettings::debug_noclip},
    };
    for (const auto& [name, field] : flags)
    {
        if (c.*field)
        {
            rules += std::format(" {}=true", name);
        }
    }
    if (c.level_lock != 0)
    {
        rules += std::format(" level_lock={}", c.level_lock);
    }
}

void AppendQolRules(std::string& rules, const CheatSettings& c)
{
    const CheatSettings retail{};
    const std::pair<std::string_view, int CheatSettings::*> dials[] = {
        {"encounter_rate", &CheatSettings::encounter_rate},
        {"bench_exp", &CheatSettings::bench_exp_percent},
        {"learn", &CheatSettings::learn_rate_mode},
        {"learn_pct", &CheatSettings::learn_rate_percent},
        {"steal", &CheatSettings::steal_rate_mode},
        {"steal_pct", &CheatSettings::steal_rate_percent},
        {"escape", &CheatSettings::escape_rate_mode},
        {"escape_pct", &CheatSettings::escape_rate_percent},
        {"scaling_curve", &CheatSettings::scaling_curve},
        {"max_level", &CheatSettings::max_level},
        {"master_penalty", &CheatSettings::master_penalty_mode},
        {"master_level", &CheatSettings::master_level_mode},
        {"recovery", &CheatSettings::post_battle_recovery},
        {"magic_int_scaling", &CheatSettings::magic_int_scaling},
        {"difficulty_scaling_mode", &CheatSettings::difficulty_scaling_mode},
        {"monster_level_offset", &CheatSettings::monster_level_offset},
        {"monster_level_target", &CheatSettings::monster_level_target},
        {"dragon_trial", &CheatSettings::world_tier},
        {"dragon_trial_director", &CheatSettings::dragon_trial_director},
        {"step_regen", &CheatSettings::field_step_regen},
        {"step_regen_percent", &CheatSettings::field_step_regen_percent},
        {"ap_cost", &CheatSettings::ap_cost_percent},
        {"dragon_ap", &CheatSettings::dragon_ap_percent},
        {"shop_buy", &CheatSettings::shop_buy_percent},
        {"shop_sell", &CheatSettings::shop_sell_percent},
        {"fairy", &CheatSettings::fairy_speed},
        {"fishing", &CheatSettings::fishing_tension_mode},
        {"desert_water", &CheatSettings::desert_water_mode},
    };
    for (const auto& [name, field] : dials)
    {
        if (c.*field != retail.*field)
        {
            rules += std::format(" {}={}", name, c.*field);
        }
    }
    AppendQolFlags(rules, c);
}

std::string_view AreaScalingModeName(int mode)
{
    if (const SettingSpec* spec = FindSetting("cheats.monster_level_scaling"); spec != nullptr)
    {
        for (const ChoiceOption& choice : spec->choices)
        {
            if (choice.value == mode)
            {
                return choice.config_name;
            }
        }
    }
    return "off";
}

void AppendCheatRules(std::string& rules, const CheatSettings& c)
{
    if (c.item_multiplier > 1)
    {
        rules.append(std::format(" items={}", c.item_multiplier));
    }
    if (c.fast_run)
    {
        rules.append(" fast_run=true");
    }
    if (c.second_wind || c.shared_training || c.keep_fishing_lure)
    {
        rules.append(std::format(" second_wind={} shared_training={} keep_fishing_lure={}",
                                 c.second_wind, c.shared_training, c.keep_fishing_lure));
    }
    AppendQolRules(rules, c);
}

std::string SimulationRules(const Session& app)
{
    const auto& s = app.settings;
    const auto& c = s.cheats;
    auto rules = std::format(
        "vanilla={} fast_cd={} text={} rollback={} desert={} "
        "no_encounters={} leveling={} monster_scaling={} zenny={} drops={}",
        app.options.vanilla, EffectiveFastCdLoad(app.options, s), s.message_speed,
        s.fix_item_rollback, s.fix_desert_notes, c.no_random_encounters, c.leveling_speed,
        AreaScalingModeName(c.monster_level_scaling), c.zenny_multiplier, c.drop_rate_multiplier);
    AppendCheatRules(rules, c);
    if (!app.asset_fingerprint.empty())
    {
        rules.append(" assets=");
        rules.append(app.asset_fingerprint);
    }
    AppendModSimulationRules(app, rules);
    return rules;
}

std::string RecordingRules(const Session& app)
{
    std::string out = std::format("{} rng={} skip_logo={}", SimulationRules(app),
                                  RngModeLogName(app.settings.rng_mode), app.settings.skip_logo);
    if (app.options.victory_seed != 0U)
    {
        out += std::format(" seed={}", app.options.victory_seed);
    }
    return out;
}

SaveStateEnvelope BuildCurrentSaveEnvelope(const Session& app)
{
    SaveStateEnvelope env{
        .disc_sha256 = app.disc_sha256,
        .toggles_digest = ComputeTogglesDigest(SimulationRules(app)),
    };
    AppendModSaveEnvelope(app, env.enabled_mods);
    return env;
}

} // namespace

void ApplySessionRules(const Session& app)
{
    const bool locked = SessionAssistsLocked(app);
    if (app.machine)
    {
        const runtime::RngMode mode = locked ? runtime::RngMode::Original : app.settings.rng_mode;
        app.machine->SetRngMode(mode);
        const bool strict_replay =
            !app.options.input_script.empty() || !app.options.record_input.empty();
        const bool has_mods = HasActiveMods(app);
        app.machine->SetSnapshotRules((strict_replay || has_mods) ? SimulationRules(app)
                                                                  : std::string{});
        LogRngModeIfChanged(app.machine.get(), mode);
    }
    if (app.game && app.game->set_vanilla_mode)
    {
        app.game->set_vanilla_mode(locked);
    }
    if (app.game && app.game->set_item_rollback_fix)
    {
        app.game->set_item_rollback_fix(!locked && app.settings.fix_item_rollback);
    }
}

namespace
{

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

void ConfigureBuiltinAreaAtmospheres(bool vanilla, bool area_atmospheres)
{
    (void)vanilla;
    (void)area_atmospheres;
    platform::gfx::ClearBuiltinAreaAtmosphere();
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
    app.features.OnSettingsAll(app.settings, locked);
    ConfigureBuiltinAreaAtmospheres(app.options.vanilla, app.settings.area_atmospheres);
    ApplySessionRules(app);
    ApplyGameFixes(app);
    SyncEffectiveMotion(app);
    SyncMemCardSelection(app);
    app.services.NotifySettingsChanged(app.settings);
}

bool SaveSuspendNow(Session& app)
{
    if constexpr (!runtime::kSaveStatesEnabled)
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

void PreviewFeedbackFromOverlay(Session& app)
{
    if (app.settings.vibration_strength <= 0)
    {
        app.overlay.ShowToast("Raise Controller Vibration above 0% to test", "info");
        return;
    }
    const auto now_ms =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch())
                                       .count());
    (void)app.feedback.Preview(now_ms);
}

std::uint64_t SteadyNowMs() noexcept
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::filesystem::path ResolveShaderOverrideDir(const Session& app)
{
    if (const char* env_dir = core::GetEnv("BOF3_SHADER_DIR");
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
    if (dir_changed || tbl_changed)
    {
        return {true, "localization catalogs reloaded"};
    }
    return {true, "localization catalogs up to date"};
}

ReloadOutcome ReloadTexturesTarget(Session& app)
{
    platform::gfx::ReloadRenderOverrides();
    if constexpr (core::kTexturePackEnabled)
    {
        platform::gfx::SetTextureModPacks(SessionTexturePackPaths(app));
    }
    else
    {
        (void)app;
    }
    return {true, "render overrides and texture cache reloaded"};
}

ReloadOutcome ReloadShadersTarget(Session& app)
{
    const std::filesystem::path dir = ResolveShaderOverrideDir(app);
    if (!dir.empty())
    {
        platform::gfx::SetShaderOverrideDirectory(dir);
    }
    const platform::gfx::ShaderReloadResult res = platform::gfx::ReloadShaders();
    if (!res.ok)
    {
        return {false, res.error.empty() ? "shader reload failed" : res.error};
    }
    return {true, std::format("reloaded {} shader override(s) (gen {})", res.reloaded_count,
                              platform::gfx::ShaderReloadGeneration())};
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
    if constexpr (core::kPlatformAndroid)
    {
        (void)app;
        reason = "game module hot-reload is unavailable on Android";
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
    app.disk_worker.Flush();
    core::jobs::DrainSharedTaskPool();
    psx::DrainSPUWorker();
    app.logo_skip.BindMachine(nullptr);
    app.machine.reset();
    ResetSessionScripts(app);
    if (app.game != nullptr && app.game->dev_room.reset != nullptr)
    {
        app.game->dev_room.reset();
    }
    auto previous = app.game_module_slot->SwapActive(std::move(candidate));
    app.game = &app.game_module_slot->GameDescriptor();
    UpdateModuleInfoFromSlot(*app.game_module_slot);
    if (!CreateOrResetMachine(app, *app.active_disc, *app.active_video))
    {
        app.game_module_slot->Rollback(std::move(previous));
        app.game = &app.game_module_slot->GameDescriptor();
        UpdateModuleInfoFromSlot(*app.game_module_slot);
        if (CreateOrResetMachine(app, *app.active_disc, *app.active_video) && had_snapshot)
        {
            (void)app.machine->Restore(snapshot);
        }
        app.services.PublishToast("Game module reload failed; rolled back to previous build",
                                  "error");
        return {false, "failed to recreate machine after module swap; rolled back"};
    }
    if (had_snapshot && app.machine->Restore(snapshot) != psx::SnapshotError::Ok)
    {
        return {true, std::format("reloaded game module (gen {}); state reset",
                                  app.game_module_slot->Generation())};
    }
    return {true, std::format("reloaded game module (gen {})", app.game_module_slot->Generation())};
}

ui::OverlayConfig MakeOverlayConfig(Session& app, psx::IDiscSource& disc,
                                    platform::gfx::IHostVideo& video);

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
        app.services.PublishToast("UI module reload failed; rolled back to previous build",
                                  "error");
        return {false, "ui module failed to create overlay; rolled back"};
    }
    RestoreOverlayWithActiveModule(app, snapshot);
    app.event_bus.Publish(ModuleReloadedEvent{
        .module_name = "ui",
        .generation = app.ui_module_slot->Generation(),
    });
    return {true, std::format("reloaded ui module (gen {})", app.ui_module_slot->Generation())};
}

ReloadOutcome ReloadUIModuleTarget(Session& app)
{
    if constexpr (core::kPlatformAndroid)
    {
        (void)app;
        return {false, "ui module hot-reload is unavailable on Android"};
    }
    else
    {
        if (app.ui_module_slot == nullptr || !app.ui_module_slot->IsDynamic())
        {
            return {false, "ui module is statically linked"};
        }
        if (app.active_disc == nullptr || app.active_video == nullptr)
        {
            return {false, "active runtime session is unavailable"};
        }
        std::string reason;
        auto candidate = app.ui_module_slot->LoadReloadCandidate(reason);
        if (!candidate)
        {
            return {false, reason.empty() ? "failed to load ui module candidate" : reason};
        }
        return SwapAndBindUIModule(app, std::move(candidate));
    }
}

[[maybe_unused]] ReloadOutcome
SwapAndRegisterUpscalerModule(Session& app, std::unique_ptr<UpscalerModuleSlot::Loaded> candidate)
{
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
        app.event_bus.Publish(ModuleReloadedEvent{
            .module_name = "upscaler",
            .generation = app.upscaler_module_slot->Generation(),
        });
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
    if constexpr (core::kPlatformAndroid)
    {
        (void)app;
        return {false, "upscaler module hot-reload is unavailable on Android"};
    }
    else
    {
        if (app.upscaler_module_slot == nullptr || !app.upscaler_module_slot->IsDynamic())
        {
            return {false, "upscaler module is statically linked"};
        }
        std::string reason;
        auto candidate = app.upscaler_module_slot->LoadReloadCandidate(reason);
        if (!candidate)
        {
            return {false, reason.empty() ? "failed to load upscaler module candidate" : reason};
        }
        return SwapAndRegisterUpscalerModule(app, std::move(candidate));
    }
}

void RegisterHotReloadWatches(Session& app)
{
    constexpr std::uint32_t kFastDebounceMs = 150U;
    constexpr std::uint32_t kModuleDebounceMs = 400U;
    if (!app.options.mods_dir.empty())
    {
        (void)app.hot_reload.WatchDirectory(ReloadCategory::Mods, "mods", app.options.mods_dir,
                                            {".luau", ".lua", ".toml"}, true, kFastDebounceMs);
        (void)app.hot_reload.WatchDirectory(ReloadCategory::Textures, "overrides",
                                            app.options.mods_dir, {".toml", ".png"}, true,
                                            kFastDebounceMs);
    }
    const std::filesystem::path shader_dir = ResolveShaderOverrideDir(app);
    if (!shader_dir.empty())
    {
        platform::gfx::SetShaderOverrideDirectory(shader_dir);
        (void)app.hot_reload.WatchDirectory(ReloadCategory::Shaders, "shaders", shader_dir,
                                            {".spv", ".glsl"}, false, kFastDebounceMs);
    }
    if (!app.data_dir.empty())
    {
        (void)app.hot_reload.WatchDirectory(ReloadCategory::Locales, "locales",
                                            app.data_dir / "locales", {".toml"}, true,
                                            kFastDebounceMs);
    }
    if (app.game_module_slot != nullptr && !app.game_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload.WatchFile(ReloadCategory::GameModule, "game",
                                       app.game_module_slot->SourcePath(), kModuleDebounceMs);
    }
    if (app.ui_module_slot != nullptr && app.ui_module_slot->IsDynamic() &&
        !app.ui_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload.WatchFile(ReloadCategory::UIModule, "ui",
                                       app.ui_module_slot->SourcePath(), kModuleDebounceMs);
    }
    if (app.upscaler_module_slot != nullptr && app.upscaler_module_slot->IsDynamic() &&
        !app.upscaler_module_slot->SourcePath().empty())
    {
        (void)app.hot_reload.WatchFile(ReloadCategory::UpscalerModule, "upscaler",
                                       app.upscaler_module_slot->SourcePath(), kModuleDebounceMs);
    }
}

void SetupHotReload(Session& app)
{
    app.hot_reload.RegisterHandler(ReloadCategory::Mods,
                                   [&app]() { return ReloadModsTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::Locales,
                                   [&app]() { return ReloadLocalesTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::Textures,
                                   [&app]() { return ReloadTexturesTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::Shaders,
                                   [&app]() { return ReloadShadersTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::GameModule,
                                   [&app]() { return ReloadGameModuleTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::UIModule,
                                   [&app]() { return ReloadUIModuleTarget(app); });
    app.hot_reload.RegisterHandler(ReloadCategory::UpscalerModule,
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
    app.hot_reload.SetWatchingEnabled(watch_enabled);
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
        return FormatReloadAllResult(app.hot_reload.ReloadAll(now_ms));
    }
    const auto category = ParseReloadCategory(target);
    if (!category.has_value())
    {
        return {false, std::format("unknown reload target '{}'", target)};
    }
    const auto ev = app.hot_reload.Reload(*category, now_ms);
    return {ev.ok, ev.message};
}

std::string HandleDevWatchCommand(Session& app, std::string_view args)
{
    if (args == "on")
    {
        const auto status = app.hot_reload.Status();
        if (std::ranges::none_of(status, [](const auto& st) { return st.watched; }))
        {
            RegisterHotReloadWatches(app);
        }
        app.hot_reload.SetWatchingEnabled(true);
        return "hot-reload watching: ON";
    }
    if (args == "off")
    {
        app.hot_reload.SetWatchingEnabled(false);
        return "hot-reload watching: OFF";
    }
    std::string out = std::format("watch: {}", app.hot_reload.IsWatchingEnabled() ? "ON" : "OFF");
    for (const auto& st : app.hot_reload.Status())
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
    snap.watchers = app.hot_reload.Status();
    const auto recent = app.hot_reload.RecentEvents();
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
    config.updater.skip_version = [&app](std::string_view v) { app.updater.SkipVersion(v); };
    config.updater.poll = [&app]() { return app.updater.PollPrompt(); };
}

ui::OverlayConfig MakeOverlayConfig(Session& app, psx::IDiscSource& disc,
                                    platform::gfx::IHostVideo& video)
{
    app.active_disc = &disc;
    app.active_video = &video;
    SetupHotReload(app);
    ui::OverlayConfig config{
        .host = {
            .game = app.game,
            .machine = app.machine.get(),
            .disc = &disc,
            .settings = &app.settings,
            .cheats = &app.cheats,
            .metrics = [&app]() -> MetricsTracker* { return app.hud.Metrics(); },
            .input = &app.input,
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
    if (!app.asset_cache || !app.asset_vfs ||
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
    app.input.SetWorker(&app.disk_worker);
    app.input.Install(app.settings_file);
    if (app.options.vanilla)
    {
        auto bindings = app.input.CurrentBindings();
        bindings.pad[static_cast<std::size_t>(InputAction::FastForwardHold)].clear();
        app.input.ApplyBindings(bindings);
    }
    if (!app.options.offscreen && !app.options.mute_audio)
    {
        if (app.live_audio.Open())
        {
            app.services.audio = &app.live_audio;
        }
        else
        {
            core::Log::Warn("audio",
                            "audio backend failed to open; falling back to NullAudioOutput");
            (void)app.null_audio.Open();
            app.services.audio = &app.null_audio;
            app.services.PublishToast("Audio device unavailable; continuing muted", "error");
        }
    }
    else
    {
        (void)app.null_audio.Open();
        app.services.audio = &app.null_audio;
    }
    // The overlay draws only through SDL_GPU; installed without it, it would take input unseen.
    if (!platform::UsesSdlRendererFallback())
    {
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
    if constexpr (!runtime::kSaveStatesEnabled)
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
    if constexpr (!runtime::kSaveStatesEnabled)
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
    platform::gfx::SetSceneLighting(
        state.radiance_cascades, state.soft_shadows,
        {
            .light_intensity = state.light_intensity,
            .light_reach = state.light_reach,
            .shadow_strength = state.shadow_strength,
            .ambient_occlusion = state.ambient_occlusion,
            .rim_lighting = state.rim_lighting,
            .radiance_all_lighting = state.radiance_all_lighting,
            .contact_shadows = state.contact_shadows,
            .pbr_micro_relief = state.pbr_micro_relief,
            .spell_impact_fx = state.spell_impact_fx,
            .pbr_shading = state.pbr_shading,
            .battle_modern_fx = state.battle_modern_fx,
            .experimental_pbr_mode = state.experimental_pbr_mode,
            .experimental_shadow_mode = state.experimental_shadow_mode,
            .experimental_spell_aura_mode = state.experimental_spell_aura_mode,
        });
}

void ApplyVideoFilters(const VideoFilterState& state)
{
    platform::gfx::SetTextureFilter(state.texture_filter);
    platform::gfx::SetPixelArtSmoothing(state.pixel_art_smoothing);
    platform::gfx::SetTexturePolicy(state.texture_policy);
    platform::gfx::SetOutputFilter(state.output_filter);
    platform::gfx::SetPostAaMode(state.post_aa_mode);
    platform::gfx::SetDisplayEffect(state.display_effect);
    ApplySceneLightingFilters(state);
    platform::gfx::SetFieldEffects({
        .ambient_particles = state.ambient_particles,
        .water_effects = state.water_effects,
        .day_night_cycle = state.day_night_cycle,
        .weather = state.weather,
        .color_grade = state.color_grade,
        .scene_detail = state.scene_detail,
        .depth_fog = state.depth_fog,
        .surface_sheen = state.surface_sheen,
        .spell_particles = state.spell_particles,
        .combat_particles = state.combat_particles,
        .status_aura_fx = state.status_aura_fx,
    });
    platform::gfx::SetPostEffects({
        .bloom = state.bloom,
        .depth_of_field = state.depth_of_field,
        .cas_sharpness = state.cas_sharpness,
    });
    platform::gfx::SetPresentLinearFilter(state.linear_filter);
    platform::gfx::SetAntiAliasMode(state.aa_mode);
    platform::gfx::SetDitherMode(state.dither_mode);
    platform::gfx::SetColor24Bit(state.color_24bit);
    platform::gfx::SetChromaSmoothing(state.chroma_smooth);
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
    ConfigureBuiltinAreaAtmospheres(app.options.vanilla, app.settings.area_atmospheres);
    app.widescreen.BindApply(+[](int aspect_mode, int extra_cols)
                             {
                                 platform::gfx::SetAspectMode(aspect_mode);
                                 platform::gfx::SetWidescreenMode(
                                     extra_cols,
                                     extra_cols == WidescreenController::kExtraColsAuto);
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
    app.feedback_sink.BindInput(&app.input);
    const bool feedback_allowed = enabled && Windowed(app.options) &&
                                  app.options.input_script.empty() && app.options.soak_seed == 0;
    app.feedback.Bind(
        &app.feedback_sink, feedback_allowed ? app.game->gameplay.set_feedback_enabled : nullptr,
        feedback_allowed ? app.game->gameplay.poll_feedback : nullptr,
        feedback_allowed ? app.game->gameplay.reset_feedback : nullptr, &platform::IsWindowFocused);
    app.feedback.SetAllowed(feedback_allowed);
    BindVideoAudioFeatureCallbacks(app);
    if (app.game != nullptr)
    {
        app.battle_ff.ConfigurePrefixes(app.game->battle_image_prefix, app.game->boss_image_prefix);
        if constexpr (runtime::kSaveStatesEnabled)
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
    if constexpr (!runtime::kSaveStatesEnabled)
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
    const bool suspend = runtime::kSaveStatesEnabled && app.options.load_snapshot.empty();
    const auto path = ResolveInitialSnapshotPath(app, suspend);
    if (!path)
    {
        return true;
    }
    if (auto bytes = core::ReadFileBytes(*path))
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

} // namespace

bool AsyncCardStore::Write(int port, std::span<const std::uint8_t> data)
{
    if (!m_disk.Active())
    {
        return true;
    }
    if (m_worker != nullptr)
    {
        const std::filesystem::path target = m_disk.CardPath(port);
        std::promise<bool> committed;
        std::future<bool> result = committed.get_future();
        const bool queued = m_worker->EnqueueTask(
            [&committed, &target, data]
            {
                std::string error;
                const bool written = core::WriteFileAtomic(target, data, &error);
                if (!written)
                {
                    core::Log::Warn("memcard", "{}", error);
                }
                committed.set_value(written);
            });
        return queued && result.get();
    }
    return m_disk.Write(port, data);
}

void DigestLogSystem::Enable()
{
    if (m_path.empty())
    {
        return;
    }
    if (!m_logger)
    {
        m_logger = std::make_unique<DigestLogger>();
    }
    if (!m_logger->IsOpen() && !m_logger->Open(m_path))
    {
        m_logger.reset();
    }
}

void DigestLogSystem::Disable()
{
    if (m_logger)
    {
        m_logger->Close();
        m_logger.reset();
    }
}

bool Windowed(const Options& options)
{
    if (options.headless || !options.dump_at.empty() || options.load_only || options.list_missing)
    {
        return false;
    }
    if (options.offscreen)
    {
        return true;
    }
    return options.soak_seed == 0 && options.input_script.empty();
}

bool LoadInputScript(Session& app)
{
    if (app.options.input_script.empty())
    {
        return true;
    }
    const auto bytes = core::ReadFileBytes(app.options.input_script);
    if (!bytes)
    {
        core::Log::Error("input", R"(cannot read the input script "{}")",
                         app.options.input_script.string());
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    InputScript script;
    std::string bad_word;
    if (!ParseInputScript(text, script, bad_word))
    {
        core::Log::Error("input", R"("{}": {})", app.options.input_script.string(), bad_word);
        return false;
    }
    app.script = std::move(script);
    return true;
}

static void ConfigureBootLockAndSafeMode(Session& app, const std::filesystem::path& exe_dir,
                                         const std::filesystem::path& settings_dir)
{
    const std::filesystem::path lock_dir = settings_dir.empty() ? exe_dir : settings_dir;
    app.boot.boot_lock_path = lock_dir / "boot.lock";
    std::error_code lock_ec;
    const bool track_boot_lock = !app.options.vanilla && Windowed(app.options) &&
                                 !app.options.offscreen && !lock_dir.empty();
    const bool stale_boot_lock =
        track_boot_lock && std::filesystem::exists(app.boot.boot_lock_path, lock_ec);
    app.boot.safe_mode = app.options.safe_mode || stale_boot_lock;
    if (app.boot.safe_mode)
    {
        if (stale_boot_lock && !app.options.safe_mode)
        {
            core::Log::Warn("game",
                            "previous startup did not complete cleanly ({}); entering safe mode "
                            "without modifying saved config",
                            app.boot.boot_lock_path.string());
        }
        else
        {
            core::Log::Warn("game",
                            "safe mode enabled; using conservative renderer defaults without "
                            "modifying saved config");
        }
        app.settings.present_shader = static_cast<int>(platform::gfx::OutputFilter::Bilinear);
        app.settings.post_aa_mode = static_cast<int>(platform::gfx::PostAaMode::None);
        app.settings.aa_mode = static_cast<int>(platform::gfx::AntiAliasMode::Off);
        app.settings.bloom = 0;
        app.settings.depth_of_field = 0;
        app.settings.texture_scale = static_cast<int>(platform::gfx::TextureScale::Off);
        app.settings.internal_res = kInternalRes1x;
        app.settings.display_effect = static_cast<int>(platform::gfx::DisplayEffect::None);
    }
    if (track_boot_lock)
    {
        std::error_code write_ec;
        std::filesystem::create_directories(lock_dir, write_ec);
        constexpr std::string_view kBootLockPayload = "boot\n";
        (void)core::WriteFileAtomic(
            app.boot.boot_lock_path,
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(kBootLockPayload.data()),
                kBootLockPayload.size()));
    }
}

static void LoadLaunchSettings(Session& app, const runtime::Game& game,
                               const std::filesystem::path& exe_dir,
                               const std::filesystem::path& settings_dir)
{
    const std::filesystem::path settings_path =
        ResolveConfigPath(app.options, settings_dir, game.config_name);
    std::error_code cfg_ec;
    const bool config_exists =
        !settings_path.empty() && std::filesystem::exists(settings_path, cfg_ec);
    app.boot.first_run_defaults = !app.options.vanilla && !config_exists;
    app.settings =
        app.options.vanilla ? VanillaSettings() : ReadLaunchSettings(app.options, settings_path);
    if (app.boot.first_run_defaults)
    {
        const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
        ApplyHardwareDefaultSettings(app.settings, {.logical_cpus = hw.logical_cpus,
                                                    .system_ram_mib = hw.system_ram_mib,
                                                    .software_renderer = false,
                                                    .steam_deck = hw.steam_deck});
    }
    app.launch_overrides.file = app.settings;
    std::string override_err;
    const bool overrides_ok = ApplyCliSettingOverrides(app.options, app.settings, &override_err);
    if (!app.script.replay_rules.empty())
    {
        ReplayHeader header;
        if (ParseReplayHeader(app.script.replay_rules, header))
        {
            ApplyReplayHeader(header, app.options, app.settings);
        }
    }
    ConfigureBootLockAndSafeMode(app, exe_dir, settings_dir);
    app.launch_overrides.launch = app.settings;
    ConfigureLogging(app, exe_dir, settings_dir);
    if (!app.script.replay_rules.empty())
    {
        core::Log::Info("input", "applied self-contained replay header rules");
    }

    if (!overrides_ok)
    {
        core::Log::Warn("settings", "{}", override_err);
    }
    app.settings_file = WritableSettingsFile(app.options, game, settings_path,
                                             settings_dir.empty() ? exe_dir : settings_dir);
}

void MountSessionVFS(Session& app, const std::filesystem::path& exe_dir, const runtime::Game& game,
                     std::unique_ptr<psx::IDiscSource>& disc)
{
    if (app.options.vanilla)
    {
        return;
    }
    const auto android_ctx = platform::GetAndroidPlatformContext();
    AssetSource::SetAndroidInitContext(
        {.jni_env = android_ctx.jni_env, .activity = android_ctx.activity});

    auto vfs = std::make_shared<AssetSource>();
    bool packs_mounted_from_set = false;
#ifdef ENHANCED_PK4
    if (app.options.pack_files && !app.options.pack_files->Archives().empty())
    {
        std::string error;
        if (vfs->MountPackSet(app.options.pack_files, MountPriority::Prepend, &error))
        {
            packs_mounted_from_set = true;
        }
        else
        {
            core::Log::Warn("vfs", "cannot mount pack set: {}", error);
        }
    }
#endif
    std::vector<std::filesystem::path> packs = SessionMediaPacks(app);
    if (!packs_mounted_from_set)
    {
        packs.insert(packs.end(), app.options.packs.begin(), app.options.packs.end());
    }
    // Explicit overrides have first claim on the bounded search path, last pack first.
    std::ranges::reverse(packs);
    for (const auto& path : packs)
    {
        std::string error;
        if (!vfs->Mount(path, MountPriority::Append, &error))
        {
            core::Log::Warn("vfs", "cannot mount {}: {}", path.string(), error);
        }
    }
    (void)vfs->MountLanguages(exe_dir / "languages");
    if (vfs->MountCount() > 0U)
    {
        const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
        if (perf.asset_cache)
        {
            const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
            core::SetSystemRamMiB(hw.system_ram_mib);
            app.asset_cache = std::make_shared<BoundedByteLruCache>(
                AssetCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
            vfs->SetCache(app.asset_cache);
        }
        app.asset_vfs = vfs;
        disc = WrapDiscWithEmiOverrides(std::move(disc), game, std::move(vfs), app.options.vanilla);
    }
}

void StartSessionAchievements(Session& app, psx::IDiscSource& disc, const runtime::Game& game)
{
    app.achievements.Configure(BuildAchievementsConfig(app));
#ifdef BOF3_HAS_HTTP
    app.achievements.SetHTTPPost(
        [](const runtime::Request& req) -> runtime::Response
        {
            const auto res =
                platform::net::HTTPPost(req.url, req.post_data, req.content_type, req.user_agent);
            return {.status = res.status, .body = res.body};
        });
#endif
    SetLiveMemoryView(&LiveMemoryView());
    app.achievements.Start(disc, game.read_area);
}

std::unique_ptr<psx::IDiscSource>
PromptForDiscIfNeeded(Session& app, const runtime::Game& game, const std::string& problem,
                      std::optional<std::filesystem::path>& picked)
{
    if (!app.options.disc.empty() || !Windowed(app.options))
    {
        return nullptr;
    }
    const ui::UIModuleDescriptor* ui = app.overlay.Descriptor();
    if (ui == nullptr || ui->ask_for_disc == nullptr)
    {
        return nullptr;
    }
    std::unique_ptr<psx::IDiscSource> disc;
    ui->ask_for_disc(
        game, problem,
        [&](const std::filesystem::path& path)
        {
            std::string why;
            disc = OpenChosen(path, game, ui, why);
            if (disc)
            {
                picked = path;
            }
            return why;
        },
        app.settings_file, &app.settings);
    return disc;
}

std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app, const std::filesystem::path& settings_dir)
{
    const runtime::Game& game = *app.game;
    const std::filesystem::path exe_dir = ExecutableDir();
    LoadLaunchSettings(app, game, exe_dir, settings_dir);
    std::string problem;
    auto disc = LocateVerifiedDisc(app, exe_dir, settings_dir, game, problem);
    std::optional<std::filesystem::path> picked;
    if (!disc)
    {
        disc = PromptForDiscIfNeeded(app, game, problem, picked);
    }
    if (!disc)
    {
        return nullptr;
    }
    if (picked && SaveDiscSetting(app.settings_file, *picked))
    {
        core::Log::Info("settings", R"(remembered the disc "{}" in "{}")", picked->string(),
                        app.settings_file.string());
    }
    if (!MountSessionModAssets(app, disc))
    {
        return nullptr;
    }
    app.disc_sha256 = ComputeDiscIdentitySHA256(*disc, game.boot_exe);
    StartSessionAchievements(app, *disc, game);
    core::Log::Info("disc", "{} (serial {})", disc->Describe(), game.serial);
    return disc;
}

std::string DetectCrashSourceKind(const psx::IDiscSource& disc,
                                  const std::filesystem::path& disc_path)
{
    const std::filesystem::path& cue = disc.Cue();
    std::error_code ec;
    if (!cue.empty() && std::filesystem::is_directory(cue, ec))
    {
        return "mixed";
    }
    if (cue.empty())
    {
        return !disc_path.empty() && std::filesystem::is_directory(disc_path, ec) ? "dir"
                                                                                  : "unknown";
    }
    const std::string ext = core::LowerAscii(cue.extension().string());
    if (ext == ".cue")
    {
        return "cue";
    }
    if (ext == ".bin" || ext == ".iso")
    {
        return "bin";
    }
    return "unknown";
}

bool PrepareFeatures(Session& app, const psx::IDiscSource& disc)
{
    const auto rules = RecordingRules(app);
    if (!app.script.replay_rules.empty() && app.script.replay_rules != rules)
    {
        core::Log::Error("input", "recording needs [{}], current session has [{}]",
                         app.script.replay_rules, rules);
        return false;
    }
    if (!RegisterGameplayFeatures(app) || !RegisterDisplayAndToolFeatures(app))
    {
        return false;
    }
    std::filesystem::path backup_path;
    app.crash_backup.Configure(ResolveBackupDir(app));
    backup_path = app.crash_backup.BackupPath();
    const std::filesystem::path disc_path = !disc.Cue().empty() ? disc.Cue() : app.options.disc;
    const std::string source_kind = DetectCrashSourceKind(disc, disc_path);
    app.flight.Configure(CrashReporterConfig{
        .crash_root = ResolveCrashRoot(app),
        .executable = app.executable,
        .disc = disc_path,
        .data_dir = app.data_dir,
        .record_input_out = app.options.record_input,
        .replay_rules = rules,
        .backup_state_path = backup_path,
        .image_id = runtime::Machine::ResidentImageID(),
        .source_kind = source_kind,
        .asset_fingerprint = source_kind == "mixed" ? "unknown" : "",
        .hang_timeout_seconds = app.options.hang_timeout,
        .install_handlers = true,
        // Periodic flight snapshots call SubmitCmdAndWait + 1 MB VRAM readback on the main
        // thread every 5s; gate them on developer mode so normal gameplay stays hitch-free.
        .capture_snapshots = !app.options.vanilla && app.settings.developer_mode,
        .on_hang_exit = &FinishOnHang,
        .on_hang_exit_user = &app.observer,
    });
    return app.features.Start(app.flight);
}

std::uint32_t InteractiveLaunchRngSeed() noexcept
{
    static std::uint64_t s_launch_counter = 0U;
    constexpr std::uint64_t kSplitMixGamma = 0x9E3779B97F4A7C15ULL;
    constexpr std::uint64_t kMulA = 0xBF58476D1CE4E5B9ULL;
    constexpr std::uint64_t kMulB = 0x94D049BB133111EBULL;
    constexpr unsigned kShiftA = 30U;
    constexpr unsigned kShiftB = 27U;
    constexpr unsigned kShiftC = 31U;
    constexpr unsigned kHighShift = 32U;
    const auto wall =
        static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    const auto mono =
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    std::uint64_t z = wall ^ (mono * kSplitMixGamma) ^ (++s_launch_counter);
    z = (z ^ (z >> kShiftA)) * kMulA;
    z = (z ^ (z >> kShiftB)) * kMulB;
    z ^= z >> kShiftC;
    const auto seed = static_cast<std::uint32_t>(z ^ (z >> kHighShift));
    return seed != 0U ? seed : 1U;
}

void SeedInteractiveSessionRng(const Session& app) noexcept
{
    if (!app.machine || PerfRuntimePolicy::IsDeterministicMode(app.options) ||
        !app.options.sim_setup.empty() || app.options.victory_seed != 0U ||
        SessionAssistsLocked(app))
    {
        return;
    }
    app.machine->SeedRng(InteractiveLaunchRngSeed());
}

bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc, platform::gfx::IHostVideo& video)
{
    app.logo_skip.BindMachine(nullptr);
    app.machine.reset();
    s_logged_rng = {};
    if (app.game->gameplay.reset != nullptr)
    {
        app.game->gameplay.reset();
    }
    if (app.game->dev_room.reset != nullptr)
    {
        app.game->dev_room.reset();
    }
    if (app.game->dev_room.set_enabled != nullptr)
    {
        app.game->dev_room.set_enabled(app.settings.developer_mode && !SessionAssistsLocked(app));
    }
    app.machine = runtime::Machine::Create(disc, *app.game, video);
    if (!app.machine)
    {
        return false;
    }
    ApplySessionRules(app);
    SeedInteractiveSessionRng(app);
    app.machine->SetOnImagesChanged(&OnSessionImagesChanged, &app);
    OnSessionImagesChanged(app.machine->Images(), &app);
    app.logo_skip.BindMachine(app.machine.get());
    if (app.async_card_store.Active())
    {
        app.disk_worker.Flush();
        app.async_card_store.SetCardName(0, app.settings.memcard_slot1);
        app.async_card_store.SetCardName(1, app.settings.memcard_slot2);
        psx::SetMemCardStore(&app.async_card_store);
    }
    else
    {
        psx::ConfigureMemCards(app.save_dir);
    }
    app.vsyncs = 0;
    app.frame = 0;
    app.next_flight_snapshot_frame = 1;
    return true;
}

void ReportMissingBodies(const runtime::OverlayRegistry& overlays, bool list)
{
    const auto missing = overlays.MissingBodies();
    if (missing.empty())
    {
        return;
    }
    std::size_t total = 0;
    for (const runtime::ProgramImage& image : overlays.All())
    {
        total += image.functions.size();
    }
    core::Log::Print(list ? core::Log::Level::Info : core::Log::Level::Debug, "game",
                     "{} of {} game functions have no native body yet; --list-missing names them",
                     missing.size(), total);
    if (list)
    {
        for (const runtime::ImageFunction* f : missing)
        {
            core::Log::Info("game", "no native body for \"{}\" at 0x{:08X}", f->name, f->address);
        }
    }
}

// The machine was created before platform init chose the software renderer.
static bool AdoptHostRenderer(Session& app, psx::IDiscSource& disc)
{
    if (!platform::UsesSdlRendererFallback())
    {
        return true;
    }
    if (app.boot.first_run_defaults && !app.options.vanilla)
    {
        const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
        ApplyHardwareDefaultSettings(app.settings, {.logical_cpus = hw.logical_cpus,
                                                    .system_ram_mib = hw.system_ram_mib,
                                                    .software_renderer = true,
                                                    .steam_deck = hw.steam_deck});
        (void)ApplyCliSettingOverrides(app.options, app.settings);
        app.launch_overrides.launch = app.settings;
    }
    if (!CreateOrResetMachine(app, disc, platform::gfx::HostVideo()))
    {
        return false;
    }
    if constexpr (core::kPlatformMobile)
    {
        if (platform::ActiveRenderer() == platform::ActiveRendererBackend::HardwareGLES)
        {
            const std::string_view backend = platform::ActiveRendererName();
            platform::ShowHostInfoDialog(
                "OpenGL ES compatibility mode",
                std::format("Running with hardware {} presentation because Vulkan is unavailable "
                            "or OpenGL ES was selected. Gameplay runs on the GPU, while "
                            "Vulkan-only features (overlay menu, widescreen, upscaling, shaders, "
                            "and motion smoothing) are disabled.",
                            backend.empty() ? "OpenGL ES" : backend));
            return true;
        }
    }
    platform::ShowHostWarningDialog(
        "Software rendering",
        "Vulkan is unavailable, or software rendering was selected "
        "(--renderer=software / BOF3_RENDERER=software). The settings menu and overlay, "
        "widescreen, upscaling, video filters and frame interpolation are unavailable. Saved "
        "gameplay settings and cheats stay active but cannot be changed. For the original rules, "
        "start with --vanilla; it uses no save folder unless BOF3_SAVE_DIR is set.");
    return true;
}

static bool PrepareHost(Session& app, psx::IDiscSource& disc)
{
    if (!platform::InitHostPlatform() || !AdoptHostRenderer(app, disc))
    {
        return false;
    }
    return InstallSessionMedia(app);
}

#ifdef BOF3_HAS_UPDATER
std::vector<std::filesystem::path> PendingUpdateSearchRoots(const Session& app)
{
    std::vector<std::filesystem::path> roots;
    if (!app.data_dir.empty())
    {
        roots.push_back(app.data_dir);
    }
    const std::filesystem::path settings_dir = SettingsDir(app.game->config_name);
    if (!settings_dir.empty() && settings_dir != app.data_dir)
    {
        roots.push_back(settings_dir);
    }
    return roots;
}

bool TryApplyPendingFromRoot(Session& app, const std::filesystem::path& install_dir,
                             const std::filesystem::path& data_root)
{
    const std::filesystem::path helper = SelectUpdateHelperExecutable(install_dir, app.executable);
    const runtime::PendingScheduleFn schedule_fn =
        [&app, &install_dir, &data_root, &helper](const runtime::PendingUpdateManifest& manifest,
                                                  std::string& error_out)
    {
        return platform::ScheduleSelfUpdate(install_dir, manifest.staging_dir, manifest.backup_dir,
                                            app.executable, helper, {}, data_root, app.launch_args,
                                            &error_out);
    };
    const runtime::PendingApplyResult result =
        runtime::ApplyPendingUpdateIfPresent(data_root, install_dir, schedule_fn);
    if (result.status == runtime::PendingApplyStatus::None)
    {
        return false;
    }
    if (result.status == runtime::PendingApplyStatus::Scheduled)
    {
        core::Log::Info("updater", "{}", result.message);
        app.update_relaunch_pending = true;
        return true;
    }
    if (result.status == runtime::PendingApplyStatus::Applied)
    {
        core::Log::Info("updater", "{}", result.message);
        std::string launch_err;
        if (core::LaunchProcessDetached(app.executable, app.launch_args, &launch_err))
        {
            app.update_relaunch_pending = true;
        }
        else
        {
            core::Log::Warn("updater", "Failed to relaunch after update: {}", launch_err);
        }
        return true;
    }
    core::Log::Warn("updater", "{}", result.message);
    return true;
}
#endif

void ApplyPendingUpdateBootstrap(Session& app)
{
#ifdef BOF3_HAS_UPDATER
    if (app.options.headless || app.options.offscreen || app.game == nullptr)
    {
        return;
    }
    const std::filesystem::path install_dir = ExecutableDir();
    if (install_dir.empty())
    {
        return;
    }
    for (const std::filesystem::path& data_root : PendingUpdateSearchRoots(app))
    {
        if (TryApplyPendingFromRoot(app, install_dir, data_root))
        {
            return;
        }
    }
#else
    (void)app;
#endif
}

void ConfigurePreHostRuntime(Session& app)
{
    const std::filesystem::path install_dir = ExecutableDir();
    (void)runtime::data::LoadEncounterTierOverrides(install_dir);
    (void)runtime::data::LoadMechanicCatalogOverrides(install_dir);
    platform::gfx::RegisterPostFilters();
    platform::gfx::RegisterTextureUpscaler();
    ApplyRuntimeCliHints(app);
    app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    platform::SetHeadlessMode(!Windowed(app.options));
    if (const auto* ui = app.overlay.Descriptor();
        ui != nullptr && ui->apply_runtime_settings != nullptr)
    {
        ui->apply_runtime_settings(app.settings, Windowed(app.options) ? &app.Audio() : nullptr);
    }
    SyncEffectiveMotion(app);
    app.Audio().SetOutputMuted(app.options.headless || app.options.offscreen ||
                               app.settings.mute_output);
    platform::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty())
    {
        platform::gfx::SetVsyncMode(platform::gfx::kVsyncLimitless);
    }
}

void ConfigurePostHostPerformance(Session& app)
{
    psx::SetFastCdLoad(EffectiveFastCdLoad(app.options, app.settings));
    const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
    psx::SetAssetCacheEnabled(perf.asset_cache);
    psx::SetDeterministicMode(PerfRuntimePolicy::IsDeterministicMode(app.options));
    const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
    core::SetSystemRamMiB(hw.system_ram_mib);
    platform::gfx::SetTextureScaleCacheBudgetBytes(
        RecommendedTextureScaleCacheBudgetBytes(hw.system_ram_mib));
    platform::gfx::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    UpdateFlightRuntimeSettings(app);
}

void BindSessionServices(Session& app)
{
    const bool headless = !Windowed(app.options);
    app.window_host = platform::CreateWindowHost({.headless = headless});
    app.input_backend = platform::CreateInputBackend({.headless = headless});
    app.services.window = app.window_host.get();
    app.services.video = &platform::gfx::HostVideo();
    app.services.input = app.input_backend.get();
    app.services.jobs = &core::jobs::SharedTaskPool();
    app.services.disk = &app.disk_worker;
}

bool PrepareToRun(Session& app, psx::IDiscSource& disc)
{
    ApplyPendingUpdateBootstrap(app);
    if (app.update_relaunch_pending)
    {
        return true;
    }
    ConfigurePreHostRuntime(app);
    if (!PrepareHost(app, disc) || !EnableRunFeatures(app))
    {
        return false;
    }
    BindSessionServices(app);
    if (Windowed(app.options))
    {
        InstallWindowedServices(app, disc, platform::gfx::HostVideo());
        SyncEffectiveMotion(app);
    }
    if (!OpenTelemetryOutputs(app) || !app.services.InitAll())
    {
        return false;
    }
    BeginCrashBackupSession(app);
    ConfigurePostHostPerformance(app);
    return true;
}

bool PrepareInitialSimOptions(Session& app)
{
    if (!PrepareInitialSnapshot(app))
    {
        return false;
    }
    if (app.options.sim_setup.empty())
    {
        return true;
    }
    if (app.game->sim_setup == nullptr)
    {
        core::Log::Error("sim", "simulation harness is disabled in this build");
        return false;
    }
    std::string sim_err;
    if (!app.game->sim_setup->Load(app.options.sim_setup, sim_err))
    {
        core::Log::Error("sim", "cannot read \"{}\": {}", app.options.sim_setup.string(), sim_err);
        return false;
    }
    app.sim_setup_pending = app.game->sim_setup->Active();
    return true;
}

std::string SetupFailureMessage(std::string_view command)
{
    const std::string_view init_err = platform::LastHostInitError();
    if (!init_err.empty())
    {
        return std::string(init_err);
    }
    return std::format("The game could not set up its window or sound. Close other programs that "
                       "use them and start {} again.",
                       command);
}

void FatalSessionError(const Session& app, std::string_view sentence)
{
    core::Log::Error("game", "{}", sentence);
    if (Windowed(app.options))
    {
        if (const auto* ui = app.overlay.Descriptor(); ui != nullptr && ui->show_fatal != nullptr)
        {
            ui->show_fatal(*app.game, sentence);
        }
    }
}

bool OpenCardSave(Session& app)
{
    if (SessionAssistsLocked(app) || !app.machine || !app.machine->CanSnapshot() ||
        !app.game->open_card_save || !app.game->open_card_save())
    {
        return false;
    }
    if (auto* reporter = app.flight.Reporter())
    {
        reporter->RecordCardSave(app.machine->VSync());
    }
    return true;
}

void FailCrashBackupRestore(Session& app, std::string_view reason, bool restart_required)
{
    app.boot.snapshot_mode = StartSnapshotMode::None;
    app.options.load_snapshot.clear();
    app.start_snapshot.reset();
    std::filesystem::path kept;
    kept = app.crash_backup.SetAsideFailedBackup();
    app.crash_backup.ResolvePendingRecovery();
    if (restart_required)
    {
        app.boot.suspend_state = SuspendState::RestoreFailed;
    }
    core::Log::Warn("state", R"(crash backup not restored: {}; {})", reason,
                    kept.empty() ? std::string("left in place, backups paused this session")
                                 : std::format(R"(kept as "{}")", kept.string()));
    const std::string message =
        restart_required ? "Couldn't resume from the automatic backup. Please restart the game."
                         : "Couldn't resume from the automatic backup. Starting fresh.";
    HoldHangWatch(app, true);
    platform::ShowHostWarningDialog("Recover Session", message);
    HoldHangWatch(app, false);
}

void UpdateFlightRuntimeSettings(Session& app) noexcept
{
    CrashReporter* reporter = app.flight.Reporter();
    if (reporter == nullptr)
    {
        return;
    }
    const CheatSettings cheats = app.cheats.Settings();
    runtime::RngMode rng_mode = runtime::RngMode::Original;
    if (!app.options.vanilla)
    {
        rng_mode = app.machine ? app.machine->GetRngMode() : app.settings.rng_mode;
    }
    reporter->SetRuntimeSettings(CrashRuntimeSettings{
        .internal_res = platform::gfx::GetInternalResolution(),
        .fast_cd_load = psx::IsFastCdLoadEnabled(),
        .vanilla = app.options.vanilla,
        .unthrottled = app.options.unthrottled,
        .fast_forward_active = app.overlay.FastForwardSteps() > 1U,
        .fast_forward_uncapped = app.overlay.IsUncappedFastForward(),
        .fast_forward_speed = app.settings.fast_forward_speed,
        .cheat_no_encounters = cheats.no_random_encounters,
        .cheat_fast_run = cheats.fast_run,
        .cheat_leveling_speed = cheats.leveling_speed,
        .cheat_zenny_mult = cheats.zenny_multiplier,
        .cheat_drop_mult = cheats.drop_rate_multiplier,
        .cheat_item_mult = cheats.item_multiplier,
        .rng_mode = static_cast<int>(rng_mode),
    });
}

bool SessionAssistsLocked(const Session& app) noexcept
{
    return app.options.vanilla || app.achievements.Hardcore();
}

void SyncSessionAssistPolicy(Session& app)
{
    const bool hardcore = app.achievements.Hardcore();
    if (hardcore == app.ra_hardcore_enforced)
    {
        return;
    }
    app.ra_hardcore_enforced = hardcore;
    SetModsHardcore(app, hardcore);
    OnOverlaySettingsChanged(app);
    if (hardcore)
    {
        app.cheats.Disable();
        app.rewind.Disable();
        app.fast_forward.Disable();
        app.battle_ff.Disable();
        app.fast_story.Disable();
        if (app.game != nullptr && app.game->dev_room.set_enabled != nullptr)
        {
            app.game->dev_room.set_enabled(false);
        }
    }
}

} // namespace runtime
