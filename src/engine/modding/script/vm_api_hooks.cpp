#include "engine/modding/script/detail/vm_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <lua.h>
#include <lualib.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{
namespace
{
int LuaAPIHas(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const char* name = VmImpl::Text(state, kMinArgIdx);
    lua_pushboolean(state, self.FindSpec(name) != nullptr ? 1 : 0);
    return 1;
}

int RecordHandle(VmImpl& self, VmImpl::HookHandleKind kind, std::string key, int opcode, int ref)
{
    const int id = self.m_next_handle++;
    self.m_handles.emplace(id, VmImpl::HookHandle{kind, std::move(key), opcode, ref});
    return id;
}

void UnrefFuncRefs(lua_State* state, const FuncRefs& refs) noexcept
{
    if (refs.pre != LUA_NOREF)
    {
        lua_unref(state, refs.pre);
    }
    if (refs.replace != LUA_NOREF)
    {
        lua_unref(state, refs.replace);
    }
    if (refs.post != LUA_NOREF)
    {
        lua_unref(state, refs.post);
    }
}

template <HookKind Kind, VmImpl::HookHandleKind HandleKind>
int RegisterSimpleHook(lua_State* state, const char* fn_name, const char* kind_name,
                       StringMap<std::vector<int>>& table)
{
    auto& self = VmImpl::Self(state);
    if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
    {
        luaL_error(state, "%s can only be called during script load", fn_name);
    }
    if (self.m_events.size() + self.m_filters.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "hook name limit reached");
    }
    const char* api = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    if (!self.SpecMatches(api, Kind))
    {
        luaL_error(state, "unknown %s hook: %s", kind_name, api);
    }
    auto& hooks = table[std::string(api)];
    if (hooks.size() >= self.m_limits.max_hooks_per_api)
    {
        luaL_error(state, "too many %s hooks for %s", kind_name, api);
    }
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    hooks.push_back(ref);
    const int handle = RecordHandle(self, HandleKind, api, -1, ref);
    self.NotifyHooksChanged();
    lua_pushinteger(state, handle);
    return 1;
}

int LuaModsOn(lua_State* state)
{
    return RegisterSimpleHook<HookKind::Event, VmImpl::HookHandleKind::Event>(
        state, "mods.on", "event", VmImpl::Self(state).m_events);
}

int LuaModsFilter(lua_State* state)
{
    return RegisterSimpleHook<HookKind::Value, VmImpl::HookHandleKind::Filter>(
        state, "mods.filter", "filter", VmImpl::Self(state).m_filters);
}

void PushOptionalFunc(lua_State* state, const char* field)
{
    lua_rawgetfield(state, kSecondArgIdx, field);
    if (!lua_isnil(state, -1) && !lua_isfunction(state, -1))
    {
        luaL_error(state, "func hook field %s must be a function", field);
    }
}

int RefFunction(lua_State* state, int index)
{
    return lua_isfunction(state, index) ? lua_ref(state, index) : LUA_NOREF;
}

int LuaModsFunc(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
    {
        luaL_error(state, "mods.func can only be called during script load");
    }
    const char* api = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);
    if (!self.SpecMatches(api, HookKind::Func))
    {
        luaL_error(state, "unknown func hook: %s", api);
    }
    const auto existing = self.m_funcs.find(api);
    if (existing == self.m_funcs.end() && self.m_funcs.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "too many func hooks registered");
    }
    PushOptionalFunc(state, "pre");
    PushOptionalFunc(state, "replace");
    PushOptionalFunc(state, "post");
    FuncRefs refs{RefFunction(state, -kThirdArgIdx), RefFunction(state, -2), RefFunction(state, -1),
                  0};
    if (refs.pre == LUA_NOREF && refs.replace == LUA_NOREF && refs.post == LUA_NOREF)
    {
        luaL_error(state, "func hook %s needs pre, replace or post", api);
    }
    const int handle = RecordHandle(self, VmImpl::HookHandleKind::Func, api, -1, refs.replace);
    refs.owner_handle = handle;
    if (existing != self.m_funcs.end())
    {
        self.m_handles.erase(existing->second.owner_handle);
        UnrefFuncRefs(state, existing->second);
        existing->second = refs;
    }
    else
    {
        self.m_funcs.emplace(api, refs);
    }
    self.NotifyHooksChanged();
    lua_pushinteger(state, handle);
    return 1;
}

template <typename MapT, typename KeyT>
static void EraseHookRef(lua_State* state, MapT& map, const KeyT& key, int ref)
{
    if (const auto found = map.find(key); found != map.end())
    {
        std::erase(found->second, ref);
        if (found->second.empty())
        {
            map.erase(found);
        }
    }
    if (ref != LUA_NOREF)
    {
        lua_unref(state, ref);
    }
}

int LuaModsOff(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int handle = VmImpl::Integer(state, kMinArgIdx, 1);
    const auto it = self.m_handles.find(handle);
    if (it == self.m_handles.end())
    {
        lua_pushboolean(state, 0);
        return 1;
    }
    const VmImpl::HookHandle entry = std::move(it->second);
    self.m_handles.erase(it);
    switch (entry.kind)
    {
    case VmImpl::HookHandleKind::Event:
        EraseHookRef(state, self.m_events, entry.key, entry.ref);
        break;
    case VmImpl::HookHandleKind::Filter:
        EraseHookRef(state, self.m_filters, entry.key, entry.ref);
        break;
    case VmImpl::HookHandleKind::Custom:
        EraseHookRef(state, self.m_custom_events, entry.key, entry.ref);
        break;
    case VmImpl::HookHandleKind::Opcode:
        EraseHookRef(state, self.m_script_opcodes, entry.opcode, entry.ref);
        break;
    case VmImpl::HookHandleKind::Func:
        if (const auto found = self.m_funcs.find(entry.key);
            found != self.m_funcs.end() && found->second.owner_handle == handle)
        {
            UnrefFuncRefs(state, found->second);
            self.m_funcs.erase(found);
        }
        break;
    }
    self.NotifyHooksChanged();
    lua_pushboolean(state, 1);
    return 1;
}

int LuaModsToggle(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* api = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
    if ((!self.m_in_load && !self.m_limits.allow_runtime_hooks) ||
        self.m_toggles.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "toggle must be declared at load within budget");
    }
    const bool ok =
        self.SpecMatches(api, HookKind::Fix) || self.SpecMatches(api, HookKind::Feature);
    if (!ok)
    {
        luaL_error(state, "unknown toggle: %s", api);
    }
    const bool enabled = lua_toboolean(state, kSecondArgIdx) != 0;
    self.m_toggles[std::string(api)] = enabled;
    self.NotifyHooksChanged();
    return 0;
}

int LuaModsCap(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* name = VmImpl::Text(state, kMinArgIdx);
    const double raw = luaL_checknumber(state, kSecondArgIdx);
    if ((!self.m_in_load && !self.m_limits.allow_runtime_hooks) ||
        self.m_caps.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "cap must be declared at load within budget");
    }
    if (name[0] == '\0' || !std::isfinite(raw))
    {
        luaL_error(state, "invalid cap declaration");
    }
    self.m_caps[std::string(name)] = static_cast<std::int64_t>(raw);
    return 0;
}

int LuaModsGetCap(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const char* name = VmImpl::Text(state, kMinArgIdx);
    const auto it = self.m_caps.find(name);
    if (it == self.m_caps.end())
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushnumber(state, static_cast<double>(it->second));
    return 1;
}

int LuaModsHooks(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    lua_newtable(state);
    for (const char* field : {"events", "filters", "funcs", "toggles", "tables"})
    {
        lua_newtable(state);
        lua_setfield(state, -2, field);
    }
    const auto push_to = [&](const char* field, const std::string& name)
    {
        lua_getfield(state, -1, field);
        const int len = lua_objlen(state, -1);
        lua_pushlstring(state, name.data(), name.size());
        lua_rawseti(state, -2, len + 1);
        lua_pop(state, 1);
    };
    std::vector<const StringMap<SpecCopy>::value_type*> sorted_specs;
    sorted_specs.reserve(self.m_specs.size());
    for (const auto& entry : self.m_specs)
    {
        sorted_specs.push_back(&entry);
    }
    std::ranges::sort(sorted_specs,
                      [](const auto* a, const auto* b) { return a->first < b->first; });
    for (const auto* entry : sorted_specs)
    {
        const auto& [name, spec] = *entry;
        switch (spec.kind)
        {
        case HookKind::Event:
            push_to("events", name);
            break;
        case HookKind::Value:
            push_to("filters", name);
            break;
        case HookKind::Func:
            push_to("funcs", name);
            break;
        case HookKind::Fix:
        case HookKind::Feature:
            push_to("toggles", name);
            break;
        case HookKind::Table:
            push_to("tables", name);
            break;
        }
    }
    return 1;
}

int LuaModsOpcode(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int op = VmImpl::Integer(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    constexpr int kMaxOpcode = 256;
    if ((!self.m_in_load && !self.m_limits.allow_runtime_hooks) ||
        self.m_script_opcodes.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "opcode must be declared at load within budget");
    }
    if (op < 0 || op >= kMaxOpcode)
    {
        luaL_error(state, "script opcode %d out of range [0, 255]", op);
    }
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    self.m_script_opcodes[op].push_back(ref);
    const int handle = RecordHandle(self, VmImpl::HookHandleKind::Opcode, {}, op, ref);
    self.NotifyHooksChanged();
    lua_pushinteger(state, handle);
    return 1;
}

int LuaModsSaveStorage(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    self.Stage(
        [&self]
        {
            if (self.m_actions != nullptr)
            {
                self.m_actions->SaveStorage();
            }
        });
    return 0;
}

int LuaModsList(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    lua_newtable(state);
    if (!self.m_runtime_queries)
    {
        return 1;
    }
    int idx = 1;
    for (const ModInfo& info : self.m_runtime_queries())
    {
        lua_newtable(state);
        lua_pushlstring(state, info.id.data(), info.id.size());
        lua_setfield(state, -2, "id");
        lua_pushlstring(state, info.version.data(), info.version.size());
        lua_setfield(state, -2, "version");
        lua_rawseti(state, -2, idx++);
    }
    return 1;
}

int LuaModsExport(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string_view name = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    if (name.empty() || self.m_exports.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "invalid or excessive export name");
    }
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    if (const auto it = self.m_exports.find(name); it != self.m_exports.end())
    {
        lua_unref(state, it->second);
        it->second = ref;
    }
    else
    {
        self.m_exports.emplace(std::string(name), ref);
    }
    return 0;
}

int LuaModsCall(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (!self.m_export_call)
    {
        luaL_error(state, "cross-mod RPC unavailable");
    }
    const std::string_view target = VmImpl::Text(state, kMinArgIdx);
    const std::string_view name = VmImpl::Text(state, kSecondArgIdx);
    const int top = lua_gettop(state);
    lua_newtable(state);
    for (int i = kThirdArgIdx; i <= top; ++i)
    {
        lua_pushvalue(state, i);
        lua_rawseti(state, -2, i - kThirdArgIdx + 1);
    }
    std::string encoded;
    if (!EncodeValue(state, lua_gettop(state), encoded, self.m_limits.max_custom_payload_bytes))
    {
        lua_pop(state, 1);
        luaL_error(state, "cross-mod RPC arguments could not be serialized");
    }
    lua_pop(state, 1);
    const auto result = self.m_export_call(target, name, encoded);
    if (!result)
    {
        luaL_error(state, "%s", result.error().c_str());
    }
    if (result->empty() || !DecodeValue(state, *result))
    {
        lua_pushnil(state);
    }
    return 1;
}

int LuaModsHasExport(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view target = VmImpl::Text(state, kMinArgIdx);
    const std::string_view name = VmImpl::Text(state, kSecondArgIdx);
    const bool found = self.m_export_query && self.m_export_query(target, name);
    lua_pushboolean(state, found ? 1 : 0);
    return 1;
}

int LuaModsListExports(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view target = VmImpl::Text(state, kMinArgIdx);
    lua_newtable(state);
    if (!self.m_export_list)
    {
        return 1;
    }
    int idx = 1;
    for (const auto& name : self.m_export_list(target))
    {
        lua_pushlstring(state, name.data(), name.size());
        lua_rawseti(state, -2, idx++);
    }
    return 1;
}

int LuaModsReadAsset(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    if (!self.HasCapability("asset.read"))
    {
        luaL_error(state, "mod.read_asset requires asset.read capability");
    }
    const std::string_view path = VmImpl::Text(state, kMinArgIdx);
    if (self.m_actions == nullptr)
    {
        lua_pushnil(state);
        return 1;
    }
    std::optional<std::string> data;
    if (lua_isnoneornil(state, kSecondArgIdx))
    {
        data = self.m_actions->ReadAsset(self.m_id, path);
    }
    else
    {
        constexpr std::int64_t kMaxExactOffset = (1LL << 53) - 1;
        const auto offset = CheckExactInt(state, kSecondArgIdx, 0, kMaxExactOffset);
        const int length = VmImpl::Integer(state, kThirdArgIdx, 0);
        if (!offset)
        {
            luaL_error(state, "expected a nonnegative integer file offset");
        }
        data = self.m_actions->ReadAssetRange(self.m_id, path, static_cast<std::uint64_t>(*offset),
                                              static_cast<std::size_t>(length));
    }
    if (!data)
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushlstring(state, data->data(), data->size());
    return 1;
}

int LuaModsListAssets(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view prefix =
        lua_isnoneornil(state, kMinArgIdx) ? std::string_view{} : VmImpl::Text(state, kMinArgIdx);
    lua_newtable(state);
    if (self.m_actions == nullptr)
    {
        return 1;
    }
    int idx = 1;
    for (const auto& file : self.m_actions->ListAssets(self.m_id, prefix))
    {
        lua_pushlstring(state, file.data(), file.size());
        lua_rawseti(state, -2, idx++);
    }
    return 1;
}

Xoshiro256PlusPlus& DomainRng(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* domain = lua_tostring(state, lua_upvalueindex(1));
    const std::string_view key = domain != nullptr ? std::string_view(domain) : "";
    const auto it = self.m_domain_rngs.find(key);
    if (it != self.m_domain_rngs.end())
    {
        return it->second;
    }
    if (self.m_domain_rngs.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "too many rng domains");
    }
    return self.m_domain_rngs
        .emplace(std::string(key), Xoshiro256PlusPlus::Seed(self.m_rng_base_seed, key))
        .first->second;
}

int RngArgBase(lua_State* state) noexcept
{
    return lua_type(state, kMinArgIdx) == LUA_TTABLE ? kSecondArgIdx : kMinArgIdx;
}

int LuaDomainRngNext(lua_State* state)
{
    const std::uint64_t raw = DomainRng(state).Next();
    lua_pushnumber(state, static_cast<double>(raw >> kRngU32Shift));
    return 1;
}

int LuaDomainRngFloat(lua_State* state)
{
    const std::uint64_t raw = DomainRng(state).Next();
    lua_pushnumber(state, static_cast<double>(raw >> kRngFloatShift) * kRngFloatScale);
    return 1;
}

int PushRngIntRange(lua_State* state, int base, int argc, std::uint64_t raw)
{
    const auto first = static_cast<std::int64_t>(VmImpl::Integer(state, base));
    std::int64_t low = 1;
    std::int64_t high = first;
    if (argc >= 2)
    {
        low = first;
        high = static_cast<std::int64_t>(VmImpl::Integer(state, base + 1));
    }
    if (low > high)
    {
        luaL_error(state, "rng range is empty");
    }
    const auto span = static_cast<std::uint64_t>(high - low) + 1U;
    lua_pushnumber(state, static_cast<double>(low + static_cast<std::int64_t>(raw % span)));
    return 1;
}

int LuaDomainRngInt(lua_State* state)
{
    const int base = RngArgBase(state);
    const int argc = lua_gettop(state) - base + 1;
    if (argc <= 0)
    {
        luaL_error(state, "rng.int requires an upper bound");
    }
    return PushRngIntRange(state, base, argc, DomainRng(state).Next());
}

int LuaDomainRngChance(lua_State* state)
{
    const double prob = luaL_checknumber(state, RngArgBase(state));
    if (!std::isfinite(prob))
    {
        luaL_error(state, "rng.chance requires a finite probability");
    }
    const std::uint64_t raw = DomainRng(state).Next();
    const double roll = static_cast<double>(raw >> kRngFloatShift) * kRngFloatScale;
    lua_pushboolean(state, (prob >= 1.0 || (prob > 0.0 && roll < prob)) ? 1 : 0);
    return 1;
}

int PushDomainRng(lua_State* state, std::string_view domain)
{
    auto& self = VmImpl::Self(state);
    if (domain.empty())
    {
        luaL_error(state, "rng domain must not be empty");
    }
    if (!self.m_domain_rngs.contains(domain) &&
        self.m_domain_rngs.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "too many rng domains");
    }
    constexpr std::array<std::pair<const char*, lua_CFunction>, kRngMethodCount> kMethods{{
        {"next", LuaDomainRngNext},
        {"int", LuaDomainRngInt},
        {"float", LuaDomainRngFloat},
        {"chance", LuaDomainRngChance},
    }};
    lua_createtable(state, 0, static_cast<int>(kMethods.size()));
    for (const auto& [name, fn] : kMethods)
    {
        lua_pushlstring(state, domain.data(), domain.size());
        lua_pushcclosure(state, fn, name, 1);
        lua_setfield(state, -2, name);
    }
    lua_setreadonly(state, -1, 1);
    return 1;
}

int LuaModsRng(lua_State* state)
{
    const int argc = lua_gettop(state);
    if (argc >= 1 && lua_type(state, kMinArgIdx) == LUA_TSTRING)
    {
        return PushDomainRng(state, VmImpl::Text(state, kMinArgIdx));
    }
    auto& self = VmImpl::Self(state);
    const std::uint64_t raw = NextRng(self.m_rng_state);
    if (argc == 0)
    {
        lua_pushnumber(state, static_cast<double>(raw & kRngMask31));
        return 1;
    }
    return PushRngIntRange(state, kMinArgIdx, argc, raw);
}

LogSeverity ParseLogSeverity(lua_State* state, int index) noexcept
{
    if (lua_gettop(state) < index || lua_type(state, index) != LUA_TSTRING)
    {
        return LogSeverity::Info;
    }
    const std::string_view level = lua_tostring(state, index);
    if (level == "error")
    {
        return LogSeverity::Error;
    }
    if (level == "warn")
    {
        return LogSeverity::Warn;
    }
    if (level == "debug")
    {
        return LogSeverity::Debug;
    }
    if (level == "trace")
    {
        return LogSeverity::Trace;
    }
    return LogSeverity::Info;
}

int LuaModsLog(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::string text = VmImpl::Text(state, kMinArgIdx);
    const LogSeverity severity = ParseLogSeverity(state, kSecondArgIdx);
    self.Stage(
        [&self, severity, msg = std::move(text)]
        {
            if (self.m_actions != nullptr)
            {
                self.m_actions->Log(
                    severity, self.m_id.empty() ? msg : std::format("pack={} {}", self.m_id, msg));
            }
        });
    return 0;
}

int LuaModsOnCustom(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
    {
        luaL_error(state, "mods.on_custom can only be called during script load");
    }
    const std::string_view event = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    if (!IsValidCustomEvent(event))
    {
        luaL_error(state, "invalid custom event name");
    }
    if (!self.m_custom_events.contains(event) &&
        self.m_custom_events.size() >= self.m_limits.max_registered_funcs)
    {
        luaL_error(state, "custom event name limit reached");
    }
    auto& hooks = self.m_custom_events[std::string(event)];
    if (hooks.size() >= self.m_limits.max_hooks_per_api)
    {
        luaL_error(state, "too many custom event listeners");
    }
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    hooks.push_back(ref);
    lua_pushinteger(
        state, RecordHandle(self, VmImpl::HookHandleKind::Custom, std::string(event), -1, ref));
    return 1;
}

int LuaModsEmit(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string_view event = VmImpl::Text(state, kMinArgIdx);
    if (!IsValidCustomEvent(event))
    {
        luaL_error(state, "invalid custom event name");
    }
    std::string payload =
        EncodeCustomPayload(state, kSecondArgIdx, self.m_limits.max_custom_payload_bytes);
    self.Stage(
        [&self, name = std::string(event), body = std::move(payload)]
        {
            if (self.m_actions != nullptr && self.m_actions->AssistsLocked())
            {
                return;
            }
            if (self.m_custom_callback)
            {
                self.m_custom_callback(name, body);
            }
            else
            {
                self.DeliverCustomImpl(name, body);
            }
        });
    return 0;
}

int InvokeCustom(lua_State* state)
{
    const auto& call = *static_cast<const VmImpl::CustomCall*>(lua_touserdata(state, 1));
    lua_getref(state, call.ref);
    DecodeCustomPayload(state, call.payload);
    lua_call(state, 1, 0);
    return 0;
}

} // namespace

void VmImpl::DeliverCustomImpl(std::string_view event, std::string_view payload)
{
    if (IsDisabled() || m_custom_depth >= m_limits.max_custom_depth)
    {
        return;
    }
    const auto it = m_custom_events.find(event);
    if (it == m_custom_events.end() || it->second.empty())
    {
        return;
    }
    const std::vector<int> refs = it->second;
    ++m_custom_depth;
    for (const int ref : refs)
    {
        if (IsDisabled())
        {
            break;
        }
        CustomCall call{.ref = ref, .payload = payload};
        if (!Transaction(InvokeCustom, &call, nullptr,
                         [] { return std::expected<void, std::string>{}; }))
        {
            continue;
        }
    }
    --m_custom_depth;
}

int VmImpl::LuaDataHas(lua_State* state)
{
    const auto& self = Self(state);
    const char* table = Text(state, kMinArgIdx);
    const SpecCopy* spec = self.FindSpec(table);
    lua_pushboolean(state, spec != nullptr && spec->kind == HookKind::Table ? 1 : 0);
    return 1;
}

namespace
{
void StageRowOverride(VmImpl& self, std::string key, std::uint16_t index, const char* ptr,
                      std::size_t len)
{
    RowOverride row;
    row.index = index;
    row.bytes.assign(reinterpret_cast<const std::uint8_t*>(ptr),
                     reinterpret_cast<const std::uint8_t*>(ptr) + len);
    self.Stage(
        [&self, key = std::move(key), row = std::move(row)]() mutable
        {
            auto& list = self.m_data_overrides[key];
            const auto it = std::ranges::find(list, row.index, &RowOverride::index);
            if (it != list.end())
            {
                it->bytes = std::move(row.bytes);
            }
            else
            {
                list.push_back(std::move(row));
            }
        });
}

} // namespace

int VmImpl::LuaDataOverride(lua_State* state)
{
    auto& self = Self(state);
    if (!self.m_in_data_stage && !self.m_limits.allow_runtime_data_override)
    {
        luaL_error(state, "data.override is only allowed during data stage (data.luau, "
                          "data-updates.luau, or data-final-fixes.luau)");
    }
    const char* table = Text(state, kMinArgIdx);
    const int idx = Integer(state, kSecondArgIdx);
    std::size_t len = 0;
    const char* ptr = luaL_checklstring(state, kThirdArgIdx, &len);
    const SpecCopy* spec = self.FindSpec(table);
    if (!self.m_specs.empty() && (spec == nullptr || spec->kind != HookKind::Table))
    {
        luaL_error(state, "unknown data table: %s", table);
    }
    if (len > self.m_limits.max_transfer || !std::in_range<std::uint16_t>(idx))
    {
        luaL_error(state, "row index out of range");
    }
    if (spec != nullptr && spec->row_size > 0U && len != spec->row_size)
    {
        luaL_error(state, "row size %u does not match table size %u", static_cast<unsigned>(len),
                   static_cast<unsigned>(spec->row_size));
    }
    StageRowOverride(self, std::string(table), static_cast<std::uint16_t>(idx), ptr, len);
    self.NotifyHooksChanged();
    return 0;
}

namespace
{
std::string PrototypeIDKey(lua_State* state, int idx)
{
    const int type = lua_type(state, idx);
    if (type == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* ptr = lua_tolstring(state, idx, &len);
        if (len == 0)
        {
            luaL_error(state, "prototype id cannot be empty");
        }
        return {ptr, len};
    }
    if (type == LUA_TNUMBER)
    {
        constexpr double kMaxExactInt = 9007199254740992.0;
        const double num = lua_tonumber(state, idx);
        if (!std::isfinite(num) || std::trunc(num) != num || num < -kMaxExactInt ||
            num > kMaxExactInt)
        {
            luaL_error(state, "numeric prototype id must be an exact integer");
        }
        return std::to_string(static_cast<std::int64_t>(num));
    }
    luaL_error(state, "prototype id must be a string or integer");
}

void PushPrototypeFields(lua_State* state, const PrototypeFields& fields)
{
    lua_newtable(state);
    for (const auto& [field, value] : fields)
    {
        std::visit(
            [state](const auto& item)
            {
                using T = std::decay_t<decltype(item)>;
                if constexpr (std::is_same_v<T, bool>)
                {
                    lua_pushboolean(state, item ? 1 : 0);
                }
                else if constexpr (std::is_same_v<T, std::int64_t>)
                {
                    lua_pushnumber(state, static_cast<double>(item));
                }
                else if constexpr (std::is_same_v<T, double>)
                {
                    lua_pushnumber(state, item);
                }
                else
                {
                    lua_pushlstring(state, item.data(), item.size());
                }
            },
            value);
        lua_setfield(state, -2, field.c_str());
    }
}

void AssignPrototypeFieldValue(lua_State* state, const std::string_view key, const char* key_ptr,
                               PrototypeFields& target)
{
    constexpr double kMaxExactInt = 9007199254740992.0;
    const int vtype = lua_type(state, -1);
    if (vtype == LUA_TBOOLEAN)
    {
        target[std::string(key)] = lua_toboolean(state, -1) != 0;
        return;
    }
    if (vtype == LUA_TNUMBER)
    {
        const double num = lua_tonumber(state, -1);
        if (std::isfinite(num) && std::trunc(num) == num && num >= -kMaxExactInt &&
            num <= kMaxExactInt)
        {
            target[std::string(key)] = static_cast<std::int64_t>(num);
        }
        else
        {
            target[std::string(key)] = num;
        }
        return;
    }
    if (vtype == LUA_TSTRING)
    {
        std::size_t val_len = 0;
        const char* val_ptr = lua_tolstring(state, -1, &val_len);
        target[std::string(key)] = std::string(val_ptr, val_len);
        return;
    }
    luaL_error(state, "prototype field '%s' must be a boolean, number, or string", key_ptr);
}

void MergePrototypeFields(lua_State* state, int table_idx, PrototypeFields& target,
                          bool skip_entry_meta)
{
    const int abs_idx = table_idx < 0 ? lua_gettop(state) + table_idx + 1 : table_idx;
    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0)
    {
        if (lua_type(state, -2) != LUA_TSTRING)
        {
            luaL_error(state, "prototype field names must be strings");
        }
        std::size_t key_len = 0;
        const char* key_ptr = lua_tolstring(state, -2, &key_len);
        const std::string_view key(key_ptr, key_len);
        if (key.empty())
        {
            luaL_error(state, "prototype field name cannot be empty");
        }
        if (!skip_entry_meta || (key != "type" && key != "id"))
        {
            AssignPrototypeFieldValue(state, key, key_ptr, target);
        }
        lua_pop(state, 1);
    }
}

void EnsurePrototypeWritable(const VmImpl& self, lua_State* state)
{
    if (self.ActiveDataStage().frozen || !self.m_in_data_stage)
    {
        luaL_error(state, "data.raw is read-only during %s stage", self.m_stage.c_str());
    }
}

} // namespace

int VmImpl::LuaDataStage(lua_State* state)
{
    const auto& self = Self(state);
    lua_pushlstring(state, self.m_stage.data(), self.m_stage.size());
    return 1;
}

namespace
{
int PushPrototypeEntry(lua_State* state, const char* domain, int key_idx)
{
    const auto& self = VmImpl::Self(state);
    const std::string key = PrototypeIDKey(state, key_idx);
    const auto& prototypes = self.ActiveDataStage().prototypes;
    const auto dom_it = prototypes.find(domain);
    if (dom_it == prototypes.end())
    {
        lua_pushnil(state);
        return 1;
    }
    const auto entry_it = dom_it->second.find(key);
    if (entry_it == dom_it->second.end())
    {
        lua_pushnil(state);
        return 1;
    }
    PushPrototypeFields(state, entry_it->second);
    return 1;
}

int WritePrototypeEntry(lua_State* state, const char* domain, int key_idx, int val_idx)
{
    auto& self = VmImpl::Self(state);
    EnsurePrototypeWritable(self, state);
    if (domain[0] == '\0')
    {
        luaL_error(state, "prototype domain cannot be empty");
    }
    const std::string key = PrototypeIDKey(state, key_idx);
    luaL_checktype(state, val_idx, LUA_TTABLE);
    auto& fields = self.ActiveDataStage().prototypes[std::string(domain)][key];
    MergePrototypeFields(state, val_idx, fields, false);
    return 0;
}

} // namespace

int VmImpl::LuaProtoGet(lua_State* state)
{
    return PushPrototypeEntry(state, Text(state, kMinArgIdx), kSecondArgIdx);
}

int VmImpl::LuaProtoSet(lua_State* state)
{
    return WritePrototypeEntry(state, Text(state, kMinArgIdx), kSecondArgIdx, kThirdArgIdx);
}

int VmImpl::LuaDataExtend(lua_State* state)
{
    auto& self = Self(state);
    EnsurePrototypeWritable(self, state);
    int list_idx = kMinArgIdx;
    if (lua_gettop(state) >= kSecondArgIdx && lua_istable(state, kMinArgIdx) &&
        lua_istable(state, kSecondArgIdx))
    {
        lua_getglobal(state, "data");
        const bool is_method_call = lua_rawequal(state, kMinArgIdx, -1) != 0;
        lua_pop(state, 1);
        if (is_method_call)
        {
            list_idx = kSecondArgIdx;
        }
    }
    luaL_checktype(state, list_idx, LUA_TTABLE);
    const int count = lua_objlen(state, list_idx);
    for (int i = 1; i <= count; ++i)
    {
        lua_rawgeti(state, list_idx, i);
        if (!lua_istable(state, -1))
        {
            luaL_error(state, "data.extend entry %d must be a table", i);
        }
        const int entry_idx = lua_gettop(state);
        lua_getfield(state, entry_idx, "type");
        if (lua_type(state, -1) != LUA_TSTRING)
        {
            luaL_error(state, "data.extend entry %d requires a string type", i);
        }
        std::size_t dom_len = 0;
        const char* dom_ptr = lua_tolstring(state, -1, &dom_len);
        if (dom_len == 0)
        {
            luaL_error(state, "data.extend entry %d type cannot be empty", i);
        }
        const std::string domain(dom_ptr, dom_len);
        lua_pop(state, 1);

        lua_getfield(state, entry_idx, "id");
        const std::string key = PrototypeIDKey(state, -1);
        lua_pop(state, 1);

        auto& fields = self.ActiveDataStage().prototypes[domain][key];
        MergePrototypeFields(state, entry_idx, fields, true);
        lua_pop(state, 1);
    }
    return 0;
}

namespace
{
int LuaRawDomainIndex(lua_State* state)
{
    return PushPrototypeEntry(state, lua_tostring(state, lua_upvalueindex(1)), kSecondArgIdx);
}

int LuaRawDomainNewIndex(lua_State* state)
{
    return WritePrototypeEntry(state, lua_tostring(state, lua_upvalueindex(1)), kSecondArgIdx,
                               kThirdArgIdx);
}

int LuaRawRootIndex(lua_State* state)
{
    if (lua_type(state, kSecondArgIdx) != LUA_TSTRING)
    {
        lua_pushnil(state);
        return 1;
    }
    std::size_t dom_len = 0;
    const char* domain = lua_tolstring(state, kSecondArgIdx, &dom_len);
    if (dom_len == 0)
    {
        lua_pushnil(state);
        return 1;
    }
    lua_newtable(state);
    lua_newtable(state);
    lua_pushlstring(state, domain, dom_len);
    lua_pushcclosure(state, LuaRawDomainIndex, "raw_domain_index", 1);
    lua_setfield(state, -2, "__index");
    lua_pushlstring(state, domain, dom_len);
    lua_pushcclosure(state, LuaRawDomainNewIndex, "raw_domain_newindex", 1);
    lua_setfield(state, -2, "__newindex");
    lua_setmetatable(state, -2);
    if (lua_getreadonly(state, kMinArgIdx) == 0)
    {
        lua_pushvalue(state, kSecondArgIdx);
        lua_pushvalue(state, -2);
        lua_rawset(state, kMinArgIdx);
    }
    return 1;
}

int LuaRawRootNewIndex(lua_State* state)
{
    luaL_error(state, "assign fields inside data.raw.<domain>[id] rather than replacing a "
                      "domain table");
}

} // namespace

void VmImpl::RegisterDataRawAndStage(lua_State* state)
{
    lua_getglobal(state, "data");
    if (!lua_istable(state, -1))
    {
        lua_pop(state, 1);
        return;
    }
    lua_pushstring(state, "control");
    lua_setfield(state, -2, "stage");
    lua_newtable(state);
    lua_newtable(state);
    lua_pushcfunction(state, LuaRawRootIndex, "raw_root_index");
    lua_setfield(state, -2, "__index");
    lua_pushcfunction(state, LuaRawRootNewIndex, "raw_root_newindex");
    lua_setfield(state, -2, "__newindex");
    lua_setmetatable(state, -2);
    lua_setfield(state, -2, "raw");
    lua_pop(state, 1);
}

void VmImpl::SyncDataStageGlobal()
{
    if (m_thread == nullptr)
    {
        return;
    }
    const auto synced = Protected(
        [](lua_State* state) -> int
        {
            const auto& self = Self(state);
            lua_getglobal(state, "data");
            if (lua_istable(state, -1))
            {
                const int was_ro = lua_getreadonly(state, -1);
                if (was_ro != 0)
                {
                    lua_setreadonly(state, -1, 0);
                }
                lua_pushstring(state, "stage");
                lua_pushlstring(state, self.m_stage.data(), self.m_stage.size());
                lua_rawset(state, -kThirdArgIdx);
                if (was_ro != 0)
                {
                    lua_setreadonly(state, -1, 1);
                }
            }
            lua_pop(state, 1);
            return 0;
        },
        nullptr);
    (void)synced;
}

int VmImpl::LuaDataTableInfo(lua_State* state)
{
    const auto& self = Self(state);
    const char* name = Text(state, kMinArgIdx);
    int count = 0;
    int row_size = 0;
    if (!self.m_records || !self.m_records->table_info ||
        !self.m_records->table_info(name, &count, &row_size))
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushinteger(state, count);
    lua_pushinteger(state, row_size);
    return 2;
}

void VmImpl::RegisterModsOnThread(lua_State* thread)
{
    lua_newtable(thread);

    lua_newtable(thread);
    lua_pushinteger(thread, kAPIVersion);
    lua_setfield(thread, -2, "revision");
    lua_pushcfunction(thread, LuaAPIHas, "has");
    lua_setfield(thread, -2, "has");
    lua_setreadonly(thread, -1, 1);
    lua_setfield(thread, -2, "api");

    PushSettingsTable(thread);
    m_settings_ref = lua_ref(thread, -1);
    lua_setfield(thread, -2, "settings");

    lua_newtable(thread);
    lua_pushvalue(thread, -1);
    m_storage_ref = lua_ref(thread, -1);
    lua_pop(thread, 1);
    lua_setfield(thread, -2, "storage");

    constexpr std::array kModFuncs{
        luaL_Reg{"on", LuaModsOn},
        luaL_Reg{"off", LuaModsOff},
        luaL_Reg{"filter", LuaModsFilter},
        luaL_Reg{"func", LuaModsFunc},
        luaL_Reg{"toggle", LuaModsToggle},
        luaL_Reg{"cap", LuaModsCap},
        luaL_Reg{"get_cap", LuaModsGetCap},
        luaL_Reg{"hooks", LuaModsHooks},
        luaL_Reg{"opcode", LuaModsOpcode},
        luaL_Reg{"rng", LuaModsRng},
        luaL_Reg{"log", LuaModsLog},
        luaL_Reg{"emit", LuaModsEmit},
        luaL_Reg{"on_custom", LuaModsOnCustom},
        luaL_Reg{"save_storage", LuaModsSaveStorage},
        luaL_Reg{"mods", LuaModsList},
        luaL_Reg{"export", LuaModsExport},
        luaL_Reg{"call", LuaModsCall},
        luaL_Reg{"has_export", LuaModsHasExport},
        luaL_Reg{"list_exports", LuaModsListExports},
        luaL_Reg{"read_asset", LuaModsReadAsset},
        luaL_Reg{"list_assets", LuaModsListAssets},
        luaL_Reg{nullptr, nullptr},
    };
    luaL_register(thread, nullptr, kModFuncs.data());
    lua_setreadonly(thread, -1, 1);
    lua_setglobal(thread, "mods");

    lua_pushcfunction(thread, LuaOriginalTrampoline, "original");
    m_original_ref = lua_ref(thread, -1);
    lua_pop(thread, 1);
}

} // namespace modding
