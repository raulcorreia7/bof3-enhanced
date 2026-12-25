#include "app/enhanced/session_mods.h"

#include "console/cdrom/disc.h"
#include "console/gpu/scene.h"

#include "base/build_info.h"
#include "base/fs/fs.h"
#include "base/log/log.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/asset_source.h"
#include "engine/media/opening.h"
#include "engine/saves/saves.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_table.h"
#include "features/mods/mod_catalog.h"
#include "features/mods/mod_manager.h"
#include "features/mods/mod_store.h"
#include "features/mods/script/manifest.h"
#include "features/mods/script/vm.h"
#include "features/mods/script_session.h"
#include "platform/video/render_overrides.h"
#include "platform/video/texture_source.h"
#include "platform/video/weather_particles.h"
#include "platform/window/bundled_packs.h"
#include "platform/window/host.h"
#include "runtime/dev_room.h"
#include "runtime/game.h"
#include "session.h"
#include "ui/screens/overlay.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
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

#ifdef ENGINE_TEXTURE_PACK
  #include "engine/media/textures.h"
#endif

namespace runtime
{
using namespace modding;
using ui::ModStoreItem;
using ui::ModStoreUpdate;
using ui::ModStoreUpdateKind;
using ui::OverlayConfig;

struct SessionMods
{
    ModManager manager;
    std::unique_ptr<ScriptSession> scripts;
};

void SessionModsDeleter::operator()(SessionMods* ptr) const noexcept
{
    delete ptr;
}

namespace
{
SessionMods& EnsureMods(Session& app)
{
    if (!app.mods)
    {
        app.mods = SessionModsPtr(std::make_unique<SessionMods>().release());
    }
    return *app.mods;
}

constexpr int kMaxRumbleStrength = 100;
constexpr std::size_t kGlowColorSlots = 4U;

template <typename Src, typename Dst> void CopyAtmosphereFields(const Src& src, Dst& dst)
{
    dst.day_phase = src.day_phase;
    dst.sun_azimuth = src.sun_azimuth;
    dst.radiance_gain = src.radiance_gain;
    dst.radiance_reach = src.radiance_reach;
    dst.shadow_strength = src.shadow_strength;
    dst.shadow_softness = src.shadow_softness;
    dst.ao_strength = src.ao_strength;
    dst.rim_strength = src.rim_strength;
    dst.shaft_strength = src.shaft_strength;
    dst.reflection_strength = src.reflection_strength;
    dst.reflection_ripple = src.reflection_ripple;
    dst.reflection_zone_mask = src.reflection_zone_mask;
    dst.fog_density = src.fog_density;
    dst.fog_color = src.fog_color;
    dst.weather = src.weather;
    dst.color_grade = src.color_grade;
    dst.ambient_particles = src.ambient_particles;
    dst.water_effects = src.water_effects;
    dst.scene_detail = src.scene_detail;
    dst.glow_colors = src.glow_colors;
}

platform::gfx::RenderAtmosphereOverride ToFrontendAtmosphere(const modding::RenderAtmosphereSpec& s)
{
    platform::gfx::RenderAtmosphereOverride out;
    if (s.region.has_value())
    {
        out.region = static_cast<SceneEnvironment>(*s.region);
    }
    CopyAtmosphereFields(s, out);
    return out;
}

modding::RenderAtmosphereSpec ToModAtmosphere(const platform::gfx::RenderAtmosphereOverride& a)
{
    modding::RenderAtmosphereSpec out;
    if (a.region.has_value())
    {
        out.region = static_cast<int>(*a.region);
    }
    CopyAtmosphereFields(a, out);
    return out;
}

template <typename Fn> void RunIfNotVanilla(const Session& app, Fn&& fn)
{
    if (!app.options.vanilla)
    {
        fn();
    }
}

template <typename T, typename Fn> T ReturnIfNotVanilla(const Session& app, T fallback, Fn&& fn)
{
    return app.options.vanilla ? fallback : fn();
}

void WireSpellAndGlowCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_set_spell_rule =
        [&app](std::uint16_t module_id, const modding::RenderSpellRuleSpec& spec)
    {
        RunIfNotVanilla(app,
                        [&]
                        {
                            platform::gfx::SetRenderSpellRule(module_id,
                                                              {.suppress = spec.suppress,
                                                               .gain = spec.gain,
                                                               .color_tint = spec.color_tint});
                        });
    };
    cb.render_clear_spell_rule = [&app](std::uint16_t module_id)
    { RunIfNotVanilla(app, [&] { platform::gfx::ClearRenderSpellRule(module_id); }); };
    cb.render_clear_spell_rules = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearRenderSpellRules(); }); };
    cb.render_set_glow_colors = [&app](const std::array<int, kGlowColorSlots>& colors)
    {
        RunIfNotVanilla(app,
                        [&]
                        {
                            platform::gfx::RenderAtmosphereOverride patch;
                            patch.glow_colors = colors;
                            platform::gfx::SetRenderAtmosphereOverride(patch);
                        });
    };
}

void WireAtmosphereCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_get_atmosphere = []()
    { return ToModAtmosphere(platform::gfx::GetEffectiveRenderAtmosphere()); };
    cb.render_set_atmosphere = [&app](const modding::RenderAtmosphereSpec& spec)
    {
        RunIfNotVanilla(
            app, [&] { platform::gfx::SetRenderAtmosphereOverride(ToFrontendAtmosphere(spec)); });
    };
    cb.render_clear_atmosphere = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearRenderAtmosphereOverride(); }); };
    cb.render_set_area_atmosphere =
        [&app](std::uint16_t area_id, const modding::RenderAtmosphereSpec& spec)
    {
        RunIfNotVanilla(
            app,
            [&] { platform::gfx::SetRenderAreaAtmosphere(area_id, ToFrontendAtmosphere(spec)); });
    };
    cb.render_clear_area_atmosphere = [&app](std::uint16_t area_id)
    { RunIfNotVanilla(app, [&] { platform::gfx::ClearRenderAreaAtmosphere(area_id); }); };
}

void WireLightCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_upsert_light = [&app](const modding::RenderDynamicLightSpec& spec) -> std::uint32_t
    {
        return ReturnIfNotVanilla(
            app, 0U,
            [&]
            {
                return platform::gfx::UpsertRenderDynamicLight({
                    .id = spec.id,
                    .space = static_cast<platform::gfx::LightSpace>(std::clamp(spec.space, 0, 2)),
                    .x = spec.x,
                    .y = spec.y,
                    .radius = spec.radius,
                    .intensity = spec.intensity,
                    .color_rgb = spec.color_rgb,
                    .flicker_amp = spec.flicker_amp,
                    .flicker_hz = spec.flicker_hz,
                    .enabled = spec.enabled,
                });
            });
    };
    cb.render_remove_light = [&app](std::uint32_t id) -> bool
    {
        return ReturnIfNotVanilla(app, false,
                                  [&] { return platform::gfx::RemoveRenderDynamicLight(id); });
    };
    cb.render_clear_lights = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearRenderDynamicLights(); }); };
    cb.render_add_vram_rule = [&app](const modding::RenderVRAMLightRuleSpec& spec) -> std::uint32_t
    {
        return ReturnIfNotVanilla(app, 0U,
                                  [&]
                                  {
                                      return platform::gfx::AddRenderVRAMLightRule({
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
                                  });
    };
    cb.render_clear_vram_rules = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearRenderVRAMLightRules(); }); };
}

platform::gfx::WeatherConfig ToFrontendWeatherConfig(const modding::WeatherSpec& spec)
{
    const platform::gfx::WeatherPreset preset =
        platform::gfx::FindWeatherPreset(spec.preset).value_or(platform::gfx::WeatherPreset::Clear);
    platform::gfx::WeatherConfig cfg =
        platform::gfx::MakeDefaultWeatherConfig(preset, spec.intensity);
    if (spec.wind_x != 0.0F)
    {
        cfg.wind_x = spec.wind_x;
    }
    if (spec.wind_y != 0.0F)
    {
        cfg.wind_y = spec.wind_y;
    }
    cfg.tint_rgb = spec.tint_rgb;
    cfg.light_gain = spec.light_gain;
    cfg.enabled = spec.enabled && preset != platform::gfx::WeatherPreset::Clear;
    return cfg;
}

void WireParticleCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.particles_emit = [&app](const modding::ParticleEmitSpec& spec) -> std::size_t
    {
        return ReturnIfNotVanilla(app, std::size_t{0U},
                                  [&]
                                  {
                                      const auto kind =
                                          platform::gfx::FindParticleKind(spec.kind).value_or(
                                              platform::gfx::ParticleKind::Ember);
                                      const auto layer =
                                          spec.layer == "effect_front"
                                              ? platform::gfx::ParticleLayer::EffectFront
                                              : platform::gfx::ParticleLayer::Effect;
                                      return platform::gfx::EmitParticles({
                                          .kind = kind,
                                          .layer = layer,
                                          .count = spec.count,
                                          .origin_x = spec.origin_x,
                                          .origin_y = spec.origin_y,
                                          .spread_x = spec.spread_x,
                                          .spread_y = spec.spread_y,
                                          .speed = spec.speed,
                                          .size = spec.size,
                                          .life_sec = spec.life_sec,
                                          .emissive = spec.emissive,
                                          .color_rgb = spec.color_rgb,
                                          .end_color_rgb = spec.end_color_rgb,
                                          .alpha_scale = spec.alpha_scale,
                                          .dir_angle_rad = spec.dir_angle_rad,
                                          .cone_half_angle_rad = spec.cone_half_angle_rad,
                                          .gravity = spec.gravity,
                                          .drag = spec.drag,
                                          .velocity_aligned = spec.velocity_aligned,
                                          .world_anchored = spec.world_anchored,
                                      });
                                  });
    };
    cb.particles_clear = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearParticles(); }); };
    cb.particles_count = []() { return platform::gfx::ActiveParticleCount(); };
}

void WireWeatherCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.weather_set = [&app](const modding::WeatherSpec& spec)
    {
        RunIfNotVanilla(app,
                        [&] { platform::gfx::SetWeatherOverride(ToFrontendWeatherConfig(spec)); });
    };
    cb.weather_clear = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearWeatherOverride(); }); };
    cb.weather_get = [](std::uint16_t area_id)
    {
        const platform::gfx::WeatherConfig cfg = platform::gfx::GetEffectiveWeather(area_id);
        return modding::WeatherSpec{
            .preset = std::string(platform::gfx::WeatherPresetName(cfg.preset)),
            .intensity = cfg.intensity,
            .wind_x = cfg.wind_x,
            .wind_y = cfg.wind_y,
            .tint_rgb = cfg.tint_rgb,
            .light_gain = cfg.light_gain,
            .enabled = cfg.enabled,
        };
    };
    cb.weather_set_area = [&app](std::uint16_t area_id, const modding::WeatherSpec& spec)
    {
        RunIfNotVanilla(
            app,
            [&] { platform::gfx::SetAreaWeatherOverride(area_id, ToFrontendWeatherConfig(spec)); });
    };
    cb.weather_clear_area = [&app](std::uint16_t area_id)
    { RunIfNotVanilla(app, [&] { platform::gfx::ClearAreaWeatherOverride(area_id); }); };
    cb.weather_clear_all = []() { platform::gfx::ClearWeatherModOverrides(); };
    WireParticleCallbacks(app, cb);
}

void WireMaterialCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.render_set_material = [&app](std::string_view key, const modding::RenderMaterialSpec& spec)
    {
        RunIfNotVanilla(app,
                        [&]
                        {
                            platform::gfx::SetRenderMaterialProfile(
                                key, {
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
                        });
    };
    cb.render_clear_material = [&app](std::string_view key)
    { RunIfNotVanilla(app, [&] { platform::gfx::ClearRenderMaterialProfile(key); }); };
    cb.render_clear_materials = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ClearRenderMaterialProfiles(); }); };
    cb.render_reload = [&app]()
    { RunIfNotVanilla(app, [] { platform::gfx::ReloadRenderOverrides(); }); };
    cb.render_clear_all = []() { platform::gfx::ClearRenderModOverrides(); };
    WireWeatherCallbacks(app, cb);
}

void WireHostSettingsCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.host_setting_get = [&app](std::string_view id) -> std::optional<std::string>
    {
        const SettingSpec* spec = FindSetting(id);
        return spec != nullptr ? std::optional<std::string>(FormatSettingValue(app.settings, id))
                               : std::nullopt;
    };
    cb.host_setting_set = [&app](std::string_view id, std::string_view value) -> bool
    {
        const SettingSpec* spec = FindSetting(id);
        if (spec == nullptr || (SessionAssistsLocked(app) && spec->vanilla_off))
        {
            return false;
        }
        std::string error;
        if (!ApplySettingText(app.settings, id, value, error))
        {
            return false;
        }
        ApplySessionRules(app);
        ApplyGameFixes(app);
        return true;
    };
    cb.host_setting_list = []() -> std::vector<std::string>
    {
        std::vector<std::string> ids;
        const auto table = SettingsTable();
        ids.reserve(table.size());
        for (const SettingSpec& spec : table)
        {
            ids.emplace_back(spec.id);
        }
        return ids;
    };
}

void WireDevRoomCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.dev_room_register_ext = [&app](const runtime::DevRoomExtension* ext) -> bool
    {
        return app.game != nullptr && app.game->dev_room.register_extension != nullptr &&
               app.game->dev_room.register_extension(ext);
    };
    cb.dev_room_unregister_ext = [&app](const runtime::DevRoomExtension* ext)
    {
        if (app.game != nullptr && app.game->dev_room.unregister_extension != nullptr)
        {
            app.game->dev_room.unregister_extension(ext);
        }
    };
    cb.dev_room_register_world_ext = [&app](const runtime::DevRoomWorldExtension* ext) -> bool
    {
        return app.game != nullptr && app.game->dev_room.register_world_extension != nullptr &&
               app.game->dev_room.register_world_extension(ext);
    };
    cb.dev_room_unregister_world_ext = [&app](const runtime::DevRoomWorldExtension* ext)
    {
        if (app.game != nullptr && app.game->dev_room.unregister_world_extension != nullptr)
        {
            app.game->dev_room.unregister_world_extension(ext);
        }
    };
}

void WireRumbleAndInfoCallbacks(Session& app, ScriptHostCallbacks& cb)
{
    cb.rumble = [&app](std::uint16_t low, std::uint16_t high, std::uint32_t ms)
    {
        if (Windowed(app.options) && app.options.input_script.empty() &&
            app.options.soak_seed == 0 && platform::IsWindowFocused() && !SessionAssistsLocked(app))
        {
            const auto now_ms =
                static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now().time_since_epoch())
                                               .count());
            (void)app.feedback.TriggerModRumble(low, high, ms, now_ms);
        }
    };
    // Scale once inside FeedbackMixer; ScriptSession only needs the on/off gate.
    cb.rumble_strength = [&app]()
    { return app.settings.vibration_strength > 0 ? kMaxRumbleStrength : 0; };
    cb.assists_locked = [&app]() { return SessionAssistsLocked(app); };
    cb.toast = [&app](std::string_view text, std::string_view style)
    { app.overlay.ShowToast(text, style); };
    cb.host_info = [&app]() -> modding::HostInfo
    {
        return modding::HostInfo{
            .version = std::string(core::GetBuildInfo().version),
            .region = app.game != nullptr ? std::string(app.game->region) : std::string{},
            .serial = app.game != nullptr ? std::string(app.game->serial) : std::string{},
            .developer_mode = app.settings.developer_mode,
            .vanilla = app.options.vanilla,
            .hardcore = app.achievements.Hardcore(),
        };
    };
}

ScriptHostCallbacks MakeScriptHostCallbacks(Session& app)
{
    ScriptHostCallbacks cb{};
    WireRumbleAndInfoCallbacks(app, cb);
    WireHostSettingsCallbacks(app, cb);
    WireDevRoomCallbacks(app, cb);
    WireSpellAndGlowCallbacks(app, cb);
    WireAtmosphereCallbacks(app, cb);
    WireLightCallbacks(app, cb);
    WireMaterialCallbacks(app, cb);
    return cb;
}

std::string SaveModSelection(const Session& app)
{
    if (!app.mods)
    {
        return {};
    }
    auto manifest = app.mods->manager.Manifest();
    if (!manifest.empty())
    {
        manifest += std::format("victory_seed={}\n", app.options.victory_seed);
    }
    return manifest;
}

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
    std::filesystem::path primary = dir / std::format("{}.pk4", id);
    if (std::filesystem::exists(primary, ec) && !ec)
    {
        return primary;
    }
    std::filesystem::path prefixed = dir / std::format("bof3-{}.pk4", id);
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
                               const std::filesystem::path& dir, std::string_view engine_ver,
                               const ModStoreWorker* worker = nullptr)
{
    const ModManager& mgr = app.mods->manager;
    const std::filesystem::path pk4 = FindInstalledPackPath(mgr, dir, entry.id);
    const bool exists = !pk4.empty();
    std::string installed_ver = FindInstalledModVersion(mgr, entry.id);
    const std::string installed_sha = ReadInstalledPackSha(pk4, exists);
    const ModUpdateStatus status = CheckModUpdateStatus(entry, installed_ver, exists, installed_sha,
                                                        modding::kAPIRevision, engine_ver);
    std::string badge = status.badge;
    if (badge.empty() && !exists && entry.default_enabled)
    {
        badge = "Default On";
    }
    else if (badge.empty() && !exists && entry.category == "movie")
    {
        badge = "Optional";
    }
    bool install_pending = false;
    std::string transfer_phase;
    if (worker != nullptr)
    {
        const PackState pack = worker->Pack(entry.id);
        if (pack.IsBusy())
        {
            install_pending = true;
            if (pack.TransferPhase() != PackTransferPhase::Idle)
            {
                transfer_phase = std::string(ToString(pack.TransferPhase()));
            }
        }
    }
    return ModStoreItem{
        .id = entry.id,
        .name = entry.name,
        .description = entry.description,
        .version = entry.version,
        .installed_version = std::move(installed_ver),
        .category = entry.category,
        .badge = std::move(badge),
        .transfer_phase = std::move(transfer_phase),
        .incompatible_reason = status.reason,
        .thumbnail_sprite = {},
        .banner_sprite = {},
        .bytes = entry.bytes,
        .restart_required = entry.restart_required,
        .installed = exists,
        .update_available = status.state == ModUpdateState::UpdateAvailable,
        .incompatible = status.state == ModUpdateState::Incompatible,
        .install_pending = install_pending,
    };
}

std::vector<ModStoreItem> BuildStoreItems(const Session& app,
                                          const std::vector<StorePackEntry>& entries,
                                          const ModStoreWorker* worker = nullptr)
{
    std::vector<ModStoreItem> items;
    items.reserve(entries.size());
    const std::filesystem::path dir = app.mods->manager.Directory();
    const std::string_view engine_ver = core::GetBuildInfo().version;
    for (const StorePackEntry& entry : entries)
    {
        items.push_back(BuildModStoreItem(app, entry, dir, engine_ver, worker));
    }
    return items;
}

std::vector<std::string> InstalledModIDs(const ModManager& mgr)
{
    std::vector<std::string> ids;
    ids.reserve(mgr.Items().size());
    for (const InstalledMod& item : mgr.Items())
    {
        ids.push_back(item.pack.id);
    }
    return ids;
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
    update.items = BuildStoreItems(app, result.catalog);
    return update;
}

[[nodiscard]] bool CanAutoRefreshStore(const Session& app) noexcept
{
    return !app.options.vanilla && !app.options.headless && !app.options.offscreen &&
           !platform::IsHeadlessMode() && !platform::IsWindowlessVideoDriver() &&
           app.settings.content_enabled;
}

[[nodiscard]] std::optional<std::size_t> FindModIndex(const ModManager& mgr, std::string_view id)
{
    const auto& items = mgr.Items();
    for (std::size_t i = 0U; i < items.size(); ++i)
    {
        if (items[i].pack.id == id)
        {
            return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool ReloadFreshPack(ModManager& mgr, std::string_view id,
                                   const std::filesystem::path& pk4,
                                   std::span<const std::uint8_t> bytes, ModStoreUpdate& update)
{
    const std::filesystem::path staged = mgr.Directory() / std::format(".{}.pk4.staging", id);
    std::error_code ec;
    std::filesystem::remove(staged, ec);
    ec.clear();
    std::filesystem::rename(pk4, staged, ec);
    const bool staged_ok = !ec;
    if (mgr.Install(id, bytes))
    {
        if (staged_ok)
        {
            std::filesystem::remove(staged, ec);
        }
        return true;
    }
    if (staged_ok && !ReadBundleFile(staged).empty())
    {
        ec.clear();
        std::filesystem::rename(staged, pk4, ec);
        if (!ec)
        {
            update.ok = true;
            if (!update.message.contains("restart"))
            {
                update.message += " (restart to apply)";
            }
            return false;
        }
    }
    std::filesystem::remove(staged, ec);
    std::filesystem::remove(pk4, ec);
    update.ok = false;
    update.message = "Downloaded pack could not be loaded";
    return false;
}

[[nodiscard]] bool ReloadExistingPack(ModManager& mgr, std::size_t existing_index,
                                      std::string_view id, const std::filesystem::path& pk4,
                                      std::span<const std::uint8_t> bytes, ModStoreUpdate& update)
{
    const std::filesystem::path existing_path = mgr.Items()[existing_index].pack.source_path;
    std::error_code ec;
    if (!mgr.Install(id, bytes))
    {
        if (existing_path != pk4)
        {
            std::filesystem::remove(pk4, ec);
        }
        update.ok = false;
        update.message = "Downloaded pack could not be loaded";
        return false;
    }
    if (const auto updated_index = FindModIndex(mgr, id))
    {
        if (mgr.Items()[*updated_index].pack.source_path != pk4)
        {
            std::filesystem::remove(pk4, ec);
        }
    }
    return true;
}

void EnableDefaultPack(Session& app, std::string_view id, bool was_present,
                       bool catalog_default_enabled)
{
    ModManager& mgr = app.mods->manager;
    const auto idx = FindModIndex(mgr, id);
    if (!idx)
    {
        return;
    }
    const InstalledMod& item = mgr.Items()[*idx];
    const bool asset_default = (item.pack.default_enabled || catalog_default_enabled) &&
                               !item.pack.mod.has_value() && item.pack.scripts.empty() &&
                               !item.pack.native.has_value();
    if (!was_present && !item.enabled && !app.options.vanilla && !SessionAssistsLocked(app) &&
        asset_default)
    {
        (void)mgr.Toggle(*idx, app.settings, app.launch_overrides);
    }
#ifdef ENGINE_TEXTURE_PACK
    if (mgr.Items()[*idx].enabled && mgr.Items()[*idx].pack.textures)
    {
        platform::gfx::SetTextureModPacks(mgr.TexturePackPaths());
    }
#endif
}

ModStoreUpdate MakeInstallUpdate(Session& app, ModStoreWorker& worker, const ModStoreResult& result)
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
        if (update.message.empty())
        {
            update.message = std::format("Failed to install {}", result.id);
        }
        update.items = BuildStoreItems(app, worker.Entries(), &worker);
        return update;
    }
    ModManager& mgr = app.mods->manager;
    const std::filesystem::path pk4 = mgr.Directory() / std::format("{}.pk4", result.id);
    const auto bytes = core::ReadFileBytes(pk4);
    if (!bytes)
    {
        update.ok = false;
        update.message = "Downloaded pack could not be read";
        worker.FailInstall(result.id, update.message, result.previous_status);
        update.items = BuildStoreItems(app, worker.Entries(), &worker);
        return update;
    }
    const auto existing_index = FindModIndex(mgr, result.id);
    const bool was_present = existing_index.has_value();
    const bool reloaded =
        was_present ? ReloadExistingPack(mgr, *existing_index, result.id, pk4, *bytes, update)
                    : ReloadFreshPack(mgr, result.id, pk4, *bytes, update);
    if (reloaded)
    {
        EnableDefaultPack(app, result.id, was_present, result.default_enabled);
        worker.SetInstalled(InstalledModIDs(mgr));
    }
    else if (!update.ok)
    {
        worker.FailInstall(result.id, update.message, result.previous_status);
    }
    update.items = BuildStoreItems(app, worker.Entries(), &worker);
    return update;
}

ModStoreUpdate HandleStoreResult(Session& app, ModStoreWorker& worker, const ModStoreResult& result)
{
    if (result.task == ModStoreTask::RefreshCatalog)
    {
        if (result.ok)
        {
            worker.SetInstalled(InstalledModIDs(app.mods->manager));
        }
        return MakeCatalogUpdate(app, result);
    }
    return MakeInstallUpdate(app, worker, result);
}

void EmitCatalogIfChanged(const Session& app, const ModStoreWorker& worker,
                          std::uint64_t& last_revision, std::vector<ModStoreUpdate>& updates)
{
    const std::uint64_t current_rev = worker.Revision();
    if (!updates.empty() || current_rev <= last_revision)
    {
        last_revision = std::max(last_revision, current_rev);
        return;
    }
    const auto catalog = worker.Entries();
    if (!catalog.empty() && worker.Status() == CatalogStatus::Ready)
    {
        updates.push_back(ModStoreUpdate{
            .kind = ModStoreUpdateKind::Catalog,
            .ok = true,
            .id = {},
            .message = {},
            .items = BuildStoreItems(app, catalog, &worker),
        });
    }
    last_revision = current_rev;
}

std::vector<ModStoreUpdate> PollModStoreUpdates(Session& app, ModStoreWorker& worker,
                                                std::uint64_t& last_revision)
{
    std::vector<ModStoreUpdate> updates;
    for (const ModStoreResult& result : worker.Poll())
    {
        updates.push_back(HandleStoreResult(app, worker, result));
        last_revision = std::max(last_revision, result.revision);
    }
    EmitCatalogIfChanged(app, worker, last_revision, updates);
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
    auto worker =
        std::make_shared<ModStoreWorker>(app.mods->manager.Directory(), std::move(sources));
    worker->SetInstalled(InstalledModIDs(app.mods->manager));
    auto last_revision = std::make_shared<std::uint64_t>(0U);
    config.mods.store_refresh_async = [worker] { return worker->RequestRefresh(); };
    config.mods.store_install_async = [worker](std::string_view id)
    { return worker->RequestInstall(id); };
    config.mods.store_busy = [worker] { return worker->Busy(); };
    config.mods.store_remove = [&app, worker](std::string_view id) -> std::pair<bool, std::string>
    {
        auto& mgr = EnsureMods(app).manager;
        const bool removed_mgr = mgr.Remove(id, app.settings, app.launch_overrides);
        const StoreActionResult res = RemoveInstalledMod(id, mgr.Directory());
        if (removed_mgr || res.ok)
        {
#ifdef ENGINE_TEXTURE_PACK
            platform::gfx::SetTextureModPacks(mgr.TexturePackPaths());
#endif
            worker->MarkRemoved(id);
            return {true, res.ok ? res.message : std::format("Removed {}.pk4", id)};
        }
        return {false, res.message};
    };
    config.mods.store_poll = [&app, worker, last_revision]
    { return PollModStoreUpdates(app, *worker, *last_revision); };
    if (CanAutoRefreshStore(app))
    {
        (void)worker->RequestRefresh();
    }
}

void InstallOpeningIfAvailable(const Session& app)
{
    if (app.options.vanilla || app.settings.skip_logo || !app.asset_vfs)
    {
        return;
    }
    const bool buffered = !app.options.unthrottled && !platform::IsHeadlessMode() &&
                          !platform::IsWindowlessVideoDriver();
    // PhysFS mounts are process-wide. A temporary second mount of the same pack
    // would unmount the session's XA and EMI entries when the logo is selected.
    OpeningTier tier = app.options.opening_tier;
    if (!app.options.opening_tier_given)
    {
        constexpr int kOpeningTierNative = 1;
        constexpr int kOpeningTierSmall = 2;
        constexpr int kOpeningTierHd = 3;
        constexpr int kOpeningTierQhd = 4;
        switch (app.settings.opening_movie_tier)
        {
        case kOpeningTierNative:
            tier = OpeningTier::Native;
            break;
        case kOpeningTierSmall:
            tier = OpeningTier::Small;
            break;
        case kOpeningTierHd:
            tier = OpeningTier::Hd;
            break;
        case kOpeningTierQhd:
            tier = OpeningTier::Qhd;
            break;
        default:
            tier = OpeningTier::Auto;
            break;
        }
    }
    platform::media::InstallOpening(*app.asset_vfs, tier, buffered);
}
} // namespace

bool OpenSessionMods(Session& app, const std::filesystem::path& exe_dir,
                     const std::filesystem::path& settings_dir)
{
    auto& mgr = EnsureMods(app).manager;
    if (!app.options.vanilla)
    {
        platform::SyncAndroidBundledPacks(exe_dir);
    }
    mgr.SetLocalization(app.localization.Layers());
    mgr.SetNativeHooks(app.game != nullptr ? app.game->native_hooks : nullptr);
    mgr.SetHardcore(app.achievements.Hardcore());
    mgr.SetUnrestrictedMods(app.options.unrestricted_mods && !app.options.vanilla &&
                            !app.achievements.Hardcore());
    const auto& cache_base = app.data_dir.empty() ? settings_dir : app.data_dir;
    if (!cache_base.empty())
    {
        mgr.SetNativeCacheDir(cache_base / "cache" / "native-mods");
    }
    return mgr.Open(app.options, exe_dir, settings_dir, app.settings, app.launch_overrides);
}

void AppendModSimulationRules(const Session& app, std::string& rules)
{
    if (!app.mods)
    {
        return;
    }
    if (const std::string mods = app.mods->manager.ActiveModSetToken(); !mods.empty())
    {
        rules += " mods=" + mods;
    }
}

void AppendModSaveEnvelope(const Session& app, std::vector<std::string>& enabled_mods)
{
    if (!app.mods)
    {
        return;
    }
    const std::string manifest = app.mods->manager.Manifest();
    std::size_t pos = 0U;
    while (pos < manifest.size())
    {
        const std::size_t nl = manifest.find('\n', pos);
        const std::string_view line = nl == std::string_view::npos
                                          ? std::string_view(manifest).substr(pos)
                                          : std::string_view(manifest).substr(pos, nl - pos);
        if (!line.empty())
        {
            enabled_mods.emplace_back(line);
        }
        pos = nl == std::string_view::npos ? manifest.size() : nl + 1U;
    }
    std::ranges::sort(enabled_mods);
}

bool HasActiveMods(const Session& app)
{
    return app.mods && !app.mods->manager.ActiveModSetToken().empty();
}

void SyncModPolicy(Session& app, bool locked)
{
    auto& mgr = EnsureMods(app).manager;
    mgr.SetAllowNativeMods((app.options.allow_native_mods || app.settings.allow_native_mods) &&
                           !locked);
    mgr.SetUnrestrictedMods(app.options.unrestricted_mods && !locked);
}

void SetModsHardcore(Session& app, bool hardcore)
{
    auto& mods = EnsureMods(app);
    mods.manager.SetHardcore(hardcore);
    if (hardcore)
    {
        mods.scripts.reset();
    }
}

void ConnectModListCallbacks(OverlayConfig& config, Session& app)
{
    auto& mods = EnsureMods(app);
    config.host.languages = mods.manager.Languages();
    config.host.language_index = [&app]() { return EnsureMods(app).manager.LanguageIndex(); };
    config.host.select_language = [&app](int i)
    { return EnsureMods(app).manager.SelectLanguage(i); };
    config.mods.count = [&app]() { return EnsureMods(app).manager.Items().size(); };
    config.mods.name = [&app](std::size_t i)
    { return EnsureMods(app).manager.Items()[i].pack.name; };
    config.mods.help = [&app](std::size_t i)
    {
        const auto& text = EnsureMods(app).manager.Items()[i].pack.description;
        return text.empty() ? std::string("Changes take effect immediately.") : text;
    };
    config.mods.enabled = [&app](std::size_t i)
    { return EnsureMods(app).manager.Items()[i].enabled; };
    config.mods.info = [&app](std::size_t i)
    {
        const auto& mod = EnsureMods(app).manager.Items()[i].pack.mod;
        return mod ? &*mod : nullptr;
    };
    config.mods.needs_consent = [&app](std::size_t i)
    { return EnsureMods(app).manager.NeedsConsent(i); };
    config.mods.consent = [&app](std::size_t i) { return EnsureMods(app).manager.Consent(i); };
}

void ConnectModActionCallbacks(OverlayConfig& config, Session& app)
{
    config.mods.setting = [&app](std::size_t i, std::size_t s)
    { return EnsureMods(app).manager.SettingValue(i, s); };
    config.mods.reset_settings = [&app](std::size_t i)
    { EnsureMods(app).manager.ResetSettings(i); };
    config.mods.action = [&app](std::size_t i, std::size_t s)
    {
        auto& state = EnsureMods(app);
        const auto& item = state.manager.Items()[i];
        if (state.scripts && item.started && item.enabled)
        {
            state.scripts->Action(item.pack.id, s);
        }
    };
    config.mods.set_setting = [&app](std::size_t i, std::size_t s, int value)
    { return EnsureMods(app).manager.SetSetting(i, s, value); };
    config.mods.toggle = [&app](std::size_t i)
    {
        auto& mgr = EnsureMods(app).manager;
        if (!mgr.Toggle(i, app.settings, app.launch_overrides))
        {
            return false;
        }
#ifdef ENGINE_TEXTURE_PACK
        platform::gfx::SetTextureModPacks(mgr.TexturePackPaths());
#endif
        return true;
    };
    config.mods.manifest = [&app]() { return SaveModSelection(app); };
}

ScriptSession* EnsureScriptSession(Session& app)
{
    if (app.game == nullptr || app.game->scripts == nullptr)
    {
        return nullptr;
    }
    auto& state = EnsureMods(app);
    if (!state.scripts)
    {
        state.scripts =
            std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
        state.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
    }
    return state.scripts.get();
}

std::string FormatLoadedScriptMods(const Session& app)
{
    if (!app.mods || !app.mods->scripts)
    {
        return "no script mods loaded";
    }
    const auto loaded = app.mods->scripts->LoadedMods();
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
}

std::pair<bool, std::string> EvalConsoleLua(Session& app, std::string_view code)
{
    ScriptSession* scripts = EnsureScriptSession(app);
    if (scripts == nullptr)
    {
        return {false, "script bridge unavailable"};
    }
    const auto res = scripts->EvalRepl(code, app.settings.developer_mode);
    return res ? std::pair{true, *res} : std::pair{false, res.error()};
}

std::string ReloadConsoleMods(Session& app)
{
    ScriptSession* scripts = EnsureScriptSession(app);
    if (scripts == nullptr)
    {
        return "script bridge unavailable";
    }
    scripts->Load(EnsureMods(app).manager, app.options.victory_seed);
    return std::format("reloaded {} script mod(s)", scripts->LoadedMods().size());
}

void ConnectConsoleCallbacks(OverlayConfig& config, Session& app)
{
    config.dev.console_eval_lua = [&app](std::string_view code)
    { return EvalConsoleLua(app, code); };
    config.dev.console_script_cmd = [&app](std::string_view name, std::string_view args)
    {
        return (app.mods && app.mods->scripts)
                   ? app.mods->scripts->ExecuteConsoleCommand(name, args)
                   : std::nullopt;
    };
    config.dev.console_script_cmds = [&app]() -> std::vector<std::pair<std::string, std::string>>
    {
        return (app.mods && app.mods->scripts) ? app.mods->scripts->ConsoleCommands()
                                               : std::vector<std::pair<std::string, std::string>>{};
    };
    config.dev.console_mods_list = [&app]() { return FormatLoadedScriptMods(app); };
    config.dev.console_mods_reload = [&app]() { return ReloadConsoleMods(app); };
}

void ConnectModOverlay(OverlayConfig& config, Session& app)
{
    auto& mods = EnsureMods(app);
    config.mods.script_hud_visible = [&app]
    { return app.mods && app.mods->scripts && app.mods->scripts->Visible(); };
    config.mods.script_hud = [&app](const auto& canvas) { app.mods->scripts->Render(canvas); };
    ConnectModListCallbacks(config, app);
    ConnectModActionCallbacks(config, app);
    ConnectConsoleCallbacks(config, app);
    if (mods.manager.CanInstall())
    {
        ConnectModStore(config, app);
    }
}

std::filesystem::path ModSelectionPath(const Session& app)
{
    return app.mods ? app.mods->manager.SelectionPath() : std::filesystem::path{};
}

bool MountSessionModAssets(Session& app, std::unique_ptr<psx::IDiscSource>& disc)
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

std::vector<std::filesystem::path> SessionMediaPacks(const Session& app)
{
    return app.mods ? app.mods->manager.SessionMediaPaths() : std::vector<std::filesystem::path>{};
}

bool InstallSessionMedia(Session& app)
{
#ifdef ENGINE_TEXTURE_PACK
    const std::vector<std::filesystem::path> paths =
        app.mods ? app.mods->manager.TexturePackPaths() : std::vector<std::filesystem::path>{};
    if (!InstallTextures(app.options, &app.settings, &app.disk_worker, paths))
    {
        return false;
    }
#endif
    InstallOpeningIfAvailable(app);
    return true;
}

void StepSessionScripts(Session& app, std::uint16_t pad_port1)
{
    if (!app.mods)
    {
        return;
    }
    if (app.mods->manager.TakeStartPending()) [[unlikely]]
    {
        if (!app.mods->manager.HasScripts())
        {
            app.mods->scripts.reset();
        }
        else if (app.game != nullptr && app.game->scripts != nullptr)
        {
            if (!app.mods->scripts)
            {
                app.mods->scripts =
                    std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
                app.mods->scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
            }
            app.mods->scripts->Load(app.mods->manager, app.options.victory_seed);
        }
    }
    if (app.mods->scripts) [[unlikely]]
    {
        app.mods->scripts->Step(app.mods->manager, pad_port1,
                                app.options.watch_mods && !app.options.mods_dir.empty(),
                                app.options.victory_seed);
    }
}

std::uint16_t ApplySessionScriptInputs(Session& app, std::uint16_t pad_port1)
{
    if (app.mods && app.mods->scripts && !SessionAssistsLocked(app)) [[unlikely]]
    {
        return app.mods->scripts->ApplyInputOverrides(pad_port1);
    }
    return pad_port1;
}

std::pair<bool, std::string> ReloadSessionScriptMods(Session& app)
{
    if (app.game == nullptr || app.game->scripts == nullptr)
    {
        return {false, "script bridge unavailable"};
    }
    SessionMods& mods = EnsureMods(app);
    if (!mods.scripts)
    {
        mods.scripts =
            std::make_unique<ScriptSession>(*app.game->scripts, app.localization.Layers());
        mods.scripts->SetHostCallbacks(MakeScriptHostCallbacks(app));
    }
    mods.scripts->Load(mods.manager, app.options.victory_seed);
    return {true, std::format("reloaded {} script mod(s)", mods.scripts->LoadedMods().size())};
}

std::vector<std::filesystem::path> SessionTexturePackPaths(const Session& app)
{
    return app.mods ? app.mods->manager.TexturePackPaths() : std::vector<std::filesystem::path>{};
}

void ResetSessionScripts(Session& app)
{
    if (app.mods)
    {
        app.mods->scripts.reset();
    }
}
} // namespace runtime
