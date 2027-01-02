#include "compat/psx/gpu/scene.h"
#include "engine/core/math/hash.h"
#include "engine/core/text/strings.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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
constexpr std::size_t kRgbChannels = 3U;
constexpr std::size_t kViewCoordinates = 3U;
constexpr std::uint16_t kVRAMPageMask = 0x01FFU;
constexpr std::int64_t kMaxU16 = 0xFFFF;
constexpr int kMaxVRAMCoord = 255;
constexpr std::size_t kGlowColorSlots = 4U;
constexpr int kMaxColorGrade = 8;
constexpr int kDecBase = 10;
constexpr int kHexBase = 16;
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
constexpr float kDefaultImpulseDecayPower = 2.0F;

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

[[nodiscard]] std::uint32_t MaskRgb(std::uint32_t rgb) noexcept
{
    return rgb & kRgbMask;
}

void ClampOptional(std::optional<float>& field, float lo, float hi, float fallback) noexcept
{
    if (field.has_value())
    {
        field = detail::ClampFinite(*field, lo, hi, fallback);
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

void SanitizeImpulseProfile(auto& p) noexcept
{
    p.color_rgb = MaskRgb(p.color_rgb);
    p.radius = detail::ClampFinite(p.radius, 1.0F, kMaxLightRadius, kDefaultImpulseRadius);
    p.peak_intensity =
        detail::ClampFinite(p.peak_intensity, 0.0F, detail::kMaxLightIntensity, 1.0F);
    p.duration_sec = detail::ClampFinite(p.duration_sec, kMinImpulseDurationSec,
                                         kMaxImpulseDurationSec, kDefaultImpulseDurationSec);
    p.attack_sec =
        detail::ClampFinite(p.attack_sec, 0.0F, p.duration_sec, kDefaultImpulseAttackSec);
    p.decay_power = detail::ClampFinite(p.decay_power, detail::kMinImpulseDecayPower,
                                        kMaxImpulseDecayPower, kDefaultImpulseDecayPower);
    p.flicker_amp = detail::ClampFinite(p.flicker_amp, 0.0F, kMaxFlickerAmp, 0.0F);
    p.flicker_hz = detail::ClampFinite(p.flicker_hz, 0.0F, kMaxFlickerHz, 0.0F);
}

} // namespace

[[nodiscard]] float detail::ClampFinite(float v, float lo, float hi, float fallback) noexcept
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

void detail::SanitizeSpellRule(RenderSpellRule& rule) noexcept
{
    rule.gain = detail::ClampFinite(rule.gain, 0.0F, kMaxSpellGain, 1.0F);
    if (rule.color_tint.has_value())
    {
        rule.color_tint = MaskRgb(*rule.color_tint);
    }
}

void detail::SanitizeAtmosphere(RenderAtmosphereOverride& a) noexcept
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
        a.weather = std::clamp(*a.weather, 0, kShowersMode);
    }
    if (a.color_grade.has_value())
    {
        a.color_grade = std::clamp(*a.color_grade, 0, kMaxColorGrade);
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

void detail::SanitizeDynamicLight(RenderDynamicLight& light) noexcept
{
    light.x = std::isfinite(light.x) ? light.x : 0.0F;
    light.y = std::isfinite(light.y) ? light.y : 0.0F;
    light.radius = detail::ClampFinite(light.radius, 1.0F, kMaxLightRadius, kDefaultLightRadius);
    light.intensity = detail::ClampFinite(light.intensity, 0.0F, detail::kMaxLightIntensity, 1.0F);
    light.color_rgb = MaskRgb(light.color_rgb);
    light.flicker_amp = detail::ClampFinite(light.flicker_amp, 0.0F, kMaxFlickerAmp, 0.0F);
    light.flicker_hz = detail::ClampFinite(light.flicker_hz, 0.0F, kMaxFlickerHz, 0.0F);
}

void detail::SanitizeVRAMRule(RenderVRAMLightRule& rule) noexcept
{
    rule.page = static_cast<std::uint16_t>(rule.page & kVRAMPageMask);
    rule.color_rgb = MaskRgb(rule.color_rgb);
    rule.gain = detail::ClampFinite(rule.gain, 0.0F, kMaxVRAMGain, 1.0F);
    rule.threshold = detail::ClampFinite(rule.threshold, 0.0F, 1.0F, 0.0F);
    rule.u0 = static_cast<std::int16_t>(std::clamp<int>(rule.u0, 0, kMaxVRAMCoord));
    rule.v0 = static_cast<std::int16_t>(std::clamp<int>(rule.v0, 0, kMaxVRAMCoord));
    rule.u1 = static_cast<std::int16_t>(std::clamp<int>(rule.u1, rule.u0, kMaxVRAMCoord));
    rule.v1 = static_cast<std::int16_t>(std::clamp<int>(rule.v1, rule.v0, kMaxVRAMCoord));
}

void detail::SanitizeMaterial(RenderMaterialProfile& mat) noexcept
{
    mat.roughness = detail::ClampFinite(mat.roughness, kMinRoughness, 1.0F, kDefaultRoughness);
    mat.metallic = detail::ClampFinite(mat.metallic, 0.0F, 1.0F, 0.0F);
    mat.normal_strength = detail::ClampFinite(mat.normal_strength, 0.0F, kMaxNormalOrSpec, 0.0F);
    mat.specular_strength =
        detail::ClampFinite(mat.specular_strength, 0.0F, kMaxNormalOrSpec, 0.0F);
    mat.emissive_gain = detail::ClampFinite(mat.emissive_gain, 0.0F, kMaxEmissiveGain, 1.0F);
    mat.rim_gain = detail::ClampFinite(mat.rim_gain, 0.0F, kMaxRimGain, 1.0F);
    mat.ao_gain = detail::ClampFinite(mat.ao_gain, 0.0F, kMaxAoGain, 1.0F);
    mat.albedo_tint = MaskRgb(mat.albedo_tint);
}

void detail::SanitizeImpulse(RenderLightImpulse& imp) noexcept
{
    imp.x = std::isfinite(imp.x) ? imp.x : 0.0F;
    imp.y = std::isfinite(imp.y) ? imp.y : 0.0F;
    SanitizeImpulseProfile(imp);
    imp.elapsed_sec = detail::ClampFinite(imp.elapsed_sec, 0.0F, imp.duration_sec, 0.0F);
}

std::optional<LightImpulsePreset> FindLightImpulsePreset(std::string_view name) noexcept
{
    for (const auto& [label, preset] : kImpulsePresetNames)
    {
        if (core::string::EqualsIgnoreCaseAscii(name, label))
        {
            return preset;
        }
    }
    return std::nullopt;
}

std::optional<MaterialSurfaceClass> detail::ParseSurfaceClass(std::string_view key) noexcept
{
    return LookupEnum(kSurfaceClasses, key);
}

namespace
{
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

enum class LightingFormat
{
    Legacy,
    Canonical,
};

bool ClearsField(const toml::node& node) noexcept
{
    if (const auto* clear = node.as_table())
    {
        return clear->size() == 1U && (*clear)["clear"].value_exact<bool>() == true;
    }
    const auto* name = node.as_string();
    return name && name->get() == "none";
}

std::optional<std::uint32_t> ParseColor(const toml::node& node, LightingFormat format) noexcept
{
    if (const auto* number = node.as_integer())
    {
        const auto value = number->get();
        if (format == LightingFormat::Legacy || (value >= 0 && value <= kRgbMask))
        {
            return MaskRgb(static_cast<std::uint32_t>(value));
        }
    }
    const auto* rgb = node.as_array();
    if (!rgb || rgb->size() != kRgbChannels)
    {
        return std::nullopt;
    }
    std::uint32_t color = 0U;
    for (const auto& channel : *rgb)
    {
        const auto value = AsFloat(channel);
        if (!value || *value < 0.0F || *value > 1.0F)
        {
            return std::nullopt;
        }
        using Channel = std::numeric_limits<std::uint8_t>;
        color = (color << Channel::digits) |
                static_cast<std::uint32_t>(std::lround(*value * Channel::max()));
    }
    return color;
}

std::optional<std::array<int, kGlowColorSlots>> ParseGlowColors(const toml::node& node,
                                                                LightingFormat format) noexcept
{
    const auto* arr = node.as_array();
    if (!arr || (format == LightingFormat::Canonical && arr->size() > kGlowColorSlots))
    {
        return std::nullopt;
    }
    std::array<int, kGlowColorSlots> colors{-1, -1, -1, -1};
    for (std::size_t i = 0U; i < std::min(arr->size(), colors.size()); ++i)
    {
        const auto* elem = (*arr)[i].as_integer();
        if (!elem ||
            (format == LightingFormat::Canonical && (elem->get() < -1 || elem->get() > kRgbMask)))
        {
            return std::nullopt;
        }
        colors[i] = static_cast<int>(elem->get());
    }
    return colors;
}

std::optional<int> ParseMode(const toml::node& value) noexcept
{
    return value.is_integer() ? value.value<int>() : std::nullopt;
}

std::optional<int> ParseWeather(const toml::node& value) noexcept
{
    // Match the saved atmosphere modes, distinct from particle preset IDs.
    static constexpr std::array<std::string_view, kShowersMode + 1> kModes{
        "clear",  "fireflies", "rain",         "snow",    "leaves",   "storm",
        "embers", "sandstorm", "chrysm_motes", "drizzle", "blizzard", "showers"};
    if (const auto* name = value.as_string())
    {
        if (name->get() == "off")
        {
            return 0;
        }
        const auto it = std::ranges::find(kModes, name->get());
        if (it != kModes.end())
        {
            return static_cast<int>(it - kModes.begin());
        }
    }
    return ParseMode(value);
}

template <typename T>
bool SetAtmosphereValue(std::optional<T>& target, std::optional<T> value, bool clear) noexcept
{
    if (clear)
    {
        target.reset();
        return true;
    }
    if (!value)
    {
        return false;
    }
    target = value;
    return true;
}

template <typename T> struct NumericField
{
    std::string_view key;
    T member;
    float min;
    float max;

    [[nodiscard]] std::optional<float> Checked(std::optional<float> value,
                                               LightingFormat format) const noexcept
    {
        if (format == LightingFormat::Canonical && value && (*value < min || *value > max))
        {
            return std::nullopt;
        }
        return value;
    }
};

using Atmosphere = RenderAtmosphereOverride;
using AtmosphereNumber = NumericField<std::optional<float> Atmosphere::*>;
constexpr float kFinite = std::numeric_limits<float>::max();
constexpr std::array kAtmosphereNumbers{
    AtmosphereNumber{"day_phase", &Atmosphere::day_phase, 0.0F, 1.0F},
    AtmosphereNumber{"sun_azimuth", &Atmosphere::sun_azimuth, -kFinite, kFinite},
    AtmosphereNumber{"radiance_gain", &Atmosphere::radiance_gain, 0.0F, kMaxRadianceGain},
    AtmosphereNumber{"radiance_reach", &Atmosphere::radiance_reach, kMinRadianceReach,
                     kMaxRadianceReach},
    AtmosphereNumber{"shadow_strength", &Atmosphere::shadow_strength, 0.0F, kMaxShadowOrAo},
    AtmosphereNumber{"shadow_softness", &Atmosphere::shadow_softness, kMinShadowSoftness,
                     kMaxShadowSoftness},
    AtmosphereNumber{"ao_strength", &Atmosphere::ao_strength, 0.0F, kMaxShadowOrAo},
    AtmosphereNumber{"rim_strength", &Atmosphere::rim_strength, 0.0F, kMaxRimOrShaft},
    AtmosphereNumber{"shaft_strength", &Atmosphere::shaft_strength, 0.0F, kMaxRimOrShaft},
    AtmosphereNumber{"reflection_strength", &Atmosphere::reflection_strength, 0.0F,
                     kMaxReflectionStrength},
    AtmosphereNumber{"reflection_ripple", &Atmosphere::reflection_ripple, 0.0F,
                     kMaxReflectionRipple},
    AtmosphereNumber{"fog_density", &Atmosphere::fog_density, 0.0F, 1.0F},
};

bool ApplyAtmosphereMode(Atmosphere& a, std::string_view key, const toml::node& val,
                         LightingFormat format) noexcept
{
    const bool clear = ClearsField(val);
    if (key == "region")
    {
        return SetAtmosphereValue(a.region, ParseRegion(val), clear);
    }
    if (key == "glow_colors")
    {
        return SetAtmosphereValue(a.glow_colors, ParseGlowColors(val, format), clear);
    }
    const auto set = [&](std::optional<int>& field, std::optional<int> mode, int max)
    {
        if (mode && format == LightingFormat::Canonical && (*mode < 0 || *mode > max))
        {
            return false;
        }
        return SetAtmosphereValue(field, mode, clear);
    };
    if (key == "weather")
    {
        return set(a.weather, ParseWeather(val), kShowersMode);
    }
    if (key == "color_grade")
    {
        return set(a.color_grade, ParseMode(val), kMaxColorGrade);
    }
    return key == "reflection_zone_mask" &&
           set(a.reflection_zone_mask, ParseMode(val), kMaxReflectionZoneMask);
}

bool ApplyAtmosphereField(Atmosphere& a, std::string_view key, const toml::node& val,
                          LightingFormat format) noexcept
{
    const auto normalized = key == "time_of_day" ? "day_phase" : key;
    const auto field = std::ranges::find(kAtmosphereNumbers, normalized, &AtmosphereNumber::key);
    const bool clear = ClearsField(val);
    if (field != kAtmosphereNumbers.end())
    {
        const auto f = AsFloat(val);
        const bool retail_clock = key == "day_phase" && f == -1.0F;
        return SetAtmosphereValue(a.*field->member, retail_clock ? f : field->Checked(f, format),
                                  clear);
    }
    const auto flags = std::to_array<std::pair<std::string_view, std::optional<bool>*>>(
        {{"ambient_particles", &a.ambient_particles},
         {"water_effects", &a.water_effects},
         {"scene_detail", &a.scene_detail}});
    for (const auto& [name, ptr] : flags)
    {
        if (key == name)
        {
            return SetAtmosphereValue(*ptr, val.value_exact<bool>(), clear);
        }
    }
    const auto colors = std::to_array<std::pair<std::string_view, std::optional<std::uint32_t>*>>(
        {{"fog_color", &a.fog_color},
         {"ambient_color", &a.ambient_color},
         {"key_color", &a.key_color}});
    for (const auto& [name, ptr] : colors)
    {
        if (key == name)
        {
            return SetAtmosphereValue(*ptr, ParseColor(val, format), clear);
        }
    }
    return ApplyAtmosphereMode(a, key, val, format);
}

bool ApplyAtmosphereTable(const toml::table& tbl, Atmosphere& a,
                          LightingFormat format = LightingFormat::Legacy) noexcept
{
    if (format == LightingFormat::Canonical && tbl.contains("time_of_day") &&
        tbl.contains("day_phase"))
    {
        return false;
    }
    for (const auto& [k, v] : tbl)
    {
        if (!ApplyAtmosphereField(a, k.str(), v, format) && format == LightingFormat::Canonical)
        {
            return false;
        }
    }
    detail::SanitizeAtmosphere(a);
    return true;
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

void ApplySpellRuleTable(const toml::table& tbl, RenderOverrides& out)
{
    const auto id = tbl[tbl.contains("module_id") ? "module_id" : "id"].value_exact<std::int64_t>();
    if (!id || !std::in_range<std::uint16_t>(*id))
    {
        return;
    }
    auto& rule = UpsertEntry(out.spell_rules, static_cast<std::uint16_t>(*id));
    if (const auto suppress = tbl["suppress"].value_exact<bool>())
    {
        rule.suppress = suppress;
    }
    if (const auto* gain = tbl.get("gain"))
    {
        rule.gain = AsFloat(*gain).value_or(rule.gain);
    }
    const auto tint =
        tbl[tbl.contains("color_tint") ? "color_tint" : "tint"].value_exact<std::int64_t>();
    if (tint)
    {
        rule.color_tint = static_cast<std::uint32_t>(*tint);
    }
    detail::SanitizeSpellRule(rule);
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

using LightNumber = NumericField<float RenderDynamicLight::*>;
constexpr std::array kLightNumbers{
    LightNumber{"x", &RenderDynamicLight::x, -kFinite, kFinite},
    LightNumber{"y", &RenderDynamicLight::y, -kFinite, kFinite},
    LightNumber{"view_z", &RenderDynamicLight::view_z, 0.0F, kFinite},
    LightNumber{"radius", &RenderDynamicLight::radius, 1.0F, kMaxLightRadius},
    LightNumber{"intensity", &RenderDynamicLight::intensity, 0.0F, detail::kMaxLightIntensity},
    LightNumber{"flicker_amp", &RenderDynamicLight::flicker_amp, 0.0F, kMaxFlickerAmp},
    LightNumber{"flicker_hz", &RenderDynamicLight::flicker_hz, 0.0F, kMaxFlickerHz},
};

constexpr unsigned kSpaceField = 1U << kLightNumbers.size();
constexpr unsigned kColorField = kSpaceField << 1U;
constexpr unsigned kEnabledField = kColorField << 1U;
static_assert(kEnabledField <= kMaxU16);

void UpdateLightFields(std::uint16_t& fields, const toml::table& table) noexcept
{
    const auto apply = [&](unsigned bit, const toml::node* value)
    {
        if (value)
        {
            fields = static_cast<std::uint16_t>(ClearsField(*value) ? fields & ~bit : fields | bit);
        }
    };
    apply(kSpaceField, table.get("space"));
    apply(kColorField, table.get(table.contains("color") ? "color" : "color_rgb"));
    apply(kEnabledField, table.get("enabled"));
    const auto* position = table.get("position");
    for (std::size_t i = 0U; i < kLightNumbers.size(); ++i)
    {
        const auto key = kLightNumbers[i].key;
        const bool coord = key == "x" || key == "y" || key == "view_z";
        apply(1U << i, coord && position ? position : table.get(key));
    }
}

} // namespace

void detail::InheritLight(RenderDynamicLight& light, const RenderDynamicLight& base,
                          std::uint16_t fields) noexcept
{
    light.space = (fields & kSpaceField) ? light.space : base.space;
    light.color_rgb = (fields & kColorField) ? light.color_rgb : base.color_rgb;
    light.enabled = (fields & kEnabledField) ? light.enabled : base.enabled;
    for (std::size_t i = 0U; i < kLightNumbers.size(); ++i)
    {
        if ((fields & (1U << i)) == 0U)
        {
            const auto member = kLightNumbers[i].member;
            light.*member = base.*member;
            if (member == &RenderDynamicLight::view_z)
            {
                light.position_triplet = base.position_triplet;
            }
        }
    }
}

namespace
{
bool SetLightPosition(RenderDynamicLight& light, const toml::node& node,
                      LightingFormat format) noexcept
{
    if (ClearsField(node))
    {
        light.x = 0.0F;
        light.y = 0.0F;
        light.view_z = 0.0F;
        light.position_triplet = false;
        return true;
    }
    const auto* coords = node.as_array();
    if (!coords || (coords->size() != 2U && coords->size() != kViewCoordinates))
    {
        return false;
    }
    const auto x = AsFloat((*coords)[0]);
    const auto y = AsFloat((*coords)[1]);
    const bool triplet = coords->size() == kViewCoordinates;
    const auto depth = triplet ? AsFloat((*coords)[2]) : std::optional{0.0F};
    if (!x || !y || !depth || (format == LightingFormat::Legacy && *depth < 0.0F))
    {
        return false;
    }
    light.x = *x;
    light.y = *y;
    light.view_z = *depth;
    light.position_triplet = triplet && format == LightingFormat::Canonical;
    return true;
}

bool ApplyDynamicLightField(RenderDynamicLight& light, std::string_view key,
                            const toml::node& value, LightingFormat format) noexcept
{
    const auto assign = [&](auto member, const auto& parsed)
    {
        if (ClearsField(value))
        {
            light.*member = RenderDynamicLight{}.*member;
            return true;
        }
        if (!parsed)
        {
            return false;
        }
        light.*member = *parsed;
        return true;
    };
    const auto field = std::ranges::find(kLightNumbers, key, &LightNumber::key);
    if (field != kLightNumbers.end())
    {
        return assign(field->member, field->Checked(AsFloat(value), format));
    }
    if (key == "space")
    {
        const auto name = value.value_exact<std::string_view>();
        return assign(&RenderDynamicLight::space,
                      name ? LookupEnum(kLightSpaces, *name) : std::nullopt);
    }
    if (key == "enabled")
    {
        return assign(&RenderDynamicLight::enabled, value.value_exact<bool>());
    }
    if (key == "color" || key == "color_rgb")
    {
        return assign(&RenderDynamicLight::color_rgb, ParseColor(value, format));
    }
    return key == "position" && SetLightPosition(light, value, format);
}

bool ValidLightName(std::string_view name) noexcept
{
    return !name.empty() &&
           std::ranges::all_of(
               name, [](char c)
               { return core::string::IsAsciiAlnum(c) || c == '_' || c == '-' || c == '.'; });
}

struct LightEdits
{
    const RenderOverrides& base;
    std::vector<RenderDynamicLight>& lights;
    RenderAreaLights* area = nullptr;
    std::map<std::uint32_t, std::string> names{};
    ankerl::unordered_dense::map<std::uint32_t, std::size_t> indices{};

    std::optional<std::uint32_t> ResolveID(const toml::table& table)
    {
        const auto key = table["id"];
        const auto name = key.value_exact<std::string_view>().value_or("");
        std::uint32_t id = 0U;
        if (key.is_integer())
        {
            id = key.value<std::uint32_t>().value_or(0U);
        }
        else if (ValidLightName(name))
        {
            id = static_cast<std::uint32_t>(core::hash::Fnv1a64(name));
        }
        if (!id)
        {
            return std::nullopt;
        }
        // Numeric IDs reserve the same namespace as names, including across areas.
        if (const auto prior = base.light_names.find(id); prior != base.light_names.end())
        {
            return prior->second == name ? std::optional{id} : std::nullopt;
        }
        const auto it = names.try_emplace(id, name).first;
        return it->second == name ? std::optional{id} : std::nullopt;
    }

    RenderDynamicLight& Upsert(std::uint32_t id)
    {
        if (id == 0U)
        {
            return lights.emplace_back();
        }
        const auto [it, inserted] = indices.try_emplace(id, lights.size());
        if (!inserted)
        {
            return lights[it->second];
        }
        return lights.emplace_back(RenderDynamicLight{.id = id});
    }
};

bool ApplyLightTable(RenderDynamicLight& light, const toml::table& table, LightingFormat format)
{
    const bool strict = format == LightingFormat::Canonical;
    if (strict && table.contains("position") &&
        (table.contains("x") || table.contains("y") || table.contains("view_z")))
    {
        return false;
    }
    for (const auto& [key, val] : table)
    {
        if (key.str() != "id" && !ApplyDynamicLightField(light, key.str(), val, format) && strict)
        {
            return false;
        }
    }
    if (table.contains("view_z"))
    {
        light.position_triplet = false;
    }
    detail::SanitizeDynamicLight(light);
    return true;
}

bool ParseLightingTables(const toml::array& entries, LightingFormat format, auto&& apply)
{
    const bool strict = format == LightingFormat::Canonical;
    for (const auto& entry : entries)
    {
        const auto* table = entry.as_table();
        if (!table)
        {
            if (strict)
            {
                return false;
            }
            continue;
        }
        if (strict && table->contains("color") && table->contains("color_rgb"))
        {
            return false;
        }
        if (!apply(*table))
        {
            return false;
        }
    }
    return true;
}

bool ParseLightArray(const toml::array& entries, LightEdits& edits, LightingFormat format)
{
    for (std::size_t i = 0; i < edits.lights.size(); ++i)
    {
        edits.indices.emplace(edits.lights[i].id, i);
    }
    ankerl::unordered_dense::set<std::uint32_t> seen;
    return ParseLightingTables(entries, format,
                               [&](const toml::table& table)
                               {
                                   const auto id = edits.ResolveID(table);
                                   if (format == LightingFormat::Canonical &&
                                       (!id || !seen.insert(*id).second))
                                   {
                                       return false;
                                   }
                                   auto& light = edits.Upsert(id.value_or(0U));
                                   if (!ApplyLightTable(light, table, format))
                                   {
                                       return false;
                                   }
                                   bool inherited_space = false;
                                   if (edits.area && id)
                                   {
                                       auto& fields = edits.area->light_fields[*id];
                                       UpdateLightFields(fields, table);
                                       inherited_space = (fields & kSpaceField) == 0U;
                                   }
                                   return !light.position_triplet || light.view_z >= 0.0F ||
                                          light.space == LightSpace::World || inherited_space;
                               });
}

bool AssignRuleNumber(RenderVRAMLightRule& rule, std::string_view key, std::int64_t value,
                      LightingFormat format) noexcept
{
    const auto in_range = [&](std::int64_t min, std::int64_t max)
    { return format == LightingFormat::Legacy || (value >= min && value <= max); };
    const auto coords = std::to_array<std::pair<std::string_view, std::int16_t*>>(
        {{"u0", &rule.u0}, {"v0", &rule.v0}, {"u1", &rule.u1}, {"v1", &rule.v1}});
    for (const auto& [name, dst] : coords)
    {
        if (key == name)
        {
            if (!in_range(0, kMaxVRAMCoord))
            {
                return false;
            }
            *dst = static_cast<std::int16_t>(value);
            return true;
        }
    }
    if (key == "id" && value > 0 && std::in_range<std::uint32_t>(value))
    {
        rule.id = static_cast<std::uint32_t>(value);
        return true;
    }
    if (key == "page" && in_range(0, kVRAMPageMask))
    {
        rule.page = static_cast<std::uint16_t>(value) & kVRAMPageMask;
        return true;
    }
    if (key == "clut" && in_range(-1, kMaxU16))
    {
        rule.clut = static_cast<std::int32_t>(value);
        return true;
    }
    return false;
}

bool ApplyVRAMRuleField(RenderVRAMLightRule& rule, std::string_view key, const toml::node& value,
                        LightingFormat format) noexcept
{
    using RuleNumber = NumericField<float RenderVRAMLightRule::*>;
    constexpr std::array kRuleNumbers{
        RuleNumber{"gain", &RenderVRAMLightRule::gain, 0.0F, kMaxVRAMGain},
        RuleNumber{"threshold", &RenderVRAMLightRule::threshold, 0.0F, 1.0F}};
    const auto field = std::ranges::find(kRuleNumbers, key, &RuleNumber::key);
    if (field != kRuleNumbers.end())
    {
        const auto number = field->Checked(AsFloat(value), format);
        if (!number)
        {
            return false;
        }
        rule.*field->member = *number;
        return true;
    }
    if (key == "battle_only" || key == "field_only")
    {
        return SetBool(key == "battle_only" ? rule.battle_only : rule.field_only, value);
    }
    if (key == "color" || key == "color_rgb")
    {
        const auto color = ParseColor(value, format);
        rule.color_rgb = color.value_or(kRgbMask);
        return color.has_value();
    }
    const auto* number = value.as_integer();
    return number && AssignRuleNumber(rule, key, number->get(), format);
}

bool ParseVRAMRuleArray(const toml::array& rules, std::vector<RenderVRAMLightRule>& out,
                        LightingFormat format)
{
    const auto lower = out.size();
    const bool strict = format == LightingFormat::Canonical;
    const bool valid = ParseLightingTables(
        rules, format,
        [&](const toml::table& table)
        {
            RenderVRAMLightRule rule{};
            for (const auto& [key, value] : table)
            {
                if (!ApplyVRAMRuleField(rule, key.str(), value, format) && strict)
                {
                    return false;
                }
            }
            if (strict && (!table.contains("page") || rule.u0 > rule.u1 || rule.v0 > rule.v1 ||
                           (rule.field_only && rule.battle_only)))
            {
                return false;
            }
            detail::SanitizeVRAMRule(rule);
            out.push_back(rule);
            return true;
        });
    if (!valid)
    {
        return false;
    }
    // Within a layer the first matching rule wins. Higher layers are consulted first.
    std::ranges::rotate(out, out.begin() + static_cast<std::ptrdiff_t>(lower));
    return true;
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
        const auto cls = detail::ParseSurfaceClass(k.str());
        const auto* tbl = v.as_table();
        if (!cls || tbl == nullptr)
        {
            continue;
        }
        auto& mat = out.surface_materials[static_cast<std::size_t>(*cls)];
        ApplyMaterialTable(*tbl, mat);
        if (mat.active)
        {
            detail::SanitizeMaterial(mat);
        }
    }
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
        RenderImpulseProfile p = out.has_impulse_override[idx]
                                     ? out.impulse_profiles[idx]
                                     : detail::kDefaultImpulseProfiles[idx];
        for (const auto& [fk, fv] : *tbl)
        {
            ApplyImpulseProfileField(p, fk.str(), fv);
        }
        SanitizeImpulseProfile(p);
        out.impulse_profiles[idx] = p;
        out.has_impulse_override[idx] = true;
    }
}

struct LightingScope
{
    std::optional<std::uint16_t> area;
    bool operator==(const LightingScope&) const = default;
};

std::optional<LightingScope> ParseLightingID(std::string_view name) noexcept
{
    if (name == "global")
    {
        return LightingScope{};
    }
    constexpr std::string_view kPrefix = "area_";
    if (name.starts_with(kPrefix))
    {
        name.remove_prefix(kPrefix.size());
    }
    if (name.find_first_not_of("0123456789") != std::string_view::npos)
    {
        return std::nullopt;
    }
    if (const auto area = ParseAreaID(name))
    {
        return LightingScope{area};
    }
    return std::nullopt;
}

bool ValidateLightingHeader(const toml::table& root, LightingScope scope) noexcept
{
    if (root["schema"].value_exact<std::int64_t>() != kRenderTOMLSchemaVersion ||
        (root.contains("inherit") && !root["inherit"].is_boolean()))
    {
        return false;
    }
    if (root.contains("id"))
    {
        auto id = root["id"].value_exact<std::string_view>().value_or("");
        constexpr std::string_view kAreas = "areas/";
        if (scope.area && id.starts_with(kAreas))
        {
            id.remove_prefix(kAreas.size());
        }
        if (ParseLightingID(id) != scope)
        {
            return false;
        }
    }
    return std::ranges::all_of(root,
                               [](const auto& member)
                               {
                                   const auto key = member.first.str();
                                   return key == "schema" || key == "id" || key == "inherit" ||
                                          key == "atmosphere" || key == "lights" ||
                                          key == "vram_rules";
                               });
}

struct LightingLayer
{
    Atmosphere atmosphere;
    RenderAreaLights lights;

    void Inherit(const RenderOverrides& out, LightingScope scope)
    {
        if (!scope.area)
        {
            atmosphere = out.global_atmosphere;
            lights.dynamic_lights = out.dynamic_lights;
            lights.vram_light_rules = out.vram_light_rules;
            return;
        }
        for (const auto& [id, value] : out.area_atmosphere)
        {
            if (id == *scope.area)
            {
                atmosphere = value;
                break;
            }
        }
        if (const auto it = out.area_lights.find(*scope.area); it != out.area_lights.end())
        {
            lights = it->second;
        }
    }

    void Publish(RenderOverrides& out, LightingScope scope)
    {
        if (!scope.area)
        {
            out.global_atmosphere = atmosphere;
            out.dynamic_lights = std::move(lights.dynamic_lights);
            out.vram_light_rules = std::move(lights.vram_light_rules);
            return;
        }
        if (atmosphere.Empty())
        {
            std::erase_if(out.area_atmosphere,
                          [&](const auto& it) { return it.first == *scope.area; });
        }
        else
        {
            UpsertEntry(out.area_atmosphere, *scope.area) = atmosphere;
        }
        if (lights.dynamic_lights.empty() && lights.vram_light_rules.empty())
        {
            out.area_lights.erase(*scope.area);
        }
        else
        {
            out.area_lights.insert_or_assign(*scope.area, std::move(lights));
        }
    }
};

bool ApplyLightingLayer(const toml::table& root, LightingLayer& layer, LightEdits& edits)
{
    constexpr auto kFormat = LightingFormat::Canonical;
    if (const auto* node = root.get("atmosphere"))
    {
        if (!node->is_table() ||
            !ApplyAtmosphereTable(*node->as_table(), layer.atmosphere, kFormat))
        {
            return false;
        }
    }
    if (const auto* node = root.get("lights"))
    {
        if (!node->is_array() || !ParseLightArray(*node->as_array(), edits, kFormat))
        {
            return false;
        }
    }
    if (const auto* node = root.get("vram_rules"))
    {
        if (!node->is_array() ||
            !ParseVRAMRuleArray(*node->as_array(), layer.lights.vram_light_rules, kFormat))
        {
            return false;
        }
    }
    return true;
}
} // namespace

bool MergeLightingDocument(std::string_view id, std::string_view text, RenderOverrides& out)
{
    const auto scope = ParseLightingID(id);
    const auto parsed = toml::parse(text);
    if (!scope || !parsed || !ValidateLightingHeader(parsed.table(), *scope))
    {
        return false;
    }
    // Stage only this scope. A bad light must not publish half an atmosphere.
    LightingLayer layer;
    if (parsed.table()["inherit"].value_or(true))
    {
        layer.Inherit(out, *scope);
    }
    LightEdits edits{out, layer.lights.dynamic_lights, scope->area ? &layer.lights : nullptr};
    if (!ApplyLightingLayer(parsed.table(), layer, edits))
    {
        return false;
    }
    layer.Publish(out, *scope);
    out.light_names.merge(edits.names);
    return true;
}

bool MergeRenderOverridesTOML(std::string_view text, RenderOverrides& out)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (root.contains("schema") &&
        root["schema"].value_exact<std::int64_t>() != kRenderTOMLSchemaVersion)
    {
        return false;
    }
    if (const auto* atmo = root["atmosphere"].as_table())
    {
        ApplyAtmosphereTable(*atmo, out.global_atmosphere);
    }
    ParseAreaTables(root["area"].as_table(), out);
    ParseSpellRuleArray(root["spell_rules"].as_array(), out);
    if (const auto* lights = root["lights"].as_array())
    {
        LightEdits edits{out, out.dynamic_lights};
        ParseLightArray(*lights, edits, LightingFormat::Legacy);
        out.light_names.merge(edits.names);
    }
    if (const auto* rules = root["vram_rules"].as_array())
    {
        ParseVRAMRuleArray(*rules, out.vram_light_rules, LightingFormat::Legacy);
    }
    ParseMaterialTables(root["materials"].as_table(), out);
    ParseImpulseTables(root["impulses"].as_table(), out);
    return true;
}

bool ParseRenderOverridesTOML(std::string_view text, RenderOverrides& out)
{
    out.Clear();
    return MergeRenderOverridesTOML(text, out);
}

} // namespace platform::gfx
