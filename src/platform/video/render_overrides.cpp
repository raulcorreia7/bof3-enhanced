#include "platform/video/render_overrides.h"

#include "console/gpu/scene.h"

#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace frontend
{
namespace
{

constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
constexpr std::uint16_t kVramPageMask = 0x01FFU;
constexpr std::int64_t kMaxU16 = 0xFFFF;
constexpr int kMaxVramCoord = 255;
constexpr std::size_t kGlowColorSlots = 4U;
constexpr int kMaxWeatherOrGrade = 4;
constexpr int kDecBase = 10;
constexpr int kHexBase = 16;
constexpr float kMinActiveIntensity = 0.001F;
constexpr float kMaxSpellGain = 4.0F;
constexpr float kMaxRadianceGain = 3.0F;
constexpr float kMinRadianceReach = 0.25F;
constexpr float kMaxRadianceReach = 2.5F;
constexpr float kMaxShadowOrAo = 2.0F;
constexpr float kMaxRimOrShaft = 3.0F;
constexpr float kMaxLightRadius = 240.0F;
constexpr float kDefaultLightRadius = 32.0F;
constexpr float kMaxLightIntensity = 4.0F;
constexpr float kMaxFlickerAmp = 0.5F;
constexpr float kMaxFlickerHz = 20.0F;
constexpr float kMaxVramGain = 4.0F;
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

std::mutex g_overrides_mutex;
RenderOverrides g_pack_overrides;
RenderOverrides g_script_overrides;
std::uint32_t g_next_light_id = 1U;
std::uint32_t g_next_vram_rule_id = 1U;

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
    ClampOptional(a.ao_strength, 0.0F, kMaxShadowOrAo, 1.0F);
    ClampOptional(a.rim_strength, 0.0F, kMaxRimOrShaft, 1.0F);
    ClampOptional(a.shaft_strength, 0.0F, kMaxRimOrShaft, 1.0F);
    ClampOptional(a.fog_density, 0.0F, 1.0F, 0.0F);
    if (a.fog_color.has_value())
    {
        a.fog_color = MaskRgb(*a.fog_color);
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

void SanitizeVramRule(RenderVramLightRule& rule) noexcept
{
    rule.page = static_cast<std::uint16_t>(rule.page & kVramPageMask);
    rule.color_rgb = MaskRgb(rule.color_rgb);
    rule.gain = ClampFinite(rule.gain, 0.0F, kMaxVramGain, 1.0F);
    rule.threshold = ClampFinite(rule.threshold, 0.0F, 1.0F, 0.0F);
    rule.u0 = static_cast<std::int16_t>(std::clamp<int>(rule.u0, 0, kMaxVramCoord));
    rule.v0 = static_cast<std::int16_t>(std::clamp<int>(rule.v0, 0, kMaxVramCoord));
    rule.u1 = static_cast<std::int16_t>(std::clamp<int>(rule.u1, rule.u0, kMaxVramCoord));
    rule.v1 = static_cast<std::int16_t>(std::clamp<int>(rule.v1, rule.v0, kMaxVramCoord));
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
        std::lock_guard lock(g_overrides_mutex);
        scene_active =
            g_pack_overrides.HasDynamicLights() || g_script_overrides.HasDynamicLights() ||
            !g_pack_overrides.vram_light_rules.empty() ||
            !g_script_overrides.vram_light_rules.empty() ||
            g_pack_overrides.HasMaterialOverrides() || g_script_overrides.HasMaterialOverrides();
        any_active = g_pack_overrides.HasAnyActive() || g_script_overrides.HasAnyActive();
    }
    auto& gpu = gpu_detail::ActiveGpu();
    gpu.present.render_overrides_scene = scene_active;
    gpu.present.render_overrides_any = any_active;
    gpu.motion_state.replay_dirty = true;
    gpu.present.scene_fade_valid = false;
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

[[nodiscard]] std::optional<std::uint16_t> ParseAreaId(std::string_view text) noexcept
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
    const std::array<std::pair<std::string_view, std::optional<float>*>, 9> fields = {{
        {"day_phase", &a.day_phase},
        {"sun_azimuth", &a.sun_azimuth},
        {"radiance_gain", &a.radiance_gain},
        {"radiance_reach", &a.radiance_reach},
        {"shadow_strength", &a.shadow_strength},
        {"ao_strength", &a.ao_strength},
        {"rim_strength", &a.rim_strength},
        {"shaft_strength", &a.shaft_strength},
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
    const std::array<std::pair<std::string_view, std::optional<bool>*>, 5> fields = {{
        {"ambient_particles", &a.ambient_particles},
        {"environment_light", &a.environment_light},
        {"water_effects", &a.water_effects},
        {"mist", &a.mist},
        {"scene_detail", &a.scene_detail},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            return SetOptBool(*ptr, val);
        }
    }
    return false;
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
    else if (key == "weather")
    {
        a.weather = static_cast<int>(iv->get());
    }
    else if (key == "color_grade")
    {
        a.color_grade = static_cast<int>(iv->get());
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
        const auto id = ParseAreaId(k.str());
        const auto* tbl = v.as_table();
        if (id && tbl != nullptr)
        {
            ApplyAtmosphereTable(*tbl, out.area_atmosphere[*id]);
        }
    }
}

bool SetSpellIdField(std::uint16_t& spell_id, bool& has_id, const toml::node& val) noexcept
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
        (void)SetSpellIdField(spell_id, has_id, val);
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
        out.spell_rules[spell_id] = rule;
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
    const auto* const it =
        std::ranges::find_if(floats, [key](const auto& e) { return e.first == key; });
    if (it == floats.end())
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
        if (tbl == nullptr || out.dynamic_lights.size() >= kMaxDynamicLights)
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

void ApplyVramRuleIntField(RenderVramLightRule& r, std::string_view key, std::int64_t iv) noexcept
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
        r.page = static_cast<std::uint16_t>(static_cast<std::uint64_t>(iv) & kVramPageMask);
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

void ApplyVramRuleField(RenderVramLightRule& r, std::string_view key,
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
        ApplyVramRuleIntField(r, key, iv->get());
    }
}

void ParseVramRuleArray(const toml::array* rules, RenderOverrides& out)
{
    if (rules == nullptr)
    {
        return;
    }
    for (const toml::node& entry : *rules)
    {
        const auto* tbl = entry.as_table();
        if (tbl == nullptr || out.vram_light_rules.size() >= kMaxVramLightRules)
        {
            continue;
        }
        RenderVramLightRule rule{};
        for (const auto& [k, v] : *tbl)
        {
            ApplyVramRuleField(rule, k.str(), v);
        }
        SanitizeVramRule(rule);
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
    if (o.dynamic_lights.size() > kMaxDynamicLights)
    {
        o.dynamic_lights.resize(kMaxDynamicLights);
    }
    for (auto& light : o.dynamic_lights)
    {
        SanitizeDynamicLight(light);
    }
    if (o.vram_light_rules.size() > kMaxVramLightRules)
    {
        o.vram_light_rules.resize(kMaxVramLightRules);
    }
    for (auto& rule : o.vram_light_rules)
    {
        SanitizeVramRule(rule);
    }
    for (auto& mat : o.surface_materials)
    {
        if (mat.active)
        {
            SanitizeMaterial(mat);
        }
    }
}

[[nodiscard]] std::uint32_t NextId(std::uint32_t& counter) noexcept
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
           !shadow_strength && !ao_strength && !rim_strength && !shaft_strength && !fog_density &&
           !fog_color && !weather && !color_grade && !ambient_particles && !environment_light &&
           !water_effects && !mist && !scene_detail && !glow_colors;
}

void RenderAtmosphereOverride::MergeFrom(const RenderAtmosphereOverride& patch) noexcept
{
    MergeOptional(region, patch.region);
    MergeOptional(day_phase, patch.day_phase);
    MergeOptional(sun_azimuth, patch.sun_azimuth);
    MergeOptional(radiance_gain, patch.radiance_gain);
    MergeOptional(radiance_reach, patch.radiance_reach);
    MergeOptional(shadow_strength, patch.shadow_strength);
    MergeOptional(ao_strength, patch.ao_strength);
    MergeOptional(rim_strength, patch.rim_strength);
    MergeOptional(shaft_strength, patch.shaft_strength);
    MergeOptional(fog_density, patch.fog_density);
    MergeOptional(fog_color, patch.fog_color);
    MergeOptional(weather, patch.weather);
    MergeOptional(color_grade, patch.color_grade);
    MergeOptional(ambient_particles, patch.ambient_particles);
    MergeOptional(environment_light, patch.environment_light);
    MergeOptional(water_effects, patch.water_effects);
    MergeOptional(mist, patch.mist);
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
}

void SetRenderSpellRule(std::uint16_t module_id, const RenderSpellRule& rule)
{
    RenderSpellRule clean = rule;
    SanitizeSpellRule(clean);
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.spell_rules[module_id] = clean;
    }
    MarkRenderOverridesDirty();
}

void ClearRenderSpellRule(std::uint16_t module_id)
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.spell_rules.erase(module_id);
    }
    MarkRenderOverridesDirty();
}

void ClearRenderSpellRules()
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.spell_rules.clear();
    }
    MarkRenderOverridesDirty();
}

void SetRenderAtmosphereOverride(const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    SanitizeAtmosphere(clean);
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.global_atmosphere.MergeFrom(clean);
    }
    MarkRenderOverridesDirty();
}

void ClearRenderAtmosphereOverride()
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.global_atmosphere = {};
    }
    MarkRenderOverridesDirty();
}

void SetRenderAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereOverride& patch)
{
    RenderAtmosphereOverride clean = patch;
    SanitizeAtmosphere(clean);
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.area_atmosphere[area_id].MergeFrom(clean);
    }
    MarkRenderOverridesDirty();
}

void ClearRenderAreaAtmosphere(std::uint16_t area_id)
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.area_atmosphere.erase(area_id);
    }
    MarkRenderOverridesDirty();
}

RenderAtmosphereOverride GetEffectiveRenderAtmosphere() noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    RenderAtmosphereOverride out = g_pack_overrides.global_atmosphere;
    out.MergeFrom(g_script_overrides.global_atmosphere);
    return out;
}

RenderAtmosphereOverride ResolveAtmosphereForArea(std::uint16_t area_id) noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    RenderAtmosphereOverride out = g_pack_overrides.global_atmosphere;
    if (const auto it = g_pack_overrides.area_atmosphere.find(area_id);
        it != g_pack_overrides.area_atmosphere.end())
    {
        out.MergeFrom(it->second);
    }
    out.MergeFrom(g_script_overrides.global_atmosphere);
    if (const auto it = g_script_overrides.area_atmosphere.find(area_id);
        it != g_script_overrides.area_atmosphere.end())
    {
        out.MergeFrom(it->second);
    }
    return out;
}

std::uint32_t UpsertRenderDynamicLight(RenderDynamicLight light)
{
    SanitizeDynamicLight(light);
    std::uint32_t assigned = 0U;
    {
        std::lock_guard lock(g_overrides_mutex);
        auto& list = g_script_overrides.dynamic_lights;
        if (light.id == 0U)
        {
            light.id = NextId(g_next_light_id);
        }
        assigned = light.id;
        const auto it = std::ranges::find_if(list, [assigned](const RenderDynamicLight& e)
                                             { return e.id == assigned; });
        if (it != list.end())
        {
            *it = light;
        }
        else if (list.size() < kMaxDynamicLights)
        {
            list.push_back(light);
        }
        else
        {
            return 0U;
        }
    }
    MarkRenderOverridesDirty();
    return assigned;
}

bool RemoveRenderDynamicLight(std::uint32_t id)
{
    bool removed = false;
    {
        std::lock_guard lock(g_overrides_mutex);
        removed = std::erase_if(g_script_overrides.dynamic_lights,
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
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.dynamic_lights.clear();
    }
    MarkRenderOverridesDirty();
}

std::uint32_t AddRenderVramLightRule(RenderVramLightRule rule)
{
    SanitizeVramRule(rule);
    std::uint32_t assigned = 0U;
    {
        std::lock_guard lock(g_overrides_mutex);
        auto& list = g_script_overrides.vram_light_rules;
        if (list.size() >= kMaxVramLightRules)
        {
            return 0U;
        }
        if (rule.id == 0U)
        {
            rule.id = NextId(g_next_vram_rule_id);
        }
        assigned = rule.id;
        list.push_back(rule);
    }
    MarkRenderOverridesDirty();
    return assigned;
}

void ClearRenderVramLightRules()
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.vram_light_rules.clear();
    }
    MarkRenderOverridesDirty();
}

void SetRenderMaterialProfile(std::string_view key, const RenderMaterialProfile& profile)
{
    RenderMaterialProfile clean = profile;
    SanitizeMaterial(clean);
    clean.active = true;
    {
        std::lock_guard lock(g_overrides_mutex);
        if (const auto cls = LookupEnum(kSurfaceClasses, key))
        {
            g_script_overrides.surface_materials[static_cast<std::size_t>(*cls)] = clean;
        }
    }
    MarkRenderOverridesDirty();
}

void ClearRenderMaterialProfile(std::string_view key)
{
    {
        std::lock_guard lock(g_overrides_mutex);
        if (const auto cls = LookupEnum(kSurfaceClasses, key))
        {
            g_script_overrides.surface_materials[static_cast<std::size_t>(*cls)] = {};
        }
    }
    MarkRenderOverridesDirty();
}

void ClearRenderMaterialProfiles()
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.surface_materials = {};
    }
    MarkRenderOverridesDirty();
}

void SetPackRenderOverrides(const RenderOverrides& pack_overrides)
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_pack_overrides = pack_overrides;
        SanitizeOverrides(g_pack_overrides);
    }
    MarkRenderOverridesDirty();
}

void ClearRenderModOverrides()
{
    {
        std::lock_guard lock(g_overrides_mutex);
        g_script_overrides.Clear();
    }
    MarkRenderOverridesDirty();
}

void ReloadRenderOverrides()
{
    auto& gpu = gpu_detail::ActiveGpu();
    if (gpu.textures)
    {
        if (const auto toml = gpu.textures->ReadRenderOverridesToml())
        {
            RenderOverrides parsed;
            if (ParseRenderOverridesToml(*toml, parsed))
            {
                SetPackRenderOverrides(parsed);
            }
        }
        else
        {
            SetPackRenderOverrides({});
        }
    }
    gpu_detail::ReleaseTexScaleCache();
    MarkRenderOverridesDirty();
}

std::optional<RenderSpellRule> ResolveRenderSpellRule(std::uint16_t module_id)
{
    std::lock_guard lock(g_overrides_mutex);
    const auto lookup = [module_id](const RenderOverrides& o) -> std::optional<RenderSpellRule>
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
    if (auto s = lookup(g_script_overrides))
    {
        return s;
    }
    return lookup(g_pack_overrides);
}

RenderMaterialProfile ResolveRenderMaterialForClass(MaterialSurfaceClass surface_class) noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    const auto idx = static_cast<std::size_t>(surface_class);
    const auto global_idx = static_cast<std::size_t>(MaterialSurfaceClass::Global);
    const std::array<const RenderMaterialProfile*, kGlowColorSlots> chain = {{
        &g_script_overrides.surface_materials[idx],
        &g_script_overrides.surface_materials[global_idx],
        &g_pack_overrides.surface_materials[idx],
        &g_pack_overrides.surface_materials[global_idx],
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
    std::lock_guard lock(g_overrides_mutex);
    return g_pack_overrides.HasAnyActive() || g_script_overrides.HasAnyActive();
}

bool HasDynamicRenderLights() noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    return g_pack_overrides.HasDynamicLights() || g_script_overrides.HasDynamicLights();
}

bool HasRenderVramLightRules() noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    return !g_pack_overrides.vram_light_rules.empty() ||
           !g_script_overrides.vram_light_rules.empty();
}

bool HasRenderMaterialOverrides() noexcept
{
    std::lock_guard lock(g_overrides_mutex);
    return g_pack_overrides.HasMaterialOverrides() || g_script_overrides.HasMaterialOverrides();
}

std::vector<RenderDynamicLight> GetEffectiveDynamicLights()
{
    std::lock_guard lock(g_overrides_mutex);
    std::vector<RenderDynamicLight> out;
    out.reserve(kMaxDynamicLights);
    const auto append = [&out](const std::vector<RenderDynamicLight>& list)
    {
        for (const auto& l : list)
        {
            if (l.enabled && l.intensity > kMinActiveIntensity && out.size() < kMaxDynamicLights)
            {
                out.push_back(l);
            }
        }
    };
    append(g_pack_overrides.dynamic_lights);
    append(g_script_overrides.dynamic_lights);
    return out;
}

std::vector<RenderVramLightRule> GetEffectiveVramLightRules()
{
    std::lock_guard lock(g_overrides_mutex);
    std::vector<RenderVramLightRule> out;
    out.reserve(kMaxVramLightRules);
    const auto append = [&out](const std::vector<RenderVramLightRule>& list)
    {
        for (const auto& r : list)
        {
            if (out.size() < kMaxVramLightRules)
            {
                out.push_back(r);
            }
        }
    };
    append(g_pack_overrides.vram_light_rules);
    append(g_script_overrides.vram_light_rules);
    return out;
}

bool ParseRenderOverridesToml(std::string_view text, RenderOverrides& out)
{
    out.Clear();
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (const auto* atmo = root["atmosphere"].as_table())
    {
        ApplyAtmosphereTable(*atmo, out.global_atmosphere);
    }
    ParseAreaTables(root["area"].as_table(), out);
    ParseSpellRuleArray(root["spell_rules"].as_array(), out);
    ParseLightArray(root["lights"].as_array(), out);
    ParseVramRuleArray(root["vram_rules"].as_array(), out);
    ParseMaterialTables(root["materials"].as_table(), out);
    SanitizeOverrides(out);
    return true;
}

} // namespace frontend
