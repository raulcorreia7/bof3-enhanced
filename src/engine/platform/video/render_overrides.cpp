#include "engine/platform/video/render_overrides.h"

#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/sdl/internal.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{
constinit const std::array<RenderImpulseProfile, 9> detail::kDefaultImpulseProfiles = {{
    {LightImpulsePreset::Custom, 0xFFFFFFU, 64.0F, 1.00F, 0.22F, 0.02F, 2.4F, 0.00F, 0.0F},
    {LightImpulsePreset::Fire, 0xFF7A1AU, 78.0F, 1.45F, 0.30F, 0.025F, 2.4F, 0.18F, 12.0F},
    {LightImpulsePreset::Thunder, 0x7CE8FFU, 110.0F, 2.10F, 0.16F, 0.01F, 3.0F, 0.30F, 18.0F},
    {LightImpulsePreset::Frost, 0x9EE7FFU, 82.0F, 1.20F, 0.32F, 0.03F, 2.2F, 0.06F, 5.0F},
    {LightImpulsePreset::Holy, 0xFFE699U, 112.0F, 1.65F, 0.36F, 0.04F, 2.2F, 0.04F, 4.0F},
    {LightImpulsePreset::Earth, 0xD48A3BU, 96.0F, 1.35F, 0.30F, 0.025F, 2.6F, 0.10F, 8.0F},
    {LightImpulsePreset::Dragon, 0xFF9C3AU, 132.0F, 1.95F, 0.44F, 0.045F, 2.3F, 0.14F, 9.0F},
    {LightImpulsePreset::Wind, 0x8CFFCEU, 72.0F, 0.95F, 0.26F, 0.025F, 2.4F, 0.08F, 8.0F},
    {LightImpulsePreset::Heal, 0xA8FFBEU, 74.0F, 1.00F, 0.30F, 0.04F, 2.2F, 0.00F, 0.0F},
}};

namespace
{

constexpr float kMinActiveIntensity = 0.001F;
constexpr float kMinImpulsePhaseSec = 0.0001F;
constexpr float kMinImpulseFlicker = 0.001F;
constexpr float kTwoPi = 6.28318530718F;

bool IsActiveLight(const RenderDynamicLight& light) noexcept
{
    return light.enabled && light.intensity > kMinActiveIntensity;
}

struct RuntimeOverrides
{
    ankerl::unordered_dense::map<std::uint16_t, RenderSpellRule> spell_rules;
    RenderAtmosphereOverride global_atmosphere;
    ankerl::unordered_dense::map<std::uint16_t, RenderAtmosphereOverride> area_atmosphere;
    std::vector<RenderDynamicLight> dynamic_lights;
    std::vector<RenderVRAMLightRule> vram_light_rules;
    ankerl::unordered_dense::map<std::uint16_t, RenderAreaLights> area_lights;
    bool has_area_lights = false;
    std::size_t area_rule_count = 0U;
    std::array<RenderMaterialProfile, 4> surface_materials{};
    std::array<RenderImpulseProfile, 9> impulse_profiles{};
    std::array<bool, 9> has_impulse_override{};

    [[nodiscard]] bool HasDynamicLights() const noexcept
    {
        return has_area_lights || std::ranges::any_of(dynamic_lights, IsActiveLight);
    }

    [[nodiscard]] const RenderAreaLights*
    AreaLights(std::optional<std::uint16_t> area) const noexcept
    {
        if (!area || area_lights.empty())
        {
            return nullptr;
        }
        const auto it = area_lights.find(*area);
        return it == area_lights.end() ? nullptr : &it->second;
    }

    [[nodiscard]] bool HasMaterialOverrides() const noexcept
    {
        return std::ranges::any_of(surface_materials,
                                   [](const RenderMaterialProfile& m) { return m.active; });
    }

    [[nodiscard]] bool HasAnyActive() const noexcept
    {
        return !spell_rules.empty() || !global_atmosphere.Empty() || !area_atmosphere.empty() ||
               HasDynamicLights() || !vram_light_rules.empty() || area_rule_count > 0U ||
               HasMaterialOverrides();
    }

    void Clear() noexcept
    {
        spell_rules.clear();
        global_atmosphere = {};
        area_atmosphere.clear();
        area_lights.clear();
        has_area_lights = false;
        area_rule_count = 0U;
        dynamic_lights.clear();
        vram_light_rules.clear();
        surface_materials = {};
        impulse_profiles = {};
        has_impulse_override = {};
    }
};

std::mutex s_overrides_mutex;
RuntimeOverrides s_pack_overrides;
RuntimeOverrides s_script_overrides;
std::array<RenderLightImpulse, kMaxActiveLightImpulses> s_impulses{};
std::size_t s_active_impulse_count = 0U;
bool s_impulses_enabled = true;
std::atomic<std::size_t> s_atomic_active_impulses{0U};
std::atomic<std::size_t> s_atomic_vram_rule_count{0U};
std::atomic<std::size_t> s_atomic_spell_rule_count{0U};
std::atomic<bool> s_atomic_impulses_enabled{true};
std::atomic<bool> s_atomic_has_dynamic_lights{false};
std::atomic<bool> s_atomic_has_materials{false};
std::atomic<bool> s_atomic_has_any{false};
std::uint32_t s_next_light_id = 1U;
std::uint32_t s_next_vram_rule_id = 1U;
std::uint32_t s_next_impulse_id = 1U;

void MergeOptional(auto& dst, const auto& src) noexcept
{
    if (src.has_value())
    {
        dst = src;
    }
}

void MarkRenderOverridesDirty() noexcept
{
    bool scene_active = false;
    bool any_active = false;
    {
        std::lock_guard lock(s_overrides_mutex);
        const bool impulse_active = s_impulses_enabled && s_active_impulse_count > 0U;
        const bool has_dyn =
            s_pack_overrides.HasDynamicLights() || s_script_overrides.HasDynamicLights();
        const std::size_t vram_count = s_pack_overrides.vram_light_rules.size() +
                                       s_pack_overrides.area_rule_count +
                                       s_script_overrides.vram_light_rules.size();
        const std::size_t spell_count =
            s_pack_overrides.spell_rules.size() + s_script_overrides.spell_rules.size();
        const bool has_mat =
            s_pack_overrides.HasMaterialOverrides() || s_script_overrides.HasMaterialOverrides();
        const bool has_any = s_pack_overrides.HasAnyActive() || s_script_overrides.HasAnyActive();
        s_atomic_active_impulses.store(s_active_impulse_count, std::memory_order_release);
        s_atomic_impulses_enabled.store(s_impulses_enabled, std::memory_order_release);
        s_atomic_has_dynamic_lights.store(has_dyn, std::memory_order_release);
        s_atomic_vram_rule_count.store(vram_count, std::memory_order_release);
        s_atomic_spell_rule_count.store(spell_count, std::memory_order_release);
        s_atomic_has_materials.store(has_mat, std::memory_order_release);
        s_atomic_has_any.store(has_any, std::memory_order_release);
        scene_active = impulse_active || has_dyn || vram_count > 0U || has_mat;
        any_active = impulse_active || has_any;
    }
    auto& gpu = platform::gfx::detail::ActiveGPU();
    gpu.present.render_overrides_scene = scene_active;
    gpu.present.render_overrides_any = any_active;
    gpu.motion_state.replay_dirty = true;
}

struct GlobalLightIndex
{
    std::uint32_t id;
    std::size_t offset;
    std::optional<std::uint16_t> matched_area{};
};

std::vector<GlobalLightIndex> IndexGlobalLights(std::span<const RenderDynamicLight> lights)
{
    std::vector<GlobalLightIndex> index;
    index.reserve(lights.size());
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        if (const auto id = lights[i].id)
        {
            index.push_back({id, i});
        }
    }
    std::ranges::sort(index, {},
                      [](const auto& light) { return std::pair{light.id, light.offset}; });
    return index;
}

void AppendGlobalLights(std::vector<RenderDynamicLight>& local,
                        std::span<const RenderDynamicLight> global, std::span<std::size_t> replaced)
{
    // Preserve authored order for equal-priority lights without probing every global per area.
    std::ranges::sort(replaced);
    std::size_t next = 0U;
    for (const auto index : replaced)
    {
        if (index >= next)
        {
            const auto kept = global.subspan(next, index - next);
            local.insert(local.end(), kept.begin(), kept.end());
            next = index + 1U;
        }
    }
    const auto tail = global.subspan(next);
    local.insert(local.end(), tail.begin(), tail.end());
}

void BuildAreaLights(RuntimeOverrides& out, const RenderOverrides& src)
{
    if (src.area_lights.empty())
    {
        return;
    }
    auto global = IndexGlobalLights(out.dynamic_lights);
    std::vector<std::size_t> replaced;
    out.area_lights.reserve(src.area_lights.size());
    for (const auto& [area, authored] : src.area_lights)
    {
        auto& scope = out.area_lights[area];
        scope.vram_light_rules = authored.vram_light_rules;
        out.area_rule_count += scope.vram_light_rules.size();
        std::ranges::for_each(scope.vram_light_rules, detail::SanitizeVRAMRule);
        if (authored.dynamic_lights.empty())
        {
            continue;
        }
        replaced.clear();
        auto& lights = scope.dynamic_lights;
        lights.reserve(authored.dynamic_lights.size() + out.dynamic_lights.size());
        for (auto light : authored.dynamic_lights)
        {
            const auto group =
                std::ranges::equal_range(global, light.id, {}, &GlobalLightIndex::id);
            const auto fields = authored.light_fields.find(light.id);
            // Direct native packs can repeat IDs. Only the first local match inherits.
            if (!group.empty() && fields != authored.light_fields.end() &&
                group.front().matched_area != area)
            {
                group.front().matched_area = area;
                detail::InheritLight(light, out.dynamic_lights[group.back().offset],
                                     fields->second);
            }
            for (const auto& match : group)
            {
                replaced.push_back(match.offset);
            }
            detail::SanitizeDynamicLight(light);
            out.has_area_lights |= IsActiveLight(light);
            lights.push_back(light);
        }
        AppendGlobalLights(lights, out.dynamic_lights, replaced);
    }
}

RuntimeOverrides BuildRuntimeOverrides(const RenderOverrides& src)
{
    RuntimeOverrides o;
    o.spell_rules.reserve(src.spell_rules.size());
    for (const auto& [id, rule] : src.spell_rules)
    {
        RenderSpellRule clean = rule;
        detail::SanitizeSpellRule(clean);
        o.spell_rules.insert_or_assign(id, clean);
    }
    o.global_atmosphere = src.global_atmosphere;
    detail::SanitizeAtmosphere(o.global_atmosphere);
    o.area_atmosphere.reserve(src.area_atmosphere.size());
    for (const auto& [id, atmo] : src.area_atmosphere)
    {
        RenderAtmosphereOverride clean = atmo;
        detail::SanitizeAtmosphere(clean);
        o.area_atmosphere.insert_or_assign(id, clean);
    }
    o.dynamic_lights = src.dynamic_lights;
    for (auto& light : o.dynamic_lights)
    {
        detail::SanitizeDynamicLight(light);
    }
    o.vram_light_rules = src.vram_light_rules;
    BuildAreaLights(o, src);
    for (auto& rule : o.vram_light_rules)
    {
        detail::SanitizeVRAMRule(rule);
    }
    o.surface_materials = src.surface_materials;
    for (auto& mat : o.surface_materials)
    {
        if (mat.active)
        {
            detail::SanitizeMaterial(mat);
        }
    }
    o.impulse_profiles = src.impulse_profiles;
    o.has_impulse_override = src.has_impulse_override;
    return o;
}

[[nodiscard]] std::uint32_t NextID(std::uint32_t& counter) noexcept
{
    const std::uint32_t id = counter++;
    if (counter == 0U)
    {
        counter = 1U;
    }
    return id;
}

} // namespace

bool RenderAtmosphereOverride::Empty() const noexcept
{
    return !region && !day_phase && !sun_azimuth && !radiance_gain && !radiance_reach &&
           !shadow_strength && !shadow_softness && !ao_strength && !rim_strength &&
           !shaft_strength && !reflection_strength && !reflection_ripple && !reflection_zone_mask &&
           !fog_density && !fog_color && !ambient_color && !key_color && !weather && !color_grade &&
           !ambient_particles && !water_effects && !scene_detail && !glow_colors;
}

void RenderAtmosphereOverride::MergeFrom(const RenderAtmosphereOverride& patch) noexcept
{
    MergeOptional(region, patch.region);
    MergeOptional(day_phase, patch.day_phase);
    MergeOptional(sun_azimuth, patch.sun_azimuth);
    MergeOptional(radiance_gain, patch.radiance_gain);
    MergeOptional(radiance_reach, patch.radiance_reach);
    MergeOptional(shadow_strength, patch.shadow_strength);
    MergeOptional(shadow_softness, patch.shadow_softness);
    MergeOptional(ao_strength, patch.ao_strength);
    MergeOptional(rim_strength, patch.rim_strength);
    MergeOptional(shaft_strength, patch.shaft_strength);
    MergeOptional(reflection_strength, patch.reflection_strength);
    MergeOptional(reflection_ripple, patch.reflection_ripple);
    MergeOptional(reflection_zone_mask, patch.reflection_zone_mask);
    MergeOptional(fog_density, patch.fog_density);
    MergeOptional(fog_color, patch.fog_color);
    MergeOptional(ambient_color, patch.ambient_color);
    MergeOptional(key_color, patch.key_color);
    MergeOptional(weather, patch.weather);
    MergeOptional(color_grade, patch.color_grade);
    MergeOptional(ambient_particles, patch.ambient_particles);
    MergeOptional(water_effects, patch.water_effects);
    MergeOptional(scene_detail, patch.scene_detail);
    MergeOptional(glow_colors, patch.glow_colors);
}

bool RenderOverrides::HasDynamicLights() const noexcept
{
    return std::ranges::any_of(dynamic_lights, IsActiveLight) ||
           std::ranges::any_of(
               area_lights, [](const auto& pair)
               { return std::ranges::any_of(pair.second.dynamic_lights, IsActiveLight); });
}

bool RenderOverrides::HasMaterialOverrides() const noexcept
{
    return std::ranges::any_of(surface_materials,
                               [](const RenderMaterialProfile& m) { return m.active; });
}

bool RenderOverrides::HasAnyActive() const noexcept
{
    return !spell_rules.empty() || !global_atmosphere.Empty() || !area_atmosphere.empty() ||
           HasDynamicLights() || !vram_light_rules.empty() || HasMaterialOverrides() ||
           std::ranges::any_of(area_lights, [](const auto& pair)
                               { return !pair.second.vram_light_rules.empty(); });
}

void RenderOverrides::Clear() noexcept
{
    spell_rules.clear();
    global_atmosphere = {};
    area_atmosphere.clear();
    area_lights.clear();
    light_names.clear();
    dynamic_lights.clear();
    vram_light_rules.clear();
    surface_materials = {};
    impulse_profiles = {};
    has_impulse_override = {};
}

void MutateOverrides(auto&& fn)
{
    {
        std::lock_guard lock(s_overrides_mutex);
        fn();
    }
    MarkRenderOverridesDirty();
}

void SetRenderSpellRule(std::uint16_t module_id, const RenderSpellRule& rule)
{
    RenderSpellRule clean = rule;
    detail::SanitizeSpellRule(clean);
    MutateOverrides([&] { s_script_overrides.spell_rules[module_id] = clean; });
}

void ClearRenderSpellRule(std::uint16_t module_id)
{
    MutateOverrides([&] { s_script_overrides.spell_rules.erase(module_id); });
}

void ClearRenderSpellRules()
{
    MutateOverrides([] { s_script_overrides.spell_rules.clear(); });
}

GlowPalette::GlowPalette(const GlowColors& rgb) noexcept : colors(rgb)
{
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    for (std::size_t i = 0; i < keys.size() && colors[i] >= 0; ++i)
    {
        const auto key = static_cast<unsigned>(colors[i]);
        const auto channel = [&](unsigned shift)
        { return detail::Color8To5((key >> shift) & detail::kByteMask); };
        keys[i] = static_cast<int>(channel(detail::kHalfWordShift) |
                                   (channel(detail::kByteShift) << kGreenShift) |
                                   (channel(0U) << kBlueShift));
    }
}

void DisplayPageState::SetEnvironment(const FieldEnvironment& env) noexcept
{
    environment = env;
    glow_override = std::optional<GlowPalette>{ResolveAtmosphereForArea(env.area_id).glow_colors};
}

namespace
{
RenderAtmosphereOverride ResolveAtmosphereLocked(std::optional<std::uint16_t> area) noexcept
{
    auto out = s_pack_overrides.global_atmosphere;
    const auto apply_area = [&](const RuntimeOverrides& source)
    {
        if (!area)
        {
            return;
        }
        out.builtin_only = false;
        const auto it = source.area_atmosphere.find(*area);
        if (it != source.area_atmosphere.end())
        {
            out.MergeFrom(it->second);
        }
    };
    apply_area(s_pack_overrides);
    out.MergeFrom(s_script_overrides.global_atmosphere);
    apply_area(s_script_overrides);
    return out;
}

RenderAtmosphereOverride ReadAtmosphere(std::optional<std::uint16_t> area) noexcept
{
    if (HasAnyRenderOverrides())
    {
        std::lock_guard lock(s_overrides_mutex);
        return ResolveAtmosphereLocked(area);
    }
    return {};
}

void MutateAtmosphere(auto&& fn)
{
    MutateOverrides(
        [&]
        {
            fn();
            // A live edit can affect either display page, including a paused scene.
            for (auto& page : detail::ActiveGPU().present.pages)
            {
                const auto atmo = ResolveAtmosphereLocked(page.environment.area_id);
                page.glow_override = std::optional<GlowPalette>{atmo.glow_colors};
            }
        });
}
} // namespace

void SetRenderAtmosphereOverride(const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    detail::SanitizeAtmosphere(clean);
    MutateAtmosphere([&] { s_script_overrides.global_atmosphere.MergeFrom(clean); });
}

void ClearRenderAtmosphereOverride()
{
    MutateAtmosphere([] { s_script_overrides.global_atmosphere = {}; });
}

void SetRenderAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    detail::SanitizeAtmosphere(clean);
    MutateAtmosphere([&] { s_script_overrides.area_atmosphere[area_id].MergeFrom(clean); });
}

void ClearRenderAreaAtmosphere(std::uint16_t area_id)
{
    MutateAtmosphere([&] { s_script_overrides.area_atmosphere.erase(area_id); });
}

RenderAtmosphereOverride GetEffectiveRenderAtmosphere() noexcept
{
    return ReadAtmosphere(std::nullopt);
}

RenderAtmosphereOverride ResolveAtmosphereForArea(std::uint16_t area_id) noexcept
{
    return ReadAtmosphere(area_id);
}

std::uint32_t UpsertRenderDynamicLight(RenderDynamicLight light)
{
    detail::SanitizeDynamicLight(light);
    std::uint32_t assigned = 0U;
    {
        std::lock_guard lock(s_overrides_mutex);
        auto& list = s_script_overrides.dynamic_lights;
        if (light.id == 0U)
        {
            light.id = NextID(s_next_light_id);
        }
        assigned = light.id;
        const auto it = std::ranges::find_if(list, [assigned](const RenderDynamicLight& e)
                                             { return e.id == assigned; });
        if (it != list.end())
        {
            *it = light;
        }
        else
        {
            list.push_back(light);
        }
    }
    MarkRenderOverridesDirty();
    return assigned;
}

bool RemoveRenderDynamicLight(std::uint32_t id)
{
    bool removed = false;
    {
        std::lock_guard lock(s_overrides_mutex);
        removed = std::erase_if(s_script_overrides.dynamic_lights,
                                [id](const RenderDynamicLight& e) { return e.id == id; }) > 0U;
    }
    if (removed)
    {
        MarkRenderOverridesDirty();
    }
    return removed;
}

void ClearRenderDynamicLights()
{
    MutateOverrides([] { s_script_overrides.dynamic_lights.clear(); });
}

std::uint32_t AddRenderVRAMLightRule(RenderVRAMLightRule rule)
{
    detail::SanitizeVRAMRule(rule);
    std::uint32_t assigned = 0U;
    MutateOverrides(
        [&]
        {
            if (rule.id == 0U)
            {
                rule.id = NextID(s_next_vram_rule_id);
            }
            assigned = rule.id;
            s_script_overrides.vram_light_rules.push_back(rule);
        });
    return assigned;
}

void ClearRenderVRAMLightRules()
{
    MutateOverrides([] { s_script_overrides.vram_light_rules.clear(); });
}

void SetRenderMaterialProfile(std::string_view key, const RenderMaterialProfile& profile)
{
    RenderMaterialProfile clean = profile;
    detail::SanitizeMaterial(clean);
    clean.active = true;
    MutateOverrides(
        [&]
        {
            if (const auto cls = detail::ParseSurfaceClass(key))
            {
                s_script_overrides.surface_materials[static_cast<std::size_t>(*cls)] = clean;
            }
        });
}

void ClearRenderMaterialProfile(std::string_view key)
{
    MutateOverrides(
        [&]
        {
            if (const auto cls = detail::ParseSurfaceClass(key))
            {
                s_script_overrides.surface_materials[static_cast<std::size_t>(*cls)] = {};
            }
        });
}

void ClearRenderMaterialProfiles()
{
    MutateOverrides([] { s_script_overrides.surface_materials = {}; });
}

void SetPackRenderOverrides(const RenderOverrides& pack_overrides)
{
    MutateAtmosphere([&] { s_pack_overrides = BuildRuntimeOverrides(pack_overrides); });
}

void ClearRenderModOverrides()
{
    MutateAtmosphere([] { s_script_overrides.Clear(); });
}

bool ReloadRenderOverrides()
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    if (gpu.textures && !gpu.textures->Reload())
    {
        return false;
    }
    platform::gfx::detail::InvalidatePresentationAssets();
    MarkRenderOverridesDirty();
    return true;
}

std::optional<RenderSpellRule> ResolveRenderSpellRule(std::uint16_t module_id)
{
    if (s_atomic_spell_rule_count.load(std::memory_order_acquire) == 0U)
    {
        return std::nullopt;
    }
    std::lock_guard lock(s_overrides_mutex);
    const auto lookup = [module_id](const RuntimeOverrides& o) -> std::optional<RenderSpellRule>
    {
        if (const auto it = o.spell_rules.find(module_id); it != o.spell_rules.end())
        {
            return it->second;
        }
        if (module_id != 0U)
        {
            if (const auto def = o.spell_rules.find(0U); def != o.spell_rules.end())
            {
                return def->second;
            }
        }
        return std::nullopt;
    };
    if (auto s = lookup(s_script_overrides))
    {
        return s;
    }
    return lookup(s_pack_overrides);
}

RenderMaterialProfile ResolveRenderMaterialForClass(MaterialSurfaceClass surface_class) noexcept
{
    if (!s_atomic_has_materials.load(std::memory_order_acquire))
    {
        return {};
    }
    std::lock_guard lock(s_overrides_mutex);
    const auto idx = static_cast<std::size_t>(surface_class);
    const auto global_idx = static_cast<std::size_t>(MaterialSurfaceClass::Global);
    const std::array chain{
        &s_script_overrides.surface_materials[idx],
        &s_script_overrides.surface_materials[global_idx],
        &s_pack_overrides.surface_materials[idx],
        &s_pack_overrides.surface_materials[global_idx],
    };
    for (const auto* candidate : chain)
    {
        if (candidate->active)
        {
            return *candidate;
        }
    }
    return {};
}

bool HasAnyRenderOverrides() noexcept
{
    return s_atomic_has_any.load(std::memory_order_acquire);
}

bool HasRenderMaterialOverrides() noexcept
{
    return s_atomic_has_materials.load(std::memory_order_acquire);
}

namespace
{

[[nodiscard]] RenderDynamicLight MakeImpulseDynamicLight(const RenderLightImpulse& imp,
                                                         float intensity) noexcept
{
    return RenderDynamicLight{
        .id = imp.id,
        .space = imp.space,
        .x = imp.x,
        .y = imp.y,
        .radius = imp.radius,
        .intensity = intensity,
        .color_rgb = imp.color_rgb,
        .flicker_amp = 0.0F,
        .flicker_hz = 0.0F,
        .enabled = true,
        .spell_derived = true,
    };
}

void ForEachActiveImpulseLight(auto&& fn) noexcept
{
    if (!s_impulses_enabled || s_active_impulse_count == 0U)
    {
        return;
    }
    for (const auto& imp : s_impulses)
    {
        if (!imp.active)
        {
            continue;
        }
        const float intensity = EvaluateLightImpulseIntensity(imp);
        if (intensity > kMinActiveIntensity)
        {
            fn(MakeImpulseDynamicLight(imp, intensity));
        }
    }
}

void ForEachActiveLightLocked(const detail::LightViewQuery* query, auto&& fn)
{
    const auto* area = query ? s_pack_overrides.AreaLights(query->field.area_id) : nullptr;
    const auto& pack = area && !area->dynamic_lights.empty() ? area->dynamic_lights
                                                             : s_pack_overrides.dynamic_lights;
    for (const auto list : {std::span<const RenderDynamicLight>{pack},
                            std::span<const RenderDynamicLight>{s_script_overrides.dynamic_lights}})
    {
        for (const auto& light : list)
        {
            if (IsActiveLight(light))
            {
                fn(light);
            }
        }
    }
    ForEachActiveImpulseLight(fn);
}

} // namespace

std::size_t detail::FillViewLights(RenderDynamicLight* out, std::size_t capacity,
                                   const LightViewQuery* query,
                                   std::size_t* before_particles) noexcept
{
    if (!out || capacity == 0U)
    {
        return 0U;
    }
    std::size_t count = 0U;
    if (s_atomic_has_dynamic_lights.load(std::memory_order_acquire) ||
        (s_atomic_impulses_enabled.load(std::memory_order_acquire) &&
         s_atomic_active_impulses.load(std::memory_order_acquire) > 0U))
    {
        std::lock_guard lock(s_overrides_mutex);
        ForEachActiveLightLocked(query,
                                 [&](RenderDynamicLight light)
                                 {
                                     if (query && !query->Project(light))
                                     {
                                         return;
                                     }
                                     if (count < capacity)
                                     {
                                         out[count++] = light;
                                         return;
                                     }
                                     // Impacts may compete with one another, but never evict a
                                     // world lamp.
                                     const auto priority = [](const RenderDynamicLight& l)
                                     { return std::pair{!l.spell_derived, l.intensity}; };
                                     const auto weakest = std::ranges::min_element(
                                         std::span{out, count}, {}, priority);
                                     if (priority(light) > priority(*weakest))
                                     {
                                         *weakest = light;
                                     }
                                 });
    }
    if (before_particles)
    {
        *before_particles = count;
    }
    // Authored and event lights take priority. Motes use spare slots only.
    if (count < capacity && (!query || query->include_particles))
    {
        const auto end = count + FillParticleLights(out + count, capacity - count);
        for (auto i = count; i < end; ++i)
        {
            if (!query || query->Project(out[i]))
            {
                out[count++] = out[i];
            }
        }
    }
    return count;
}

void SetRenderImpulsesEnabled(bool enabled) noexcept
{
    {
        std::lock_guard lock(s_overrides_mutex);
        s_impulses_enabled = enabled;
        if (!enabled)
        {
            s_impulses = {};
            s_active_impulse_count = 0U;
        }
    }
    MarkRenderOverridesDirty();
}

float EvaluateLightImpulseIntensity(const RenderLightImpulse& imp) noexcept
{
    if (!imp.active || imp.duration_sec <= 0.0F || imp.elapsed_sec >= imp.duration_sec)
    {
        return 0.0F;
    }
    float env = 1.0F;
    if (imp.attack_sec > kMinImpulsePhaseSec && imp.elapsed_sec < imp.attack_sec)
    {
        env = std::clamp(imp.elapsed_sec / imp.attack_sec, 0.0F, 1.0F);
    }
    else
    {
        const float tail_dur = std::max(kMinImpulsePhaseSec, imp.duration_sec - imp.attack_sec);
        const float progress =
            std::clamp((imp.elapsed_sec - imp.attack_sec) / tail_dur, 0.0F, 1.0F);
        env = std::pow(1.0F - progress, std::max(detail::kMinImpulseDecayPower, imp.decay_power));
    }
    float flicker = 1.0F;
    if (imp.flicker_amp > kMinImpulseFlicker && imp.flicker_hz > kMinImpulseFlicker)
    {
        flicker = 1.0F + imp.flicker_amp * std::sin(imp.elapsed_sec * imp.flicker_hz * kTwoPi);
    }
    return std::clamp(imp.peak_intensity * env * flicker, 0.0F, detail::kMaxLightIntensity);
}

std::uint32_t TriggerRenderLightImpulse(RenderLightImpulse impulse)
{
    detail::SanitizeImpulse(impulse);
    impulse.elapsed_sec = 0.0F;
    impulse.active = impulse.peak_intensity > kMinActiveIntensity;
    if (!impulse.active)
    {
        return 0U;
    }
    std::uint32_t assigned = 0U;
    {
        std::lock_guard lock(s_overrides_mutex);
        if (!s_impulses_enabled)
        {
            return 0U;
        }
        std::size_t target_idx = s_impulses.size();
        float highest_progress = -1.0F;
        std::size_t evict_idx = 0U;
        for (std::size_t i = 0U; i < s_impulses.size(); ++i)
        {
            if (!s_impulses[i].active)
            {
                target_idx = i;
                break;
            }
            const float prog =
                s_impulses[i].elapsed_sec / std::max(0.001F, s_impulses[i].duration_sec);
            if (prog > highest_progress)
            {
                highest_progress = prog;
                evict_idx = i;
            }
        }
        if (target_idx >= s_impulses.size())
        {
            target_idx = evict_idx;
        }
        else
        {
            ++s_active_impulse_count;
        }
        assigned = NextID(s_next_impulse_id);
        impulse.id = assigned;
        s_impulses[target_idx] = impulse;
    }
    MarkRenderOverridesDirty();
    return assigned;
}

std::uint32_t TriggerRenderLightImpulsePreset(std::string_view preset_name, float x, float y,
                                              LightSpace space, float scale)
{
    const auto preset = FindLightImpulsePreset(preset_name);
    if (!preset)
    {
        return 0U;
    }
    const float clamped_scale = detail::ClampFinite(scale, 0.0F, 4.0F, 1.0F);
    if (clamped_scale <= kMinActiveIntensity)
    {
        return 0U;
    }
    RenderImpulseProfile profile{};
    {
        std::lock_guard lock(s_overrides_mutex);
        const auto idx = static_cast<std::size_t>(*preset);
        if (s_script_overrides.has_impulse_override[idx])
        {
            profile = s_script_overrides.impulse_profiles[idx];
        }
        else if (s_pack_overrides.has_impulse_override[idx])
        {
            profile = s_pack_overrides.impulse_profiles[idx];
        }
        else
        {
            profile = detail::kDefaultImpulseProfiles[idx];
        }
    }
    return TriggerRenderLightImpulse(RenderLightImpulse{
        .space = space,
        .x = x,
        .y = y,
        .radius = profile.radius,
        .peak_intensity = profile.peak_intensity * clamped_scale,
        .color_rgb = profile.color_rgb,
        .duration_sec = profile.duration_sec,
        .attack_sec = profile.attack_sec,
        .decay_power = profile.decay_power,
        .flicker_amp = profile.flicker_amp,
        .flicker_hz = profile.flicker_hz,
    });
}

void StepRenderLightImpulses(float dt_sec) noexcept
{
    if (!std::isfinite(dt_sec) || dt_sec <= 0.0F ||
        s_atomic_active_impulses.load(std::memory_order_acquire) == 0U)
    {
        return;
    }
    bool changed = false;
    {
        std::lock_guard lock(s_overrides_mutex);
        if (s_active_impulse_count == 0U)
        {
            return;
        }
        std::size_t active = 0U;
        for (auto& imp : s_impulses)
        {
            if (!imp.active)
            {
                continue;
            }
            imp.elapsed_sec += dt_sec;
            if (imp.elapsed_sec >= imp.duration_sec)
            {
                imp = RenderLightImpulse{};
                changed = true;
            }
            else
            {
                ++active;
                changed = true;
            }
        }
        s_active_impulse_count = active;
    }
    if (changed)
    {
        MarkRenderOverridesDirty();
    }
}

void ClearRenderLightImpulses() noexcept
{
    if (s_atomic_active_impulses.load(std::memory_order_acquire) == 0U)
    {
        return;
    }
    bool had_any = false;
    {
        std::lock_guard lock(s_overrides_mutex);
        had_any = s_active_impulse_count > 0U;
        s_impulses = {};
        s_active_impulse_count = 0U;
    }
    if (had_any)
    {
        MarkRenderOverridesDirty();
    }
}

std::size_t ActiveRenderLightImpulseCount() noexcept
{
    return s_atomic_active_impulses.load(std::memory_order_acquire);
}

std::size_t FillEffectiveVRAMLightRules(RenderVRAMLightRule* out, std::size_t capacity,
                                        std::optional<std::uint16_t> area) noexcept
{
    if (out == nullptr || capacity == 0U ||
        s_atomic_vram_rule_count.load(std::memory_order_acquire) == 0U)
    {
        return 0U;
    }
    std::lock_guard lock(s_overrides_mutex);
    std::size_t count = 0U;
    // The mask uses the first match. Live scripts precede the area, then pack defaults.
    const auto copy = [&](std::span<const RenderVRAMLightRule> list)
    {
        const auto n = std::min(capacity - count, list.size());
        std::copy_n(list.begin(), n, out + count);
        count += n;
    };
    copy(s_script_overrides.vram_light_rules);
    if (const auto* local = s_pack_overrides.AreaLights(area))
    {
        copy(local->vram_light_rules);
    }
    copy(s_pack_overrides.vram_light_rules);
    return count;
}

} // namespace platform::gfx
