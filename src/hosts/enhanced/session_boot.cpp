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
#include "engine/core/math/math.h"
#include "engine/core/math/rng.h"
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
  #include "engine/assets/http_vfs_backend.h"
  #include "engine/console/cdrom/http_disc_source.h"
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

Session::Session() noexcept
{
    active_audio = &live_audio;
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

} // namespace

void SyncEffectiveMotion(const Session& app) noexcept
{
    const bool blocked = app.options.vanilla || app.achievements.Hardcore();
    const int mode = blocked ? 0 : app.settings.motion_interpolation;
    psx::SetPrecision(app.settings.precise_geometry, mode > 0);
    platform::gfx::SetMotionInterpolationMode(mode);
}

namespace
{
// A replay has no window service to register shader watches. Only an explicit
// override may replace the packaged shaders there, regardless of the save path.
std::filesystem::path ResolveShaderOverrideDir(const Session& app)
{
    if (SessionAssistsLocked(app))
    {
        return {};
    }
    if (!app.options.shader_dir.empty())
    {
        return app.options.shader_dir;
    }
    if (const char* env_dir = core::os::GetEnv("BOF3_SHADER_DIR");
        env_dir != nullptr && env_dir[0] != '\0')
    {
        return {env_dir};
    }
    if (Windowed(app.options) && !app.data_dir.empty())
    {
        return app.data_dir / "shaders";
    }
    return {};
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
    if (!app.options.disc_url.empty())
    {
#ifdef BOF3_HAS_HTTP
        auto remote =
            runtime::OpenHttpDiscSource(app.options.disc_url, platform::net::DefaultTransport());
        problem = remote ? VerifyDiscOrSentence(**remote, game, app.overlay.Descriptor())
                         : remote.error();
        if (problem.empty())
        {
            return std::move(*remote);
        }
#else
        problem = "HTTP streaming unavailable in this build";
#endif
        core::Log::Error("disc", "--disc-url failed: {}", problem);
        if (app.options.disc.empty())
        {
            return nullptr;
        }
        core::Log::Warn("disc", "Falling back to --disc");
    }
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
    platform::SetPreferredRenderer(app.options.renderer.empty()
                                       ? std::nullopt
                                       : platform::ParseRendererMode(app.options.renderer));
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

} // namespace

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

namespace
{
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
        {"enemy_action_tickets", &CheatSettings::enemy_action_tickets},
        {"enemy_ticket_attackers", &CheatSettings::enemy_ticket_attackers},
        {"enemy_ticket_aoe", &CheatSettings::enemy_ticket_aoe},
        {"enemy_ticket_support", &CheatSettings::enemy_ticket_support},
        {"enemy_ticket_defend", &CheatSettings::enemy_ticket_defend},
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

} // namespace

SaveStateEnvelope BuildCurrentSaveEnvelope(const Session& app)
{
    SaveStateEnvelope env{
        .disc_sha256 = app.disc_sha256,
        .toggles_digest = ComputeTogglesDigest(SimulationRules(app)),
    };
    AppendModSaveEnvelope(app, env);
    return env;
}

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
                const bool written = core::fs::WriteFileAtomic(target, data, &error);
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
    const auto bytes = core::fs::ReadFileBytes(app.options.input_script);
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
        app.settings.texture_policy = kDefaultTexturePolicy;
        app.settings.dither_mode = static_cast<int>(platform::gfx::DitherMode::Off);
        app.settings.battle_occlusion_reveal =
            static_cast<int>(platform::gfx::BattleOcclusionMode::Off);
        app.settings.motion_interpolation =
            static_cast<int>(platform::gfx::MotionInterpolationMode::Off);
        app.settings.decoupled_render = false;
        app.settings.internal_res = kInternalRes1x;
        app.settings.display_effect = static_cast<int>(platform::gfx::DisplayEffect::None);
    }
    if (track_boot_lock)
    {
        std::error_code write_ec;
        std::filesystem::create_directories(lock_dir, write_ec);
        constexpr std::string_view kBootLockPayload = "boot\n";
        (void)core::fs::WriteFileAtomic(
            app.boot.boot_lock_path,
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(kBootLockPayload.data()),
                kBootLockPayload.size()));
    }
}

static void ApplyFirstRunHardwareDefaults(Settings& settings, bool software_renderer)
{
    const auto hw = platform::ProbeHostHardware();
    ApplyHardwareDefaultSettings(
        settings, {hw.logical_cpus, hw.system_ram_mib, software_renderer, hw.steam_deck});
}

static bool ApplyLaunchCliOverrides(const Options& options, Settings& settings,
                                    std::string* err = nullptr)
{
    const bool ok = ApplyCliSettingOverrides(options, settings, err);
    if (options.frame_limit_override)
    {
        settings.frame_limit = *options.frame_limit_override;
    }
    return ok;
}

static void LoadLaunchSettings(Session& app, const runtime::Game& game,
                               const std::filesystem::path& exe_dir,
                               const std::filesystem::path& settings_dir)
{
    const auto settings_path = ResolveConfigPath(app.options, settings_dir, game.config_name);
    std::error_code cfg_ec;
    const bool config_exists =
        !settings_path.empty() && std::filesystem::exists(settings_path, cfg_ec);
    app.boot.first_run_defaults = !app.options.vanilla && !config_exists;
    app.settings =
        app.options.vanilla ? VanillaSettings() : ReadLaunchSettings(app.options, settings_path);
    if (app.boot.first_run_defaults)
    {
        ApplyFirstRunHardwareDefaults(app.settings, false);
    }
    app.launch_overrides.file = app.settings;
    std::string override_err;
    const bool overrides_ok = ApplyLaunchCliOverrides(app.options, app.settings, &override_err);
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

void MountSessionPacks(const Session& app, AssetSource& vfs)
{
    bool packs_mounted_from_set = false;
#ifdef ENHANCED_PK4
    if (app.options.pack_files && !app.options.pack_files->Archives().empty())
    {
        std::string error;
        if (vfs.MountPackSet(app.options.pack_files, MountPriority::Prepend, &error))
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
        if (!vfs.Mount(path, MountPriority::Append, &error))
        {
            core::Log::Warn("vfs", "cannot mount {}: {}", path.string(), error);
        }
    }
}

void MountSessionVFS(Session& app, const std::filesystem::path& exe_dir,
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
    MountSessionPacks(app, *vfs);
    if (!app.options.vfs_url.empty())
    {
#ifdef BOF3_HAS_HTTP
        auto remote = OpenHttpVfsBackend(app.options.vfs_url, platform::net::DefaultTransport());
        if (!remote || !vfs->MountStream(std::move(*remote)))
        {
            core::Log::Warn("vfs", "--vfs-url failed: {}. Using local assets.",
                            remote ? "mount limit reached" : remote.error());
        }
#else
        core::Log::Warn("vfs", "HTTP streaming unavailable in this build. Using local assets.");
#endif
    }
    (void)vfs->MountLanguages(exe_dir / "languages");
    if (vfs->MountCount() > 0U)
    {
        const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
        if (perf.asset_cache)
        {
            const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
            core::os::SetSystemRamMiB(hw.system_ram_mib);
            app.asset_cache = std::make_shared<BoundedByteLruCache>(
                AssetCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
            vfs->SetCache(app.asset_cache);
        }
        app.asset_vfs = vfs;
        disc = WrapDiscWithEmiOverrides(
            std::move(disc), [&app]() -> const Game& { return *app.game; }, std::move(vfs),
            app.options.vanilla);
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
    if (!app.options.lang.empty())
    {
        if (app.localization.SetLocale(app.options.lang))
        {
            core::Log::Info("i18n", "active locale set to \"{}\"", app.localization.ActiveLocale());
        }
        else
        {
            core::Log::Warn("i18n", "ignoring invalid --lang tag \"{}\"", app.options.lang);
        }
    }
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
    const std::string ext = core::string::LowerAscii(cue.extension().string());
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
    constexpr unsigned kHighShift = 32U;
    const auto wall =
        static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    const auto mono =
        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t z =
        core::rng::SplitMix64Mix(wall ^ (mono * kSplitMixGamma) ^ (++s_launch_counter));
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
        ApplyFirstRunHardwareDefaults(app.settings, true);
        (void)ApplyLaunchCliOverrides(app.options, app.settings);
        app.launch_overrides.launch = app.settings;
    }
    if (!CreateOrResetMachine(app, disc, platform::gfx::HostVideo()))
    {
        return false;
    }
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
    platform::ShowHostWarningDialog(
        "Software rendering",
        "Vulkan is unavailable, or software rendering was selected "
        "(--renderer=software / BOF3_RENDERER=software). The settings menu and overlay, "
        "widescreen, upscaling, video filters and frame interpolation are unavailable. Saved "
        "gameplay settings and cheats stay active but cannot be changed. For the original rules, "
        "start with --vanilla; it uses no save folder unless --save-dir or BOF3_SAVE_DIR is set.");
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
        if (core::os::LaunchProcessDetached(app.executable, app.launch_args, &launch_err))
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
    (void)runtime::data::LoadScalingConfigOverrides(install_dir);
    (void)runtime::data::LoadMechanicCatalogOverrides(install_dir);
    // Boot, pipeline warmup and later reloads share the same source directory.
    platform::gfx::SetShaderOverrideDirectory(ResolveShaderOverrideDir(app));
    platform::gfx::RegisterPostFilters();
    platform::gfx::RegisterTextureUpscaler();
    ApplyRuntimeCliHints(app);
    app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    platform::SetHeadlessMode(!Windowed(app.options));
    ApplyRuntimeSettings(app, SessionAssistsLocked(app),
                         Windowed(app.options) ? &app.Audio() : nullptr);
    SyncEffectiveMotion(app);
    app.Audio().SetOutputMuted(app.options.headless || app.options.offscreen ||
                               app.settings.mute_output);
    platform::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty())
    {
        platform::gfx::SetVsyncMode(platform::gfx::kVsyncLimitless);
    }
}

bool ConfigurePostHostPerformance(Session& app)
{
    psx::SetFastCdLoad(EffectiveFastCdLoad(app.options, app.settings));
    const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
    psx::SetAssetCacheEnabled(perf.asset_cache);
    psx::SetDeterministicMode(PerfRuntimePolicy::IsDeterministicMode(app.options));
    const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
    core::os::SetSystemRamMiB(hw.system_ram_mib);
    platform::gfx::SetTextureScaleCacheBudgetBytes(
        RecommendedTextureScaleCacheBudgetBytes(hw.system_ram_mib));
    const auto size = app.options.shot_present.value_or(ShotPresentSize{});
    if (!Windowed(app.options))
    {
        platform::gfx::SetHeadlessPresentationSize(size.width, size.height);
    }
    else if (app.options.offscreen && app.options.shot_present)
    {
        platform::SetHostWindowSizeInPixels(size.width, size.height);
        if (app.options.shots.empty())
        {
            if (!platform::gfx::StartOffscreenPresentation(size.width, size.height))
            {
                core::Log::Error("video", "Cannot start offscreen GPU presentation at {}x{}",
                                 size.width, size.height);
                return false;
            }
            core::Log::Info("video", "Continuous offscreen presentation at {}x{}", size.width,
                            size.height);
        }
    }
    platform::gfx::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    UpdateFlightRuntimeSettings(app);
    return true;
}

void BindSessionServices(Session& app)
{
    const bool headless = !Windowed(app.options);
    app.window_host = platform::CreateWindowHost({.headless = headless});
    app.input_backend = platform::CreateInputBackend({.headless = headless});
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
        if (!app.options.vanilla)
        {
            platform::gfx::WarmConfiguredPipelines();
        }
        InstallWindowedServices(app, disc, platform::gfx::HostVideo());
        SyncEffectiveMotion(app);
    }
    if (!OpenTelemetryOutputs(app))
    {
        return false;
    }
    BeginCrashBackupSession(app);
    return ConfigurePostHostPerformance(app);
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

core::EnhancementPolicy SessionPolicy(const Session& app) noexcept
{
    return core::EnhancementPolicy::FromVanilla(app.options.vanilla, app.achievements.Hardcore());
}

bool SessionAssistsLocked(const Session& app) noexcept
{
    return SessionPolicy(app).assists_locked;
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
