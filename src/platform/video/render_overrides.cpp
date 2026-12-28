#include "platform/video/render_overrides.h"

#include "console/gpu/scene.h"

#include "platform/video/sdl/internal.h"
#include "platform/video/weather_particles.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace platform::gfx
{
namespace
{

constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
constexpr std::uint16_t kVRAMPageMask = 0x01FFU;
constexpr std::int64_t kMaxU16 = 0xFFFF;
constexpr int kMaxVRAMCoord = 255;
constexpr std::size_t kGlowColorSlots = 4U;
constexpr int kMaxWeatherOrGrade = 8;
constexpr int kDecBase = 10;
constexpr int kHexBase = 16;
constexpr float kMinActiveIntensity = 0.001F;
constexpr float kMaxSpellGain = 4.0F;
constexpr float kMaxRadianceGain = 3.0F;
constexpr float kMinRadianceReach = 0.25F;
constexpr float kMaxRadianceReach = 2.5F;
constexpr float kMaxShadowOrAo = 2.0F;
constexpr float kMaxRimOrShaft = 3.0F;
constexpr float kMinShadowSoftness = 0.25F;
constexpr float kMaxShadowSoftness = 3.0F;
constexpr float kMaxReflectionStrength = 1.5F;
constexpr float kMaxReflectionRipple = 3.0F;
constexpr int kMaxReflectionZoneMask = 7;
constexpr float kMaxLightRadius = 240.0F;
constexpr float kDefaultLightRadius = 32.0F;
constexpr float kMaxLightIntensity = 4.0F;
constexpr float kMaxFlickerAmp = 0.5F;
constexpr float kMaxFlickerHz = 20.0F;
constexpr float kMaxVRAMGain = 4.0F;
constexpr float kMinRoughness = 0.05F;
constexpr float kDefaultRoughness = 0.82F;
constexpr float kMaxNormalOrSpec = 2.0F;
constexpr float kMaxEmissiveGain = 4.0F;
constexpr float kMaxRimGain = 3.0F;
constexpr float kMaxAoGain = 2.0F;

constexpr std::array<std::pair<std::string_view, SceneEnvironment>, 11> kRegionNames = {{
    {"default", SceneDefault},
    {"mine", SceneMine},
    {"woods", SceneWoods},
    {"road", SceneRoad},
    {"camp", SceneCamp},
    {"water", SceneWater},
    {"desert", SceneDesert},
    {"battle", SceneBattle},
    {"map", SceneMap},
    {"outdoor", SceneOutdoor},
    {"outdoor_battle", SceneOutdoorBattle},
}};

constexpr std::array<std::pair<std::string_view, MaterialSurfaceClass>, 4> kSurfaceClasses = {{
    {"global", MaterialSurfaceClass::Global},
    {"ground", MaterialSurfaceClass::Ground},
    {"actor", MaterialSurfaceClass::Actor},
    {"raised", MaterialSurfaceClass::Raised},
}};

constexpr std::array<std::pair<std::string_view, LightSpace>, 3> kLightSpaces = {{
    {"screen", LightSpace::Screen},
    {"world", LightSpace::World},
    {"actor", LightSpace::Actor},
}};

constexpr int kRenderTOMLSchemaVersion = 1;
constexpr float kMaxImpulseDurationSec = 10.0F;
constexpr float kMaxImpulseDecayPower = 8.0F;
constexpr float kDefaultImpulseRadius = 64.0F;
constexpr float kMinImpulseDurationSec = 0.02F;
constexpr float kDefaultImpulseDurationSec = 0.35F;
constexpr float kDefaultImpulseAttackSec = 0.03F;
constexpr float kMinImpulseDecayPower = 0.5F;
constexpr float kDefaultImpulseDecayPower = 2.0F;
constexpr float kMinImpulsePhaseSec = 0.0001F;
constexpr float kMinImpulseFlicker = 0.001F;
constexpr float kTwoPi = 6.28318530718F;

constexpr std::array<std::pair<std::string_view, LightImpulsePreset>, 8> kImpulsePresetNames = {{
    {"fire", LightImpulsePreset::Fire},
    {"thunder", LightImpulsePreset::Thunder},
    {"frost", LightImpulsePreset::Frost},
    {"holy", LightImpulsePreset::Holy},
    {"earth", LightImpulsePreset::Earth},
    {"dragon", LightImpulsePreset::Dragon},
    {"wind", LightImpulsePreset::Wind},
    {"heal", LightImpulsePreset::Heal},
}};

constexpr std::array<RenderImpulseProfile, 9> kDefaultImpulseProfiles = {{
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

constexpr std::array<std::string_view, 12> kNonEmissiveSpellNames = {{
    "influence",
    "sleep",
    "silence",
    "blind",
    "confuse",
    "poison",
    "paralyze",
    "unmotivate",
    "chlorine",
    "mind_flay",
    "blunt",
    "weak",
}};

struct RuntimeOverrides
{
    ankerl::unordered_dense::map<std::uint16_t, RenderSpellRule> spell_rules;
    RenderAtmosphereOverride global_atmosphere;
    ankerl::unordered_dense::map<std::uint16_t, RenderAtmosphereOverride> area_atmosphere;
    std::vector<RenderDynamicLight> dynamic_lights;
    std::vector<RenderVRAMLightRule> vram_light_rules;
    std::array<RenderMaterialProfile, 4> surface_materials{};
    std::array<RenderImpulseProfile, 9> impulse_profiles{};
    std::array<bool, 9> has_impulse_override{};

    [[nodiscard]] bool HasDynamicLights() const noexcept
    {
        return std::ranges::any_of(dynamic_lights, [](const RenderDynamicLight& l)
                                   { return l.enabled && l.intensity > kMinActiveIntensity; });
    }

    [[nodiscard]] bool HasMaterialOverrides() const noexcept
    {
        return std::ranges::any_of(surface_materials,
                                   [](const RenderMaterialProfile& m) { return m.active; });
    }

    [[nodiscard]] bool HasAnyActive() const noexcept
    {
        return !spell_rules.empty() || !global_atmosphere.Empty() || !area_atmosphere.empty() ||
               HasDynamicLights() || !vram_light_rules.empty() || HasMaterialOverrides();
    }

    void Clear() noexcept
    {
        spell_rules.clear();
        global_atmosphere = {};
        area_atmosphere.clear();
        dynamic_lights.clear();
        vram_light_rules.clear();
        surface_materials = {};
        impulse_profiles = {};
        has_impulse_override = {};
    }
};

template <typename T>
T& UpsertEntry(std::vector<std::pair<std::uint16_t, T>>& entries, std::uint16_t id)
{
    for (auto& [existing_id, value] : entries)
    {
        if (existing_id == id)
        {
            return value;
        }
    }
    return entries.emplace_back(id, T{}).second;
}

std::mutex s_overrides_mutex;
RuntimeOverrides s_pack_overrides;
RuntimeOverrides s_script_overrides;
ankerl::unordered_dense::map<std::uint16_t, RenderAtmosphereOverride> s_builtin_area_atmosphere;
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

[[nodiscard]] float ClampFinite(float v, float lo, float hi, float fallback) noexcept
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

[[nodiscard]] std::uint32_t MaskRgb(std::uint32_t rgb) noexcept
{
    return rgb & kRgbMask;
}

void ClampOptional(std::optional<float>& field, float lo, float hi, float fallback) noexcept
{
    if (field.has_value())
    {
        field = ClampFinite(*field, lo, hi, fallback);
    }
}

void MergeOptional(auto& dst, const auto& src) noexcept
{
    if (src.has_value())
    {
        dst = src;
    }
}

void SanitizeSpellRule(RenderSpellRule& rule) noexcept
{
    rule.gain = ClampFinite(rule.gain, 0.0F, kMaxSpellGain, 1.0F);
    if (rule.color_tint.has_value())
    {
        rule.color_tint = MaskRgb(*rule.color_tint);
    }
}

void SanitizeDayPhase(std::optional<float>& phase) noexcept
{
    if (!phase.has_value())
    {
        return;
    }
    if (!std::isfinite(*phase))
    {
        phase.reset();
    }
    else
    {
        phase = *phase >= 0.0F ? std::fmod(*phase, 1.0F) : -1.0F;
    }
}

void SanitizeAtmosphere(RenderAtmosphereOverride& a) noexcept
{
    SanitizeDayPhase(a.day_phase);
    if (a.sun_azimuth.has_value() && !std::isfinite(*a.sun_azimuth))
    {
        a.sun_azimuth.reset();
    }
    ClampOptional(a.radiance_gain, 0.0F, kMaxRadianceGain, 1.0F);
    ClampOptional(a.radiance_reach, kMinRadianceReach, kMaxRadianceReach, 1.0F);
    ClampOptional(a.shadow_strength, 0.0F, kMaxShadowOrAo, 1.0F);
    ClampOptional(a.shadow_softness, kMinShadowSoftness, kMaxShadowSoftness, 1.0F);
    ClampOptional(a.ao_strength, 0.0F, kMaxShadowOrAo, 1.0F);
    ClampOptional(a.rim_strength, 0.0F, kMaxRimOrShaft, 1.0F);
    ClampOptional(a.shaft_strength, 0.0F, kMaxRimOrShaft, 1.0F);
    ClampOptional(a.reflection_strength, 0.0F, kMaxReflectionStrength, 0.0F);
    ClampOptional(a.reflection_ripple, 0.0F, kMaxReflectionRipple, 1.0F);
    if (a.reflection_zone_mask.has_value())
    {
        *a.reflection_zone_mask = std::clamp(*a.reflection_zone_mask, 0, kMaxReflectionZoneMask);
    }
    ClampOptional(a.fog_density, 0.0F, 1.0F, 0.0F);
    if (a.fog_color.has_value())
    {
        a.fog_color = MaskRgb(*a.fog_color);
    }
    if (a.ambient_color.has_value())
    {
        a.ambient_color = MaskRgb(*a.ambient_color);
    }
    if (a.key_color.has_value())
    {
        a.key_color = MaskRgb(*a.key_color);
    }
    if (a.weather.has_value())
    {
        a.weather = std::clamp(*a.weather, 0, kMaxWeatherOrGrade);
    }
    if (a.color_grade.has_value())
    {
        a.color_grade = std::clamp(*a.color_grade, 0, kMaxWeatherOrGrade);
    }
    if (a.region.has_value())
    {
        const int r = static_cast<int>(*a.region);
        if (r < static_cast<int>(SceneDefault) || r > static_cast<int>(SceneOutdoorBattle))
        {
            a.region.reset();
        }
    }
}

void SanitizeDynamicLight(RenderDynamicLight& light) noexcept
{
    light.x = std::isfinite(light.x) ? light.x : 0.0F;
    light.y = std::isfinite(light.y) ? light.y : 0.0F;
    light.radius = ClampFinite(light.radius, 1.0F, kMaxLightRadius, kDefaultLightRadius);
    light.intensity = ClampFinite(light.intensity, 0.0F, kMaxLightIntensity, 1.0F);
    light.color_rgb = MaskRgb(light.color_rgb);
    light.flicker_amp = ClampFinite(light.flicker_amp, 0.0F, kMaxFlickerAmp, 0.0F);
    light.flicker_hz = ClampFinite(light.flicker_hz, 0.0F, kMaxFlickerHz, 0.0F);
}

void SanitizeVRAMRule(RenderVRAMLightRule& rule) noexcept
{
    rule.page = static_cast<std::uint16_t>(rule.page & kVRAMPageMask);
    rule.color_rgb = MaskRgb(rule.color_rgb);
    rule.gain = ClampFinite(rule.gain, 0.0F, kMaxVRAMGain, 1.0F);
    rule.threshold = ClampFinite(rule.threshold, 0.0F, 1.0F, 0.0F);
    rule.u0 = static_cast<std::int16_t>(std::clamp<int>(rule.u0, 0, kMaxVRAMCoord));
    rule.v0 = static_cast<std::int16_t>(std::clamp<int>(rule.v0, 0, kMaxVRAMCoord));
    rule.u1 = static_cast<std::int16_t>(std::clamp<int>(rule.u1, rule.u0, kMaxVRAMCoord));
    rule.v1 = static_cast<std::int16_t>(std::clamp<int>(rule.v1, rule.v0, kMaxVRAMCoord));
}

void SanitizeMaterial(RenderMaterialProfile& mat) noexcept
{
    mat.roughness = ClampFinite(mat.roughness, kMinRoughness, 1.0F, kDefaultRoughness);
    mat.metallic = ClampFinite(mat.metallic, 0.0F, 1.0F, 0.0F);
    mat.normal_strength = ClampFinite(mat.normal_strength, 0.0F, kMaxNormalOrSpec, 0.0F);
    mat.specular_strength = ClampFinite(mat.specular_strength, 0.0F, kMaxNormalOrSpec, 0.0F);
    mat.emissive_gain = ClampFinite(mat.emissive_gain, 0.0F, kMaxEmissiveGain, 1.0F);
    mat.rim_gain = ClampFinite(mat.rim_gain, 0.0F, kMaxRimGain, 1.0F);
    mat.ao_gain = ClampFinite(mat.ao_gain, 0.0F, kMaxAoGain, 1.0F);
    mat.albedo_tint = MaskRgb(mat.albedo_tint);
}

template <typename Enum, std::size_t N>
[[nodiscard]] std::optional<Enum>
LookupEnum(const std::array<std::pair<std::string_view, Enum>, N>& table,
           std::string_view key) noexcept
{
    for (const auto& [name, value] : table)
    {
        if (key == name)
        {
            return value;
        }
    }
    return std::nullopt;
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
        const std::size_t vram_count =
            s_pack_overrides.vram_light_rules.size() + s_script_overrides.vram_light_rules.size();
        const std::size_t spell_count =
            s_pack_overrides.spell_rules.size() + s_script_overrides.spell_rules.size();
        const bool has_mat =
            s_pack_overrides.HasMaterialOverrides() || s_script_overrides.HasMaterialOverrides();
        const bool has_any = s_pack_overrides.HasAnyActive() || s_script_overrides.HasAnyActive() ||
                             !s_builtin_area_atmosphere.empty();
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
    gpu.present.scene_fade.Reset();
}

[[nodiscard]] std::optional<float> AsFloat(const toml::node& node) noexcept
{
    double raw = 0.0;
    if (const auto* real = node.as_floating_point())
    {
        raw = real->get();
    }
    else if (const auto* integer = node.as_integer())
    {
        raw = static_cast<double>(integer->get());
    }
    else
    {
        return std::nullopt;
    }
    const auto val = static_cast<float>(raw);
    return std::isfinite(val) ? std::optional<float>(val) : std::nullopt;
}

[[nodiscard]] bool SetOptFloat(std::optional<float>& dst, const toml::node& node) noexcept
{
    dst = AsFloat(node);
    return dst.has_value();
}

[[nodiscard]] bool SetFloat(float& dst, const toml::node& node) noexcept
{
    const auto f = AsFloat(node);
    if (!f)
    {
        return false;
    }
    dst = *f;
    return true;
}

[[nodiscard]] bool SetOptBool(std::optional<bool>& dst, const toml::node& node) noexcept
{
    const auto* b = node.as_boolean();
    if (b == nullptr)
    {
        return false;
    }
    dst = b->get();
    return true;
}

[[nodiscard]] bool SetBool(bool& dst, const toml::node& node) noexcept
{
    const auto* b = node.as_boolean();
    if (b == nullptr)
    {
        return false;
    }
    dst = b->get();
    return true;
}

[[nodiscard]] std::optional<std::uint16_t> ParseAreaID(std::string_view text) noexcept
{
    if (text.empty())
    {
        return std::nullopt;
    }
    int base = kDecBase;
    if (text.size() > 2U && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        base = kHexBase;
        text.remove_prefix(2U);
    }
    std::uint16_t id = 0U;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), id, base);
    if (ec != std::errc{} || ptr != text.data() + text.size())
    {
        return std::nullopt;
    }
    return id;
}

[[nodiscard]] std::optional<SceneEnvironment> ParseRegion(const toml::node& node) noexcept
{
    if (const auto* iv = node.as_integer())
    {
        const std::int64_t numeric = iv->get();
        if (numeric >= static_cast<int>(SceneDefault) &&
            numeric <= static_cast<int>(SceneOutdoorBattle))
        {
            return static_cast<SceneEnvironment>(numeric);
        }
        return std::nullopt;
    }
    if (const auto* sv = node.as_string())
    {
        return LookupEnum(kRegionNames, sv->get());
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::array<int, kGlowColorSlots>>
ParseGlowColors(const toml::node& node) noexcept
{
    const auto* arr = node.as_array();
    if (arr == nullptr)
    {
        return std::nullopt;
    }
    std::array<int, kGlowColorSlots> colors{-1, -1, -1, -1};
    const std::size_t count = std::min(arr->size(), colors.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto* elem = (*arr)[i].as_integer();
        if (elem == nullptr)
        {
            return std::nullopt;
        }
        colors[i] = static_cast<int>(elem->get());
    }
    return colors;
}

bool ApplyAtmosphereFloatField(RenderAtmosphereOverride& a, std::string_view key,
                               const toml::node& val) noexcept
{
    const std::array<std::pair<std::string_view, std::optional<float>*>, 12> fields = {{
        {"day_phase", &a.day_phase},
        {"sun_azimuth", &a.sun_azimuth},
        {"radiance_gain", &a.radiance_gain},
        {"radiance_reach", &a.radiance_reach},
        {"shadow_strength", &a.shadow_strength},
        {"shadow_softness", &a.shadow_softness},
        {"ao_strength", &a.ao_strength},
        {"rim_strength", &a.rim_strength},
        {"shaft_strength", &a.shaft_strength},
        {"reflection_strength", &a.reflection_strength},
        {"reflection_ripple", &a.reflection_ripple},
        {"fog_density", &a.fog_density},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            return SetOptFloat(*ptr, val);
        }
    }
    return false;
}

bool ApplyAtmosphereBoolField(RenderAtmosphereOverride& a, std::string_view key,
                              const toml::node& val) noexcept
{
    const std::array<std::pair<std::string_view, std::optional<bool>*>, 3> fields = {{
        {"ambient_particles", &a.ambient_particles},
        {"water_effects", &a.water_effects},
        {"scene_detail", &a.scene_detail},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            return SetOptBool(*ptr, val);
        }
    }
    return key == "environment_light" || key == "mist";
}

void ApplyAtmosphereIntField(RenderAtmosphereOverride& a, std::string_view key,
                             const toml::node& val) noexcept
{
    const auto* iv = val.as_integer();
    if (iv == nullptr)
    {
        return;
    }
    if (key == "fog_color")
    {
        a.fog_color = MaskRgb(static_cast<std::uint32_t>(iv->get()));
    }
    else if (key == "ambient_color")
    {
        a.ambient_color = MaskRgb(static_cast<std::uint32_t>(iv->get()));
    }
    else if (key == "key_color")
    {
        a.key_color = MaskRgb(static_cast<std::uint32_t>(iv->get()));
    }
    else if (key == "weather")
    {
        a.weather = static_cast<int>(iv->get());
    }
    else if (key == "color_grade")
    {
        a.color_grade = static_cast<int>(iv->get());
    }
    else if (key == "reflection_zone_mask")
    {
        a.reflection_zone_mask = static_cast<int>(iv->get());
    }
}

void ApplyAtmosphereField(RenderAtmosphereOverride& a, std::string_view key,
                          const toml::node& val) noexcept
{
    if (ApplyAtmosphereFloatField(a, key, val) || ApplyAtmosphereBoolField(a, key, val))
    {
        return;
    }
    if (key == "region")
    {
        if (const auto r = ParseRegion(val))
        {
            a.region = r;
        }
        return;
    }
    if (key == "glow_colors")
    {
        if (const auto colors = ParseGlowColors(val))
        {
            a.glow_colors = colors;
        }
        return;
    }
    ApplyAtmosphereIntField(a, key, val);
}

void ApplyAtmosphereTable(const toml::table& tbl, RenderAtmosphereOverride& a) noexcept
{
    for (const auto& [k, v] : tbl)
    {
        ApplyAtmosphereField(a, k.str(), v);
    }
}

void ParseAreaTables(const toml::table* areas, RenderOverrides& out)
{
    if (areas == nullptr)
    {
        return;
    }
    for (const auto& [k, v] : *areas)
    {
        const auto id = ParseAreaID(k.str());
        const auto* tbl = v.as_table();
        if (id && tbl != nullptr)
        {
            ApplyAtmosphereTable(*tbl, UpsertEntry(out.area_atmosphere, *id));
        }
    }
}

bool SetSpellIDField(std::uint16_t& spell_id, bool& has_id, const toml::node& val) noexcept
{
    const auto* iv = val.as_integer();
    if (iv == nullptr || iv->get() < 0 || iv->get() > kMaxU16)
    {
        return false;
    }
    spell_id = static_cast<std::uint16_t>(iv->get());
    has_id = true;
    return true;
}

void ApplySpellRuleField(RenderSpellRule& rule, std::uint16_t& spell_id, bool& has_id,
                         std::string_view key, const toml::node& val) noexcept
{
    if (key == "module_id" || key == "id")
    {
        (void)SetSpellIDField(spell_id, has_id, val);
        return;
    }
    if (key == "suppress")
    {
        (void)SetOptBool(rule.suppress, val);
        return;
    }
    if (key == "gain")
    {
        (void)SetFloat(rule.gain, val);
        return;
    }
    if (key == "color_tint" || key == "tint")
    {
        if (const auto* iv = val.as_integer())
        {
            rule.color_tint = MaskRgb(static_cast<std::uint32_t>(iv->get()));
        }
    }
}

void ApplySpellRuleTable(const toml::table& tbl, RenderOverrides& out)
{
    RenderSpellRule rule{};
    std::uint16_t spell_id = 0U;
    bool has_id = false;
    for (const auto& [k, v] : tbl)
    {
        ApplySpellRuleField(rule, spell_id, has_id, k.str(), v);
    }
    if (has_id)
    {
        SanitizeSpellRule(rule);
        UpsertEntry(out.spell_rules, spell_id) = rule;
    }
}

void ParseSpellRuleArray(const toml::array* rules, RenderOverrides& out)
{
    if (rules == nullptr)
    {
        return;
    }
    for (const toml::node& entry : *rules)
    {
        if (const auto* tbl = entry.as_table())
        {
            ApplySpellRuleTable(*tbl, out);
        }
    }
}

bool ApplyDynamicLightFloatField(RenderDynamicLight& l, std::string_view key,
                                 const toml::node& val) noexcept
{
    const std::array<std::pair<std::string_view, float*>, 6> floats = {{
        {"x", &l.x},
        {"y", &l.y},
        {"radius", &l.radius},
        {"intensity", &l.intensity},
        {"flicker_amp", &l.flicker_amp},
        {"flicker_hz", &l.flicker_hz},
    }};
    const std::span float_fields(floats);
    const auto it =
        std::ranges::find_if(float_fields, [key](const auto& e) { return e.first == key; });
    if (it == float_fields.end())
    {
        return false;
    }
    (void)SetFloat(*it->second, val);
    return true;
}

void SetLightSpaceField(RenderDynamicLight& l, const toml::node& val) noexcept
{
    const auto* sv = val.as_string();
    if (sv == nullptr)
    {
        return;
    }
    if (const auto sp = LookupEnum(kLightSpaces, sv->get()))
    {
        l.space = *sp;
    }
}

void ApplyDynamicLightField(RenderDynamicLight& l, std::string_view key,
                            const toml::node& val) noexcept
{
    if (ApplyDynamicLightFloatField(l, key, val))
    {
        return;
    }
    if (key == "space")
    {
        SetLightSpaceField(l, val);
        return;
    }
    if (key == "enabled")
    {
        (void)SetBool(l.enabled, val);
        return;
    }
    const auto* iv = val.as_integer();
    if (iv == nullptr)
    {
        return;
    }
    if (key == "id" && iv->get() > 0)
    {
        l.id = static_cast<std::uint32_t>(iv->get());
    }
    else if (key == "color" || key == "color_rgb")
    {
        l.color_rgb = MaskRgb(static_cast<std::uint32_t>(iv->get()));
    }
}

void ParseLightArray(const toml::array* lights, RenderOverrides& out)
{
    if (lights == nullptr)
    {
        return;
    }
    for (const toml::node& entry : *lights)
    {
        const auto* tbl = entry.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        RenderDynamicLight light{};
        for (const auto& [k, v] : *tbl)
        {
            ApplyDynamicLightField(light, k.str(), v);
        }
        SanitizeDynamicLight(light);
        out.dynamic_lights.push_back(light);
    }
}

void ApplyVRAMRuleIntField(RenderVRAMLightRule& r, std::string_view key, std::int64_t iv) noexcept
{
    const std::array<std::pair<std::string_view, std::int16_t*>, 4> coords = {{
        {"u0", &r.u0},
        {"v0", &r.v0},
        {"u1", &r.u1},
        {"v1", &r.v1},
    }};
    for (const auto& [name, ptr] : coords)
    {
        if (key == name)
        {
            *ptr = static_cast<std::int16_t>(iv);
            return;
        }
    }
    if (key == "id" && iv > 0)
    {
        r.id = static_cast<std::uint32_t>(iv);
    }
    else if (key == "page")
    {
        r.page = static_cast<std::uint16_t>(static_cast<std::uint64_t>(iv) & kVRAMPageMask);
    }
    else if (key == "clut")
    {
        r.clut = static_cast<std::int32_t>(iv);
    }
    else if (key == "color" || key == "color_rgb")
    {
        r.color_rgb = MaskRgb(static_cast<std::uint32_t>(iv));
    }
}

void ApplyVRAMRuleField(RenderVRAMLightRule& r, std::string_view key,
                        const toml::node& val) noexcept
{
    if (key == "gain")
    {
        (void)SetFloat(r.gain, val);
    }
    else if (key == "threshold")
    {
        (void)SetFloat(r.threshold, val);
    }
    else if (key == "battle_only")
    {
        (void)SetBool(r.battle_only, val);
    }
    else if (key == "field_only")
    {
        (void)SetBool(r.field_only, val);
    }
    else if (const auto* iv = val.as_integer())
    {
        ApplyVRAMRuleIntField(r, key, iv->get());
    }
}

void ParseVRAMRuleArray(const toml::array* rules, RenderOverrides& out)
{
    if (rules == nullptr)
    {
        return;
    }
    for (const toml::node& entry : *rules)
    {
        const auto* tbl = entry.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        RenderVRAMLightRule rule{};
        for (const auto& [k, v] : *tbl)
        {
            ApplyVRAMRuleField(rule, k.str(), v);
        }
        SanitizeVRAMRule(rule);
        out.vram_light_rules.push_back(rule);
    }
}

void ApplyMaterialField(RenderMaterialProfile& m, std::string_view key,
                        const toml::node& val) noexcept
{
    const std::array<std::pair<std::string_view, float*>, 7> fields = {{
        {"roughness", &m.roughness},
        {"metallic", &m.metallic},
        {"normal_strength", &m.normal_strength},
        {"specular_strength", &m.specular_strength},
        {"emissive_gain", &m.emissive_gain},
        {"rim_gain", &m.rim_gain},
        {"ao_gain", &m.ao_gain},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            if (SetFloat(*ptr, val))
            {
                m.active = true;
            }
            return;
        }
    }
    if (key == "albedo_tint")
    {
        if (const auto* iv = val.as_integer())
        {
            m.albedo_tint = MaskRgb(static_cast<std::uint32_t>(iv->get()));
            m.active = true;
        }
    }
}

void ApplyMaterialTable(const toml::table& tbl, RenderMaterialProfile& m) noexcept
{
    for (const auto& [k, v] : tbl)
    {
        ApplyMaterialField(m, k.str(), v);
    }
}

void ParseMaterialTables(const toml::table* materials, RenderOverrides& out) noexcept
{
    if (materials == nullptr)
    {
        return;
    }
    for (const auto& [k, v] : *materials)
    {
        const auto cls = LookupEnum(kSurfaceClasses, k.str());
        const auto* tbl = v.as_table();
        if (!cls || tbl == nullptr)
        {
            continue;
        }
        RenderMaterialProfile mat{};
        ApplyMaterialTable(*tbl, mat);
        if (mat.active)
        {
            SanitizeMaterial(mat);
            out.surface_materials[static_cast<std::size_t>(*cls)] = mat;
        }
    }
}

void SanitizeOverrides(RenderOverrides& o) noexcept
{
    for (auto& [id, rule] : o.spell_rules)
    {
        (void)id;
        SanitizeSpellRule(rule);
    }
    SanitizeAtmosphere(o.global_atmosphere);
    for (auto& [id, atmo] : o.area_atmosphere)
    {
        (void)id;
        SanitizeAtmosphere(atmo);
    }
    for (auto& light : o.dynamic_lights)
    {
        SanitizeDynamicLight(light);
    }
    for (auto& rule : o.vram_light_rules)
    {
        SanitizeVRAMRule(rule);
    }
    for (auto& mat : o.surface_materials)
    {
        if (mat.active)
        {
            SanitizeMaterial(mat);
        }
    }
}

RuntimeOverrides BuildRuntimeOverrides(const RenderOverrides& src)
{
    RuntimeOverrides o;
    o.spell_rules.reserve(src.spell_rules.size());
    for (const auto& [id, rule] : src.spell_rules)
    {
        RenderSpellRule clean = rule;
        SanitizeSpellRule(clean);
        o.spell_rules.insert_or_assign(id, clean);
    }
    o.global_atmosphere = src.global_atmosphere;
    SanitizeAtmosphere(o.global_atmosphere);
    o.area_atmosphere.reserve(src.area_atmosphere.size());
    for (const auto& [id, atmo] : src.area_atmosphere)
    {
        RenderAtmosphereOverride clean = atmo;
        SanitizeAtmosphere(clean);
        o.area_atmosphere.insert_or_assign(id, clean);
    }
    o.dynamic_lights = src.dynamic_lights;
    for (auto& light : o.dynamic_lights)
    {
        SanitizeDynamicLight(light);
    }
    o.vram_light_rules = src.vram_light_rules;
    for (auto& rule : o.vram_light_rules)
    {
        SanitizeVRAMRule(rule);
    }
    o.surface_materials = src.surface_materials;
    for (auto& mat : o.surface_materials)
    {
        if (mat.active)
        {
            SanitizeMaterial(mat);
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
    return std::ranges::any_of(dynamic_lights, [](const RenderDynamicLight& l)
                               { return l.enabled && l.intensity > kMinActiveIntensity; });
}

bool RenderOverrides::HasMaterialOverrides() const noexcept
{
    return std::ranges::any_of(surface_materials,
                               [](const RenderMaterialProfile& m) { return m.active; });
}

bool RenderOverrides::HasAnyActive() const noexcept
{
    return !spell_rules.empty() || !global_atmosphere.Empty() || !area_atmosphere.empty() ||
           HasDynamicLights() || !vram_light_rules.empty() || HasMaterialOverrides();
}

void RenderOverrides::Clear() noexcept
{
    spell_rules.clear();
    global_atmosphere = {};
    area_atmosphere.clear();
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
    SanitizeSpellRule(clean);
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

void SetRenderAtmosphereOverride(const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    SanitizeAtmosphere(clean);
    MutateOverrides([&] { s_script_overrides.global_atmosphere.MergeFrom(clean); });
}

void ClearRenderAtmosphereOverride()
{
    MutateOverrides([] { s_script_overrides.global_atmosphere = {}; });
}

void SetRenderAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    SanitizeAtmosphere(clean);
    MutateOverrides([&] { s_script_overrides.area_atmosphere[area_id].MergeFrom(clean); });
}

void ClearRenderAreaAtmosphere(std::uint16_t area_id)
{
    MutateOverrides([&] { s_script_overrides.area_atmosphere.erase(area_id); });
}

RenderAtmosphereOverride GetEffectiveRenderAtmosphere() noexcept
{
    if (!s_atomic_has_any.load(std::memory_order_acquire))
    {
        return {};
    }
    std::lock_guard lock(s_overrides_mutex);
    RenderAtmosphereOverride out = s_pack_overrides.global_atmosphere;
    out.MergeFrom(s_script_overrides.global_atmosphere);
    return out;
}

void SetBuiltinAreaAtmosphere(std::uint16_t area_id, std::string_view preset_name)
{
    const auto preset = GetBuiltinAtmospherePreset(preset_name);
    if (!preset.has_value())
    {
        return;
    }
    RenderAtmosphereOverride clean = *preset;
    SanitizeAtmosphere(clean);
    MutateOverrides([&] { s_builtin_area_atmosphere[area_id] = clean; });
}

void ClearBuiltinAreaAtmosphere()
{
    MutateOverrides([] { s_builtin_area_atmosphere.clear(); });
}

RenderAtmosphereOverride ResolveAtmosphereForArea(std::uint16_t area_id) noexcept
{
    if (!s_atomic_has_any.load(std::memory_order_acquire))
    {
        return {};
    }
    std::lock_guard lock(s_overrides_mutex);
    RenderAtmosphereOverride out{};
    if (const auto it = s_builtin_area_atmosphere.find(area_id);
        it != s_builtin_area_atmosphere.end())
    {
        out.MergeFrom(it->second);
        out.builtin_only = true;
    }
    const auto merge_override = [&out](const RenderAtmosphereOverride& patch) noexcept
    {
        if (!patch.Empty())
        {
            out.MergeFrom(patch);
            out.builtin_only = false;
        }
    };
    merge_override(s_pack_overrides.global_atmosphere);
    if (const auto it = s_pack_overrides.area_atmosphere.find(area_id);
        it != s_pack_overrides.area_atmosphere.end())
    {
        merge_override(it->second);
    }
    merge_override(s_script_overrides.global_atmosphere);
    if (const auto it = s_script_overrides.area_atmosphere.find(area_id);
        it != s_script_overrides.area_atmosphere.end())
    {
        merge_override(it->second);
    }
    return out;
}

std::uint32_t UpsertRenderDynamicLight(RenderDynamicLight light)
{
    SanitizeDynamicLight(light);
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
    SanitizeVRAMRule(rule);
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
    SanitizeMaterial(clean);
    clean.active = true;
    MutateOverrides(
        [&]
        {
            if (const auto cls = LookupEnum(kSurfaceClasses, key))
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
            if (const auto cls = LookupEnum(kSurfaceClasses, key))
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
    MutateOverrides([&] { s_pack_overrides = BuildRuntimeOverrides(pack_overrides); });
}

void ClearRenderModOverrides()
{
    MutateOverrides([] { s_script_overrides.Clear(); });
}

void ReloadRenderOverrides()
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    if (gpu.textures)
    {
        if (const auto toml = gpu.textures->ReadRenderOverridesTOML())
        {
            RenderOverrides parsed;
            if (ParseRenderOverridesTOML(*toml, parsed))
            {
                SetPackRenderOverrides(parsed);
            }
        }
        else
        {
            SetPackRenderOverrides({});
        }
    }
    platform::gfx::detail::ReleaseTexScaleCache();
    MarkRenderOverridesDirty();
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
    const std::array<const RenderMaterialProfile*, kGlowColorSlots> chain = {{
        &s_script_overrides.surface_materials[idx],
        &s_script_overrides.surface_materials[global_idx],
        &s_pack_overrides.surface_materials[idx],
        &s_pack_overrides.surface_materials[global_idx],
    }};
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

bool HasDynamicRenderLights() noexcept
{
    const bool has_override_lights =
        (s_atomic_impulses_enabled.load(std::memory_order_acquire) &&
         s_atomic_active_impulses.load(std::memory_order_acquire) > 0U) ||
        s_atomic_has_dynamic_lights.load(std::memory_order_acquire);
    return has_override_lights || HasActiveParticleLights();
}

bool HasRenderVRAMLightRules() noexcept
{
    return s_atomic_vram_rule_count.load(std::memory_order_acquire) > 0U;
}

bool HasRenderMaterialOverrides() noexcept
{
    return s_atomic_has_materials.load(std::memory_order_acquire);
}

namespace
{

void SanitizeImpulseProfile(RenderImpulseProfile& p) noexcept
{
    p.color_rgb = MaskRgb(p.color_rgb);
    p.radius = ClampFinite(p.radius, 1.0F, kMaxLightRadius, kDefaultImpulseRadius);
    p.peak_intensity = ClampFinite(p.peak_intensity, 0.0F, kMaxLightIntensity, 1.0F);
    p.duration_sec = ClampFinite(p.duration_sec, kMinImpulseDurationSec, kMaxImpulseDurationSec,
                                 kDefaultImpulseDurationSec);
    p.attack_sec = ClampFinite(p.attack_sec, 0.0F, p.duration_sec, kDefaultImpulseAttackSec);
    p.decay_power = ClampFinite(p.decay_power, kMinImpulseDecayPower, kMaxImpulseDecayPower,
                                kDefaultImpulseDecayPower);
    p.flicker_amp = ClampFinite(p.flicker_amp, 0.0F, kMaxFlickerAmp, 0.0F);
    p.flicker_hz = ClampFinite(p.flicker_hz, 0.0F, kMaxFlickerHz, 0.0F);
}

void SanitizeImpulse(RenderLightImpulse& imp) noexcept
{
    imp.x = std::isfinite(imp.x) ? imp.x : 0.0F;
    imp.y = std::isfinite(imp.y) ? imp.y : 0.0F;
    imp.color_rgb = MaskRgb(imp.color_rgb);
    imp.radius = ClampFinite(imp.radius, 1.0F, kMaxLightRadius, kDefaultImpulseRadius);
    imp.peak_intensity = ClampFinite(imp.peak_intensity, 0.0F, kMaxLightIntensity, 1.0F);
    imp.duration_sec = ClampFinite(imp.duration_sec, kMinImpulseDurationSec, kMaxImpulseDurationSec,
                                   kDefaultImpulseDurationSec);
    imp.attack_sec = ClampFinite(imp.attack_sec, 0.0F, imp.duration_sec, kDefaultImpulseAttackSec);
    imp.decay_power = ClampFinite(imp.decay_power, kMinImpulseDecayPower, kMaxImpulseDecayPower,
                                  kDefaultImpulseDecayPower);
    imp.flicker_amp = ClampFinite(imp.flicker_amp, 0.0F, kMaxFlickerAmp, 0.0F);
    imp.flicker_hz = ClampFinite(imp.flicker_hz, 0.0F, kMaxFlickerHz, 0.0F);
    imp.elapsed_sec = ClampFinite(imp.elapsed_sec, 0.0F, imp.duration_sec, 0.0F);
}

void ApplyImpulseProfileField(RenderImpulseProfile& p, std::string_view key,
                              const toml::node& fv) noexcept
{
    if (key == "color" || key == "color_rgb")
    {
        if (const auto* iv = fv.as_integer())
        {
            p.color_rgb = MaskRgb(static_cast<std::uint32_t>(iv->get()));
        }
        return;
    }
    const std::array<std::pair<std::string_view, float*>, 11> fields = {{
        {"radius", &p.radius},
        {"peak_intensity", &p.peak_intensity},
        {"intensity", &p.peak_intensity},
        {"duration_sec", &p.duration_sec},
        {"duration", &p.duration_sec},
        {"attack_sec", &p.attack_sec},
        {"attack", &p.attack_sec},
        {"decay_power", &p.decay_power},
        {"decay", &p.decay_power},
        {"flicker_amp", &p.flicker_amp},
        {"flicker_hz", &p.flicker_hz},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            (void)SetFloat(*ptr, fv);
            return;
        }
    }
}

void ParseImpulseTables(const toml::table* impulses, RenderOverrides& out) noexcept
{
    if (impulses == nullptr)
    {
        return;
    }
    for (const auto& [k, v] : *impulses)
    {
        const auto preset = LookupEnum(kImpulsePresetNames, k.str());
        const auto* tbl = v.as_table();
        if (!preset || tbl == nullptr)
        {
            continue;
        }
        const auto idx = static_cast<std::size_t>(*preset);
        RenderImpulseProfile p = kDefaultImpulseProfiles[idx];
        for (const auto& [fk, fv] : *tbl)
        {
            ApplyImpulseProfileField(p, fk.str(), fv);
        }
        SanitizeImpulseProfile(p);
        out.impulse_profiles[idx] = p;
        out.has_impulse_override[idx] = true;
    }
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        auto ca = static_cast<unsigned char>(a[i]);
        auto cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z')
        {
            ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z')
        {
            cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        }
        if (ca != cb)
        {
            return false;
        }
    }
    return true;
}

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

void ForEachActiveLightLocked(auto&& fn)
{
    for (const auto* overrides : {&s_pack_overrides, &s_script_overrides})
    {
        for (const auto& light : overrides->dynamic_lights)
        {
            if (light.enabled && light.intensity > kMinActiveIntensity)
            {
                fn(light);
            }
        }
    }
    ForEachActiveImpulseLight(fn);
}

constexpr std::array<std::pair<std::string_view, RenderAtmosphereOverride>, 13>
    kBuiltinAtmospherePresets = {{
        {"camp",
         RenderAtmosphereOverride{
             .region = SceneCamp,
             .day_phase = 0.85F,
             .radiance_gain = 1.25F,
             .radiance_reach = 1.15F,
             .shadow_strength = 0.85F,
             .ao_strength = 1.05F,
             .rim_strength = 0.90F,
             .shaft_strength = 0.40F,
             .fog_density = 0.12F,
             .fog_color = 0x2A1F18U,
             .ambient_particles = false,
         }},
        {"torch",
         RenderAtmosphereOverride{
             .region = SceneMine,
             .radiance_gain = 1.35F,
             .radiance_reach = 1.20F,
             .shadow_strength = 1.15F,
             .ao_strength = 1.20F,
             .rim_strength = 0.75F,
             .fog_density = 0.18F,
             .fog_color = 0x1D140EU,
         }},
        {"crystal",
         RenderAtmosphereOverride{
             .region = SceneMine,
             .radiance_gain = 1.30F,
             .radiance_reach = 1.25F,
             .shadow_strength = 0.90F,
             .ao_strength = 1.05F,
             .rim_strength = 1.15F,
             .shaft_strength = 0.85F,
             .fog_density = 0.15F,
             .fog_color = 0x1A2338U,
         }},
        {"sanctuary",
         RenderAtmosphereOverride{
             .region = SceneOutdoor,
             .day_phase = 0.35F,
             .radiance_gain = 1.20F,
             .radiance_reach = 1.30F,
             .shadow_strength = 0.75F,
             .ao_strength = 0.90F,
             .rim_strength = 1.10F,
             .shaft_strength = 1.25F,
             .fog_density = 0.08F,
             .fog_color = 0xEAE0C5U,
         }},
        {"lava",
         RenderAtmosphereOverride{
             .region = SceneMine,
             .radiance_gain = 1.45F,
             .radiance_reach = 1.15F,
             .shadow_strength = 1.10F,
             .ao_strength = 1.15F,
             .rim_strength = 1.05F,
             .fog_density = 0.22F,
             .fog_color = 0x3A1208U,
         }},
        {"storm",
         RenderAtmosphereOverride{
             .region = SceneOutdoor,
             .day_phase = 0.72F,
             .radiance_gain = 1.10F,
             .radiance_reach = 1.10F,
             .shadow_strength = 1.05F,
             .ao_strength = 1.15F,
             .rim_strength = 1.25F,
             .shaft_strength = 0.65F,
             .fog_density = 0.26F,
             .fog_color = 0x1E2A3AU,
             .weather = 2,
         }},
        {"dauna-mine",
         RenderAtmosphereOverride{
             .region = SceneMine,
             .radiance_gain = 1.25F,
             .shadow_strength = 0.72F,
             .ao_strength = 0.65F,
             .rim_strength = 0.35F,
             .shaft_strength = 0.18F,
             .fog_density = 0.38F,
             .fog_color = 0x26313EU,
             .ambient_color = 0x26313EU,
             .key_color = 0xF4B462U,
             .ambient_particles = true,
         }},
        {"cedar-woods",
         RenderAtmosphereOverride{
             .region = SceneWoods,
             .day_phase = 0.08F,
             .radiance_gain = 1.15F,
             .shadow_strength = 0.55F,
             .ao_strength = 0.52F,
             .rim_strength = 0.42F,
             .shaft_strength = 0.68F,
             .fog_density = 0.22F,
             .fog_color = 0x344A39U,
             .ambient_color = 0x344A39U,
             .key_color = 0xFFE8B0U,
             .ambient_particles = true,
         }},
        {"rhapala",
         RenderAtmosphereOverride{
             .region = SceneOutdoor,
             .day_phase = 0.25F,
             .radiance_gain = 1.18F,
             .shadow_strength = 0.46F,
             .ao_strength = 0.36F,
             .rim_strength = 0.50F,
             .shaft_strength = 0.40F,
             .fog_density = 0.14F,
             .fog_color = 0x587FA1U,
             .ambient_color = 0x587FA1U,
             .key_color = 0xFFF4DEU,
             .ambient_particles = true,
             .water_effects = true,
         }},
        {"desert",
         RenderAtmosphereOverride{
             .region = SceneDesert,
             .day_phase = 0.30F,
             .radiance_gain = 1.32F,
             .shadow_strength = 0.62F,
             .ao_strength = 0.30F,
             .rim_strength = 0.58F,
             .shaft_strength = 0.52F,
             .fog_density = 0.34F,
             .fog_color = 0x7F6444U,
             .ambient_color = 0x7F6444U,
             .key_color = 0xFFE4A6U,
             .weather = 7,
             .ambient_particles = true,
         }},
        {"volcano",
         RenderAtmosphereOverride{
             .region = SceneMine,
             .radiance_gain = 1.42F,
             .shadow_strength = 0.78F,
             .ao_strength = 0.70F,
             .rim_strength = 0.68F,
             .shaft_strength = 0.28F,
             .fog_density = 0.42F,
             .fog_color = 0x3F231EU,
             .ambient_color = 0x3F231EU,
             .key_color = 0xFF7F3FU,
             .weather = 6,
             .ambient_particles = true,
         }},
        {"caer-xhan",
         RenderAtmosphereOverride{
             .region = SceneOutdoor,
             .day_phase = 0.54F,
             .radiance_gain = 1.28F,
             .shadow_strength = 0.66F,
             .ao_strength = 0.58F,
             .rim_strength = 0.62F,
             .shaft_strength = 0.46F,
             .fog_density = 0.26F,
             .fog_color = 0x2C3B4FU,
             .ambient_color = 0x2C3B4FU,
             .key_color = 0x9CD9FFU,
             .weather = 8,
             .ambient_particles = true,
         }},
        {"camp-night",
         RenderAtmosphereOverride{
             .region = SceneCamp,
             .day_phase = 0.75F,
             .radiance_gain = 1.22F,
             .shadow_strength = 0.76F,
             .ao_strength = 0.60F,
             .rim_strength = 0.44F,
             .shaft_strength = 0.12F,
             .fog_density = 0.0F,
             .key_color = 0xFF9E44U,
             .weather = 0,
             .ambient_particles = false,
         }},
    }};

} // namespace

std::vector<RenderDynamicLight> GetEffectiveDynamicLights()
{
    if (!s_atomic_has_dynamic_lights.load(std::memory_order_acquire) &&
        (!s_atomic_impulses_enabled.load(std::memory_order_acquire) ||
         s_atomic_active_impulses.load(std::memory_order_acquire) == 0U))
    {
        return {};
    }
    std::lock_guard lock(s_overrides_mutex);
    std::vector<RenderDynamicLight> out;
    out.reserve(s_pack_overrides.dynamic_lights.size() + s_script_overrides.dynamic_lights.size() +
                (s_impulses_enabled ? s_active_impulse_count : 0U));
    ForEachActiveLightLocked([&](const RenderDynamicLight& light) { out.push_back(light); });
    return out;
}

std::size_t FillEffectiveDynamicLights(RenderDynamicLight* out, std::size_t capacity) noexcept
{
    return detail::FillViewLights(out, capacity, nullptr);
}

std::size_t detail::FillViewLights(RenderDynamicLight* out, std::size_t capacity,
                                   const LightViewQuery* query) noexcept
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
        ForEachActiveLightLocked(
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
                const auto weakest = std::ranges::min_element(std::span{out, count}, {},
                                                              &RenderDynamicLight::intensity);
                if (light.intensity > weakest->intensity)
                {
                    *weakest = light;
                }
            });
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

bool AreRenderImpulsesEnabled() noexcept
{
    return s_atomic_impulses_enabled.load(std::memory_order_acquire);
}

const RenderImpulseProfile& GetDefaultLightImpulseProfile(LightImpulsePreset preset) noexcept
{
    const auto idx = static_cast<std::size_t>(preset);
    return idx < kDefaultImpulseProfiles.size() ? kDefaultImpulseProfiles[idx]
                                                : kDefaultImpulseProfiles[0];
}

std::optional<LightImpulsePreset> FindLightImpulsePreset(std::string_view name) noexcept
{
    for (const auto& [label, preset] : kImpulsePresetNames)
    {
        if (EqualsIgnoreCaseAscii(name, label))
        {
            return preset;
        }
    }
    return std::nullopt;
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
        env = std::pow(1.0F - progress, std::max(kMinImpulseDecayPower, imp.decay_power));
    }
    float flicker = 1.0F;
    if (imp.flicker_amp > kMinImpulseFlicker && imp.flicker_hz > kMinImpulseFlicker)
    {
        flicker = 1.0F + imp.flicker_amp * std::sin(imp.elapsed_sec * imp.flicker_hz * kTwoPi);
    }
    return std::clamp(imp.peak_intensity * env * flicker, 0.0F, kMaxLightIntensity);
}

std::uint32_t TriggerRenderLightImpulse(RenderLightImpulse impulse)
{
    SanitizeImpulse(impulse);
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
    const float clamped_scale = ClampFinite(scale, 0.0F, 4.0F, 1.0F);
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
            profile = kDefaultImpulseProfiles[idx];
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

bool IsNonEmissiveSpellName(std::string_view spell_name) noexcept
{
    return std::ranges::any_of(kNonEmissiveSpellNames, [spell_name](std::string_view candidate)
                               { return EqualsIgnoreCaseAscii(spell_name, candidate); });
}

bool ShouldSuppressSpellLight(std::uint16_t module_id, bool is_non_emissive_status) noexcept
{
    if (const auto rule = ResolveRenderSpellRule(module_id))
    {
        if (rule->suppress.has_value())
        {
            return *rule->suppress;
        }
    }
    return is_non_emissive_status;
}

std::optional<RenderAtmosphereOverride>
GetBuiltinAtmospherePreset(std::string_view preset_name) noexcept
{
    for (const auto& [name, preset] : kBuiltinAtmospherePresets)
    {
        if (EqualsIgnoreCaseAscii(preset_name, name))
        {
            return preset;
        }
    }
    return std::nullopt;
}

std::vector<RenderVRAMLightRule> GetEffectiveVRAMLightRules()
{
    if (s_atomic_vram_rule_count.load(std::memory_order_acquire) == 0U)
    {
        return {};
    }
    std::lock_guard lock(s_overrides_mutex);
    std::vector<RenderVRAMLightRule> out;
    out.reserve(s_pack_overrides.vram_light_rules.size() +
                s_script_overrides.vram_light_rules.size());
    out.insert(out.end(), s_pack_overrides.vram_light_rules.begin(),
               s_pack_overrides.vram_light_rules.end());
    out.insert(out.end(), s_script_overrides.vram_light_rules.begin(),
               s_script_overrides.vram_light_rules.end());
    return out;
}

std::size_t FillEffectiveVRAMLightRules(RenderVRAMLightRule* out, std::size_t capacity) noexcept
{
    if (out == nullptr || capacity == 0U ||
        s_atomic_vram_rule_count.load(std::memory_order_acquire) == 0U)
    {
        return 0U;
    }
    std::lock_guard lock(s_overrides_mutex);
    std::size_t count = 0U;
    for (const auto* list :
         {&s_pack_overrides.vram_light_rules, &s_script_overrides.vram_light_rules})
    {
        for (const auto& rule : *list)
        {
            if (count >= capacity)
            {
                return count;
            }
            out[count++] = rule;
        }
    }
    return count;
}

bool ParseRenderOverridesTOML(std::string_view text, RenderOverrides& out)
{
    out.Clear();
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (const auto* schema = root.get_as<std::int64_t>("schema"))
    {
        if (schema->get() != kRenderTOMLSchemaVersion)
        {
            return false;
        }
    }
    if (const auto* atmo = root["atmosphere"].as_table())
    {
        ApplyAtmosphereTable(*atmo, out.global_atmosphere);
    }
    ParseAreaTables(root["area"].as_table(), out);
    ParseSpellRuleArray(root["spell_rules"].as_array(), out);
    ParseLightArray(root["lights"].as_array(), out);
    ParseVRAMRuleArray(root["vram_rules"].as_array(), out);
    ParseMaterialTables(root["materials"].as_table(), out);
    ParseImpulseTables(root["impulses"].as_table(), out);
    SanitizeOverrides(out);
    return true;
}

} // namespace platform::gfx
