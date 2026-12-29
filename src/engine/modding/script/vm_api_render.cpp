#include "engine/modding/script/detail/vm_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <lua.h>
#include <lualib.h>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding
{
namespace
{
int ParseLightSpaceField(lua_State* state, int idx);

std::optional<int> TableOptIntOpt(lua_State* state, int table_idx, const char* key)
{
    lua_rawgetfield(state, table_idx, key);
    std::optional<int> out = std::nullopt;
    if (lua_type(state, -1) == LUA_TNUMBER)
    {
        out = static_cast<int>(lua_tonumber(state, -1));
    }
    lua_pop(state, 1);
    return out;
}

void RequireRenderWrite(lua_State* state, const VmImpl& self, const char* fn_name)
{
    if (!self.HasCapability("render.write"))
    {
        luaL_error(state, "%s requires render.write capability", fn_name);
    }
}

std::optional<int> ParseRenderRegion(lua_State* state, int table_idx)
{
    lua_rawgetfield(state, table_idx, "region");
    std::optional<int> out = std::nullopt;
    if (lua_type(state, -1) == LUA_TNUMBER)
    {
        out = static_cast<int>(lua_tonumber(state, -1));
    }
    else if (lua_type(state, -1) == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* ptr = lua_tolstring(state, -1, &len);
        const std::string_view name(ptr, len);
        constexpr std::array<std::pair<std::string_view, int>, 11> kRegions = {{
            {"default", 0},
            {"mine", 1},
            {"woods", 2},
            {"road", 3},
            {"camp", 4},
            {"water", 5},
            {"desert", 6},
            {"battle", 7},
            {"map", 8},
            {"outdoor", 9},
            {"outdoor_battle", 10},
        }};
        for (const auto& [k, v] : kRegions)
        {
            if (k == name)
            {
                out = v;
                break;
            }
        }
    }
    lua_pop(state, 1);
    return out;
}

static constexpr int kGlowColorCount = 4;

static constexpr int kRenderVRAMPageMask = 0x01FF;

static constexpr int kRenderMaxVRAMCoord = 255;

static constexpr int kRenderMaxU16 = 0xFFFF;

static constexpr float kDefaultLightRadius = 32.0F;

static constexpr float kDefaultMaterialRoughness = 0.82F;

std::optional<std::array<int, kGlowColorCount>> ParseGlowColorsTable(lua_State* state, int idx)
{
    if (lua_type(state, idx) != LUA_TTABLE)
    {
        return std::nullopt;
    }
    std::array<int, kGlowColorCount> colors{-1, -1, -1, -1};
    for (int i = 0; i < kGlowColorCount; ++i)
    {
        lua_rawgeti(state, idx, i + 1);
        if (lua_type(state, -1) == LUA_TNUMBER)
        {
            colors[static_cast<std::size_t>(i)] = static_cast<int>(lua_tonumber(state, -1));
        }
        lua_pop(state, 1);
    }
    return colors;
}

RenderAtmosphereSpec ParseAtmosphereTable(lua_State* state, int idx)
{
    luaL_checktype(state, idx, LUA_TTABLE);
    RenderAtmosphereSpec spec{};
    spec.region = ParseRenderRegion(state, idx);
    spec.day_phase = TableOptFloat(state, idx, "day_phase");
    spec.sun_azimuth = TableOptFloat(state, idx, "sun_azimuth");
    spec.radiance_gain = TableOptFloat(state, idx, "radiance_gain");
    spec.radiance_reach = TableOptFloat(state, idx, "radiance_reach");
    spec.shadow_strength = TableOptFloat(state, idx, "shadow_strength");
    spec.shadow_softness = TableOptFloat(state, idx, "shadow_softness");
    spec.ao_strength = TableOptFloat(state, idx, "ao_strength");
    spec.rim_strength = TableOptFloat(state, idx, "rim_strength");
    spec.shaft_strength = TableOptFloat(state, idx, "shaft_strength");
    spec.reflection_strength = TableOptFloat(state, idx, "reflection_strength");
    spec.reflection_ripple = TableOptFloat(state, idx, "reflection_ripple");
    spec.reflection_zone_mask = TableOptIntOpt(state, idx, "reflection_zone_mask");
    spec.fog_density = TableOptFloat(state, idx, "fog_density");
    if (const auto c = TableOptIntOpt(state, idx, "fog_color"))
    {
        spec.fog_color = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    spec.weather = TableOptIntOpt(state, idx, "weather");
    spec.color_grade = TableOptIntOpt(state, idx, "color_grade");
    spec.ambient_particles = TableOptBool(state, idx, "ambient_particles");
    spec.water_effects = TableOptBool(state, idx, "water_effects");
    spec.scene_detail = TableOptBool(state, idx, "scene_detail");
    lua_rawgetfield(state, idx, "glow_colors");
    if (lua_type(state, -1) == LUA_TTABLE)
    {
        spec.glow_colors = ParseGlowColorsTable(state, lua_gettop(state));
    }
    lua_pop(state, 1);
    return spec;
}

RenderDynamicLightSpec ParseDynamicLightTable(lua_State* state, int idx, std::uint32_t id = 0U)
{
    luaL_checktype(state, idx, LUA_TTABLE);
    RenderDynamicLightSpec spec{};
    spec.id =
        id != 0U ? id : static_cast<std::uint32_t>(std::max(0, TableOptInt(state, idx, "id", 0)));
    spec.space = ParseLightSpaceField(state, idx);
    spec.x = TableOptFloat(state, idx, "x").value_or(0.0F);
    spec.y = TableOptFloat(state, idx, "y").value_or(0.0F);
    spec.radius = TableOptFloat(state, idx, "radius").value_or(kDefaultLightRadius);
    spec.intensity = TableOptFloat(state, idx, "intensity").value_or(1.0F);
    if (const auto c = TableOptIntOpt(state, idx, "color_rgb"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, idx, "color"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    spec.flicker_amp = TableOptFloat(state, idx, "flicker_amp").value_or(0.0F);
    spec.flicker_hz = TableOptFloat(state, idx, "flicker_hz").value_or(0.0F);
    spec.enabled = TableOptBool(state, idx, "enabled").value_or(true);
    return spec;
}

RenderVRAMLightRuleSpec ParseVRAMRuleTable(lua_State* state, int idx)
{
    luaL_checktype(state, idx, LUA_TTABLE);
    RenderVRAMLightRuleSpec spec{};
    spec.page =
        static_cast<std::uint16_t>(TableOptInt(state, idx, "page", 0) & kRenderVRAMPageMask);
    spec.clut = TableOptInt(state, idx, "clut", -1);
    spec.u0 = static_cast<std::int16_t>(TableOptInt(state, idx, "u0", 0));
    spec.v0 = static_cast<std::int16_t>(TableOptInt(state, idx, "v0", 0));
    spec.u1 = static_cast<std::int16_t>(TableOptInt(state, idx, "u1", kRenderMaxVRAMCoord));
    spec.v1 = static_cast<std::int16_t>(TableOptInt(state, idx, "v1", kRenderMaxVRAMCoord));
    if (const auto c = TableOptIntOpt(state, idx, "color_rgb"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, idx, "color"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    spec.gain = TableOptFloat(state, idx, "gain").value_or(1.0F);
    spec.threshold = TableOptFloat(state, idx, "threshold").value_or(0.0F);
    spec.battle_only = TableOptBool(state, idx, "battle_only").value_or(false);
    spec.field_only = TableOptBool(state, idx, "field_only").value_or(false);
    return spec;
}

RenderMaterialSpec ParseMaterialTable(lua_State* state, int idx)
{
    luaL_checktype(state, idx, LUA_TTABLE);
    RenderMaterialSpec spec{};
    spec.roughness = TableOptFloat(state, idx, "roughness").value_or(kDefaultMaterialRoughness);
    spec.metallic = TableOptFloat(state, idx, "metallic").value_or(0.0F);
    spec.normal_strength = TableOptFloat(state, idx, "normal_strength").value_or(0.0F);
    spec.specular_strength = TableOptFloat(state, idx, "specular_strength").value_or(0.0F);
    spec.emissive_gain = TableOptFloat(state, idx, "emissive_gain").value_or(1.0F);
    spec.rim_gain = TableOptFloat(state, idx, "rim_gain").value_or(1.0F);
    spec.ao_gain = TableOptFloat(state, idx, "ao_gain").value_or(1.0F);
    if (const auto t = TableOptIntOpt(state, idx, "albedo_tint"))
    {
        spec.albedo_tint = static_cast<std::uint32_t>(*t) & kRenderRgbMask;
    }
    return spec;
}

int LuaRenderSetSpellRule(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lighting.set_spell_rule");
    const auto id = static_cast<std::uint16_t>(
        std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
    luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);
    RenderSpellRuleSpec spec{};
    spec.suppress = TableOptBool(state, kSecondArgIdx, "suppress");
    spec.gain = TableOptFloat(state, kSecondArgIdx, "gain").value_or(1.0F);
    if (const auto c = TableOptIntOpt(state, kSecondArgIdx, "color_tint"))
    {
        spec.color_tint = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, kSecondArgIdx, "tint"))
    {
        spec.color_tint = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderSetSpellRule(id, spec);
    }
    return 0;
}

int LuaRenderClearSpellRule(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lighting.clear_spell_rule");
    const auto id = static_cast<std::uint16_t>(
        std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearSpellRule(id);
    }
    return 0;
}

int LuaRenderClearSpellRules(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lighting.clear_spell_rules");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearSpellRules();
    }
    return 0;
}

int LuaRenderSetGlowColors(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lighting.set_glow_colors");
    luaL_checktype(state, kMinArgIdx, LUA_TTABLE);
    if (const auto colors = ParseGlowColorsTable(state, kMinArgIdx))
    {
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderSetGlowColors(*colors);
        }
    }
    return 0;
}

void PushOptNumber(lua_State* state, const char* key, const std::optional<float>& v)
{
    if (v.has_value())
    {
        lua_pushnumber(state, *v);
        lua_setfield(state, -2, key);
    }
}

void PushOptInt(lua_State* state, const char* key, const std::optional<int>& v)
{
    if (v.has_value())
    {
        lua_pushinteger(state, *v);
        lua_setfield(state, -2, key);
    }
}

void PushOptBool(lua_State* state, const char* key, const std::optional<bool>& v)
{
    if (v.has_value())
    {
        lua_pushboolean(state, *v ? 1 : 0);
        lua_setfield(state, -2, key);
    }
}

int LuaRenderGetAtmosphere(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const RenderAtmosphereSpec a =
        self.m_actions != nullptr ? self.m_actions->RenderGetAtmosphere() : RenderAtmosphereSpec{};
    lua_newtable(state);
    PushOptInt(state, "region", a.region);
    PushOptNumber(state, "day_phase", a.day_phase);
    PushOptNumber(state, "sun_azimuth", a.sun_azimuth);
    PushOptNumber(state, "radiance_gain", a.radiance_gain);
    PushOptNumber(state, "radiance_reach", a.radiance_reach);
    PushOptNumber(state, "shadow_strength", a.shadow_strength);
    PushOptNumber(state, "shadow_softness", a.shadow_softness);
    PushOptNumber(state, "ao_strength", a.ao_strength);
    PushOptNumber(state, "rim_strength", a.rim_strength);
    PushOptNumber(state, "shaft_strength", a.shaft_strength);
    PushOptNumber(state, "reflection_strength", a.reflection_strength);
    PushOptNumber(state, "reflection_ripple", a.reflection_ripple);
    PushOptInt(state, "reflection_zone_mask", a.reflection_zone_mask);
    PushOptNumber(state, "fog_density", a.fog_density);
    if (a.fog_color.has_value())
    {
        lua_pushinteger(state, static_cast<int>(*a.fog_color));
        lua_setfield(state, -2, "fog_color");
    }
    PushOptInt(state, "weather", a.weather);
    PushOptInt(state, "color_grade", a.color_grade);
    PushOptBool(state, "ambient_particles", a.ambient_particles);
    PushOptBool(state, "water_effects", a.water_effects);
    PushOptBool(state, "scene_detail", a.scene_detail);
    if (a.glow_colors.has_value())
    {
        lua_newtable(state);
        for (int i = 0; i < kGlowColorCount; ++i)
        {
            lua_pushinteger(state, (*a.glow_colors)[static_cast<std::size_t>(i)]);
            lua_rawseti(state, -2, i + 1);
        }
        lua_setfield(state, -2, "glow_colors");
    }
    return 1;
}

int LuaRenderOverrideAtmosphere(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.atmosphere.override");
    const RenderAtmosphereSpec spec = ParseAtmosphereTable(state, kMinArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderSetAtmosphereOverride(spec);
    }
    return 0;
}

int LuaRenderClearAtmosphere(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.atmosphere.clear");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearAtmosphereOverride();
    }
    return 0;
}

int LuaRenderSetAreaProfile(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.atmosphere.set_area_profile");
    const auto area_id =
        static_cast<std::uint16_t>(std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, 65535));
    const RenderAtmosphereSpec spec = ParseAtmosphereTable(state, kSecondArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderSetAreaAtmosphere(area_id, spec);
    }
    return 0;
}

int LuaRenderClearAreaProfile(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.atmosphere.clear_area_profile");
    const auto area_id =
        static_cast<std::uint16_t>(std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, 65535));
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearAreaAtmosphere(area_id);
    }
    return 0;
}

int LuaRenderAddEmitter(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.add_emitter");
    const RenderDynamicLightSpec spec = ParseDynamicLightTable(state, kMinArgIdx);
    const std::uint32_t id =
        self.m_actions != nullptr ? self.m_actions->RenderUpsertLight(spec) : 0U;
    lua_pushinteger(state, static_cast<int>(id));
    return 1;
}

int LuaRenderUpdateEmitter(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.update_emitter");
    const auto id = static_cast<std::uint32_t>(std::max(1, luaL_checkinteger(state, kMinArgIdx)));
    const RenderDynamicLightSpec spec = ParseDynamicLightTable(state, kSecondArgIdx, id);
    const std::uint32_t out =
        self.m_actions != nullptr ? self.m_actions->RenderUpsertLight(spec) : 0U;
    lua_pushboolean(state, out != 0U ? 1 : 0);
    return 1;
}

int LuaRenderRemoveEmitter(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.remove_emitter");
    const auto id = static_cast<std::uint32_t>(std::max(0, luaL_checkinteger(state, kMinArgIdx)));
    const bool ok = self.m_actions != nullptr && self.m_actions->RenderRemoveLight(id);
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaRenderClearEmitters(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.clear");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearLights();
    }
    return 0;
}

int LuaRenderAddVRAMRule(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.add_vram_rule");
    const RenderVRAMLightRuleSpec spec = ParseVRAMRuleTable(state, kMinArgIdx);
    const std::uint32_t id =
        self.m_actions != nullptr ? self.m_actions->RenderAddVRAMLightRule(spec) : 0U;
    lua_pushinteger(state, static_cast<int>(id));
    return 1;
}

int LuaRenderClearVRAMRules(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.lights.clear_vram_rules");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearVRAMLightRules();
    }
    return 0;
}

int LuaRenderSetMaterial(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.materials.set_profile");
    const std::string_view key = VmImpl::Text(state, kMinArgIdx);
    const RenderMaterialSpec spec = ParseMaterialTable(state, kSecondArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderSetMaterialProfile(key, spec);
    }
    return 0;
}

int LuaRenderClearMaterial(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.materials.clear_profile");
    const std::string_view key = VmImpl::Text(state, kMinArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearMaterialProfile(key);
    }
    return 0;
}

int LuaRenderClearMaterials(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.materials.clear_profiles");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderClearMaterialProfiles();
    }
    return 0;
}

int LuaEventsOn(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* kind = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    if (kind == nullptr || kind[0] == '\0')
    {
        luaL_error(state, "events.on requires a non-empty event kind");
    }
    if (self.m_structured_listener_count >= self.m_limits.max_registered_funcs ||
        self.m_next_event_handle == std::numeric_limits<int>::max())
    {
        luaL_error(state, "events.on listener limit reached");
    }
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    const int handle = self.m_next_event_handle++;
    auto& listeners = self.m_structured_listeners;
    const auto free_slot =
        self.m_structured_listener_count == listeners.size()
            ? listeners.end()
            : std::ranges::find_if(listeners, [](const auto& slot) { return !slot.active; });
    auto& slot = free_slot == listeners.end() ? listeners.emplace_back() : *free_slot;
    slot.handle = handle;
    slot.ref = ref;
    slot.kind.assign(kind);
    slot.active = true;
    ++self.m_structured_listener_count;
    lua_pushinteger(state, handle);
    return 1;
}

int LuaEventsOff(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int handle = VmImpl::Integer(state, kMinArgIdx, 1);
    for (auto& slot : self.m_structured_listeners)
    {
        if (slot.active && slot.handle == handle)
        {
            if (slot.ref != LUA_NOREF)
            {
                lua_unref(state, slot.ref);
            }
            slot = VmImpl::StructuredListener{};
            if (self.m_structured_listener_count > 0U)
            {
                --self.m_structured_listener_count;
            }
            lua_pushboolean(state, 1);
            return 1;
        }
    }
    lua_pushboolean(state, 0);
    return 1;
}

std::optional<HapticKeyframeSpec> ParseHapticKeyframe(lua_State* state)
{
    constexpr float kMaxShakeAmp = 2.4F;
    constexpr int kMaxKeyframeMs = 2000;
    if (lua_istable(state, -1) == 0)
    {
        return std::nullopt;
    }
    const int ms = TableOptIntOpt(state, -1, "ms")
                       .value_or(TableOptIntOpt(state, -1, "duration_ms").value_or(0));
    if (ms <= 0)
    {
        return std::nullopt;
    }
    HapticKeyframeSpec kf{};
    kf.low = std::clamp(TableOptFloat(state, -1, "low").value_or(0.0F), 0.0F, 1.0F);
    kf.high = std::clamp(TableOptFloat(state, -1, "high").value_or(0.0F), 0.0F, 1.0F);
    kf.trigger_left =
        std::clamp(TableOptFloat(state, -1, "trigger_left").value_or(0.0F), 0.0F, 1.0F);
    kf.trigger_right =
        std::clamp(TableOptFloat(state, -1, "trigger_right").value_or(0.0F), 0.0F, 1.0F);
    kf.shake_amp =
        std::clamp(TableOptFloat(state, -1, "shake_amp").value_or(0.0F), 0.0F, kMaxShakeAmp);
    kf.ms = static_cast<std::uint32_t>(std::clamp(ms, 1, kMaxKeyframeMs));
    return kf;
}

HapticEnvelopeSpec ParseHapticEnvelope(lua_State* state, int idx)
{
    constexpr int kDefaultPriority = 4;
    constexpr int kMaxPriority = 255;
    constexpr int kDefaultCooldownMs = 50;
    constexpr int kMaxCooldownMs = 10000;
    constexpr float kMaxHapticIntensity = 2.0F;
    luaL_checktype(state, idx, LUA_TTABLE);
    HapticEnvelopeSpec spec{};
    spec.priority = static_cast<std::uint8_t>(std::clamp(
        TableOptIntOpt(state, idx, "priority").value_or(kDefaultPriority), 1, kMaxPriority));
    spec.cooldown_ms = static_cast<std::uint32_t>(std::clamp(
        TableOptIntOpt(state, idx, "cooldown_ms").value_or(kDefaultCooldownMs), 0, kMaxCooldownMs));
    spec.intensity = static_cast<float>(std::clamp(
        TableOptFloat(state, idx, "intensity").value_or(1.0F), 0.0F, kMaxHapticIntensity));
    spec.duck_background = TableOptBool(state, idx, "duck_background").value_or(false);
    lua_getfield(state, idx, "keyframes");
    if (lua_istable(state, -1) != 0)
    {
        const int len = lua_objlen(state, -1);
        std::size_t out_n = 0U;
        for (int i = 1; i <= len && out_n < HapticEnvelopeSpec::kMaxKeyframes; ++i)
        {
            lua_rawgeti(state, -1, i);
            if (const auto kf = ParseHapticKeyframe(state))
            {
                spec.keyframes[out_n++] = *kf;
            }
            lua_pop(state, 1);
        }
        spec.keyframe_count = static_cast<std::uint8_t>(out_n);
    }
    lua_pop(state, 1);
    return spec;
}

void StageHapticProfile(VmImpl& self, lua_State* state)
{
    const std::string profile = VmImpl::Text(state, kMinArgIdx);
    const double scale =
        lua_isnoneornil(state, kSecondArgIdx) != 0 ? 1.0 : luaL_checknumber(state, kSecondArgIdx);
    if (!std::isfinite(scale))
    {
        luaL_error(state, "haptics.play scale must be finite");
    }
    const auto scale_f = static_cast<float>(std::clamp(scale, 0.0, 2.0));
    self.Stage(
        [&self, profile, scale_f]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->HapticsPlay(profile, scale_f);
            }
        });
}

int LuaHapticsPlay(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (lua_isstring(state, kMinArgIdx) != 0)
    {
        StageHapticProfile(self, state);
        return 0;
    }
    const HapticEnvelopeSpec spec = ParseHapticEnvelope(state, kMinArgIdx);
    if (spec.keyframe_count == 0U)
    {
        luaL_error(state, "haptics.play envelope requires at least one keyframe");
    }
    self.Stage(
        [&self, spec]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->HapticsPlayEnvelope(spec);
            }
        });
    return 0;
}

int ParseLightSpaceField(lua_State* state, int idx)
{
    int space = 0;
    lua_getfield(state, idx, "space");
    const int type = lua_type(state, -1);
    if (type == LUA_TNUMBER)
    {
        space = std::clamp(lua_tointeger(state, -1), 0, 2);
    }
    else if (type == LUA_TSTRING)
    {
        const std::string_view sp = lua_tostring(state, -1);
        if (sp == "world")
        {
            space = 1;
        }
        else if (sp == "actor")
        {
            space = 2;
        }
    }
    lua_pop(state, 1);
    return space;
}

int LuaLightingPulse(lua_State* state)
{
    constexpr float kDefaultPulseRadius = 64.0F;
    constexpr float kDefaultPulseDuration = 0.35F;
    constexpr float kDefaultPulseAttack = 0.03F;
    constexpr float kDefaultPulseDecay = 2.0F;
    auto& self = VmImpl::Self(state);
    luaL_checktype(state, kMinArgIdx, LUA_TTABLE);
    RenderLightImpulseSpec spec{};
    lua_getfield(state, kMinArgIdx, "preset");
    if (lua_isstring(state, -1) != 0)
    {
        spec.preset = lua_tostring(state, -1);
    }
    lua_pop(state, 1);
    spec.space = ParseLightSpaceField(state, kMinArgIdx);
    spec.x = TableOptFloat(state, kMinArgIdx, "x").value_or(0.0F);
    spec.y = TableOptFloat(state, kMinArgIdx, "y").value_or(0.0F);
    spec.radius = TableOptFloat(state, kMinArgIdx, "radius").value_or(kDefaultPulseRadius);
    spec.peak_intensity =
        TableOptFloat(state, kMinArgIdx, "intensity")
            .value_or(TableOptFloat(state, kMinArgIdx, "peak_intensity").value_or(1.0F));
    if (const auto c = TableOptIntOpt(state, kMinArgIdx, "color"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, kMinArgIdx, "color_rgb"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    spec.duration_sec =
        TableOptFloat(state, kMinArgIdx, "duration")
            .value_or(
                TableOptFloat(state, kMinArgIdx, "duration_sec").value_or(kDefaultPulseDuration));
    spec.attack_sec =
        TableOptFloat(state, kMinArgIdx, "attack")
            .value_or(TableOptFloat(state, kMinArgIdx, "attack_sec").value_or(kDefaultPulseAttack));
    spec.decay_power =
        TableOptFloat(state, kMinArgIdx, "decay")
            .value_or(TableOptFloat(state, kMinArgIdx, "decay_power").value_or(kDefaultPulseDecay));
    spec.flicker_amp = TableOptFloat(state, kMinArgIdx, "flicker_amp").value_or(0.0F);
    spec.flicker_hz = TableOptFloat(state, kMinArgIdx, "flicker_hz").value_or(0.0F);
    spec.scale = TableOptFloat(state, kMinArgIdx, "scale").value_or(1.0F);
    const std::uint32_t id =
        self.m_actions != nullptr ? self.m_actions->RenderTriggerImpulse(spec) : 0U;
    lua_pushinteger(state, static_cast<int>(id));
    return 1;
}

int LuaRenderReloadMaterials(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "render.materials.reload");
    if (self.m_actions != nullptr)
    {
        self.m_actions->RenderReloadOverrides();
    }
    return 0;
}

WeatherSpec ParseWeatherTable(lua_State* state, int idx)
{
    WeatherSpec spec{};
    if (lua_type(state, idx) == LUA_TSTRING)
    {
        spec.preset = lua_tostring(state, idx);
        spec.enabled = spec.preset != "clear";
        spec.intensity = spec.enabled ? 1.0F : 0.0F;
        return spec;
    }
    luaL_checktype(state, idx, LUA_TTABLE);
    lua_rawgetfield(state, idx, "preset");
    if (lua_type(state, -1) == LUA_TSTRING)
    {
        spec.preset = lua_tostring(state, -1);
    }
    lua_pop(state, 1);
    const auto intensity = TableOptFloat(state, idx, "intensity");
    spec.intensity = intensity.value_or(spec.preset == "clear" ? 0.0F : 1.0F);
    spec.wind_x = TableOptFloat(state, idx, "wind_x").value_or(0.0F);
    spec.wind_y = TableOptFloat(state, idx, "wind_y").value_or(0.0F);
    if (const auto c = TableOptIntOpt(state, idx, "tint_rgb"))
    {
        spec.tint_rgb = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, idx, "tint"))
    {
        spec.tint_rgb = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    spec.light_gain = TableOptFloat(state, idx, "light_gain").value_or(1.0F);
    spec.enabled = TableOptBool(state, idx, "enabled")
                       .value_or(spec.preset != "clear" && spec.intensity > 0.0F);
    return spec;
}

void ParseParticleEmitColorsAndMotion(lua_State* state, int idx, ParticleEmitSpec& spec)
{
    if (const auto c = TableOptIntOpt(state, idx, "color_rgb"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c) & kRenderRgbMask;
    }
    else if (const auto c2 = TableOptIntOpt(state, idx, "color"))
    {
        spec.color_rgb = static_cast<std::uint32_t>(*c2) & kRenderRgbMask;
    }
    if (const auto ec = TableOptIntOpt(state, idx, "end_color_rgb"))
    {
        spec.end_color_rgb = static_cast<std::uint32_t>(*ec) & kRenderRgbMask;
    }
    else if (const auto ec2 = TableOptIntOpt(state, idx, "end_color"))
    {
        spec.end_color_rgb = static_cast<std::uint32_t>(*ec2) & kRenderRgbMask;
    }
    spec.alpha_scale = TableOptFloat(state, idx, "alpha_scale").value_or(1.0F);
    spec.dir_angle_rad = TableOptFloat(state, idx, "dir_angle_rad")
                             .value_or(TableOptFloat(state, idx, "angle").value_or(0.0F));
    spec.cone_half_angle_rad =
        TableOptFloat(state, idx, "cone_half_angle_rad")
            .value_or(TableOptFloat(state, idx, "cone").value_or(std::numbers::pi_v<float>));
    spec.gravity = TableOptFloat(state, idx, "gravity").value_or(0.0F);
    spec.drag = TableOptFloat(state, idx, "drag").value_or(0.0F);
    spec.velocity_aligned = TableOptBool(state, idx, "velocity_aligned").value_or(false);
    spec.world_anchored = TableOptBool(state, idx, "world_anchored").value_or(false);
    spec.animated_lifetime = TableOptBool(state, idx, "animated_lifetime").value_or(false);
}

ParticleEmitSpec ParseParticleEmitTable(lua_State* state, int idx)
{
    luaL_checktype(state, idx, LUA_TTABLE);
    ParticleEmitSpec spec{};
    lua_rawgetfield(state, idx, "kind");
    if (lua_type(state, -1) == LUA_TSTRING)
    {
        spec.kind = lua_tostring(state, -1);
    }
    lua_pop(state, 1);
    lua_rawgetfield(state, idx, "layer");
    if (lua_type(state, -1) == LUA_TSTRING)
    {
        spec.layer = lua_tostring(state, -1);
    }
    lua_pop(state, 1);
    if (const auto count = TableOptIntOpt(state, idx, "count"))
    {
        spec.count = static_cast<std::size_t>(std::max(0, *count));
    }
    constexpr float kDefaultOrigin = 0.5F;
    constexpr float kDefaultSpreadX = 0.12F;
    constexpr float kDefaultSpreadY = 0.08F;
    constexpr float kDefaultSpeed = 0.25F;
    constexpr float kDefaultLifeSec = 1.2F;
    spec.origin_x = TableOptFloat(state, idx, "origin_x").value_or(kDefaultOrigin);
    spec.origin_y = TableOptFloat(state, idx, "origin_y").value_or(kDefaultOrigin);
    spec.spread_x = TableOptFloat(state, idx, "spread_x").value_or(kDefaultSpreadX);
    spec.spread_y = TableOptFloat(state, idx, "spread_y").value_or(kDefaultSpreadY);
    spec.speed = TableOptFloat(state, idx, "speed").value_or(kDefaultSpeed);
    spec.size = TableOptFloat(state, idx, "size").value_or(1.0F);
    spec.life_sec = TableOptFloat(state, idx, "life_sec").value_or(kDefaultLifeSec);
    spec.emissive = TableOptFloat(state, idx, "emissive").value_or(0.0F);
    ParseParticleEmitColorsAndMotion(state, idx, spec);
    return spec;
}

int LuaWeatherSet(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "weather.set");
    const WeatherSpec spec = ParseWeatherTable(state, kMinArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->WeatherSet(spec);
    }
    return 0;
}

int LuaWeatherClear(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "weather.clear");
    if (self.m_actions != nullptr)
    {
        self.m_actions->WeatherClear();
    }
    return 0;
}

int LuaWeatherGet(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const auto area_id = lua_gettop(state) >= kMinArgIdx && !lua_isnil(state, kMinArgIdx)
                             ? static_cast<std::uint16_t>(std::clamp(
                                   luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16))
                             : std::uint16_t{0U};
    const WeatherSpec w =
        self.m_actions != nullptr ? self.m_actions->WeatherGet(area_id) : WeatherSpec{};
    lua_newtable(state);
    lua_pushlstring(state, w.preset.data(), w.preset.size());
    lua_setfield(state, -2, "preset");
    lua_pushnumber(state, w.intensity);
    lua_setfield(state, -2, "intensity");
    lua_pushnumber(state, w.wind_x);
    lua_setfield(state, -2, "wind_x");
    lua_pushnumber(state, w.wind_y);
    lua_setfield(state, -2, "wind_y");
    lua_pushinteger(state, static_cast<int>(w.tint_rgb));
    lua_setfield(state, -2, "tint_rgb");
    lua_pushnumber(state, w.light_gain);
    lua_setfield(state, -2, "light_gain");
    lua_pushboolean(state, w.enabled ? 1 : 0);
    lua_setfield(state, -2, "enabled");
    return 1;
}

int LuaWeatherSetArea(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "weather.set_area");
    const auto area_id = static_cast<std::uint16_t>(
        std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
    const WeatherSpec spec = ParseWeatherTable(state, kSecondArgIdx);
    if (self.m_actions != nullptr)
    {
        self.m_actions->WeatherSetArea(area_id, spec);
    }
    return 0;
}

int LuaWeatherClearArea(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "weather.clear_area");
    const auto area_id = static_cast<std::uint16_t>(
        std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
    if (self.m_actions != nullptr)
    {
        self.m_actions->WeatherClearArea(area_id);
    }
    return 0;
}

int LuaParticlesEmit(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "particles.emit");
    const ParticleEmitSpec spec = ParseParticleEmitTable(state, kMinArgIdx);
    const std::size_t emitted =
        self.m_actions != nullptr ? self.m_actions->ParticlesEmit(spec) : 0U;
    lua_pushinteger(state, static_cast<int>(emitted));
    return 1;
}

int LuaParticlesClear(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    RequireRenderWrite(state, self, "particles.clear");
    if (self.m_actions != nullptr)
    {
        self.m_actions->ParticlesClear();
    }
    return 0;
}

int LuaParticlesCount(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::size_t count = self.m_actions != nullptr ? self.m_actions->ParticlesCount() : 0U;
    lua_pushinteger(state, static_cast<int>(count));
    return 1;
}

} // namespace

void VmImpl::RegisterRenderAndEffectsTables(lua_State* state)
{
    constexpr std::array kRender{luaL_Reg{"set_spell_rule", LuaRenderSetSpellRule},
                                 luaL_Reg{"clear_spell_rule", LuaRenderClearSpellRule},
                                 luaL_Reg{"clear_spell_rules", LuaRenderClearSpellRules},
                                 luaL_Reg{"set_glow_colors", LuaRenderSetGlowColors},
                                 luaL_Reg{"get_atmosphere", LuaRenderGetAtmosphere},
                                 luaL_Reg{"override_atmosphere", LuaRenderOverrideAtmosphere},
                                 luaL_Reg{"clear_atmosphere", LuaRenderClearAtmosphere},
                                 luaL_Reg{"set_area_profile", LuaRenderSetAreaProfile},
                                 luaL_Reg{"clear_area_profile", LuaRenderClearAreaProfile},
                                 luaL_Reg{"add_emitter", LuaRenderAddEmitter},
                                 luaL_Reg{"update_emitter", LuaRenderUpdateEmitter},
                                 luaL_Reg{"remove_emitter", LuaRenderRemoveEmitter},
                                 luaL_Reg{"clear_emitters", LuaRenderClearEmitters},
                                 luaL_Reg{"add_vram_rule", LuaRenderAddVRAMRule},
                                 luaL_Reg{"clear_vram_rules", LuaRenderClearVRAMRules},
                                 luaL_Reg{"set_material", LuaRenderSetMaterial},
                                 luaL_Reg{"clear_material", LuaRenderClearMaterial},
                                 luaL_Reg{"clear_materials", LuaRenderClearMaterials},
                                 luaL_Reg{"reload_materials", LuaRenderReloadMaterials},
                                 luaL_Reg{nullptr, nullptr}};
    constexpr std::array kEvents{luaL_Reg{"on", LuaEventsOn}, luaL_Reg{"off", LuaEventsOff},
                                 luaL_Reg{nullptr, nullptr}};
    constexpr std::array kHaptics{luaL_Reg{"play", LuaHapticsPlay}, luaL_Reg{nullptr, nullptr}};
    constexpr std::array kLighting{luaL_Reg{"pulse", LuaLightingPulse}, luaL_Reg{nullptr, nullptr}};
    constexpr std::array kWeather{luaL_Reg{"set", LuaWeatherSet},
                                  luaL_Reg{"clear", LuaWeatherClear},
                                  luaL_Reg{"get", LuaWeatherGet},
                                  luaL_Reg{"set_area", LuaWeatherSetArea},
                                  luaL_Reg{"clear_area", LuaWeatherClearArea},
                                  luaL_Reg{nullptr, nullptr}};
    constexpr std::array kParticles{
        luaL_Reg{"emit", LuaParticlesEmit}, luaL_Reg{"clear", LuaParticlesClear},
        luaL_Reg{"count", LuaParticlesCount}, luaL_Reg{nullptr, nullptr}};
    RegisterGlobalTable(state, "render", kRender.data());
    RegisterGlobalTable(state, "events", kEvents.data());
    RegisterGlobalTable(state, "haptics", kHaptics.data());
    RegisterGlobalTable(state, "lighting", kLighting.data());
    RegisterGlobalTable(state, "weather", kWeather.data());
    RegisterGlobalTable(state, "particles", kParticles.data());
}

} // namespace modding
