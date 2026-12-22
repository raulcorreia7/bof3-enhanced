#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/gpu/precision.h"
#include "console/memcard.h"
#include "console/snapshot.h"
#include "console/spu/audio.h"

#include "base/build_info.h"
#include "base/fs.h"
#include "base/log.h"
#include "base/metrics.h"
#include "base/os.h"
#include "base/strings.h"
#include "engine/asset_cache.h"
#include "engine/asset_mount.h"
#include "engine/asset_source.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/crash.h"
#include "engine/feature_flags.h"
#include "engine/input/keybindings.h"
#include "engine/perf_loading.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#ifdef ENGINE_MOD_MANAGER
  #include "engine/media/opening.h"
  #include "features/mods/mod_manager.h"
  #include "features/mods/mod_store.h"
  #include "features/mods/script/manifest.h"
#endif
#ifdef ENGINE_TEXTURE_PACK
  #include "engine/media/textures.h"
#endif
#include "engine/diagnostics/metrics.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine/worker.h"
#include "platform/video/render_overrides.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/feedback.h"
#include "runtime/game.h"
#include "runtime/game_module_loader.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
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

namespace engine
{
namespace
{
struct LoggedRngState
{
    const machine::Machine* machine = nullptr;
    machine::RngMode mode = machine::RngMode::Original;
};

LoggedRngState s_logged_rng{};

void SyncEffectiveMotion(const Session& app) noexcept
{
    const bool blocked = app.options.vanilla || app.achievements.Hardcore();
    const int mode = blocked ? 0 : app.settings.motion_interpolation;
    psx::SetPrecision(app.settings.precise_geometry, mode > 0);
    frontend::SetMotionInterpolationMode(mode);
}

std::string VerifyDiscOrSentence(psx::IDiscSource& disc, const machine::Game& game)
{
    const psx::DiscVerifyResult res = psx::VerifyDisc(disc, game.serial, game.boot_exe);
    return res.ok ? std::string{} : WrongDiscSentence(res.found_serial, game, res.reason);
}

std::unique_ptr<psx::IDiscSource> OpenChosen(const std::filesystem::path& path,
                                             const machine::Game& game, std::string& problem)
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
    problem = VerifyDiscOrSentence(*disc, game);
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
                                                     const machine::Game& game,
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
    problem = VerifyDiscOrSentence(*disc, game);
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

std::filesystem::path WritableSettingsFile(const Options& options, const machine::Game& game,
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
        frontend::PreferOffscreenVideo();
    }
    if (app.options.dev_mode)
    {
        app.settings.developer_mode = true;
    }
}

void OnSessionImagesChanged(const machine::OverlayRegistry& registry, void* user)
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
        const std::string normalized = psx::CDiskCardStore::NormalizeCardName(port, raw);
        if (app.async_card_store.CardName(port) == normalized)
        {
            continue;
        }
        app.disk_worker.Flush();
        app.async_card_store.SetCardName(port, raw);
        psx::SetMemCardName(port, raw);
    }
}

machine::Machine* ResetMachineForOverlay(Session& app, psx::IDiscSource& disc,
                                         frontend::IHostVideo& video)
{
    return CreateOrResetMachine(app, disc, video) ? app.machine.get() : nullptr;
}

machine::Machine* ResetToTitleForOverlay(Session& app, psx::IDiscSource& disc,
                                         frontend::IHostVideo& video)
{
    if (!CreateOrResetMachine(app, disc, video))
    {
        return nullptr;
    }
    app.machine->SetSkipLogo(true);
    return app.machine.get();
}

const char* RngModeLogName(machine::RngMode mode)
{
    return mode == machine::RngMode::Modern ? "modern" : "original";
}

void LogRngModeIfChanged(const machine::Machine* machine, machine::RngMode mode)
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
        {"magic_int_boost", &CheatSettings::magic_int_boost},
        {"desert_compass", &CheatSettings::desert_compass},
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
        {"steal", &CheatSettings::steal_rate_mode},
        {"escape", &CheatSettings::escape_rate_mode},
        {"master_penalty", &CheatSettings::master_penalty_mode},
        {"master_level", &CheatSettings::master_level_mode},
        {"recovery", &CheatSettings::post_battle_recovery},
        {"magic_int_scaling", &CheatSettings::magic_int_scaling},
        {"monster_level_offset", &CheatSettings::monster_level_offset},
        {"monster_level_target", &CheatSettings::monster_level_target},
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
    if (c.item_multiplier > 1)
    {
        rules += std::format(" items={}", c.item_multiplier);
    }
    if (c.fast_run)
    {
        rules += " fast_run=true";
    }
    if (c.second_wind || c.shared_training || c.keep_fishing_lure)
    {
        rules += std::format(" second_wind={} shared_training={} keep_fishing_lure={}",
                             c.second_wind, c.shared_training, c.keep_fishing_lure);
    }
    AppendQolRules(rules, c);
    if (!app.asset_fingerprint.empty())
    {
        rules += " assets=" + app.asset_fingerprint;
    }
#ifdef ENGINE_MOD_MANAGER
    if (const std::string mods = app.mods.ActiveModSetToken(); !mods.empty())
    {
        rules += " mods=" + mods;
    }
#endif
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
#ifdef ENGINE_MOD_MANAGER
    const std::string manifest = app.mods.Manifest();
    std::size_t pos = 0U;
    while (pos < manifest.size())
    {
        const std::size_t nl = manifest.find('\n', pos);
        const std::string_view line = nl == std::string_view::npos
                                          ? std::string_view(manifest).substr(pos)
                                          : std::string_view(manifest).substr(pos, nl - pos);
        if (!line.empty())
        {
            env.enabled_mods.emplace_back(line);
        }
        pos = nl == std::string_view::npos ? manifest.size() : nl + 1U;
    }
    std::ranges::sort(env.enabled_mods);
#endif
    return env;
}

} // namespace

void ApplySessionRules(const Session& app)
{
    const bool locked = SessionAssistsLocked(app);
    if (app.machine)
    {
        const machine::RngMode mode = locked ? machine::RngMode::Original : app.settings.rng_mode;
        app.machine->SetRngMode(mode);
        const bool strict_replay =
            !app.options.input_script.empty() || !app.options.record_input.empty();
        bool has_mods = false;
#ifdef ENGINE_MOD_MANAGER
        has_mods = !app.mods.ActiveModSetToken().empty();
#endif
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

void OnOverlaySettingsChanged(Session& app)
{
    const bool locked = SessionAssistsLocked(app);
    const PerfRuntimePolicy perf = PerfRuntimePolicy::Resolve(app.options, app.settings);
    if (app.asset_cache)
    {
        app.asset_cache->SetEnabled(perf.asset_cache);
    }
    app.rewind.SetAllowAsyncCompress(!PerfRuntimePolicy::IsDeterministicMode(app.options));
    app.cheats.SetHardcoreLocked(locked);
#ifdef ENGINE_MOD_MANAGER
    app.mods.SetAllowNativeMods((app.options.allow_native_mods || app.settings.allow_native_mods) &&
                                !locked);
    app.mods.SetUnrestrictedMods(app.options.unrestricted_mods && !locked);
#endif
    app.features.OnSettingsAll(app.settings, locked);
    ApplySessionRules(app);
    ApplyGameFixes(app);
    SyncEffectiveMotion(app);
    SyncMemCardSelection(app);
}

#ifdef ENGINE_MOD_MANAGER
std::string SaveModSelection(const Session& app)
{
    auto manifest = app.mods.Manifest();
    if (!manifest.empty())
    {
        manifest += std::format("victory_seed={}\n", app.options.victory_seed);
    }
    return manifest;
}
#endif

#ifdef ENGINE_MOD_MANAGER
std::string FindInstalledModVersion(const ModManager& mods, std::string_view id)
{
    for (const InstalledMod& item : mods.Items())
    {
        if (item.pack.id != id)
        {
            continue;
        }
        if (!item.pack.version.empty())
        {
            return item.pack.version;
        }
        if (item.pack.mod && item.pack.mod->version)
        {
            return *item.pack.mod->version;
        }
    }
    return {};
}

std::filesystem::path FindInstalledPackPath(const ModManager& mods,
                                            const std::filesystem::path& dir, std::string_view id)
{
    for (const InstalledMod& item : mods.Items())
    {
        if (item.pack.id == id && !item.pack.source_path.empty())
        {
            std::error_code ec;
            if (std::filesystem::exists(item.pack.source_path, ec) && !ec)
            {
                return item.pack.source_path;
            }
        }
    }
    std::error_code ec;
    const std::filesystem::path primary = dir / std::format("{}.pk4", id);
    if (std::filesystem::exists(primary, ec) && !ec)
    {
        return primary;
    }
    const std::filesystem::path prefixed = dir / std::format("bof3-{}.pk4", id);
    if (std::filesystem::exists(prefixed, ec) && !ec)
    {
        return prefixed;
    }
    return {};
}

std::string ReadInstalledPackSha(const std::filesystem::path& pk4, bool exists)
{
    if (!exists)
    {
        return {};
    }
    const auto bytes = core::ReadFileBytes(pk4, nullptr);
    if (!bytes)
    {
        return {};
    }
    const std::string_view view(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return ComputeTogglesDigest(view);
}

ModStoreItem BuildModStoreItem(const Session& app, const StorePackEntry& entry,
                               const std::filesystem::path& dir, std::string_view engine_ver)
{
    const std::filesystem::path pk4 = FindInstalledPackPath(app.mods, dir, entry.id);
    const bool exists = !pk4.empty();
    std::string installed_ver = FindInstalledModVersion(app.mods, entry.id);
    const std::string installed_sha = ReadInstalledPackSha(pk4, exists);
    const ModUpdateStatus status = CheckModUpdateStatus(entry, installed_ver, exists, installed_sha,
                                                        modding::kApiRevision, engine_ver);
    std::string badge = status.badge;
    if (badge.empty() && !exists && entry.category == "movie")
    {
        badge = "Optional";
    }
    return ModStoreItem{
        .id = entry.id,
        .name = entry.name,
        .description = entry.description,
        .version = entry.version,
        .installed_version = std::move(installed_ver),
        .category = entry.category,
        .badge = std::move(badge),
        .incompatible_reason = status.reason,
        .bytes = entry.bytes,
        .restart_required = entry.restart_required,
        .installed = exists,
        .update_available = status.state == ModUpdateState::UpdateAvailable,
        .incompatible = status.state == ModUpdateState::Incompatible,
    };
}

ModStoreUpdate MakeCatalogUpdate(Session& app, const ModStoreResult& result)
{
    ModStoreUpdate update{
        .kind = ModStoreUpdateKind::Catalog,
        .ok = result.ok,
        .id = {},
        .message = result.message,
        .items = {},
    };
    if (!result.ok)
    {
        return update;
    }
    const std::filesystem::path dir = app.mods.Directory();
    const std::string_view engine_ver = GetBuildInfo().version;
    for (const StorePackEntry& entry : result.catalog)
    {
        update.items.push_back(BuildModStoreItem(app, entry, dir, engine_ver));
    }
    return update;
}

ModStoreUpdate MakeInstallUpdate(Session& app, const ModStoreResult& result)
{
    ModStoreUpdate update{
        .kind = ModStoreUpdateKind::Install,
        .ok = result.ok,
        .id = result.id,
        .message = result.message,
        .items = {},
    };
    if (!result.ok)
    {
        return update;
    }
    const std::filesystem::path pk4 = app.mods.Directory() / std::format("{}.pk4", result.id);
    const auto bytes = core::ReadFileBytes(pk4);
    if (!bytes || !app.mods.Install(result.id, *bytes))
    {
        update.ok = false;
        update.message = "Downloaded pack could not be loaded";
    }
    return update;
}

std::vector<ModStoreUpdate> PollModStoreUpdates(Session& app, ModStoreWorker& worker)
{
    std::vector<ModStoreUpdate> updates;
    for (const ModStoreResult& result : worker.Poll())
    {
        updates.push_back(result.task == ModStoreTask::RefreshCatalog
                              ? MakeCatalogUpdate(app, result)
                              : MakeInstallUpdate(app, result));
    }
    return updates;
}

void ConnectModStore(OverlayConfig& config, Session& app)
{
    std::vector<std::string> sources = app.options.mod_sources;
    for (const std::string& url : app.settings.mod_catalog_urls)
    {
        if (std::ranges::find(sources, url) == sources.end())
        {
            sources.push_back(url);
        }
    }
    auto worker = std::make_shared<ModStoreWorker>(app.mods.Directory(), std::move(sources));
    config.mod_store_refresh_async = [worker] { return worker->RequestRefresh(); };
    config.mod_store_install_async = [worker](std::string_view id)
    { return worker->RequestInstall(id); };
    config.mod_store_busy = [worker] { return worker->Busy(); };
    config.mod_store_remove = [&app](std::string_view id) -> std::pair<bool, std::string>
    {
        const bool removed_mgr = app.mods.Remove(id, app.settings, app.launch_overrides);
        const StoreActionResult res = RemoveInstalledMod(id, app.mods.Directory());
        if (removed_mgr || res.ok)
        {
            return {true, res.ok ? res.message : std::format("Removed {}.pk4", id)};
        }
        return {false, res.message};
    };
    config.mod_store_poll = [&app, worker] { return PollModStoreUpdates(app, *worker); };
}

void ConnectMods(OverlayConfig& config, Session& app)
{
    config.script_hud_visible = [&app] { return app.scripts && app.scripts->Visible(); };
    config.script_hud = [&app](const auto& canvas) { app.scripts->Render(canvas); };
    config.languages = app.mods.Languages();
    config.language_index = [&app]() { return app.mods.LanguageIndex(); };
    config.select_language = [&app](int i) { return app.mods.SelectLanguage(i); };
    config.mod_count = [&app]() { return app.mods.Items().size(); };
    config.mod_name = [&app](std::size_t i) { return app.mods.Items()[i].pack.name; };
    config.mod_help = [&app](std::size_t i)
    {
        const auto& text = app.mods.Items()[i].pack.description;
        return text.empty() ? std::string("Changes take effect immediately.") : text;
    };
    config.mod_enabled = [&app](std::size_t i) { return app.mods.Items()[i].enabled; };
    config.mod_info = [&app](std::size_t i)
    {
        const auto& mod = app.mods.Items()[i].pack.mod;
        return mod ? &*mod : nullptr;
    };
    config.mod_needs_consent = [&app](std::size_t i) { return app.mods.NeedsConsent(i); };
    config.consent_mod = [&app](std::size_t i) { return app.mods.Consent(i); };
    config.mod_setting = [&app](std::size_t i, std::size_t s)
    { return app.mods.SettingValue(i, s); };
    config.reset_mod_settings = [&app](std::size_t i) { app.mods.ResetSettings(i); };
    config.mod_action = [&app](std::size_t i, std::size_t s)
    {
        const auto& item = app.mods.Items()[i];
        if (app.scripts && item.started && item.enabled)
        {
            app.scripts->Action(item.pack.id, s);
        }
    };
    config.set_mod_setting = [&app](std::size_t i, std::size_t s, int value)
    { return app.mods.SetSetting(i, s, value); };
    config.toggle_mod = [&app](std::size_t i)
    {
        if (!app.mods.Toggle(i, app.settings, app.launch_overrides))
        {
            return false;
        }
  #ifdef ENGINE_TEXTURE_PACK
        frontend::SetTextureModPacks(app.mods.TexturePackPaths());
  #endif
        return true;
    };
    config.mod_manifest = [&app]() { return SaveModSelection(app); };
    config.console_eval_lua = [&app](std::string_view code) -> std::pair<bool, std::string>
    {
        if (app.game == nullptr || app.game->scripts == nullptr)
        {
            return {false, "script bridge unavailable"};
        }
        if (!app.scripts)
        {
            app.scripts =
                std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
            app.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
        }
        const auto res = app.scripts->EvalRepl(code, app.settings.developer_mode);
        return res ? std::pair{true, *res} : std::pair{false, res.error()};
    };
    config.console_script_cmd = [&app](std::string_view name,
                                       std::string_view args) -> std::optional<std::string>
    { return app.scripts ? app.scripts->ExecuteConsoleCommand(name, args) : std::nullopt; };
    config.console_script_cmds = [&app]() -> std::vector<std::pair<std::string, std::string>>
    {
        return app.scripts ? app.scripts->ConsoleCommands()
                           : std::vector<std::pair<std::string, std::string>>{};
    };
    config.console_mods_list = [&app]() -> std::string
    {
        if (!app.scripts)
        {
            return "no script mods loaded";
        }
        const auto loaded = app.scripts->LoadedMods();
        if (loaded.empty())
        {
            return "no script mods loaded";
        }
        std::string out = "mods:";
        for (const auto& info : loaded)
        {
            out += std::format(" {}@{}", info.id, info.version);
        }
        return out;
    };
    config.console_mods_reload = [&app]() -> std::string
    {
        if (app.game == nullptr || app.game->scripts == nullptr)
        {
            return "script bridge unavailable";
        }
        if (!app.scripts)
        {
            app.scripts =
                std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
            app.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
        }
        app.scripts->Load(app.mods, app.options.victory_seed);
        return std::format("reloaded {} script mod(s)", app.scripts->LoadedMods().size());
    };
    if (app.mods.CanInstall())
    {
        ConnectModStore(config, app);
    }
}
#endif

bool SaveSuspendNow(Session& app)
{
    if constexpr (!engine::kSaveStatesEnabled)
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
#ifdef ENGINE_MOD_MANAGER
    if (app.game == nullptr || app.game->scripts == nullptr)
    {
        return {false, "script bridge unavailable"};
    }
    if (!app.scripts)
    {
        app.scripts =
            std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
        app.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
    }
    app.scripts->Load(app.mods, app.options.victory_seed);
    return {true, std::format("reloaded {} script mod(s)", app.scripts->LoadedMods().size())};
#else
    return {false, "mod manager disabled"};
#endif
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
    frontend::ReloadRenderOverrides();
#ifdef ENGINE_TEXTURE_PACK
    frontend::SetTextureModPacks(app.mods.TexturePackPaths());
#else
    (void)app;
#endif
    return {true, "render overrides and texture cache reloaded"};
}

ReloadOutcome ReloadShadersTarget(Session& app)
{
    const std::filesystem::path dir = ResolveShaderOverrideDir(app);
    if (!dir.empty())
    {
        frontend::SetShaderOverrideDirectory(dir);
    }
    const frontend::ShaderReloadResult res = frontend::ReloadShaders();
    if (!res.ok)
    {
        return {false, res.error.empty() ? "shader reload failed" : res.error};
    }
    return {true, std::format("reloaded {} shader override(s) (gen {})", res.reloaded_count,
                              frontend::ShaderReloadGeneration())};
}

void UpdateModuleInfoFromSlot(const machine::GameModuleSlot& slot)
{
    const machine::LoadedGameModule* active = slot.Active();
    if (active == nullptr)
    {
        return;
    }
    auto copy_cstr = [](const char* text) -> std::string
    { return text != nullptr ? std::string(text) : std::string{}; };
    SetActiveGameModuleInfo(RuntimeModuleInfo{
        .id = copy_cstr(active->ModuleId()),
        .version = copy_cstr(active->ModuleVersion()),
        .git_commit = copy_cstr(active->ModuleGitCommit()),
        .git_commit_full = copy_cstr(active->ModuleGitCommitFull()),
        .decomp_git_commit = copy_cstr(active->DecompGitCommit()),
        .decomp_git_commit_full = copy_cstr(active->DecompGitCommitFull()),
        .abi_version = active->AbiVersion(),
        .edition = std::string(machine::GameModuleEditionName(active->Edition())),
        .path = slot.SourcePath().string(),
    });
    machine::Machine::SetResidentImagePath(active->Path());
}

bool CanReloadGameModule(const Session& app, std::string& reason)
{
#ifdef __ANDROID__
    (void)app;
    reason = "game module hot-reload is unavailable on Android";
    return false;
#else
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
#endif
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
    psx::DrainSpuWorker();
    app.logo_skip.BindMachine(nullptr);
    app.machine.reset();
#ifdef ENGINE_MOD_MANAGER
    app.scripts.reset();
#endif
    if (app.game != nullptr && app.game->dev_room.reset != nullptr)
    {
        app.game->dev_room.reset();
    }
    app.game_module_slot->SwapActive(std::move(candidate));
    app.game = &app.game_module_slot->GameDescriptor();
    UpdateModuleInfoFromSlot(*app.game_module_slot);
    if (!CreateOrResetMachine(app, *app.active_disc, *app.active_video))
    {
        return {false, "failed to recreate machine after module swap"};
    }
    if (had_snapshot && app.machine->Restore(snapshot) != psx::SnapshotError::Ok)
    {
        return {true, std::format("reloaded game module (gen {}); state reset",
                                  app.game_module_slot->Generation())};
    }
    return {true, std::format("reloaded game module (gen {})", app.game_module_slot->Generation())};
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
        frontend::SetShaderOverrideDirectory(shader_dir);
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
    RegisterHotReloadWatches(app);
    app.hot_reload.SetWatchingEnabled(app.settings.developer_mode || app.options.watch_mods);
}

std::pair<bool, std::string> HandleDevReloadCommand(Session& app, std::string_view target)
{
    const std::uint64_t now_ms = SteadyNowMs();
    if (target.empty() || target == "all")
    {
        const auto events = app.hot_reload.ReloadAll(now_ms);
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
        return {ok_count == events.size(),
                summary.empty() ? "no reload handlers registered" : summary};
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
        machine::DevRoomActor actor{};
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
        {"shader_gen", std::to_string(frontend::ShaderReloadGeneration())});
    if (app.game != nullptr && app.game->dev_room.diagnostics != nullptr)
    {
        machine::DevRoomDiagnostics diag{};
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

OverlayConfig MakeOverlayConfig(Session& app, psx::IDiscSource& disc, frontend::IHostVideo& video)
{
    app.active_disc = &disc;
    app.active_video = &video;
    SetupHotReload(app);
    OverlayConfig config{
        .game = app.game,
        .machine = app.machine.get(),
        .disc = &disc,
        .settings = &app.settings,
        .cheats = &app.cheats,
        .metrics = [&app]() -> MetricsTracker* { return app.hud.Metrics(); },
        .input = &app.input,
        .audio = &app.live_audio,
        .disk_worker = &app.disk_worker,
        .crash_reporter = [&app]() -> CCrashReporter* { return app.flight.Reporter(); },
        .localization = &app.localization,
        .reset_machine = [&app, &disc, &video]() -> machine::Machine*
        { return ResetMachineForOverlay(app, disc, video); },
        .reset_to_title = [&app, &disc, &video]() -> machine::Machine*
        { return ResetToTitleForOverlay(app, disc, video); },
        .open_card_save = [&app]() { return OpenCardSave(app); },
        .save_suspend = [&app]() { return SaveSuspendNow(app); },
        .rewind_buffer = [&app]() -> core::RewindBuffer* { return app.rewind.Buffer(); },
        .save_envelope = [&app]() { return BuildCurrentSaveEnvelope(app); },
        .on_settings_changed = [&app]() { OnOverlaySettingsChanged(app); },
        .test_feedback = [&app]() { PreviewFeedbackFromOverlay(app); },
        .push_feedback = [&app](const machine::FeedbackEvent& event)
        { (void)app.feedback.TriggerEvent(event); },
        .settings_file = app.settings_file,
        .launch_overrides = &app.launch_overrides,
        .save_dir = app.save_dir,
        .data_dir = app.data_dir,
        .force_fast_cd_load = app.options.fast_cd_load,
        .offscreen = app.options.offscreen,
        .vanilla = app.options.vanilla,
        .is_hardcore = [&app]() { return app.achievements.Hardcore(); },
        .guides_dir = app.data_dir / "guides",
        .guide_bookmarks_file = app.data_dir / "guide_bookmarks.toml",
        .initial_surface = app.options.ui_open,
        .open_menu = app.options.open_menu,
        .dev_reload = [&app](std::string_view target)
        { return HandleDevReloadCommand(app, target); },
        .dev_watch_cmd = [&app](std::string_view args) { return HandleDevWatchCommand(app, args); },
        .read_dev_inspector = [&app]() { return BuildInspectorSnapshot(app); },
        .dev_metrics_reset = []() { core::Metrics::Instance().Reset(); },
    };
#ifdef ENGINE_MOD_MANAGER
    ConnectMods(config, app);
#endif
    return config;
}

void PrefetchHotVfsAssets(Session& app)
{
    if (!app.asset_cache || !app.asset_vfs ||
        !PerfRuntimePolicy::Resolve(app.options, app.settings).asset_cache)
    {
        return;
    }
    constexpr std::size_t kMaxBootPrefetchEntries = 32U;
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

void InstallWindowedServices(Session& app, psx::IDiscSource& disc, frontend::IHostVideo& video)
{
    app.disk_worker.Start();
    PrefetchHotVfsAssets(app);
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
        (void)app.live_audio.Open();
    }
    // The overlay draws only through SDL_GPU; installed without it, it would take input unseen.
    if (!frontend::SoftwareRendering())
    {
        app.overlay.Install(MakeOverlayConfig(app, disc, video));
    }
}

void HoldHangWatch(Session& app, bool held) noexcept
{
    if (CCrashReporter* reporter = app.flight.Reporter(); reporter != nullptr)
    {
        reporter->SetPaused(held);
    }
}

bool PromptResumeBeforeCrash()
{
    return frontend::ShowHostConfirmation(
        "Recover Session",
        "The previous session ended unexpectedly. Resume from the last automatic backup?",
        "Resume before crash", "Start fresh");
}

std::filesystem::path ResolveCrashRoot(const Session& app);

bool CanPromptCrashRecovery(const Options& options) noexcept
{
    return options.load_snapshot.empty() && Windowed(options) && !options.offscreen &&
           !frontend::IsHeadlessMode() && !frontend::IsWindowlessVideoDriver();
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
#ifdef ENGINE_MOD_MANAGER
    inputs.mods_enabled_path = app.mods.SelectionPath();
#endif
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
               CrashRecoveryChoice::Resume)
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
    if constexpr (!engine::kSaveStatesEnabled)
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
    app.crash_backup_restore = true;
    core::Log::Info("state", "scheduled crash backup restore from \"{}\"", resume_path.string());
}

void BeginCrashBackupSession(Session& app)
{
    if constexpr (!engine::kSaveStatesEnabled)
    {
        return;
    }
    app.crash_backup.BeginSession(Windowed(app.options), app.options.vanilla);
    if (app.crash_backup.MarkerUnwritable())
    {
        HoldHangWatch(app, true);
        frontend::ShowHostWarningDialog(
            "Automatic Backups", std::format("Automatic backups are off: can't write to {}.",
                                             app.crash_backup.MarkerPath().parent_path().string()));
        HoldHangWatch(app, false);
    }
    MaybePromptAndRestoreCrashBackup(app);
}

void ApplyVideoFilters(const VideoFilterState& state)
{
    frontend::SetTextureFilter(state.texture_filter);
    frontend::SetTexturePolicy(state.texture_policy);
    frontend::SetOutputFilter(state.output_filter);
    frontend::SetPostAaMode(state.post_aa_mode);
    frontend::SetDisplayEffect(state.display_effect);
    frontend::SetSceneLighting(state.radiance_cascades, state.soft_shadows,
                               {
                                   .light_intensity = state.light_intensity,
                                   .light_reach = state.light_reach,
                                   .shadow_strength = state.shadow_strength,
                                   .ambient_occlusion = state.ambient_occlusion,
                                   .rim_lighting = state.rim_lighting,
                                   .light_shafts = state.light_shafts,
                               });
    frontend::SetFieldEffects({
        .ambient_particles = state.ambient_particles,
        .environment_light = state.environment_light,
        .water_effects = state.water_effects,
        .footstep_particles = state.footstep_particles,
        .day_night_cycle = state.day_night_cycle,
        .weather = state.weather,
        .color_grade = state.color_grade,
        .mist = state.mist,
        .scene_detail = state.scene_detail,
    });
    frontend::SetPresentLinearFilter(state.linear_filter);
    frontend::SetAntiAliasMode(state.aa_mode);
    frontend::SetDitherMode(state.dither_mode);
    frontend::SetColor24Bit(state.color_24bit);
    frontend::SetChromaSmoothing(state.chroma_smooth);
}

void BindVideoAudioFeatureCallbacks(Session& app)
{
    // Keep the extra columns available before the overlay pauses native drawing.
    frontend::KeepWidescreenOverscan(!app.options.vanilla && !app.options.headless);
    frontend::SetBattleOcclusionReveal(
        app.options.vanilla
            ? frontend::BattleOcclusionMode::Off
            : static_cast<frontend::BattleOcclusionMode>(app.settings.battle_occlusion_reveal));
    app.widescreen.BindApply(+[](int aspect_mode, int extra_cols)
                             {
                                 frontend::SetAspectMode(aspect_mode);
                                 frontend::SetWidescreenMode(
                                     extra_cols, extra_cols == CWidescreenFeature::kExtraColsAuto);
                             });
    app.video_filters.BindApply(&ApplyVideoFilters);
    app.texture_scale.BindApply(+[](int scale, int algo)
                                {
                                    frontend::SetTextureScaleAlgo(algo);
                                    frontend::SetTextureScale(scale);
                                });
    app.audio_filters.BindApply(
        +[](void* user, bool low_pass, int character, const std::string& device)
        {
            if (auto* audio = static_cast<AudioOut*>(user); audio != nullptr)
            {
                audio->SetLowPassEnabled(low_pass);
                audio->SetCharacter(character);
                psx::DrainSpuWorker();
                audio->SetDeviceName(device);
            }
        },
        &app.live_audio);
    frontend::SetGpuRebuildCallback(
        +[](void* user) noexcept
        {
            if (auto* audio = static_cast<AudioOut*>(user); audio != nullptr)
            {
                audio->RequestRefill();
            }
        },
        &app.live_audio);
    (void)app;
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
        feedback_allowed ? app.game->gameplay.reset_feedback : nullptr, &frontend::IsWindowFocused);
    app.feedback.SetAllowed(feedback_allowed);
    BindVideoAudioFeatureCallbacks(app);
    if (app.game != nullptr)
    {
        app.battle_ff.ConfigurePrefixes(app.game->battle_image_prefix, app.game->boss_image_prefix);
        if constexpr (engine::kSaveStatesEnabled)
        {
            app.auto_save_area.Configure(app.data_dir, app.game->area_image_prefix);
        }
    }
}

bool RegisterFeatureList(CFeatureRegistry& registry, std::initializer_list<IFeature*> features)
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
    if (!exe_dir.empty() && std::filesystem::exists(exe_dir / CCrashBackupFeature::kMarkerFile, ec))
    {
        return exe_dir;
    }
    return !app.data_dir.empty() ? app.data_dir : exe_dir;
}

bool InitialSnapshotRequested(const Options& options) noexcept
{
    if constexpr (!engine::kSaveStatesEnabled)
    {
        return !options.load_snapshot.empty();
    }
    return true;
}

bool PrepareInitialSnapshot(Session& app)
{
    if (!InitialSnapshotRequested(app.options))
    {
        return true;
    }
    const bool suspend = engine::kSaveStatesEnabled && app.options.load_snapshot.empty();
    if (suspend && (!Windowed(app.options) || !app.settings.suspend_on_quit))
    {
        return true;
    }
    const auto path = suspend ? SuspendStatePath(app.data_dir) : app.options.load_snapshot;
    if (suspend)
    {
        const auto status = InspectSuspendState(path);
        if (status != SuspendStateStatus::Present)
        {
            app.suspend_restore_failed = status == SuspendStateStatus::Failed;
            return true;
        }
    }

    auto bytes = core::ReadFileBytes(path);
    if (bytes)
    {
        app.start_snapshot = app.machine->PrepareStartSnapshot(std::move(*bytes));
    }
    if (app.start_snapshot)
    {
        return true;
    }
    if (app.crash_backup_restore)
    {
        FailCrashBackupRestore(app, "missing or incompatible snapshot", false);
        return true;
    }
    core::Log::Error("snapshot", "missing or incompatible snapshot {}", path.string());
    app.suspend_restore_failed = suspend;
    return suspend;
}

} // namespace

bool CAsyncCardStore::Write(int port, std::span<const std::uint8_t> data)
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

void CDigestLogFeature::Enable()
{
    if (m_path.empty())
    {
        return;
    }
    if (!m_logger)
    {
        m_logger = std::make_unique<frontend::DigestLogger>();
    }
    if (!m_logger->IsOpen() && !m_logger->Open(m_path))
    {
        m_logger.reset();
    }
}

void CDigestLogFeature::Disable()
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

static void LoadLaunchSettings(Session& app, const machine::Game& game,
                               const std::filesystem::path& exe_dir,
                               const std::filesystem::path& settings_dir)
{
    const std::filesystem::path settings_path =
        ResolveConfigPath(app.options, settings_dir, game.config_name);
    std::error_code cfg_ec;
    const bool config_exists =
        !settings_path.empty() && std::filesystem::exists(settings_path, cfg_ec);
    app.first_run_defaults = !app.options.vanilla && !config_exists;
    app.settings =
        app.options.vanilla ? VanillaSettings() : ReadLaunchSettings(app.options, settings_path);
    if (app.first_run_defaults)
    {
        const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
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

#ifdef ENHANCED_PK4
static bool MountSessionAssets(Session& app, std::unique_ptr<psx::IDiscSource>& disc)
{
    if (app.options.vanilla || app.options.asset_pack.empty())
    {
        return true;
    }
    std::vector<AssetReplacement> entries;
    std::string error = "invalid asset manifest or payload";
    const bool loaded = ReadAssets(app.options.asset_pack, entries);
    const auto count = entries.size();
    if (!loaded || !MountAssets(*app.game, disc, std::move(entries), app.asset_fingerprint, error))
    {
        core::Log::Error("disc", "{}: {}", app.options.asset_pack.string(), error);
        return false;
    }
    core::Log::Info("disc", "mounted {} assets ({})", count, app.asset_fingerprint);
    return true;
}
#endif

void MountSessionVfs(Session& app, const std::filesystem::path& exe_dir, const machine::Game& game,
                     std::unique_ptr<psx::IDiscSource>& disc)
{
    if (app.options.vanilla)
    {
        return;
    }
    const auto android_ctx = frontend::GetAndroidPlatformContext();
    AssetSource::SetAndroidInitContext(
        {.jni_env = android_ctx.jni_env, .activity = android_ctx.activity});

    auto vfs = std::make_shared<AssetSource>();
    std::vector<std::filesystem::path> packs;
#ifdef ENGINE_MOD_MANAGER
    packs = app.mods.SessionMediaPaths();
#endif
    packs.insert(packs.end(), app.options.packs.begin(), app.options.packs.end());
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
            const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
            app.asset_cache = std::make_shared<BoundedByteLruCache>(
                AssetCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
            vfs->SetCache(app.asset_cache);
        }
        app.asset_vfs = vfs;
        disc = WrapDiscWithEmiOverrides(std::move(disc), game, std::move(vfs), app.options.vanilla);
    }
}

std::unique_ptr<psx::IDiscSource> OpenDisc(Session& app, const std::filesystem::path& settings_dir)
{
    const machine::Game& game = *app.game;
    const std::filesystem::path exe_dir = ExecutableDir();
    LoadLaunchSettings(app, game, exe_dir, settings_dir);
    std::string problem;
    auto disc = LocateVerifiedDisc(app, exe_dir, settings_dir, game, problem);
    std::optional<std::filesystem::path> picked;
    if (!disc && app.options.disc.empty() && Windowed(app.options))
    {
        AskForDisc(
            game, problem,
            [&](const std::filesystem::path& path)
            {
                std::string why;
                disc = OpenChosen(path, game, why);
                if (disc)
                {
                    picked = path;
                }
                return why;
            },
            app.settings_file, &app.settings);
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
#ifdef ENHANCED_PK4
    if (!MountSessionAssets(app, disc))
    {
        return nullptr;
    }
#endif
    app.disc_sha256 = ComputeDiscIdentitySha256(*disc, game.boot_exe);
    app.achievements.Start(*disc, game.read_area);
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
        .image_id = machine::Machine::ResidentImageId(),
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

bool CreateOrResetMachine(Session& app, psx::IDiscSource& disc, frontend::IHostVideo& video)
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
        app.game->dev_room.set_enabled(app.settings.developer_mode);
    }
    app.machine = machine::Machine::Create(disc, *app.game, video);
    if (!app.machine)
    {
        return false;
    }
    ApplySessionRules(app);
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

void ReportMissingBodies(const machine::OverlayRegistry& overlays, bool list)
{
    const auto missing = overlays.MissingBodies();
    if (missing.empty())
    {
        return;
    }
    std::size_t total = 0;
    for (const machine::ProgramImage& image : overlays.All())
    {
        total += image.functions.size();
    }
    core::Log::Print(list ? core::Log::Level::Info : core::Log::Level::Debug, "game",
                     "{} of {} game functions have no native body yet; --list-missing names them",
                     missing.size(), total);
    if (list)
    {
        for (const machine::ImageFunction* f : missing)
        {
            core::Log::Info("game", "no native body for \"{}\" at 0x{:08X}", f->name, f->address);
        }
    }
}

// The machine was created before platform init chose the software renderer.
static bool AdoptHostRenderer(Session& app, psx::IDiscSource& disc)
{
    if (!frontend::SoftwareRendering())
    {
        return true;
    }
    if (app.first_run_defaults && !app.options.vanilla)
    {
        const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
        ApplyHardwareDefaultSettings(app.settings, {.logical_cpus = hw.logical_cpus,
                                                    .system_ram_mib = hw.system_ram_mib,
                                                    .software_renderer = true,
                                                    .steam_deck = hw.steam_deck});
        (void)ApplyCliSettingOverrides(app.options, app.settings);
        app.launch_overrides.launch = app.settings;
    }
    if (!CreateOrResetMachine(app, disc, frontend::HostVideo()))
    {
        return false;
    }
    frontend::ShowHostWarningDialog(
        "Software rendering",
        "Vulkan is unavailable or BOF3_RENDERER=software is set, so this session uses software "
        "rendering. The settings menu and overlay, widescreen, upscaling, video filters and frame "
        "interpolation are unavailable. Saved gameplay settings and cheats stay active but cannot "
        "be changed. For the original rules, start with --vanilla; it uses no save folder unless "
        "BOF3_SAVE_DIR is set.");
    return true;
}

#ifdef ENGINE_MOD_MANAGER
static void InstallOpeningIfAvailable(const Session& app)
{
    if (app.options.vanilla || app.settings.skip_logo || !app.asset_vfs)
    {
        return;
    }
    const bool buffered = !app.options.unthrottled && !frontend::IsHeadlessMode() &&
                          !frontend::IsWindowlessVideoDriver();
    // PhysFS mounts are process-wide. A temporary second mount of the same pack
    // would unmount the session's XA and EMI entries when the logo is selected.
    OpeningTier tier = app.options.opening_tier;
    if (!app.options.opening_tier_given)
    {
        switch (app.settings.opening_movie_tier)
        {
        case 1:
            tier = OpeningTier::Native;
            break;
        case 2:
            tier = OpeningTier::Small;
            break;
        case 3:
            tier = OpeningTier::Hd;
            break;
        case 4:
            tier = OpeningTier::Qhd;
            break;
        default:
            tier = OpeningTier::Auto;
            break;
        }
    }
    media::InstallOpening(*app.asset_vfs, tier, buffered);
}
#endif

static bool PrepareHost(Session& app, psx::IDiscSource& disc)
{
    if (!frontend::InitHostPlatform() || !AdoptHostRenderer(app, disc))
    {
        return false;
    }
#ifdef ENGINE_MOD_MANAGER
  #ifdef ENGINE_TEXTURE_PACK
    if (!InstallTextures(app.options, &app.settings, &app.disk_worker, app.mods.TexturePackPaths()))
    {
        return false;
    }
  #endif
    InstallOpeningIfAvailable(app);
#endif
    return true;
}

bool PrepareToRun(Session& app, psx::IDiscSource& disc)
{
    frontend::RegisterPostFilters();
    frontend::RegisterTextureUpscaler();
    ApplyRuntimeCliHints(app);
    if (app.options.internal_res_given)
    {
        app.settings.internal_res = EffectiveInternalRes(app.options, app.settings);
    }
    frontend::SetHeadlessMode(!Windowed(app.options));
    ApplyRuntimeSettings(app.settings, Windowed(app.options) ? &app.live_audio : nullptr);
    SyncEffectiveMotion(app);
    app.live_audio.SetOutputMuted(app.options.headless || app.options.offscreen ||
                                  app.settings.mute_output);
    frontend::SetWindowTitle(std::string(app.game->title).c_str());
    if (app.options.headless || app.options.unthrottled || !app.options.dump_at.empty())
    {
        frontend::SetVsyncMode(frontend::kVsyncLimitless);
    }
    if (!PrepareHost(app, disc) || !EnableRunFeatures(app))
    {
        return false;
    }
    if (Windowed(app.options))
    {
        InstallWindowedServices(app, disc, frontend::HostVideo());
        SyncEffectiveMotion(app);
    }
    if (!OpenTelemetryOutputs(app))
    {
        return false;
    }
    BeginCrashBackupSession(app);
    psx::SetFastCdLoad(EffectiveFastCdLoad(app.options, app.settings));
    const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
    frontend::SetTextureScaleCacheBudgetBytes(
        RecommendedTextureScaleCacheBudgetBytes(hw.system_ram_mib));
    frontend::SetInternalResolution(EffectiveInternalRes(app.options, app.settings));
    UpdateFlightRuntimeSettings(app);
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
    const std::string_view init_err = frontend::LastHostInitError();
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
        ShowFatal(*app.game, sentence);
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
    app.crash_backup_restore = false;
    app.options.load_snapshot.clear();
    app.start_snapshot.reset();
    std::filesystem::path kept;
    kept = app.crash_backup.SetAsideFailedBackup();
    app.crash_backup.ResolvePendingRecovery();
    if (restart_required)
    {
        app.suspend_restore_failed = true;
    }
    core::Log::Warn("state", R"(crash backup not restored: {}; {})", reason,
                    kept.empty() ? std::string("left in place, backups paused this session")
                                 : std::format(R"(kept as "{}")", kept.string()));
    const std::string message =
        restart_required ? "Couldn't resume from the automatic backup. Please restart the game."
                         : "Couldn't resume from the automatic backup. Starting fresh.";
    HoldHangWatch(app, true);
    frontend::ShowHostWarningDialog("Recover Session", message);
    HoldHangWatch(app, false);
}

void UpdateFlightRuntimeSettings(Session& app) noexcept
{
    CCrashReporter* reporter = app.flight.Reporter();
    if (reporter == nullptr)
    {
        return;
    }
    const CheatSettings cheats = app.cheats.Settings();
    machine::RngMode rng_mode = machine::RngMode::Original;
    if (!app.options.vanilla)
    {
        rng_mode = app.machine ? app.machine->GetRngMode() : app.settings.rng_mode;
    }
    reporter->SetRuntimeSettings(CrashRuntimeSettings{
        .internal_res = frontend::GetInternalResolution(),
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
#ifdef ENGINE_MOD_MANAGER
    app.mods.SetHardcore(hardcore);
    if (hardcore)
    {
        app.scripts.reset();
    }
#endif
    OnOverlaySettingsChanged(app);
    if (hardcore)
    {
        app.cheats.Disable();
        app.rewind.Disable();
        app.fast_forward.Disable();
        app.battle_ff.Disable();
        app.fast_story.Disable();
    }
}

} // namespace engine
