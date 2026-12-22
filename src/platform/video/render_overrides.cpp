#include "platform/video/render_overrides.h"

#include "console/gpu/scene.h"

#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace frontend
{
namespace
{

constexpr std::uint32_t kRgbMask = 0x00FFFFFFU;
constexpr std::uint16_t kVramPageMask = 0x01FFU;
constexpr std::int64_t kMaxU16 = 0xFFFF;
constexpr int kMaxVramCoord = 255;
constexpr std::size_t kMaxFloatLen = 64U;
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
constexpr std::string_view kAreaPrefix = "area.";
constexpr std::string_view kMaterialsPrefix = "materials.";
constexpr std::size_t kDoubleBracketLen = 4U;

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

// Lightweight TOML helpers for comments, strings, ints/hex, floats, bools, and int arrays.
[[nodiscard]] std::string_view Trim(std::string_view sv) noexcept
{
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
    {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
    {
        sv.remove_suffix(1U);
    }
    return sv;
}

[[nodiscard]] std::string_view StripComment(std::string_view line) noexcept
{
    bool in_quote = false;
    for (std::size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '"')
        {
            in_quote = !in_quote;
        }
        else if (line[i] == '#' && !in_quote)
        {
            return line.substr(0U, i);
        }
    }
    return line;
}

[[nodiscard]] bool ParseBool(std::string_view v, bool& out) noexcept
{
    if (v == "true" || v == "false")
    {
        out = (v == "true");
        return true;
    }
    return false;
}

[[nodiscard]] bool ParseInt(std::string_view v, std::int64_t& out) noexcept
{
    v = Trim(v);
    if (v.empty())
    {
        return false;
    }
    int base = kDecBase;
    bool neg = false;
    if (v.front() == '-' || v.front() == '+')
    {
        neg = (v.front() == '-');
        v.remove_prefix(1U);
    }
    if (v.size() > 2U && v[0] == '0' && (v[1] == 'x' || v[1] == 'X'))
    {
        base = kHexBase;
        v.remove_prefix(2U);
    }
    std::uint64_t mag = 0U;
    const auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), mag, base);
    if (ec != std::errc{} || ptr != v.data() + v.size())
    {
        return false;
    }
    out = neg ? -static_cast<std::int64_t>(mag) : static_cast<std::int64_t>(mag);
    return true;
}

[[nodiscard]] bool ParseFloat(std::string_view v, float& out) noexcept
{
    v = Trim(v);
    if (v.empty() || v.size() >= kMaxFloatLen)
    {
        return false;
    }
    std::string buf(v);
    char* end = nullptr;
    const float val = std::strtof(buf.c_str(), &end);
    if (end != buf.c_str() + buf.size() || !std::isfinite(val))
    {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] bool ParseString(std::string_view v, std::string& out)
{
    v = Trim(v);
    if (v.size() >= 2U && v.front() == '"' && v.back() == '"')
    {
        out.assign(v.substr(1U, v.size() - 2U));
        return true;
    }
    return false;
}

[[nodiscard]] bool ParseGlowColors(std::string_view v,
                                   std::array<int, kGlowColorSlots>& out) noexcept
{
    v = Trim(v);
    if (v.size() < 2U || v.front() != '[' || v.back() != ']')
    {
        return false;
    }
    v = v.substr(1U, v.size() - 2U);
    out = {-1, -1, -1, -1};
    for (std::size_t idx = 0U; !v.empty() && idx < out.size();)
    {
        const std::size_t comma = v.find(',');
        const std::string_view elem =
            Trim(comma == std::string_view::npos ? v : v.substr(0U, comma));
        v = comma == std::string_view::npos ? std::string_view{} : v.substr(comma + 1U);
        if (elem.empty())
        {
            continue;
        }
        std::int64_t val = -1;
        if (!ParseInt(elem, val))
        {
            return false;
        }
        out[idx++] = static_cast<int>(val);
    }
    return true;
}

[[nodiscard]] std::optional<SceneEnvironment> ParseRegionName(std::string_view s) noexcept
{
    std::int64_t numeric = -1;
    if (ParseInt(s, numeric) && numeric >= static_cast<int>(SceneDefault) &&
        numeric <= static_cast<int>(SceneOutdoorBattle))
    {
        return static_cast<SceneEnvironment>(numeric);
    }
    return LookupEnum(kRegionNames, s);
}

[[nodiscard]] bool TrySetOptFloat(std::optional<float>& dst, std::string_view val) noexcept
{
    float f = 0.0F;
    if (!ParseFloat(val, f))
    {
        return false;
    }
    dst = f;
    return true;
}

[[nodiscard]] bool TrySetOptBool(std::optional<bool>& dst, std::string_view val) noexcept
{
    bool b = false;
    if (!ParseBool(val, b))
    {
        return false;
    }
    dst = b;
    return true;
}

bool ApplyAtmosphereFloatField(RenderAtmosphereOverride& a, std::string_view key,
                               std::string_view val) noexcept
{
    const std::array<std::pair<std::string_view, std::optional<float>*>, 8> fields = {{
        {"day_phase", &a.day_phase},
        {"sun_azimuth", &a.sun_azimuth},
        {"radiance_gain", &a.radiance_gain},
        {"radiance_reach", &a.radiance_reach},
        {"shadow_strength", &a.shadow_strength},
        {"ao_strength", &a.ao_strength},
        {"rim_strength", &a.rim_strength},
        {"shaft_strength", &a.shaft_strength},
    }};
    for (const auto& [name, ptr] : fields)
    {
        if (key == name)
        {
            return TrySetOptFloat(*ptr, val);
        }
    }
    return key == "fog_density" && TrySetOptFloat(a.fog_density, val);
}

bool ApplyAtmosphereBoolField(RenderAtmosphereOverride& a, std::string_view key,
                              std::string_view val) noexcept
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
            return TrySetOptBool(*ptr, val);
        }
    }
    return false;
}

void ApplyAtmosphereIntField(RenderAtmosphereOverride& a, std::string_view key,
                             std::string_view val) noexcept
{
    std::int64_t iv = 0;
    if (!ParseInt(val, iv))
    {
        return;
    }
    if (key == "fog_color")
    {
        a.fog_color = MaskRgb(static_cast<std::uint32_t>(iv));
    }
    else if (key == "weather")
    {
        a.weather = static_cast<int>(iv);
    }
    else if (key == "color_grade")
    {
        a.color_grade = static_cast<int>(iv);
    }
}

void ApplyAtmosphereField(RenderAtmosphereOverride& a, std::string_view key, std::string_view val)
{
    if (ApplyAtmosphereFloatField(a, key, val) || ApplyAtmosphereBoolField(a, key, val))
    {
        return;
    }
    if (key == "region")
    {
        std::string sv;
        const std::string_view raw = ParseString(val, sv) ? std::string_view(sv) : val;
        if (const auto r = ParseRegionName(raw))
        {
            a.region = r;
        }
        return;
    }
    if (key == "glow_colors")
    {
        std::array<int, kGlowColorSlots> colors{};
        if (ParseGlowColors(val, colors))
        {
            a.glow_colors = colors;
        }
        return;
    }
    ApplyAtmosphereIntField(a, key, val);
}

void ApplyMaterialField(RenderMaterialProfile& m, std::string_view key, std::string_view val)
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
    float f = 0.0F;
    for (const auto& [name, ptr] : fields)
    {
        if (key == name && ParseFloat(val, f))
        {
            *ptr = f;
            m.active = true;
            return;
        }
    }
    std::int64_t iv = 0;
    if (key == "albedo_tint" && ParseInt(val, iv))
    {
        m.albedo_tint = MaskRgb(static_cast<std::uint32_t>(iv));
        m.active = true;
    }
}

void ApplySpellRuleField(RenderSpellRule& rule, std::uint16_t& spell_id, bool& has_id,
                         std::string_view key, std::string_view val) noexcept
{
    bool b = false;
    float f = 0.0F;
    std::int64_t iv = 0;
    if ((key == "module_id" || key == "id") && ParseInt(val, iv) && iv >= 0 && iv <= kMaxU16)
    {
        spell_id = static_cast<std::uint16_t>(iv);
        has_id = true;
    }
    else if (key == "suppress" && ParseBool(val, b))
    {
        rule.suppress = b;
    }
    else if (key == "gain" && ParseFloat(val, f))
    {
        rule.gain = f;
    }
    else if ((key == "color_tint" || key == "tint") && ParseInt(val, iv))
    {
        rule.color_tint = MaskRgb(static_cast<std::uint32_t>(iv));
    }
}

bool TrySetFloat(float& dst, std::string_view val) noexcept
{
    float f = 0.0F;
    if (!ParseFloat(val, f))
    {
        return false;
    }
    dst = f;
    return true;
}

bool TrySetBool(bool& dst, std::string_view val) noexcept
{
    bool b = false;
    if (!ParseBool(val, b))
    {
        return false;
    }
    dst = b;
    return true;
}

bool ApplyDynamicLightFloatField(RenderDynamicLight& l, std::string_view key,
                                 std::string_view val) noexcept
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
    (void)TrySetFloat(*it->second, val);
    return true;
}

void ApplyDynamicLightSpace(RenderDynamicLight& l, std::string_view val)
{
    std::string sv;
    if (!ParseString(val, sv))
    {
        return;
    }
    if (const auto sp = LookupEnum(kLightSpaces, sv))
    {
        l.space = *sp;
    }
}

void ApplyDynamicLightField(RenderDynamicLight& l, std::string_view key, std::string_view val)
{
    if (ApplyDynamicLightFloatField(l, key, val))
    {
        return;
    }
    if (key == "space")
    {
        ApplyDynamicLightSpace(l, val);
        return;
    }
    if (key == "enabled")
    {
        (void)TrySetBool(l.enabled, val);
        return;
    }
    std::int64_t iv = 0;
    if (!ParseInt(val, iv))
    {
        return;
    }
    if (key == "id" && iv > 0)
    {
        l.id = static_cast<std::uint32_t>(iv);
    }
    else if (key == "color" || key == "color_rgb")
    {
        l.color_rgb = MaskRgb(static_cast<std::uint32_t>(iv));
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

void ApplyVramRuleField(RenderVramLightRule& r, std::string_view key, std::string_view val) noexcept
{
    if (key == "gain")
    {
        (void)TrySetFloat(r.gain, val);
    }
    else if (key == "threshold")
    {
        (void)TrySetFloat(r.threshold, val);
    }
    else if (key == "battle_only")
    {
        (void)TrySetBool(r.battle_only, val);
    }
    else if (key == "field_only")
    {
        (void)TrySetBool(r.field_only, val);
    }
    else if (std::int64_t iv = 0; ParseInt(val, iv))
    {
        ApplyVramRuleIntField(r, key, iv);
    }
}

enum class TomlSection : std::uint8_t
{
    None,
    Atmosphere,
    Area,
    SpellRule,
    Light,
    VramRule,
    Material,
};

struct TomlParseState
{
    TomlSection section = TomlSection::None;
    std::uint16_t area_id = 0U;
    std::uint16_t spell_id = 0U;
    RenderSpellRule spell{};
    bool has_spell_id = false;
    RenderDynamicLight light{};
    RenderVramLightRule vram{};
    std::optional<MaterialSurfaceClass> material_class = std::nullopt;
    RenderMaterialProfile material{};
};

void FlushTomlEntry(TomlParseState& st, RenderOverrides& out)
{
    switch (st.section)
    {
    case TomlSection::SpellRule:
        if (st.has_spell_id)
        {
            SanitizeSpellRule(st.spell);
            out.spell_rules[st.spell_id] = st.spell;
        }
        st.spell = {};
        st.spell_id = 0U;
        st.has_spell_id = false;
        break;
    case TomlSection::Light:
        if (out.dynamic_lights.size() < kMaxDynamicLights)
        {
            SanitizeDynamicLight(st.light);
            out.dynamic_lights.push_back(st.light);
        }
        st.light = {};
        break;
    case TomlSection::VramRule:
        if (out.vram_light_rules.size() < kMaxVramLightRules)
        {
            SanitizeVramRule(st.vram);
            out.vram_light_rules.push_back(st.vram);
        }
        st.vram = {};
        break;
    case TomlSection::Material:
        if (st.material_class.has_value() && st.material.active)
        {
            SanitizeMaterial(st.material);
            out.surface_materials[static_cast<std::size_t>(*st.material_class)] = st.material;
        }
        st.material = {};
        st.material_class.reset();
        break;
    case TomlSection::None:
    case TomlSection::Atmosphere:
    case TomlSection::Area:
        break;
    }
}

void SelectArraySection(TomlParseState& st, std::string_view name) noexcept
{
    if (name == "spell_rules")
    {
        st.section = TomlSection::SpellRule;
    }
    else if (name == "lights")
    {
        st.section = TomlSection::Light;
    }
    else if (name == "vram_rules")
    {
        st.section = TomlSection::VramRule;
    }
    else
    {
        st.section = TomlSection::None;
    }
}

void SelectTableSection(TomlParseState& st, std::string_view name) noexcept
{
    if (name == "atmosphere")
    {
        st.section = TomlSection::Atmosphere;
        return;
    }
    if (name.starts_with(kAreaPrefix))
    {
        std::int64_t id = 0;
        const bool ok = ParseInt(name.substr(kAreaPrefix.size()), id) && id >= 0 && id <= kMaxU16;
        st.area_id = ok ? static_cast<std::uint16_t>(id) : 0U;
        st.section = ok ? TomlSection::Area : TomlSection::None;
        return;
    }
    if (name.starts_with(kMaterialsPrefix))
    {
        st.material_class = LookupEnum(kSurfaceClasses, Trim(name.substr(kMaterialsPrefix.size())));
        st.material = {};
        st.section = st.material_class.has_value() ? TomlSection::Material : TomlSection::None;
        return;
    }
    st.section = TomlSection::None;
}

void ApplyTomlField(TomlParseState& st, RenderOverrides& out, std::string_view key,
                    std::string_view val)
{
    switch (st.section)
    {
    case TomlSection::Atmosphere:
        ApplyAtmosphereField(out.global_atmosphere, key, val);
        break;
    case TomlSection::Area:
        ApplyAtmosphereField(out.area_atmosphere[st.area_id], key, val);
        break;
    case TomlSection::SpellRule:
        ApplySpellRuleField(st.spell, st.spell_id, st.has_spell_id, key, val);
        break;
    case TomlSection::Light:
        ApplyDynamicLightField(st.light, key, val);
        break;
    case TomlSection::VramRule:
        ApplyVramRuleField(st.vram, key, val);
        break;
    case TomlSection::Material:
        ApplyMaterialField(st.material, key, val);
        break;
    case TomlSection::None:
        break;
    }
}

bool ProcessTomlLine(TomlParseState& st, RenderOverrides& out, std::string_view raw_line)
{
    const std::string_view line = Trim(StripComment(raw_line));
    if (line.empty())
    {
        return true;
    }
    if (line.starts_with("[[") && line.ends_with("]]"))
    {
        FlushTomlEntry(st, out);
        SelectArraySection(st, Trim(line.substr(2U, line.size() - kDoubleBracketLen)));
        return true;
    }
    if (line.starts_with('[') && line.ends_with(']'))
    {
        FlushTomlEntry(st, out);
        SelectTableSection(st, Trim(line.substr(1U, line.size() - 2U)));
        return true;
    }
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos)
    {
        return false;
    }
    ApplyTomlField(st, out, Trim(line.substr(0U, eq)), Trim(line.substr(eq + 1U)));
    return true;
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
    TomlParseState st{};
    while (!text.empty())
    {
        const std::size_t nl = text.find('\n');
        const std::string_view raw = nl == std::string_view::npos ? text : text.substr(0U, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1U);
        if (!ProcessTomlLine(st, out, raw))
        {
            return false;
        }
    }
    FlushTomlEntry(st, out);
    SanitizeOverrides(out);
    return true;
}

} // namespace frontend
