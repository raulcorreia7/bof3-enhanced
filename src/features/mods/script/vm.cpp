#include "features/mods/script/vm.h"

#include "features/mods/script/manifest.h"
#include "features/mods/script/records.h"
#include "features/mods/script/vm_codec.h"
#include "mod_library.h"
#include "sdk_modules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <functional>
#include <lua.h>
#include <luacode.h>
#include <lualib.h>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{
namespace
{

struct StringHash
{
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
    {
        return std::hash<std::string_view>{}(sv);
    }
};

template <typename V>
using StringMap = std::unordered_map<std::string, V, StringHash, std::equal_to<>>;

constexpr std::array kBaseLibraries{
    luaL_Reg{"", luaopen_base},
    luaL_Reg{LUA_COLIBNAME, luaopen_coroutine},
    luaL_Reg{LUA_TABLIBNAME, luaopen_table},
    luaL_Reg{LUA_STRLIBNAME, luaopen_string},
    luaL_Reg{LUA_MATHLIBNAME, luaopen_math},
    luaL_Reg{LUA_UTF8LIBNAME, luaopen_utf8},
    luaL_Reg{LUA_BITLIBNAME, luaopen_bit32},
    luaL_Reg{LUA_BUFFERLIBNAME, luaopen_buffer},
    luaL_Reg{LUA_VECLIBNAME, luaopen_vector},
};

constexpr double kInt64Limit = 0x1p63;
constexpr std::uint64_t kRngMask31 = 0x7FFFFFFFULL;
constexpr unsigned kRngFloatShift = 11U;
constexpr unsigned kRngU32Shift = 32U;
constexpr double kRngFloatScale = 0x1p-53;
constexpr std::size_t kRngMethodCount = 4U;
constexpr int kMaxRumbleMs = 5000;
constexpr int kMaxSeID = 65535;
constexpr int kArgThird = 3;
constexpr int kMaxPercent = 100;
constexpr int kMinArgIdx = 1;
constexpr int kSecondArgIdx = 2;
constexpr int kThirdArgIdx = 3;

struct FuncRefs
{
    int pre = LUA_NOREF;
    int replace = LUA_NOREF;
    int post = LUA_NOREF;
};

struct SpecCopy
{
    std::string api;
    HookKind kind = HookKind::Value;
    bool cancel = false;
    std::size_t row_size = 0;
    std::uint32_t row_count = 0;
};

void CallOpener(lua_State* state, lua_CFunction open, const char* name)
{
    lua_pushcfunction(state, open, nullptr);
    lua_pushstring(state, name);
    lua_call(state, 1, 0);
}

void RemoveUnseededRandom(lua_State* state)
{
    lua_getglobal(state, LUA_MATHLIBNAME);
    for (const char* name : {"random", "randomseed"})
    {
        lua_pushnil(state);
        lua_setfield(state, -2, name);
    }
    lua_pop(state, 1);
}

std::optional<std::int64_t> CheckExactInt(lua_State* state, int index, std::int64_t low,
                                          std::int64_t high)
{
    if (lua_type(state, index) != LUA_TNUMBER)
    {
        return std::nullopt;
    }
    const double raw = lua_tonumber(state, index);
    const bool fits = raw >= -kInt64Limit && raw < kInt64Limit;
    if (!std::isfinite(raw) || !fits || std::trunc(raw) != raw)
    {
        return std::nullopt;
    }
    const auto integer = static_cast<std::int64_t>(raw);
    if (integer < low || integer > high)
    {
        return std::nullopt;
    }
    return integer;
}

}

struct Vm::Impl
{
    explicit Impl(const VmConfig& config)
        : m_limits(config.limits), m_actions(config.actions),
          m_rng_state(config.rng_seed == 0U ? 1U : config.rng_seed),
          m_rng_base_seed(config.rng_seed == 0U ? 1U : config.rng_seed),
          m_internals_consent(config.grants.internals_consent)
    {
        m_id = config.id;
        m_menu = config.menu;
        m_lookup = config.lookup;
        m_valid_text = config.valid_text;
        for (const std::string_view cap : config.grants.capabilities)
        {
            m_capabilities.emplace_back(cap);
        }
        for (const std::string_view path : config.grants.internals)
        {
            m_internals.emplace_back(path);
        }
        for (const HookSpec& spec : config.specs)
        {
            m_specs.emplace(std::string(spec.api),
                            SpecCopy{std::string(spec.api), spec.kind, spec.cancel, spec.row_size,
                                     spec.row_count});
        }
        for (const auto& [key, val] : config.settings)
        {
            m_settings.emplace_back(std::string(key), val);
        }
    }

    ~Impl()
    {
        if (m_state != nullptr)
        {
            lua_close(m_state);
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] bool HasCapability(std::string_view capability) const
    {
        if (capability.empty())
        {
            return true;
        }
        if (capability == kInternalsCapability)
        {
            return m_internals_consent && std::ranges::contains(m_capabilities, capability);
        }
        return std::ranges::contains(m_capabilities, capability) ||
               std::ranges::contains(m_capabilities, kUnrestrictedCapability);
    }

    [[nodiscard]] bool HasInternal(std::string_view path) const
    {
        return HasCapability(kInternalsCapability) &&
               (std::ranges::contains(m_internals, path) ||
                std::ranges::contains(m_internals, kUnrestrictedCapability));
    }

    [[nodiscard]] bool IsDisabled() const noexcept
    {
        return m_mem_failed || (m_limits.max_failures > 0 && m_failures >= m_limits.max_failures);
    }

    void NotifyHooksChanged() const
    {
        if (!m_in_load && m_hooks_changed)
        {
            m_hooks_changed();
        }
    }

    [[nodiscard]] const SpecCopy* FindSpec(std::string_view api) const
    {
        const auto it = m_specs.find(api);
        return it == m_specs.end() ? nullptr : &it->second;
    }

    [[nodiscard]] bool SpecMatches(std::string_view api, HookKind kind) const
    {
        if (m_specs.empty())
        {
            return true;
        }
        const SpecCopy* spec = FindSpec(api);
        return spec != nullptr && spec->kind == kind;
    }

    static Impl& Self(lua_State* state)
    {
        return *static_cast<Impl*>(lua_callbacks(state)->userdata);
    }

    static void* Allocate(void* context, void* block, std::size_t previous, std::size_t requested)
    {
        auto& self = *static_cast<Impl*>(context);
        if (requested == 0)
        {
            std::free(block);
            self.m_heap_used -= previous;
            return nullptr;
        }
        if (requested > previous &&
            requested - previous > self.m_limits.heap_bytes - self.m_heap_used)
        {
            return nullptr;
        }
        void* resized = std::realloc(block, requested);
        if (resized != nullptr)
        {
            self.m_heap_used = self.m_heap_used - previous + requested;
        }
        return resized;
    }

    static void Interrupt(lua_State* state, int gc)
    {
        auto& self = Self(state);
        if (gc >= 0 || self.m_limits.interrupts == 0U || self.m_interrupts_left-- > 0)
        {
            return;
        }
        self.m_interrupts_left = 0;
        luaL_error(state, "interrupt budget of %u exceeded", self.m_limits.interrupts);
    }

    void Stage(std::function<void()> commit)
    {
        if (m_staged.size() >= m_limits.max_actions)
        {
            m_overflow = true;
            return;
        }
        m_staged.push_back(std::move(commit));
    }

    struct Call
    {
        int ref = LUA_NOREF;
        const char* global = nullptr;
        std::span<const std::int64_t> args;
        std::optional<std::int64_t> value = std::nullopt;
        const OriginalFunc* original = nullptr;
        int type = LUA_TNIL;
        std::optional<std::int64_t> result = std::nullopt;
        bool flag = false;
    };

    static int Invoke(lua_State* state)
    {
        auto& call = *static_cast<Call*>(lua_touserdata(state, 1));
        if (call.global != nullptr)
        {
            lua_getglobal(state, call.global);
        }
        else
        {
            lua_getref(state, call.ref);
        }
        if (call.original != nullptr)
        {
            lua_getref(state, Self(state).m_original_ref);
        }
        if (call.value)
        {
            lua_pushnumber(state, static_cast<double>(*call.value));
        }
        for (const auto arg : call.args)
        {
            lua_pushnumber(state, static_cast<double>(arg));
        }
        lua_call(state, lua_gettop(state) - 2, 1);
        call.type = lua_type(state, -1);
        call.result = CheckExactInt(state, -1, INT64_MIN, INT64_MAX);
        call.flag = lua_toboolean(state, -1) != 0;
        return 0;
    }

    std::expected<void, std::string> Protected(lua_CFunction function, void* context)
    {
        const int base = lua_gettop(m_thread);
        const int status = lua_cpcall(m_thread, function, context);
        if (status == LUA_OK)
        {
            return {};
        }
        std::string message = "error object is not a string";
        if (status == LUA_ERRMEM)
        {
            m_mem_failed = true;
            m_failures = std::max(m_failures,
                                  m_limits.max_failures > 0 ? m_limits.max_failures : kMaxFailures);
            message = std::format("memory limit of {} bytes exceeded", m_limits.heap_bytes);
        }
        else if (lua_type(m_thread, -1) == LUA_TSTRING)
        {
            message = lua_tostring(m_thread, -1);
        }
        lua_settop(m_thread, base);
        return std::unexpected(std::move(message));
    }

    void ReportError(std::string_view message)
    {
        if (m_limits.max_failures > 0)
        {
            m_failures = std::min(m_limits.max_failures, m_failures + 1);
        }
        else
        {
            ++m_failures;
        }
        if (m_actions && !m_id.empty())
        {
            const bool disabled = IsDisabled();
            const LogSeverity severity = disabled ? LogSeverity::Error : LogSeverity::Warn;
            m_actions->Log(severity,
                           std::format("pack={} failures={} status={} error={}", m_id, m_failures,
                                       disabled ? "disabled" : "rejected", message));
        }
    }

    template <class F>
    std::expected<void, std::string> Transaction(lua_CFunction function, void* context,
                                                 const OriginalFunc* original, F validate)
    {
        if (m_depth >= m_limits.max_depth || IsDisabled())
        {
            return std::unexpected(
                m_depth >= m_limits.max_depth
                    ? "nested callback limit exceeded"
                    : std::format("disabled after {} failures", m_limits.max_failures));
        }
        ++m_depth;
        auto outer = std::exchange(m_staged, std::exchange(m_load_actions, {}));
        auto writes = std::exchange(m_pending, std::exchange(m_load_writes, {}));
        const bool overflow = std::exchange(m_overflow, false);
        const auto* previous = std::exchange(m_active_original, original);
        const auto remaining = std::exchange(m_interrupts_left, m_limits.interrupts);
        auto result = Protected(function, context);
        m_active_original = previous;
        m_interrupts_left = remaining;
        if (result)
        {
            result = validate();
        }
        if (m_overflow)
        {
            result = std::unexpected("action budget exceeded");
        }
        auto staged = std::exchange(m_staged, std::move(outer));
        m_overflow = overflow;
        std::swap(writes, m_pending);
        if (result && m_defer)
        {
            m_load_actions = std::move(staged);
            m_load_writes = std::move(writes);
        }
        else if (result)
        {
            Commit(writes);
            for (auto& action : staged)
            {
                action();
            }
        }
        else
        {
            ReportError(result.error());
        }
        --m_depth;
        return result;
    }

    static int LuaAPIHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* name = Text(state, kMinArgIdx);
        lua_pushboolean(state, self.FindSpec(name) != nullptr ? 1 : 0);
        return 1;
    }

    enum class HookHandleKind : std::uint8_t
    {
        Event,
        Filter,
        Func,
        Opcode,
        Custom,
    };

    struct HookHandle
    {
        HookHandleKind kind = HookHandleKind::Event;
        std::string key;
        int opcode = -1;
        int ref = LUA_NOREF;
    };

    int RecordHandle(HookHandleKind kind, std::string key, int opcode, int ref)
    {
        const int id = m_next_handle++;
        m_handles.emplace(id, HookHandle{kind, std::move(key), opcode, ref});
        return id;
    }

    static void UnrefFuncRefs(lua_State* state, const FuncRefs& refs) noexcept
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

    template <HookKind Kind, HookHandleKind HandleKind>
    static int RegisterSimpleHook(lua_State* state, const char* fn_name, const char* kind_name,
                                  StringMap<std::vector<int>>& table)
    {
        auto& self = Self(state);
        if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
        {
            luaL_error(state, "%s can only be called during script load", fn_name);
        }
        if (self.m_events.size() + self.m_filters.size() >= self.m_limits.max_registered_funcs)
        {
            luaL_error(state, "hook name limit reached");
        }
        const char* api = Text(state, kMinArgIdx);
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
        const int handle = self.RecordHandle(HandleKind, api, -1, ref);
        self.NotifyHooksChanged();
        lua_pushinteger(state, handle);
        return 1;
    }

    static int LuaModsOn(lua_State* state)
    {
        return RegisterSimpleHook<HookKind::Event, HookHandleKind::Event>(state, "mods.on", "event",
                                                                          Self(state).m_events);
    }

    static int LuaModsFilter(lua_State* state)
    {
        return RegisterSimpleHook<HookKind::Value, HookHandleKind::Filter>(
            state, "mods.filter", "filter", Self(state).m_filters);
    }

    static void PushOptionalFunc(lua_State* state, const char* field)
    {
        lua_rawgetfield(state, kSecondArgIdx, field);
        if (!lua_isnil(state, -1) && !lua_isfunction(state, -1))
        {
            luaL_error(state, "func hook field %s must be a function", field);
        }
    }

    static int RefFunction(lua_State* state, int index)
    {
        return lua_isfunction(state, index) ? lua_ref(state, index) : LUA_NOREF;
    }

    static int LuaModsFunc(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
        {
            luaL_error(state, "mods.func can only be called during script load");
        }
        const char* api = Text(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);
        if (!self.SpecMatches(api, HookKind::Func))
        {
            luaL_error(state, "unknown func hook: %s", api);
        }
        const auto existing = self.m_funcs.find(api);
        if (existing == self.m_funcs.end() &&
            self.m_funcs.size() >= self.m_limits.max_registered_funcs)
        {
            luaL_error(state, "too many func hooks registered");
        }
        PushOptionalFunc(state, "pre");
        PushOptionalFunc(state, "replace");
        PushOptionalFunc(state, "post");
        FuncRefs refs{RefFunction(state, -kThirdArgIdx), RefFunction(state, -2),
                      RefFunction(state, -1)};
        if (refs.pre == LUA_NOREF && refs.replace == LUA_NOREF && refs.post == LUA_NOREF)
        {
            luaL_error(state, "func hook %s needs pre, replace or post", api);
        }
        if (existing != self.m_funcs.end())
        {
            UnrefFuncRefs(state, existing->second);
            existing->second = refs;
        }
        else
        {
            self.m_funcs.emplace(api, refs);
        }
        const int handle = self.RecordHandle(HookHandleKind::Func, api, -1, refs.replace);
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

    static int LuaModsOff(lua_State* state)
    {
        auto& self = Self(state);
        const int handle = Integer(state, kMinArgIdx, 1);
        const auto it = self.m_handles.find(handle);
        if (it == self.m_handles.end())
        {
            lua_pushboolean(state, 0);
            return 1;
        }
        const HookHandle entry = std::move(it->second);
        self.m_handles.erase(it);
        switch (entry.kind)
        {
        case HookHandleKind::Event:
            EraseHookRef(state, self.m_events, entry.key, entry.ref);
            break;
        case HookHandleKind::Filter:
            EraseHookRef(state, self.m_filters, entry.key, entry.ref);
            break;
        case HookHandleKind::Custom:
            EraseHookRef(state, self.m_custom_events, entry.key, entry.ref);
            break;
        case HookHandleKind::Opcode:
            EraseHookRef(state, self.m_script_opcodes, entry.opcode, entry.ref);
            break;
        case HookHandleKind::Func:
            if (const auto found = self.m_funcs.find(entry.key); found != self.m_funcs.end())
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

    static int LuaModsToggle(lua_State* state)
    {
        auto& self = Self(state);
        const char* api = Text(state, kMinArgIdx);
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

    static int LuaModsCap(lua_State* state)
    {
        auto& self = Self(state);
        const char* name = Text(state, kMinArgIdx);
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

    static int LuaModsGetCap(lua_State* state)
    {
        const auto& self = Self(state);
        const char* name = Text(state, kMinArgIdx);
        const auto it = self.m_caps.find(name);
        if (it == self.m_caps.end())
        {
            lua_pushnil(state);
            return 1;
        }
        lua_pushnumber(state, static_cast<double>(it->second));
        return 1;
    }

    static int LuaModsHooks(lua_State* state)
    {
        const auto& self = Self(state);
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
        std::vector<const std::pair<const std::string, SpecCopy>*> sorted_specs;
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

    static int LuaModsOpcode(lua_State* state)
    {
        auto& self = Self(state);
        const int op = Integer(state, kMinArgIdx);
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
        const int handle = self.RecordHandle(HookHandleKind::Opcode, {}, op, ref);
        self.NotifyHooksChanged();
        lua_pushinteger(state, handle);
        return 1;
    }

    static int LuaModsSaveStorage(lua_State* state)
    {
        auto& self = Self(state);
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

    static int LuaModsList(lua_State* state)
    {
        const auto& self = Self(state);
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

    static int LuaModsExport(lua_State* state)
    {
        auto& self = Self(state);
        const std::string_view name = Text(state, kMinArgIdx);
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

    static int LuaModsCall(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_export_call)
        {
            luaL_error(state, "cross-mod RPC unavailable");
        }
        const std::string_view target = Text(state, kMinArgIdx);
        const std::string_view name = Text(state, kSecondArgIdx);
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

    static int LuaModsReadAsset(lua_State* state)
    {
        const auto& self = Self(state);
        if (!self.HasCapability("asset.read"))
        {
            luaL_error(state, "mod.read_asset requires asset.read capability");
        }
        const std::string_view path = Text(state, kMinArgIdx);
        if (self.m_actions == nullptr)
        {
            lua_pushnil(state);
            return 1;
        }
        const auto data = self.m_actions->ReadAsset(self.m_id, path);
        if (!data)
        {
            lua_pushnil(state);
            return 1;
        }
        lua_pushlstring(state, data->data(), data->size());
        return 1;
    }

    static int LuaModsListAssets(lua_State* state)
    {
        const auto& self = Self(state);
        const std::string_view prefix =
            lua_isnoneornil(state, kMinArgIdx) ? std::string_view{} : Text(state, kMinArgIdx);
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

    static Xoshiro256PlusPlus& DomainRng(lua_State* state)
    {
        auto& self = Self(state);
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

    static int RngArgBase(lua_State* state) noexcept
    {
        return lua_type(state, kMinArgIdx) == LUA_TTABLE ? kSecondArgIdx : kMinArgIdx;
    }

    static int LuaDomainRngNext(lua_State* state)
    {
        const std::uint64_t raw = DomainRng(state).Next();
        lua_pushnumber(state, static_cast<double>(raw >> kRngU32Shift));
        return 1;
    }

    static int LuaDomainRngFloat(lua_State* state)
    {
        const std::uint64_t raw = DomainRng(state).Next();
        lua_pushnumber(state, static_cast<double>(raw >> kRngFloatShift) * kRngFloatScale);
        return 1;
    }

    static int LuaDomainRngInt(lua_State* state)
    {
        const int base = RngArgBase(state);
        const int argc = lua_gettop(state) - base + 1;
        if (argc <= 0)
        {
            luaL_error(state, "rng.int requires an upper bound");
        }
        const auto first = static_cast<std::int64_t>(Integer(state, base));
        std::int64_t low = 1;
        std::int64_t high = first;
        if (argc >= 2)
        {
            low = first;
            high = static_cast<std::int64_t>(Integer(state, base + 1));
        }
        if (low > high)
        {
            luaL_error(state, "rng range is empty");
        }
        const auto span = static_cast<std::uint64_t>(high - low) + 1U;
        const std::uint64_t raw = DomainRng(state).Next();
        lua_pushnumber(state, static_cast<double>(low + static_cast<std::int64_t>(raw % span)));
        return 1;
    }

    static int LuaDomainRngChance(lua_State* state)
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

    static int PushDomainRng(lua_State* state, std::string_view domain)
    {
        auto& self = Self(state);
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

    static int LuaModsRng(lua_State* state)
    {
        const int argc = lua_gettop(state);
        if (argc >= 1 && lua_type(state, kMinArgIdx) == LUA_TSTRING)
        {
            return PushDomainRng(state, Text(state, kMinArgIdx));
        }
        auto& self = Self(state);
        const std::uint64_t raw = NextRng(self.m_rng_state);
        if (argc == 0)
        {
            lua_pushnumber(state, static_cast<double>(raw & kRngMask31));
            return 1;
        }
        const auto first = static_cast<std::int64_t>(Integer(state, kMinArgIdx));
        std::int64_t low = 1;
        std::int64_t high = first;
        if (argc >= kSecondArgIdx)
        {
            low = first;
            high = static_cast<std::int64_t>(Integer(state, kSecondArgIdx));
        }
        if (low > high)
        {
            luaL_error(state, "rng range is empty");
        }
        const auto span = static_cast<std::uint64_t>(high - low) + 1U;
        lua_pushnumber(state, static_cast<double>(low + static_cast<std::int64_t>(raw % span)));
        return 1;
    }

    static LogSeverity ParseLogSeverity(lua_State* state, int index) noexcept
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

    static int LuaModsLog(lua_State* state)
    {
        auto& self = Self(state);
        std::string text = Text(state, kMinArgIdx);
        const LogSeverity severity = ParseLogSeverity(state, kSecondArgIdx);
        self.Stage(
            [&self, severity, msg = std::move(text)]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->Log(severity, self.m_id.empty()
                                                      ? msg
                                                      : std::format("pack={} {}", self.m_id, msg));
                }
            });
        return 0;
    }

    static int LuaModsOnCustom(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_in_load && !self.m_limits.allow_runtime_hooks)
        {
            luaL_error(state, "mods.on_custom can only be called during script load");
        }
        const std::string_view event = Text(state, kMinArgIdx);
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
        lua_pushinteger(state,
                        self.RecordHandle(HookHandleKind::Custom, std::string(event), -1, ref));
        return 1;
    }

    static int LuaModsEmit(lua_State* state)
    {
        auto& self = Self(state);
        const std::string_view event = Text(state, kMinArgIdx);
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

    static int LuaInputRumble(lua_State* state)
    {
        auto& self = Self(state);
        const double low = luaL_checknumber(state, kMinArgIdx);
        const double high = luaL_checknumber(state, kSecondArgIdx);
        if (!std::isfinite(low) || !std::isfinite(high))
        {
            luaL_error(state, "input.rumble requires finite motor values");
        }
        const auto ms = static_cast<std::uint32_t>(Integer(state, kThirdArgIdx, 0, kMaxRumbleMs));
        const float low_f = static_cast<float>(std::clamp(low, 0.0, 1.0));
        const float high_f = static_cast<float>(std::clamp(high, 0.0, 1.0));
        self.Stage(
            [&self, low_f, high_f, ms]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->Rumble(low_f, high_f, ms);
                }
            });
        return 0;
    }

    static int LuaAudioPlaySe(lua_State* state)
    {
        auto& self = Self(state);
        const int id = Integer(state, kMinArgIdx, 0, kMaxSeID);
        self.Stage(
            [&self, id]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->PlaySe(id);
                }
            });
        return 0;
    }

    static int LuaUIToast(lua_State* state)
    {
        auto& self = Self(state);
        std::string text = Text(state, kMinArgIdx);
        std::string style = lua_isnoneornil(state, kSecondArgIdx)
                                ? std::string("info")
                                : std::string(Text(state, kSecondArgIdx));
        self.Stage(
            [&self, msg = std::move(text), kind = std::move(style)]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->Toast(msg, kind);
                }
            });
        return 0;
    }

    struct CustomCall
    {
        int ref = LUA_NOREF;
        std::string_view payload;
    };

    static int InvokeCustom(lua_State* state)
    {
        const auto& call = *static_cast<const CustomCall*>(lua_touserdata(state, 1));
        lua_getref(state, call.ref);
        DecodeCustomPayload(state, call.payload);
        lua_call(state, 1, 0);
        return 0;
    }

    void DeliverCustomImpl(std::string_view event, std::string_view payload)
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

    static int LuaDataHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* table = Text(state, kMinArgIdx);
        const SpecCopy* spec = self.FindSpec(table);
        lua_pushboolean(state, spec != nullptr && spec->kind == HookKind::Table ? 1 : 0);
        return 1;
    }

    void StageRowOverride(std::string key, std::uint16_t index, const char* ptr, std::size_t len)
    {
        RowOverride row;
        row.index = index;
        row.bytes.assign(reinterpret_cast<const std::uint8_t*>(ptr),
                         reinterpret_cast<const std::uint8_t*>(ptr) + len);
        Stage(
            [this, key = std::move(key), row = std::move(row)]() mutable
            {
                auto& list = m_data_overrides[key];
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

    static int LuaDataOverride(lua_State* state)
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
        constexpr int kMaxExpandedRows = 4096;
        if (len > self.m_limits.max_transfer || idx < 0 || idx >= kMaxExpandedRows)
        {
            luaL_error(state, "row index out of range");
        }
        if (spec != nullptr && spec->row_size > 0U && len != spec->row_size)
        {
            luaL_error(state, "row size %u does not match table size %u",
                       static_cast<unsigned>(len), static_cast<unsigned>(spec->row_size));
        }
        self.StageRowOverride(std::string(table), static_cast<std::uint16_t>(idx), ptr, len);
        self.NotifyHooksChanged();
        return 0;
    }

    DataStageState& ActiveDataStage() noexcept
    {
        return m_data_stage != nullptr ? *m_data_stage : m_own_data_stage;
    }

    [[nodiscard]] const DataStageState& ActiveDataStage() const noexcept
    {
        return m_data_stage != nullptr ? *m_data_stage : m_own_data_stage;
    }

    static std::string PrototypeIDKey(lua_State* state, int idx)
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

    static void PushPrototypeFields(lua_State* state, const PrototypeFields& fields)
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

    static void AssignPrototypeFieldValue(lua_State* state, const std::string_view key,
                                          const char* key_ptr, PrototypeFields& target)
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

    static void MergePrototypeFields(lua_State* state, int table_idx, PrototypeFields& target,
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

    void EnsurePrototypeWritable(lua_State* state) const
    {
        if (ActiveDataStage().frozen || !m_in_data_stage)
        {
            luaL_error(state, "data.raw is read-only during %s stage", m_stage.c_str());
        }
    }

    static int LuaDataStage(lua_State* state)
    {
        const auto& self = Self(state);
        lua_pushlstring(state, self.m_stage.data(), self.m_stage.size());
        return 1;
    }

    static int LuaProtoGet(lua_State* state)
    {
        const auto& self = Self(state);
        const char* domain = Text(state, kMinArgIdx);
        const std::string key = PrototypeIDKey(state, kSecondArgIdx);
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

    static int LuaProtoSet(lua_State* state)
    {
        auto& self = Self(state);
        self.EnsurePrototypeWritable(state);
        const char* domain = Text(state, kMinArgIdx);
        if (domain[0] == '\0')
        {
            luaL_error(state, "prototype domain cannot be empty");
        }
        const std::string key = PrototypeIDKey(state, kSecondArgIdx);
        luaL_checktype(state, kThirdArgIdx, LUA_TTABLE);
        auto& fields = self.ActiveDataStage().prototypes[std::string(domain)][key];
        MergePrototypeFields(state, kThirdArgIdx, fields, false);
        return 0;
    }

    static int LuaDataExtend(lua_State* state)
    {
        auto& self = Self(state);
        self.EnsurePrototypeWritable(state);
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

    static int LuaRawDomainIndex(lua_State* state)
    {
        const auto& self = Self(state);
        const char* domain = lua_tostring(state, lua_upvalueindex(1));
        const std::string key = PrototypeIDKey(state, kSecondArgIdx);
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

    static int LuaRawDomainNewIndex(lua_State* state)
    {
        auto& self = Self(state);
        self.EnsurePrototypeWritable(state);
        const char* domain = lua_tostring(state, lua_upvalueindex(1));
        const std::string key = PrototypeIDKey(state, kSecondArgIdx);
        luaL_checktype(state, kThirdArgIdx, LUA_TTABLE);
        auto& fields = self.ActiveDataStage().prototypes[std::string(domain)][key];
        MergePrototypeFields(state, kThirdArgIdx, fields, false);
        return 0;
    }

    static int LuaRawRootIndex(lua_State* state)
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

    static int LuaRawRootNewIndex(lua_State* state)
    {
        luaL_error(state, "assign fields inside data.raw.<domain>[id] rather than replacing a "
                          "domain table");
    }

    static void RegisterDataRawAndStage(lua_State* state)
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

    // NOLINTNEXTLINE(readability-make-member-function-const)
    void SyncDataStageGlobal()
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

    static int LuaDataTableInfo(lua_State* state)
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

    static int LuaPartyLevelLocked(lua_State* state)
    {
        const auto& self = Self(state);
        const int character = Integer(state, kMinArgIdx);
        const bool locked = self.m_actions != nullptr && self.m_actions->LevelLocked(character);
        lua_pushboolean(state, locked ? 1 : 0);
        return 1;
    }

    static int LuaPartySetLevelLocked(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("party.write"))
        {
            luaL_error(state, "party.set_level_locked requires party.write capability");
        }
        const int character = Integer(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
        const bool locked = lua_toboolean(state, kSecondArgIdx) != 0;
        self.Stage(
            [&self, character, locked]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->SetLevelLocked(character, locked);
                }
            });
        return 0;
    }

    static int LuaPartyRestore(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("party.write"))
        {
            luaL_error(state, "party.restore requires party.write capability");
        }
        const int hp_pct = std::clamp(Integer(state, kMinArgIdx), 0, kMaxPercent);
        const int ap_pct = std::clamp(Integer(state, kSecondArgIdx), 0, kMaxPercent);
        self.Stage(
            [&self, hp_pct, ap_pct]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->RestoreParty(hp_pct, ap_pct);
                }
            });
        return 0;
    }

    static int LuaInventoryGrant(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("inventory.write"))
        {
            luaL_error(state, "inventory.grant requires inventory.write capability");
        }
        const int category = Integer(state, kMinArgIdx);
        const int item = Integer(state, kSecondArgIdx);
        const int count = Integer(state, kArgThird);
        self.Stage(
            [&self, category, item, count]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->GrantItem(category, item, count);
                }
            });
        return 0;
    }

    static int LuaGameMessage(lua_State* state)
    {
        auto& self = Self(state);
        std::string text = Text(state, kMinArgIdx);
        self.Stage(
            [&self, msg = std::move(text)]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->Message(msg);
                }
            });
        return 0;
    }

    static int LuaGameCue(lua_State* state)
    {
        auto& self = Self(state);
        std::string id = Text(state, kMinArgIdx);
        self.Stage(
            [&self, cue = std::move(id)]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->Cue(cue);
                }
            });
        return 0;
    }

    static int LuaGameSetFlag(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("party.write"))
        {
            luaL_error(state, "game.set_flag requires party.write capability");
        }
        const int flag = Integer(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
        const bool value = lua_toboolean(state, kSecondArgIdx) != 0;
        self.Stage(
            [&self, flag, value]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->SetFlag(flag, value);
                }
            });
        return 0;
    }

    static int LuaGameVictory(lua_State* state)
    {
        const auto& self = Self(state);
        const VictoryFacts facts =
            self.m_actions != nullptr ? self.m_actions->Victory() : VictoryFacts{};
        lua_newtable(state);
        lua_pushinteger(state, facts.fallen);
        lua_setfield(state, -2, "fallen");
        lua_pushinteger(state, facts.wounded);
        lua_setfield(state, -2, "wounded");
        lua_pushinteger(state, facts.turns);
        lua_setfield(state, -2, "turns");
        lua_pushinteger(state, facts.battle_count);
        lua_setfield(state, -2, "battle_count");
        lua_pushinteger(state, facts.enemy_count);
        lua_setfield(state, -2, "enemy_count");
        lua_pushinteger(state, facts.party_count);
        lua_setfield(state, -2, "party_count");
        return 1;
    }

    static int LuaInternalsHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* path = Text(state, kMinArgIdx);
        lua_pushboolean(state, self.HasInternal(path) ? 1 : 0);
        return 1;
    }

    static int LuaOriginalTrampoline(lua_State* state)
    {
        auto& self = Self(state);
        if (self.m_active_original == nullptr || !(*self.m_active_original))
        {
            luaL_error(state, "original function is unavailable");
        }
        const int argc = lua_gettop(state);
        std::array<std::int64_t, kMaxArgs> args{};
        if (std::cmp_greater(argc, args.size()))
        {
            luaL_error(state, "too many original arguments");
        }
        for (int i = 1; i <= argc; ++i)
        {
            const auto arg = CheckExactInt(state, i, INT64_MIN, INT64_MAX);
            if (!arg)
            {
                luaL_error(state, "original requires finite integer arguments");
            }
            args[static_cast<std::size_t>(i - 1)] = *arg;
        }
        const std::int32_t ret =
            (*self.m_active_original)(std::span(args).first(static_cast<std::size_t>(argc)));
        lua_pushinteger(state, ret);
        return 1;
    }

    void PushSettingsTable(lua_State* state) const
    {
        lua_newtable(state);
        if (m_menu.rows)
        {
            std::size_t i = 0;
            for (const auto& row : m_menu.rows())
            {
                if (row.IsValue())
                {
                    PushSetting(state, row, m_menu.get(i));
                    lua_setfield(state, -2, row.key.c_str());
                }
                ++i;
            }
        }
        for (const auto& [key, val] : m_settings)
        {
            if (std::holds_alternative<bool>(val))
            {
                lua_pushboolean(state, std::get<bool>(val));
            }
            else if (std::holds_alternative<std::int64_t>(val))
            {
                lua_pushnumber(state, static_cast<double>(std::get<std::int64_t>(val)));
            }
            else
            {
                const auto& str = std::get<std::string>(val);
                lua_pushlstring(state, str.data(), str.size());
            }
            lua_setfield(state, -2, key.c_str());
        }
        lua_setreadonly(state, -1, 1);
    }

    static void RegisterGlobalTable(lua_State* state, const char* name, const luaL_Reg* funcs)
    {
        luaL_register(state, name, funcs);
        lua_pop(state, 1);
    }

    static int LuaInputSuppress(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("input.write"))
        {
            luaL_error(state, "input.suppress requires input.write capability");
        }
        const auto mask = static_cast<std::uint16_t>(Integer(state, kMinArgIdx, 0, UINT16_MAX));
        self.Stage(
            [&self, mask]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->SuppressInput(mask);
                }
            });
        return 0;
    }

    static int LuaInputInject(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("input.write"))
        {
            luaL_error(state, "input.inject requires input.write capability");
        }
        const auto mask = static_cast<std::uint16_t>(Integer(state, kMinArgIdx, 0, UINT16_MAX));
        self.Stage(
            [&self, mask]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->InjectInput(mask);
                }
            });
        return 0;
    }

    static int LuaUIViewport(lua_State* state)
    {
        const auto& self = Self(state);
        const ViewportInfo vp =
            self.m_actions != nullptr ? self.m_actions->Viewport() : ViewportInfo{};
        lua_newtable(state);
        lua_pushnumber(state, vp.width);
        lua_setfield(state, -2, "width");
        lua_pushnumber(state, vp.height);
        lua_setfield(state, -2, "height");
        lua_pushnumber(state, vp.safe_x);
        lua_setfield(state, -2, "safe_x");
        lua_pushnumber(state, vp.safe_y);
        lua_setfield(state, -2, "safe_y");
        lua_pushnumber(state, vp.safe_w);
        lua_setfield(state, -2, "safe_w");
        lua_pushnumber(state, vp.safe_h);
        lua_setfield(state, -2, "safe_h");
        lua_pushnumber(state, vp.dpi);
        lua_setfield(state, -2, "dpi");
        return 1;
    }

    static int LuaUIMeasureText(lua_State* state)
    {
        const auto& self = Self(state);
        const std::string_view text = Text(state, kMinArgIdx);
        const auto size = static_cast<float>(luaL_optnumber(state, kSecondArgIdx, 20.0));
        const bool bold =
            !lua_isnoneornil(state, kThirdArgIdx) && lua_toboolean(state, kThirdArgIdx) != 0;
        const auto [w, h] =
            self.m_actions != nullptr
                ? self.m_actions->MeasureText(text, size, bold)
                : std::pair<float, float>{static_cast<float>(text.size()) * size * 0.55F, size};
        lua_pushnumber(state, w);
        lua_pushnumber(state, h);
        return 2;
    }

    static int LuaHostSettingGet(lua_State* state)
    {
        const auto& self = Self(state);
        const std::string_view id = Text(state, kMinArgIdx);
        if (self.m_actions == nullptr)
        {
            lua_pushnil(state);
            return 1;
        }
        const auto val = self.m_actions->HostSettingGet(id);
        if (!val)
        {
            lua_pushnil(state);
            return 1;
        }
        lua_pushlstring(state, val->data(), val->size());
        return 1;
    }

    static int LuaHostSettingSet(lua_State* state)
    {
        const auto& self = Self(state);
        if (!self.HasCapability("settings.write"))
        {
            luaL_error(state, "host.settings.set requires settings.write capability");
        }
        const std::string_view id = Text(state, kMinArgIdx);
        const std::string val = lua_isboolean(state, kSecondArgIdx)
                                    ? (lua_toboolean(state, kSecondArgIdx) != 0 ? "true" : "false")
                                    : std::string(luaL_checkstring(state, kSecondArgIdx));
        const bool ok = self.m_actions != nullptr && !self.m_actions->AssistsLocked() &&
                        self.m_actions->HostSettingSet(id, val);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaHostSettingList(lua_State* state)
    {
        const auto& self = Self(state);
        lua_newtable(state);
        if (self.m_actions == nullptr)
        {
            return 1;
        }
        int idx = 1;
        for (const auto& id : self.m_actions->HostSettingList())
        {
            lua_pushlstring(state, id.data(), id.size());
            lua_rawseti(state, -2, idx++);
        }
        return 1;
    }

    static int LuaHostInfo(lua_State* state)
    {
        const auto& self = Self(state);
        const HostInfo info =
            self.m_actions != nullptr ? self.m_actions->GetHostInfo() : HostInfo{};
        lua_newtable(state);
        lua_pushlstring(state, info.version.data(), info.version.size());
        lua_setfield(state, -2, "version");
        lua_pushlstring(state, info.region.data(), info.region.size());
        lua_setfield(state, -2, "region");
        lua_pushlstring(state, info.serial.data(), info.serial.size());
        lua_setfield(state, -2, "serial");
        lua_pushboolean(state, info.developer_mode ? 1 : 0);
        lua_setfield(state, -2, "developer_mode");
        lua_pushboolean(state, info.vanilla ? 1 : 0);
        lua_setfield(state, -2, "vanilla");
        lua_pushboolean(state, info.hardcore ? 1 : 0);
        lua_setfield(state, -2, "hardcore");
        return 1;
    }

    static std::string TableOptStr(lua_State* state, int table_idx, const char* key)
    {
        lua_rawgetfield(state, table_idx, key);
        std::string out;
        if (lua_type(state, -1) == LUA_TSTRING)
        {
            std::size_t len = 0;
            const char* data = lua_tolstring(state, -1, &len);
            out.assign(data, len);
        }
        lua_pop(state, 1);
        return out;
    }

    static int TableOptInt(lua_State* state, int table_idx, const char* key, int fallback = 0)
    {
        lua_rawgetfield(state, table_idx, key);
        const int out = lua_type(state, -1) == LUA_TNUMBER
                            ? static_cast<int>(lua_tonumber(state, -1))
                            : fallback;
        lua_pop(state, 1);
        return out;
    }

    static int LuaDevRoomAddRecord(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("dev.write"))
        {
            luaL_error(state, "ui.dev_room.add_record requires dev.write capability");
        }
        luaL_checktype(state, kMinArgIdx, LUA_TTABLE);
        constexpr int kDefaultDevRoomTab = 15;
        DevRoomRecordSpec spec{
            .tab = TableOptInt(state, kMinArgIdx, "tab", kDefaultDevRoomTab),
            .id = TableOptStr(state, kMinArgIdx, "id"),
            .label = TableOptStr(state, kMinArgIdx, "label"),
            .summary = TableOptStr(state, kMinArgIdx, "summary"),
            .detail = TableOptStr(state, kMinArgIdx, "detail"),
            .action_label = TableOptStr(state, kMinArgIdx, "action_label"),
        };
        int cb_id = -1;
        if (lua_isfunction(state, kSecondArgIdx))
        {
            lua_pushvalue(state, kSecondArgIdx);
            const int ref = lua_ref(state, -1);
            lua_pop(state, 1);
            cb_id = self.m_next_callback_id++;
            self.m_callbacks.emplace(cb_id, ref);
        }
        const bool ok = self.m_actions != nullptr &&
                        self.m_actions->RegisterDevRoomRecord(self.m_id, spec, cb_id);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaDevRoomAddStation(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.HasCapability("dev.write"))
        {
            luaL_error(state, "ui.dev_room.add_station requires dev.write capability");
        }
        luaL_checktype(state, kMinArgIdx, LUA_TTABLE);
        DevRoomStationSpec spec{
            .room = TableOptInt(state, kMinArgIdx, "room", 0),
            .x = TableOptInt(state, kMinArgIdx, "x", -1),
            .y = TableOptInt(state, kMinArgIdx, "y", -1),
            .id = TableOptStr(state, kMinArgIdx, "id"),
            .label = TableOptStr(state, kMinArgIdx, "label"),
            .detail = TableOptStr(state, kMinArgIdx, "detail"),
        };
        int cb_id = -1;
        if (lua_isfunction(state, kSecondArgIdx))
        {
            lua_pushvalue(state, kSecondArgIdx);
            const int ref = lua_ref(state, -1);
            lua_pop(state, 1);
            cb_id = self.m_next_callback_id++;
            self.m_callbacks.emplace(cb_id, ref);
        }
        const bool ok = self.m_actions != nullptr &&
                        self.m_actions->RegisterDevRoomStation(self.m_id, spec, cb_id);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaConsoleRegister(lua_State* state)
    {
        auto& self = Self(state);
        const std::string_view name = Text(state, kMinArgIdx);
        const std::string_view help = Text(state, kSecondArgIdx);
        luaL_checktype(state, kThirdArgIdx, LUA_TFUNCTION);
        lua_pushvalue(state, kThirdArgIdx);
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        const int cb_id = self.m_next_callback_id++;
        self.m_callbacks.emplace(cb_id, ref);
        const bool ok = self.m_actions != nullptr &&
                        self.m_actions->RegisterConsoleCommand(self.m_id, name, help, cb_id);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static std::optional<float> TableOptFloat(lua_State* state, int table_idx, const char* key)
    {
        lua_rawgetfield(state, table_idx, key);
        std::optional<float> out = std::nullopt;
        if (lua_type(state, -1) == LUA_TNUMBER)
        {
            out = static_cast<float>(lua_tonumber(state, -1));
        }
        lua_pop(state, 1);
        return out;
    }

    static std::optional<bool> TableOptBool(lua_State* state, int table_idx, const char* key)
    {
        lua_rawgetfield(state, table_idx, key);
        std::optional<bool> out = std::nullopt;
        if (lua_type(state, -1) == LUA_TBOOLEAN)
        {
            out = lua_toboolean(state, -1) != 0;
        }
        lua_pop(state, 1);
        return out;
    }

    static std::optional<int> TableOptIntOpt(lua_State* state, int table_idx, const char* key)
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

    static void RequireRenderWrite(lua_State* state, const Impl& self, const char* fn_name)
    {
        if (!self.HasCapability("render.write"))
        {
            luaL_error(state, "%s requires render.write capability", fn_name);
        }
    }

    static std::optional<int> ParseRenderRegion(lua_State* state, int table_idx)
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
    static constexpr std::uint32_t kRenderRgbMask = 0x00FFFFFFU;
    static constexpr int kRenderVRAMPageMask = 0x01FF;
    static constexpr int kRenderMaxVRAMCoord = 255;
    static constexpr int kRenderMaxU16 = 0xFFFF;
    static constexpr float kDefaultLightRadius = 32.0F;
    static constexpr float kDefaultMaterialRoughness = 0.82F;

    static std::optional<std::array<int, kGlowColorCount>> ParseGlowColorsTable(lua_State* state,
                                                                                int idx)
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

    static RenderAtmosphereSpec ParseAtmosphereTable(lua_State* state, int idx)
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

    static RenderDynamicLightSpec ParseDynamicLightTable(lua_State* state, int idx,
                                                         std::uint32_t id = 0U)
    {
        luaL_checktype(state, idx, LUA_TTABLE);
        RenderDynamicLightSpec spec{};
        spec.id = id != 0U
                      ? id
                      : static_cast<std::uint32_t>(std::max(0, TableOptInt(state, idx, "id", 0)));
        lua_rawgetfield(state, idx, "space");
        if (lua_type(state, -1) == LUA_TSTRING)
        {
            std::size_t len = 0;
            const char* ptr = lua_tolstring(state, -1, &len);
            const std::string_view s(ptr != nullptr ? ptr : "", len);
            if (s == "world")
            {
                spec.space = 1;
            }
            else if (s == "actor")
            {
                spec.space = 2;
            }
            else
            {
                spec.space = 0;
            }
        }
        else if (lua_type(state, -1) == LUA_TNUMBER)
        {
            spec.space = static_cast<int>(lua_tonumber(state, -1));
        }
        lua_pop(state, 1);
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

    static RenderVRAMLightRuleSpec ParseVRAMRuleTable(lua_State* state, int idx)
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

    static RenderMaterialSpec ParseMaterialTable(lua_State* state, int idx)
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

    static int LuaRenderSetSpellRule(lua_State* state)
    {
        auto& self = Self(state);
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

    static int LuaRenderClearSpellRule(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lighting.clear_spell_rule");
        const auto id = static_cast<std::uint16_t>(
            std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearSpellRule(id);
        }
        return 0;
    }

    static int LuaRenderClearSpellRules(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lighting.clear_spell_rules");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearSpellRules();
        }
        return 0;
    }

    static int LuaRenderSetGlowColors(lua_State* state)
    {
        auto& self = Self(state);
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

    static void PushOptNumber(lua_State* state, const char* key, const std::optional<float>& v)
    {
        if (v.has_value())
        {
            lua_pushnumber(state, *v);
            lua_setfield(state, -2, key);
        }
    }

    static void PushOptInt(lua_State* state, const char* key, const std::optional<int>& v)
    {
        if (v.has_value())
        {
            lua_pushinteger(state, *v);
            lua_setfield(state, -2, key);
        }
    }

    static void PushOptBool(lua_State* state, const char* key, const std::optional<bool>& v)
    {
        if (v.has_value())
        {
            lua_pushboolean(state, *v ? 1 : 0);
            lua_setfield(state, -2, key);
        }
    }

    static int LuaRenderGetAtmosphere(lua_State* state)
    {
        const auto& self = Self(state);
        const RenderAtmosphereSpec a = self.m_actions != nullptr
                                           ? self.m_actions->RenderGetAtmosphere()
                                           : RenderAtmosphereSpec{};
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

    static int LuaRenderOverrideAtmosphere(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.atmosphere.override");
        const RenderAtmosphereSpec spec = ParseAtmosphereTable(state, kMinArgIdx);
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderSetAtmosphereOverride(spec);
        }
        return 0;
    }

    static int LuaRenderClearAtmosphere(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.atmosphere.clear");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearAtmosphereOverride();
        }
        return 0;
    }

    static int LuaRenderSetAreaProfile(lua_State* state)
    {
        auto& self = Self(state);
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

    static int LuaRenderClearAreaProfile(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.atmosphere.clear_area_profile");
        const auto area_id =
            static_cast<std::uint16_t>(std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, 65535));
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearAreaAtmosphere(area_id);
        }
        return 0;
    }

    static int LuaRenderAddEmitter(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.add_emitter");
        const RenderDynamicLightSpec spec = ParseDynamicLightTable(state, kMinArgIdx);
        const std::uint32_t id =
            self.m_actions != nullptr ? self.m_actions->RenderUpsertLight(spec) : 0U;
        lua_pushinteger(state, static_cast<int>(id));
        return 1;
    }

    static int LuaRenderUpdateEmitter(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.update_emitter");
        const auto id =
            static_cast<std::uint32_t>(std::max(1, luaL_checkinteger(state, kMinArgIdx)));
        const RenderDynamicLightSpec spec = ParseDynamicLightTable(state, kSecondArgIdx, id);
        const std::uint32_t out =
            self.m_actions != nullptr ? self.m_actions->RenderUpsertLight(spec) : 0U;
        lua_pushboolean(state, out != 0U ? 1 : 0);
        return 1;
    }

    static int LuaRenderRemoveEmitter(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.remove_emitter");
        const auto id =
            static_cast<std::uint32_t>(std::max(0, luaL_checkinteger(state, kMinArgIdx)));
        const bool ok = self.m_actions != nullptr && self.m_actions->RenderRemoveLight(id);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaRenderClearEmitters(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.clear");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearLights();
        }
        return 0;
    }

    static int LuaRenderAddVRAMRule(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.add_vram_rule");
        const RenderVRAMLightRuleSpec spec = ParseVRAMRuleTable(state, kMinArgIdx);
        const std::uint32_t id =
            self.m_actions != nullptr ? self.m_actions->RenderAddVRAMLightRule(spec) : 0U;
        lua_pushinteger(state, static_cast<int>(id));
        return 1;
    }

    static int LuaRenderClearVRAMRules(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.lights.clear_vram_rules");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearVRAMLightRules();
        }
        return 0;
    }

    static int LuaRenderSetMaterial(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.materials.set_profile");
        const std::string_view key = Text(state, kMinArgIdx);
        const RenderMaterialSpec spec = ParseMaterialTable(state, kSecondArgIdx);
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderSetMaterialProfile(key, spec);
        }
        return 0;
    }

    static int LuaRenderClearMaterial(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.materials.clear_profile");
        const std::string_view key = Text(state, kMinArgIdx);
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearMaterialProfile(key);
        }
        return 0;
    }

    static int LuaRenderClearMaterials(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.materials.clear_profiles");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderClearMaterialProfiles();
        }
        return 0;
    }

    static int LuaEventsOn(lua_State* state)
    {
        auto& self = Self(state);
        const char* kind = Text(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
        if (kind == nullptr || kind[0] == '\0')
        {
            luaL_error(state, "events.on requires a non-empty event kind");
        }
        std::size_t slot_idx = kMaxStructuredListeners;
        for (std::size_t i = 0U; i < kMaxStructuredListeners; ++i)
        {
            if (!self.m_structured_listeners[i].active)
            {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx >= kMaxStructuredListeners)
        {
            luaL_error(state, "events.on listener limit reached");
        }
        lua_pushvalue(state, kSecondArgIdx);
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        const int handle = self.m_next_event_handle++;
        if (self.m_next_event_handle <= 0)
        {
            self.m_next_event_handle = 1;
        }
        auto& slot = self.m_structured_listeners[slot_idx];
        slot.handle = handle;
        slot.ref = ref;
        slot.kind.assign(kind);
        slot.active = true;
        ++self.m_structured_listener_count;
        lua_pushinteger(state, handle);
        return 1;
    }

    static int LuaEventsOff(lua_State* state)
    {
        auto& self = Self(state);
        const int handle = Integer(state, kMinArgIdx, 1);
        for (auto& slot : self.m_structured_listeners)
        {
            if (slot.active && slot.handle == handle)
            {
                if (slot.ref != LUA_NOREF)
                {
                    lua_unref(state, slot.ref);
                }
                slot = StructuredListener{};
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

    static std::optional<HapticKeyframeSpec> ParseHapticKeyframe(lua_State* state)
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

    static HapticEnvelopeSpec ParseHapticEnvelope(lua_State* state, int idx)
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
        spec.cooldown_ms = static_cast<std::uint32_t>(
            std::clamp(TableOptIntOpt(state, idx, "cooldown_ms").value_or(kDefaultCooldownMs), 0,
                       kMaxCooldownMs));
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

    static void StageHapticProfile(Impl& self, lua_State* state)
    {
        const std::string profile = Text(state, kMinArgIdx);
        const double scale = lua_isnoneornil(state, kSecondArgIdx) != 0
                                 ? 1.0
                                 : luaL_checknumber(state, kSecondArgIdx);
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

    static int LuaHapticsPlay(lua_State* state)
    {
        auto& self = Self(state);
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

    static int ParseLightSpaceField(lua_State* state, int idx)
    {
        int space = 0;
        lua_getfield(state, idx, "space");
        if (lua_isstring(state, -1) != 0)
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
        else if (lua_isnumber(state, -1) != 0)
        {
            space = std::clamp(lua_tointeger(state, -1), 0, 2);
        }
        lua_pop(state, 1);
        return space;
    }

    static int LuaLightingPulse(lua_State* state)
    {
        constexpr float kDefaultPulseRadius = 64.0F;
        constexpr float kDefaultPulseDuration = 0.35F;
        constexpr float kDefaultPulseAttack = 0.03F;
        constexpr float kDefaultPulseDecay = 2.0F;
        auto& self = Self(state);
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
        spec.duration_sec = TableOptFloat(state, kMinArgIdx, "duration")
                                .value_or(TableOptFloat(state, kMinArgIdx, "duration_sec")
                                              .value_or(kDefaultPulseDuration));
        spec.attack_sec =
            TableOptFloat(state, kMinArgIdx, "attack")
                .value_or(
                    TableOptFloat(state, kMinArgIdx, "attack_sec").value_or(kDefaultPulseAttack));
        spec.decay_power =
            TableOptFloat(state, kMinArgIdx, "decay")
                .value_or(
                    TableOptFloat(state, kMinArgIdx, "decay_power").value_or(kDefaultPulseDecay));
        spec.flicker_amp = TableOptFloat(state, kMinArgIdx, "flicker_amp").value_or(0.0F);
        spec.flicker_hz = TableOptFloat(state, kMinArgIdx, "flicker_hz").value_or(0.0F);
        spec.scale = TableOptFloat(state, kMinArgIdx, "scale").value_or(1.0F);
        const std::uint32_t id =
            self.m_actions != nullptr ? self.m_actions->RenderTriggerImpulse(spec) : 0U;
        lua_pushinteger(state, static_cast<int>(id));
        return 1;
    }

    static int LuaRenderReloadMaterials(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "render.materials.reload");
        if (self.m_actions != nullptr)
        {
            self.m_actions->RenderReloadOverrides();
        }
        return 0;
    }

    static WeatherSpec ParseWeatherTable(lua_State* state, int idx)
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

    static void ParseParticleEmitColorsAndMotion(lua_State* state, int idx, ParticleEmitSpec& spec)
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
    }

    static ParticleEmitSpec ParseParticleEmitTable(lua_State* state, int idx)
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

    static int LuaWeatherSet(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "weather.set");
        const WeatherSpec spec = ParseWeatherTable(state, kMinArgIdx);
        if (self.m_actions != nullptr)
        {
            self.m_actions->WeatherSet(spec);
        }
        return 0;
    }

    static int LuaWeatherClear(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "weather.clear");
        if (self.m_actions != nullptr)
        {
            self.m_actions->WeatherClear();
        }
        return 0;
    }

    static int LuaWeatherGet(lua_State* state)
    {
        const auto& self = Self(state);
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

    static int LuaWeatherSetArea(lua_State* state)
    {
        auto& self = Self(state);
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

    static int LuaWeatherClearArea(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "weather.clear_area");
        const auto area_id = static_cast<std::uint16_t>(
            std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kRenderMaxU16));
        if (self.m_actions != nullptr)
        {
            self.m_actions->WeatherClearArea(area_id);
        }
        return 0;
    }

    static int LuaParticlesEmit(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "particles.emit");
        const ParticleEmitSpec spec = ParseParticleEmitTable(state, kMinArgIdx);
        const std::size_t emitted =
            self.m_actions != nullptr ? self.m_actions->ParticlesEmit(spec) : 0U;
        lua_pushinteger(state, static_cast<int>(emitted));
        return 1;
    }

    static int LuaParticlesClear(lua_State* state)
    {
        auto& self = Self(state);
        RequireRenderWrite(state, self, "particles.clear");
        if (self.m_actions != nullptr)
        {
            self.m_actions->ParticlesClear();
        }
        return 0;
    }

    static int LuaParticlesCount(lua_State* state)
    {
        const auto& self = Self(state);
        const std::size_t count = self.m_actions != nullptr ? self.m_actions->ParticlesCount() : 0U;
        lua_pushinteger(state, static_cast<int>(count));
        return 1;
    }

    static std::string_view ViewText(lua_State* state, int idx)
    {
        std::size_t len = 0U;
        const char* s = luaL_checklstring(state, idx, &len);
        return {s, len};
    }

    static const ExtendedSdkOps* RequireExtended(lua_State* state, const Vm::Impl& self)
    {
        if (self.m_extended == nullptr)
        {
            luaL_error(state, "extended limits SDK unavailable");
        }
        return self.m_extended;
    }

    static double ReadOptNumber(lua_State* state, int table_idx, const char* key, double fallback)
    {
        lua_getfield(state, table_idx, key);
        const double out = lua_isnumber(state, -1) != 0 ? lua_tonumber(state, -1) : fallback;
        lua_pop(state, 1);
        return out;
    }

    static std::int64_t ReadOptI64(lua_State* state, int table_idx, const char* key,
                                   std::int64_t fallback)
    {
        lua_getfield(state, table_idx, key);
        const std::int64_t out = lua_isnumber(state, -1) != 0
                                     ? static_cast<std::int64_t>(lua_tonumber(state, -1))
                                     : fallback;
        lua_pop(state, 1);
        return out;
    }

    static ExtendedStatScaleSpec ParseStatScaleField(lua_State* state, int table_idx,
                                                     const char* key)
    {
        ExtendedStatScaleSpec out{};
        lua_getfield(state, table_idx, key);
        if (lua_isnumber(state, -1) != 0)
        {
            out.mult = lua_tonumber(state, -1);
        }
        else if (lua_istable(state, -1) != 0)
        {
            const int sub = lua_gettop(state);
            out.mult = ReadOptNumber(state, sub, "mult", 1.0);
            out.flat = ReadOptI64(state, sub, "flat", 0);
            out.cap = ReadOptI64(state, sub, "cap", 0);
        }
        lua_pop(state, 1);
        return out;
    }

    static ExtendedEnemyScaleSpec ParseEnemyScaleTable(lua_State* state, int idx)
    {
        luaL_checktype(state, idx, LUA_TTABLE);
        ExtendedEnemyScaleSpec s{};
        s.level = ParseStatScaleField(state, idx, "level");
        s.hp = ParseStatScaleField(state, idx, "hp");
        s.ap = ParseStatScaleField(state, idx, "ap");
        s.power = ParseStatScaleField(state, idx, "power");
        s.defense = ParseStatScaleField(state, idx, "defense");
        s.agility = ParseStatScaleField(state, idx, "agility");
        s.intelligence = ParseStatScaleField(state, idx, "intelligence");
        s.phys_out_mult = ReadOptNumber(state, idx, "phys_out_mult", 1.0);
        s.phys_in_mult = ReadOptNumber(state, idx, "phys_in_mult", 1.0);
        s.mag_out_mult = ReadOptNumber(state, idx, "mag_out_mult", 1.0);
        s.mag_in_mult = ReadOptNumber(state, idx, "mag_in_mult", 1.0);
        s.ability_power_mult = ReadOptNumber(state, idx, "ability_power_mult", 1.0);
        s.ap_cost_mult = ReadOptNumber(state, idx, "ap_cost_mult", 1.0);
        lua_getfield(state, idx, "resistances");
        if (lua_istable(state, -1) != 0)
        {
            for (std::size_t i = 0U; i < s.resistance_overrides.size(); ++i)
            {
                lua_rawgeti(state, -1, static_cast<int>(i + 1U));
                if (lua_isnumber(state, -1) != 0)
                {
                    s.resistance_overrides[i] = static_cast<std::int16_t>(lua_tonumber(state, -1));
                }
                lua_pop(state, 1);
            }
        }
        lua_pop(state, 1);
        s.hit_rate_delta = static_cast<std::int16_t>(ReadOptI64(state, idx, "hit_rate_delta", 0));
        s.evasion_rate_delta =
            static_cast<std::int16_t>(ReadOptI64(state, idx, "evasion_rate_delta", 0));
        s.crit_rate_delta = static_cast<std::int16_t>(ReadOptI64(state, idx, "crit_rate_delta", 0));
        s.counter_rate_delta =
            static_cast<std::int16_t>(ReadOptI64(state, idx, "counter_rate_delta", 0));
        s.phase_override = static_cast<std::int32_t>(ReadOptI64(state, idx, "phase_override", -1));
        s.exp_mult = ReadOptNumber(state, idx, "exp_mult", 1.0);
        s.zenny_mult = ReadOptNumber(state, idx, "zenny_mult", 1.0);
        s.exp_flat = ReadOptI64(state, idx, "exp_flat", 0);
        s.zenny_flat = ReadOptI64(state, idx, "zenny_flat", 0);
        s.drop_item_id = static_cast<std::int32_t>(ReadOptI64(state, idx, "drop_item_id", -1));
        s.drop_rate = static_cast<std::int32_t>(ReadOptI64(state, idx, "drop_rate", -1));
        s.steal_item_id = static_cast<std::int32_t>(ReadOptI64(state, idx, "steal_item_id", -1));
        s.steal_rate = static_cast<std::int32_t>(ReadOptI64(state, idx, "steal_rate", -1));
        return s;
    }

    static void PushStatScale(lua_State* state, const char* key, const ExtendedStatScaleSpec& s)
    {
        lua_newtable(state);
        lua_pushnumber(state, s.mult);
        lua_setfield(state, -2, "mult");
        lua_pushnumber(state, static_cast<double>(s.flat));
        lua_setfield(state, -2, "flat");
        lua_pushnumber(state, static_cast<double>(s.cap));
        lua_setfield(state, -2, "cap");
        lua_setfield(state, -2, key);
    }

    static void PushEnemyCombatMultipliers(lua_State* state, const ExtendedEnemyScaleSpec& s)
    {
        constexpr std::int16_t kUnsetResistance = -32768;
        lua_pushnumber(state, s.phys_out_mult);
        lua_setfield(state, -2, "phys_out_mult");
        lua_pushnumber(state, s.phys_in_mult);
        lua_setfield(state, -2, "phys_in_mult");
        lua_pushnumber(state, s.mag_out_mult);
        lua_setfield(state, -2, "mag_out_mult");
        lua_pushnumber(state, s.mag_in_mult);
        lua_setfield(state, -2, "mag_in_mult");
        lua_pushnumber(state, s.ability_power_mult);
        lua_setfield(state, -2, "ability_power_mult");
        lua_pushnumber(state, s.ap_cost_mult);
        lua_setfield(state, -2, "ap_cost_mult");
        lua_newtable(state);
        for (std::size_t i = 0U; i < s.resistance_overrides.size(); ++i)
        {
            if (s.resistance_overrides[i] != kUnsetResistance)
            {
                lua_pushinteger(state, s.resistance_overrides[i]);
                lua_rawseti(state, -2, static_cast<int>(i + 1U));
            }
        }
        lua_setfield(state, -2, "resistances");
    }

    static void PushEnemyScaleTable(lua_State* state, const ExtendedEnemyScaleSpec& s)
    {
        lua_newtable(state);
        PushStatScale(state, "level", s.level);
        PushStatScale(state, "hp", s.hp);
        PushStatScale(state, "ap", s.ap);
        PushStatScale(state, "power", s.power);
        PushStatScale(state, "defense", s.defense);
        PushStatScale(state, "agility", s.agility);
        PushStatScale(state, "intelligence", s.intelligence);
        PushEnemyCombatMultipliers(state, s);
        lua_pushinteger(state, s.hit_rate_delta);
        lua_setfield(state, -2, "hit_rate_delta");
        lua_pushinteger(state, s.evasion_rate_delta);
        lua_setfield(state, -2, "evasion_rate_delta");
        lua_pushinteger(state, s.crit_rate_delta);
        lua_setfield(state, -2, "crit_rate_delta");
        lua_pushinteger(state, s.counter_rate_delta);
        lua_setfield(state, -2, "counter_rate_delta");
        lua_pushinteger(state, s.phase_override);
        lua_setfield(state, -2, "phase_override");
        lua_pushnumber(state, s.exp_mult);
        lua_setfield(state, -2, "exp_mult");
        lua_pushnumber(state, s.zenny_mult);
        lua_setfield(state, -2, "zenny_mult");
        lua_pushnumber(state, static_cast<double>(s.exp_flat));
        lua_setfield(state, -2, "exp_flat");
        lua_pushnumber(state, static_cast<double>(s.zenny_flat));
        lua_setfield(state, -2, "zenny_flat");
        lua_pushinteger(state, s.drop_item_id);
        lua_setfield(state, -2, "drop_item_id");
        lua_pushinteger(state, s.drop_rate);
        lua_setfield(state, -2, "drop_rate");
        lua_pushinteger(state, s.steal_item_id);
        lua_setfield(state, -2, "steal_item_id");
        lua_pushinteger(state, s.steal_rate);
        lua_setfield(state, -2, "steal_rate");
    }

    static void PushEntityTable(lua_State* state, const ExtendedEntitySnapshot& e,
                                const ExtendedSdkOps* ops)
    {
        lua_newtable(state);
        lua_pushlstring(state, e.id.data(), e.id.size());
        lua_setfield(state, -2, "id");
        lua_pushlstring(state, e.kind.data(), e.kind.size());
        lua_setfield(state, -2, "kind");
        lua_pushboolean(state, e.active ? 1 : 0);
        lua_setfield(state, -2, "active");
        lua_pushnumber(state, static_cast<double>(e.hp));
        lua_setfield(state, -2, "hp");
        lua_pushnumber(state, static_cast<double>(e.max_hp));
        lua_setfield(state, -2, "max_hp");
        lua_pushnumber(state, static_cast<double>(e.ap));
        lua_setfield(state, -2, "ap");
        lua_pushnumber(state, static_cast<double>(e.max_ap));
        lua_setfield(state, -2, "max_ap");
        lua_pushnumber(state, static_cast<double>(e.exp));
        lua_setfield(state, -2, "exp");
        lua_pushnumber(state, static_cast<double>(e.zenny));
        lua_setfield(state, -2, "zenny");
        lua_pushnumber(state, static_cast<double>(e.level));
        lua_setfield(state, -2, "level");
        lua_newtable(state);
        if (ops->visit_entity_attrs != nullptr)
        {
            ops->visit_entity_attrs(e.id, state,
                                    [](void* ctx, std::string_view key, double value)
                                    {
                                        auto* st = static_cast<lua_State*>(ctx);
                                        lua_pushlstring(st, key.data(), key.size());
                                        lua_pushnumber(st, value);
                                        lua_rawset(st, -kThirdArgIdx);
                                    });
        }
        lua_setfield(state, -2, "attrs");
    }

    static int LuaGameLimitsGet(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = ViewText(state, 1);
        const auto def = lua_gettop(state) >= 2 && lua_isnumber(state, 2) != 0
                             ? static_cast<std::int64_t>(lua_tonumber(state, 2))
                             : 0;
        const std::int64_t val = ops->get_limit != nullptr ? ops->get_limit(key, def) : def;
        lua_pushnumber(state, static_cast<double>(val));
        return 1;
    }

    static int LuaGameLimitsSet(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = ViewText(state, 1);
        const auto val = static_cast<std::int64_t>(luaL_checknumber(state, 2));
        if (ops->set_limit != nullptr)
        {
            ops->set_limit(key, val);
        }
        return 0;
    }

    static int LuaGameLimitsClear(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = (lua_gettop(state) >= 1 && lua_isstring(state, 1) != 0)
                                         ? ViewText(state, 1)
                                         : std::string_view{};
        if (ops->clear_limit != nullptr)
        {
            ops->clear_limit(key);
        }
        return 0;
    }

    static int LuaGameLimitsAll(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        lua_newtable(state);
        if (ops->visit_limits != nullptr)
        {
            ops->visit_limits(state,
                              [](void* ctx, std::string_view key, std::int64_t value)
                              {
                                  auto* st = static_cast<lua_State*>(ctx);
                                  lua_pushlstring(st, key.data(), key.size());
                                  lua_pushnumber(st, static_cast<double>(value));
                                  lua_rawset(st, -kThirdArgIdx);
                              });
        }
        return 1;
    }

    static int LuaGameTablesCount(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = ViewText(state, 1);
        const auto def = lua_gettop(state) >= 2 && lua_isnumber(state, 2) != 0
                             ? static_cast<std::uint32_t>(lua_tonumber(state, 2))
                             : 0U;
        const std::uint32_t val = ops->table_count != nullptr ? ops->table_count(key, def) : def;
        lua_pushnumber(state, static_cast<double>(val));
        return 1;
    }

    static int LuaGameTablesSetCount(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = ViewText(state, 1);
        const auto count = static_cast<std::uint32_t>(luaL_checknumber(state, 2));
        if (ops->set_table_count != nullptr)
        {
            ops->set_table_count(key, count);
        }
        return 0;
    }

    static int LuaGameTablesHas(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view key = ViewText(state, 1);
        lua_pushboolean(state,
                        (ops->has_table_count != nullptr && ops->has_table_count(key)) ? 1 : 0);
        return 1;
    }

    static int LuaGameEntitiesGet(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        ExtendedEntitySnapshot snap{};
        if (ops->get_entity == nullptr || !ops->get_entity(ViewText(state, 1), snap))
        {
            lua_pushnil(state);
            return 1;
        }
        PushEntityTable(state, snap, ops);
        return 1;
    }

    static int LuaGameEntitiesSet(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::string_view id = ViewText(state, 1);
        luaL_checktype(state, 2, LUA_TTABLE);
        ExtendedEntitySnapshot snap{};
        snap.id = id;
        lua_getfield(state, 2, "kind");
        if (lua_isstring(state, -1) != 0)
        {
            std::size_t len = 0U;
            const char* k = lua_tolstring(state, -1, &len);
            snap.kind = {k, len};
        }
        lua_getfield(state, 2, "active");
        if (lua_isboolean(state, -1) != 0)
        {
            snap.active = lua_toboolean(state, -1) != 0;
        }
        lua_pop(state, 1);
        snap.hp = ReadOptI64(state, 2, "hp", 0);
        snap.max_hp = ReadOptI64(state, 2, "max_hp", snap.hp);
        snap.ap = ReadOptI64(state, 2, "ap", 0);
        snap.max_ap = ReadOptI64(state, 2, "max_ap", snap.ap);
        snap.exp = ReadOptI64(state, 2, "exp", 0);
        snap.zenny = ReadOptI64(state, 2, "zenny", 0);
        snap.level = ReadOptI64(state, 2, "level", 0);
        if (ops->set_entity != nullptr)
        {
            ops->set_entity(snap);
        }
        lua_pop(state, 1); // pop kind string (kept alive during set_entity!)
        lua_getfield(state, 2, "attrs");
        if (lua_istable(state, -1) != 0 && ops->set_entity_attr != nullptr)
        {
            lua_pushnil(state);
            while (lua_next(state, -2) != 0)
            {
                if (lua_type(state, -2) == LUA_TSTRING && lua_isnumber(state, -1) != 0)
                {
                    std::size_t klen = 0U;
                    const char* kptr = lua_tolstring(state, -2, &klen);
                    ops->set_entity_attr(id, {kptr, klen}, lua_tonumber(state, -1));
                }
                lua_pop(state, 1);
            }
        }
        lua_pop(state, 1);
        return 0;
    }

    static int LuaGameEntitiesRemove(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const bool ok = ops->remove_entity != nullptr && ops->remove_entity(ViewText(state, 1));
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaGameEntitiesCount(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::size_t n = ops->entity_count != nullptr ? ops->entity_count() : 0U;
        lua_pushnumber(state, static_cast<double>(n));
        return 1;
    }

    static int LuaGameEntitiesList(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));

        struct ListCtx
        {
            lua_State* st = nullptr;
            const ExtendedSdkOps* ops = nullptr;
            int idx = 1;
        } ctx{state, ops, 1};

        lua_newtable(state);
        if (ops->visit_entities != nullptr)
        {
            ops->visit_entities(&ctx,
                                [](void* raw, const ExtendedEntitySnapshot& snap)
                                {
                                    auto& c = *static_cast<ListCtx*>(raw);
                                    PushEntityTable(c.st, snap, c.ops);
                                    lua_rawseti(c.st, -2, c.idx++);
                                });
        }
        return 1;
    }

    static int LuaGameEntitiesClear(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        if (ops->clear_entities != nullptr)
        {
            ops->clear_entities();
        }
        return 0;
    }

    static int LuaBattleScaleEnemy(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::int32_t enemy_id =
            lua_isnumber(state, 1) != 0 ? static_cast<std::int32_t>(lua_tonumber(state, 1)) : -1;
        const ExtendedEnemyScaleSpec spec = ParseEnemyScaleTable(state, 2);
        if (ops->set_enemy_scale != nullptr)
        {
            ops->set_enemy_scale(enemy_id, spec);
        }
        return 0;
    }

    static int LuaBattleGetEnemyScale(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::int32_t enemy_id = (lua_gettop(state) >= 1 && lua_isnumber(state, 1) != 0)
                                          ? static_cast<std::int32_t>(lua_tonumber(state, 1))
                                          : -1;
        ExtendedEnemyScaleSpec spec{};
        if (ops->get_enemy_scale == nullptr || !ops->get_enemy_scale(enemy_id, spec))
        {
            lua_pushnil(state);
            return 1;
        }
        PushEnemyScaleTable(state, spec);
        return 1;
    }

    static int LuaBattleClearEnemyScale(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::int32_t enemy_id = (lua_gettop(state) >= 1 && lua_isnumber(state, 1) != 0)
                                          ? static_cast<std::int32_t>(lua_tonumber(state, 1))
                                          : -1;
        const bool ok = ops->clear_enemy_scale != nullptr && ops->clear_enemy_scale(enemy_id);
        lua_pushboolean(state, ok ? 1 : 0);
        return 1;
    }

    static int LuaBattleSpawnEnemy(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        ExtendedSpawnSpec req{};
        req.enemy_id = static_cast<std::uint32_t>(luaL_checknumber(state, 1));
        if (lua_gettop(state) >= 2 && lua_istable(state, 2) != 0)
        {
            req.slot = static_cast<std::int32_t>(ReadOptI64(state, 2, "slot", -1));
            req.x = static_cast<std::int32_t>(ReadOptI64(state, 2, "x", 0));
            req.y = static_cast<std::int32_t>(ReadOptI64(state, 2, "y", 0));
            lua_getfield(state, 2, "scale");
            if (lua_istable(state, -1) != 0)
            {
                req.has_scale = true;
                req.scale = ParseEnemyScaleTable(state, lua_gettop(state));
            }
            lua_pop(state, 1);
        }
        const std::size_t count =
            ops->queue_enemy_spawn != nullptr ? ops->queue_enemy_spawn(req) : 0U;
        lua_pushnumber(state, static_cast<double>(count));
        return 1;
    }

    static int LuaBattlePendingSpawns(lua_State* state)
    {
        const auto* ops = RequireExtended(state, Self(state));
        const std::size_t count =
            ops->pending_spawn_count != nullptr ? ops->pending_spawn_count() : 0U;
        lua_pushnumber(state, static_cast<double>(count));
        return 1;
    }

    static void RegisterGameSubtables(lua_State* state)
    {
        constexpr std::array kGameLimits{
            luaL_Reg{"get", LuaGameLimitsGet}, luaL_Reg{"set", LuaGameLimitsSet},
            luaL_Reg{"clear", LuaGameLimitsClear}, luaL_Reg{"all", LuaGameLimitsAll},
            luaL_Reg{nullptr, nullptr}};
        constexpr std::array kGameTables{
            luaL_Reg{"count", LuaGameTablesCount}, luaL_Reg{"set_count", LuaGameTablesSetCount},
            luaL_Reg{"has", LuaGameTablesHas}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kGameEntities{luaL_Reg{"get", LuaGameEntitiesGet},
                                           luaL_Reg{"set", LuaGameEntitiesSet},
                                           luaL_Reg{"remove", LuaGameEntitiesRemove},
                                           luaL_Reg{"count", LuaGameEntitiesCount},
                                           luaL_Reg{"list", LuaGameEntitiesList},
                                           luaL_Reg{"clear", LuaGameEntitiesClear},
                                           luaL_Reg{nullptr, nullptr}};
        lua_getglobal(state, "game");
        lua_newtable(state);
        luaL_register(state, nullptr, kGameLimits.data());
        lua_setfield(state, -2, "limits");
        lua_newtable(state);
        luaL_register(state, nullptr, kGameTables.data());
        lua_setfield(state, -2, "tables");
        lua_newtable(state);
        luaL_register(state, nullptr, kGameEntities.data());
        lua_setfield(state, -2, "entities");
        lua_pop(state, 1);
    }

    static void RegisterRenderAndEffectsTables(lua_State* state)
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
        constexpr std::array kLighting{luaL_Reg{"pulse", LuaLightingPulse},
                                       luaL_Reg{nullptr, nullptr}};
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

    static void RegisterCoreHostTables(lua_State* state)
    {
        constexpr std::array kData{luaL_Reg{"has", LuaDataHas},
                                   luaL_Reg{"override", LuaDataOverride},
                                   luaL_Reg{"extend", LuaDataExtend}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kParty{luaL_Reg{"level_locked", LuaPartyLevelLocked},
                                    luaL_Reg{"set_level_locked", LuaPartySetLevelLocked},
                                    luaL_Reg{"restore", LuaPartyRestore},
                                    luaL_Reg{nullptr, nullptr}};
        constexpr std::array kInventory{luaL_Reg{"grant", LuaInventoryGrant},
                                        luaL_Reg{nullptr, nullptr}};
        constexpr std::array kGame{luaL_Reg{"message", LuaGameMessage}, luaL_Reg{"cue", LuaGameCue},
                                   luaL_Reg{"set_flag", LuaGameSetFlag},
                                   luaL_Reg{"victory", LuaGameVictory}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kBattle{luaL_Reg{"scale_enemy", LuaBattleScaleEnemy},
                                     luaL_Reg{"get_enemy_scale", LuaBattleGetEnemyScale},
                                     luaL_Reg{"clear_enemy_scale", LuaBattleClearEnemyScale},
                                     luaL_Reg{"spawn_enemy", LuaBattleSpawnEnemy},
                                     luaL_Reg{"pending_spawns", LuaBattlePendingSpawns},
                                     luaL_Reg{nullptr, nullptr}};
        RegisterGlobalTable(state, "data", kData.data());
        RegisterDataRawAndStage(state);
        RegisterGlobalTable(state, "party", kParty.data());
        RegisterGlobalTable(state, "inventory", kInventory.data());
        RegisterGlobalTable(state, "game", kGame.data());
        RegisterGameSubtables(state);
        RegisterGlobalTable(state, "battle", kBattle.data());
    }

    static void RegisterPlatformHostTables(lua_State* state)
    {
        constexpr std::array kInput{luaL_Reg{"rumble", LuaInputRumble},
                                    luaL_Reg{"suppress", LuaInputSuppress},
                                    luaL_Reg{"inject", LuaInputInject}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kAudio{luaL_Reg{"play_se", LuaAudioPlaySe},
                                    luaL_Reg{nullptr, nullptr}};
        constexpr std::array kUI{luaL_Reg{"toast", LuaUIToast}, luaL_Reg{"viewport", LuaUIViewport},
                                 luaL_Reg{"measure_text", LuaUIMeasureText},
                                 luaL_Reg{nullptr, nullptr}};
        constexpr std::array kHost{
            luaL_Reg{"info", LuaHostInfo}, luaL_Reg{"setting_get", LuaHostSettingGet},
            luaL_Reg{"setting_set", LuaHostSettingSet},
            luaL_Reg{"setting_list", LuaHostSettingList}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kConsole{luaL_Reg{"register", LuaConsoleRegister},
                                      luaL_Reg{nullptr, nullptr}};
        RegisterGlobalTable(state, "input", kInput.data());
        RegisterGlobalTable(state, "audio", kAudio.data());
        RegisterGlobalTable(state, "ui", kUI.data());
        RegisterGlobalTable(state, "host", kHost.data());
        RegisterGlobalTable(state, "console", kConsole.data());
    }

    void RegisterHostTables(lua_State* state) const
    {
        RegisterCoreHostTables(state);
        RegisterPlatformHostTables(state);
        RegisterRenderAndEffectsTables(state);
        if (HasCapability(kInternalsCapability))
        {
            constexpr std::array kInternals{luaL_Reg{"has", LuaInternalsHas},
                                            luaL_Reg{nullptr, nullptr}};
            RegisterGlobalTable(state, "internals", kInternals.data());
        }
    }

    void RegisterModsOnThread(lua_State* thread)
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

    static int Open(lua_State* state)
    {
        auto& self = *static_cast<Impl*>(lua_touserdata(state, 1));
        for (const auto& library : kBaseLibraries)
        {
            CallOpener(state, library.func, library.name);
        }
        RemoveUnseededRandom(state);
        self.RegisterHostTables(state);
        luaL_sandbox(state);

        self.m_thread = lua_newthread(state);
        lua_ref(state, -1);
        lua_pop(state, 1);
        return 0;
    }

    static int OpenThread(lua_State* state)
    {
        luaL_sandboxthread(state);
        Self(state).RegisterModsOnThread(state);
        return 0;
    }

    struct Chunk
    {
        const char* name;
        const char* code;
        std::size_t length;
    };

    static int RunChunk(lua_State* state)
    {
        const auto& chunk = *static_cast<Chunk*>(lua_touserdata(state, 1));
        if (luau_load(state, chunk.name, chunk.code, chunk.length, 0) != LUA_OK)
        {
            lua_error(state);
        }
        lua_call(state, 0, 0);
        return 0;
    }

    std::expected<void, std::string> CompileAndRun(std::string_view chunk, std::string_view source,
                                                   bool module = false)
    {
        constexpr std::array<const char*, kThirdArgIdx> kMutable{"mod", "mods", nullptr};
        lua_CompileOptions options{};
        options.optimizationLevel = 1;
        options.debugLevel = 1;
        options.mutableGlobals = kMutable.data();
        std::size_t length = 0;
        const std::unique_ptr<char, decltype(&std::free)> bytecode(
            luau_compile(source.data(), source.size(), &options, &length), &std::free);
        if (bytecode == nullptr)
        {
            return std::unexpected("out of memory compiling " + std::string(chunk));
        }
        const std::string name = "=" + std::string(chunk);
        Chunk program{name.c_str(), bytecode.get(), length};
        return Transaction(module ? LoadModule : RunChunk, &program, nullptr,
                           [] { return std::expected<void, std::string>{}; });
    }

    static constexpr std::size_t kMaxArgs = 8;

    std::expected<void, std::string> Dispatch(Call& call, std::string_view api,
                                              std::int64_t low = INT32_MIN,
                                              std::int64_t high = INT32_MAX, bool pre = false,
                                              bool post = false)
    {
        if (call.args.size() > kMaxArgs)
        {
            return std::unexpected("too many arguments");
        }
        return Transaction(Invoke, &call, call.original,
                           [&]() -> std::expected<void, std::string>
                           {
                               if (call.result && *call.result >= low && *call.result <= high)
                               {
                                   return {};
                               }
                               if ((!call.value || post) &&
                                   (call.type == LUA_TNIL || (pre && call.type == LUA_TBOOLEAN)))
                               {
                                   return {};
                               }
                               return std::unexpected(std::format(
                                   "{} must return an integer in [{}, {}]", api, low, high));
                           });
    }

    static constexpr int kFourth = 4;
    static constexpr int kFifth = 5;
    static constexpr int kSixth = 6;
    static constexpr int kMaxTransfer = 4096;
    static constexpr std::size_t kMaxWrites = 1024;

    struct Write
    {
        void* address;
        std::string bytes;
    };

    struct Pending
    {
        std::vector<Write> writes;
        std::vector<std::pair<std::pair<int, int>, int>> counts;
        std::vector<std::pair<std::size_t, int>> settings;

        const int* FindCount(std::pair<int, int> key) const noexcept
        {
            const auto it =
                std::ranges::find_if(counts, [&](const auto& entry) { return entry.first == key; });
            return it == counts.end() ? nullptr : &it->second;
        }

        void SetCount(std::pair<int, int> key, int value)
        {
            for (auto& [k, v] : counts)
            {
                if (k == key)
                {
                    v = value;
                    return;
                }
            }
            counts.emplace_back(key, value);
        }

        const int* FindSetting(std::size_t index) const noexcept
        {
            const auto it = std::ranges::find_if(settings, [&](const auto& entry)
                                                 { return entry.first == index; });
            return it == settings.end() ? nullptr : &it->second;
        }

        void SetSetting(std::size_t index, int value)
        {
            for (auto& [k, v] : settings)
            {
                if (k == index)
                {
                    v = value;
                    return;
                }
            }
            settings.emplace_back(index, value);
        }
    };

    static int Integer(lua_State* state, int index, int low = INT32_MIN, int high = INT32_MAX)
    {
        const auto value = CheckExactInt(state, index, low, high);
        if (!value)
        {
            luaL_error(state, "argument %d must be an integer in [%d, %d]", index, low, high);
        }
        return static_cast<int>(*value);
    }

    static const char* Text(lua_State* state, int index)
    {
        std::size_t size = 0;
        const char* text = luaL_checklstring(state, index, &size);
        const std::size_t limit = Self(state).m_limits.max_text_bytes;
        if (size > limit || std::string_view(text, size).contains('\0'))
        {
            luaL_error(state, "expected at most %u bytes without NUL",
                       static_cast<unsigned>(limit));
        }
        return text;
    }

    void Read(void* dst, const void* source, std::size_t size) const
    {
        std::memcpy(dst, source, size);
        const auto begin = reinterpret_cast<std::uintptr_t>(source);
        for (const auto& write : m_pending.writes)
        {
            const auto start = reinterpret_cast<std::uintptr_t>(write.address);
            const auto first = std::max(begin, start);
            const auto last = std::min(begin + size, start + write.bytes.size());
            if (first < last)
            {
                std::memcpy(static_cast<char*>(dst) + (first - begin),
                            write.bytes.data() + (first - start), last - first);
            }
        }
    }

    void Queue(lua_State* state, void* address, const void* bytes, std::size_t size)
    {
        if (m_pending.writes.size() >= m_limits.max_writes)
        {
            luaL_error(state, "write budget exceeded");
        }
        m_pending.writes.push_back({address, std::string(static_cast<const char*>(bytes), size)});
    }

    void Commit(const Pending& pending) const
    {
        for (const auto& [key, value] : pending.settings)
        {
            m_menu.set(key, value);
        }
        for (const auto& entry : pending.writes)
        {
            std::memcpy(entry.address, entry.bytes.data(), entry.bytes.size());
        }
        for (const auto& [key, count] : pending.counts)
        {
            m_records->inventory(key.first, key.second, count);
        }
    }

    static ModRecord& View(lua_State* state)
    {
        auto& self = Self(state);
        const char* name = Text(state, 1);
        const int id = Integer(state, 2, 0);
        self.m_view = {};
        if (!self.m_records || !self.m_records->view(name, id, &self.m_view) ||
            self.m_view.count > MOD_MAX_FIELDS || self.m_view.size > self.m_limits.max_transfer)
        {
            luaL_error(state, "unknown or unavailable record %s[%d]", name, id);
        }
        return self.m_view;
    }

    static double DecodeFieldNumber(const ModField& field, std::uint32_t value) noexcept
    {
        if (field.minimum >= 0)
        {
            return static_cast<double>(value);
        }
        if (field.width == 1U)
        {
            return static_cast<double>(static_cast<std::int8_t>(value));
        }
        if (field.width == 2U)
        {
            return static_cast<double>(static_cast<std::int16_t>(value));
        }
        return static_cast<double>(static_cast<std::int32_t>(value));
    }

    static int LuaRead(lua_State* state)
    {
        const auto& view = View(state);
        lua_createtable(state, 0, static_cast<int>(view.count));
        for (const auto& field : std::span(view.fields, view.count))
        {
            if (field.width != 1U && field.width != 2U && field.width != sizeof(std::uint32_t))
            {
                luaL_error(state, "invalid field width for %s", field.name);
            }
            std::uint32_t value = 0;
            Self(state).Read(&value, field.address, field.width);
            lua_pushnumber(state, DecodeFieldNumber(field, value));
            lua_setfield(state, -2, field.name);
        }
        return 1;
    }

    struct Change
    {
        const ModField* field;
        std::uint32_t bits;
    };

    static Change PatchField(lua_State* state, const ModRecord& view)
    {
        luaL_checktype(state, -2, LUA_TSTRING);
        const char* key = Text(state, -2);
        const auto fields = std::span(view.fields, view.count);
        const auto found = std::ranges::find(fields, std::string_view(key), &ModField::name);
        if (found == fields.end() || found->minimum > found->maximum)
        {
            luaL_error(state, "unknown or read-only field %s", key);
        }
        const auto value = CheckExactInt(state, -1, found->minimum, found->maximum);
        if (!value)
        {
            luaL_error(state, "integer outside range for %s", key);
        }
        return {&*found, static_cast<std::uint32_t>(*value)};
    }

    static int LuaPatch(lua_State* state)
    {
        auto& self = Self(state);
        const auto& view = View(state);
        const char* cap = view.capability ? view.capability : "data.write";
        if (!self.HasCapability(cap) && (view.capability != nullptr || !self.m_in_data_stage))
        {
            luaL_error(state, "patch requires %s", cap);
        }
        luaL_checktype(state, kThirdArgIdx, LUA_TTABLE);
        const auto start = self.m_pending.writes.size();
        std::array<Change, MOD_MAX_FIELDS> changes{};
        std::size_t count = 0;
        lua_pushnil(state);
        while (lua_next(state, kThirdArgIdx) != 0)
        {
            if (count >= changes.size() || start + count >= self.m_limits.max_writes)
            {
                luaL_error(state, "write budget exceeded");
            }
            changes[count++] = PatchField(state, view);
            lua_pop(state, 1);
        }
        for (const auto& [field, bits] : std::span(changes).first(count))
        {
            self.Queue(state, field->address, &bits, field->width);
        }
        if (view.valid != nullptr)
        {
            std::vector<std::uint8_t> bytes(view.size);
            self.Read(bytes.data(), view.row, view.size);
            if (!view.valid(bytes.data()))
            {
                self.m_pending.writes.resize(start);
                luaL_error(state, "invalid row contents");
            }
        }
        return 0;
    }

    static int LuaInventory(lua_State* state)
    {
        auto& self = Self(state);
        const int category = Integer(state, 1);
        const int item = Integer(state, 2);
        const auto key = std::pair{category, item};
        const int current = self.m_records->inventory(category, item, -1);
        if (current < 0)
        {
            luaL_error(state, "invalid inventory category or item");
        }
        if (lua_gettop(state) == 2)
        {
            const int* pending = self.m_pending.FindCount(key);
            lua_pushinteger(state, pending == nullptr ? current : *pending);
            return 1;
        }
        if (!self.HasCapability("inventory.write"))
        {
            luaL_error(state, "inventory change requires inventory.write");
        }
        constexpr int kStack = 99;
        constexpr int kKeyItems = 4;
        self.m_pending.SetCount(
            key, Integer(state, kThirdArgIdx, 0, category == kKeyItems ? 1 : kStack));
        return 0;
    }

    static const char* CommandCapability(std::string_view name) noexcept
    {
        if (name == "sfx" || name == "se" || name == "bgm" || name == "bgm_stop" ||
            name == "bgm_mute")
        {
            return name == "sfx" ? "" : "audio.write";
        }
        if (name == "encounter" || name == "encounter_formation" || name == "battle_end" ||
            name == "swap_turns" || name == "refill_ap")
        {
            return "battle.write";
        }
        if (name.starts_with("actor_"))
        {
            return "field.write";
        }
        return "party.write";
    }

    static int LuaCommand(lua_State* state)
    {
        auto& self = Self(state);
        const char* action = Text(state, 1);
        const std::string_view name = action;
        const std::string_view cap = CommandCapability(name);
        const bool warp_ok = name == "warp" && self.HasCapability("field.write");
        if (!cap.empty() && !warp_ok && !self.HasCapability(cap))
        {
            luaL_error(state, "%s requires %.*s", action, static_cast<int>(cap.size()), cap.data());
        }
        const auto arg = [&](int i) { return lua_isnoneornil(state, i) ? 0 : Integer(state, i); };
        const int a = arg(2);
        const int b = arg(kThirdArgIdx);
        const int c = arg(kFourth);
        const int d = arg(kFifth);
        const auto command = self.m_records->command;
        if (!command(action, a, b, c, d, 0))
        {
            luaL_error(state, "invalid or unavailable command %s", action);
        }
        self.Stage([=, key = std::string(name)] { command(key.c_str(), a, b, c, d, 1); });
        return 0;
    }

    static int LuaDraw(lua_State* state)
    {
        constexpr int kMinCoordinate = -4096;
        constexpr int kMaxCoordinate = 8192;
        constexpr int kRgb = 0xffffff;
        auto& self = Self(state);
        const int x = Integer(state, 1, kMinCoordinate, kMaxCoordinate);
        const int y = Integer(state, 2, kMinCoordinate, kMaxCoordinate);
        const int w = Integer(state, kThirdArgIdx, 0, kMaxCoordinate);
        const int h = Integer(state, kFourth, 1, kMaxCoordinate);
        const auto color = static_cast<std::uint32_t>(Integer(state, kFifth, 0, kRgb));
        const auto* label = Text(state, kSixth);
        DrawCommand command{};
        command.x = x;
        command.y = y;
        command.width = w;
        command.height = h;
        command.color = color;
        command.text = label;
        command.kind = command.text.empty() ? DrawKind::Rect : DrawKind::Text;
        self.Stage(
            [&self, command = std::move(command)]
            {
                if (self.m_actions)
                {
                    self.m_actions->Draw(command);
                }
            });
        return 0;
    }

    static DrawKind ParseDrawKind(std::string_view kind_str) noexcept
    {
        if (kind_str == "text")
        {
            return DrawKind::Text;
        }
        if (kind_str == "border")
        {
            return DrawKind::Border;
        }
        if (kind_str == "gradient")
        {
            return DrawKind::Gradient;
        }
        if (kind_str == "line")
        {
            return DrawKind::Line;
        }
        if (kind_str == "circle")
        {
            return DrawKind::Circle;
        }
        if (kind_str == "triangle")
        {
            return DrawKind::Triangle;
        }
        if (kind_str == "clip_push")
        {
            return DrawKind::ClipPush;
        }
        if (kind_str == "clip_pop")
        {
            return DrawKind::ClipPop;
        }
        return DrawKind::Rect;
    }

    static DrawCommand ParseDrawCommand(lua_State* state, int idx)
    {
        constexpr int kMinCoord = -4096;
        constexpr int kMaxCoord = 8192;
        constexpr int kOpaqueAlpha = 255;
        DrawCommand cmd{};
        cmd.kind = ParseDrawKind(TableOptStr(state, idx, "kind"));
        cmd.x = std::clamp(TableOptInt(state, idx, "x", 0), kMinCoord, kMaxCoord);
        cmd.y = std::clamp(TableOptInt(state, idx, "y", 0), kMinCoord, kMaxCoord);
        cmd.width = std::clamp(TableOptInt(state, idx, "w", 0), 0, kMaxCoord);
        cmd.height = std::clamp(TableOptInt(state, idx, "h", 0), 0, kMaxCoord);
        cmd.x2 = std::clamp(TableOptInt(state, idx, "x2", 0), kMinCoord, kMaxCoord);
        cmd.y2 = std::clamp(TableOptInt(state, idx, "y2", 0), kMinCoord, kMaxCoord);
        cmd.x3 = std::clamp(TableOptInt(state, idx, "x3", 0), kMinCoord, kMaxCoord);
        cmd.y3 = std::clamp(TableOptInt(state, idx, "y3", 0), kMinCoord, kMaxCoord);
        cmd.color = static_cast<std::uint32_t>(
                        TableOptInt(state, idx, "color", static_cast<int>(kRenderRgbMask))) &
                    kRenderRgbMask;
        cmd.color2 = static_cast<std::uint32_t>(
                         TableOptInt(state, idx, "color2", static_cast<int>(cmd.color))) &
                     kRenderRgbMask;
        cmd.color3 = static_cast<std::uint32_t>(
                         TableOptInt(state, idx, "color3", static_cast<int>(cmd.color))) &
                     kRenderRgbMask;
        cmd.color4 = static_cast<std::uint32_t>(
                         TableOptInt(state, idx, "color4", static_cast<int>(cmd.color))) &
                     kRenderRgbMask;
        cmd.alpha = static_cast<std::uint8_t>(
            std::clamp(TableOptInt(state, idx, "alpha", kOpaqueAlpha), 0, kOpaqueAlpha));
        cmd.thickness = TableOptFloat(state, idx, "thickness").value_or(1.0F);
        cmd.rounding = TableOptFloat(state, idx, "rounding").value_or(0.0F);
        cmd.bold = TableOptBool(state, idx, "bold").value_or(false);
        cmd.outline = TableOptBool(state, idx, "outline").value_or(true);
        cmd.text = TableOptStr(state, idx, "text");
        return cmd;
    }

    static int LuaDrawEx(lua_State* state)
    {
        auto& self = Self(state);
        luaL_checktype(state, kMinArgIdx, LUA_TTABLE);
        DrawCommand cmd = ParseDrawCommand(state, kMinArgIdx);
        self.Stage(
            [&self, cmd = std::move(cmd)]
            {
                if (self.m_actions)
                {
                    self.m_actions->Draw(cmd);
                }
            });
        return 0;
    }

    static int LuaSymbol(lua_State* state)
    {
        const auto addr = Self(state).m_records->symbol(Text(state, 1));
        if (addr == 0)
        {
            luaL_error(state, "unavailable data symbol");
        }
        lua_pushnumber(state, addr);
        return 1;
    }

    static int LuaSymbols(lua_State* state)
    {
        const auto& self = Self(state);
        lua_newtable(state);
        if (!self.m_records || !self.m_records->symbol_at)
        {
            return 1;
        }
        for (int i = 0;; ++i)
        {
            const char* name = nullptr;
            const std::uint32_t addr = self.m_records->symbol_at(i, &name);
            if (name == nullptr)
            {
                break;
            }
            lua_pushnumber(state, addr);
            lua_setfield(state, -2, name);
        }
        return 1;
    }

    static int LuaMemory(lua_State* state)
    {
        auto& self = Self(state);
        const auto address = CheckExactInt(state, 1, 0, UINT32_MAX);
        const auto size = static_cast<std::uint32_t>(
            Integer(state, 2, 1, static_cast<int>(self.m_limits.max_transfer)));
        const int full_ram = (self.HasInternal("ram") || self.HasInternal("unrestricted")) ? 1 : 0;
        std::uint8_t* ptr = nullptr;
        if (address)
        {
            const auto addr = static_cast<std::uint32_t>(*address);
            ptr = self.m_records->memory_ex != nullptr
                      ? self.m_records->memory_ex(addr, size, full_ram)
                      : self.m_records->memory(addr, size);
        }
        if (!ptr)
        {
            luaL_error(state, "outside permitted guest data");
        }
        if (lua_gettop(state) == 2)
        {
            std::vector<char> bytes(size);
            self.Read(bytes.data(), ptr, size);
            lua_pushlstring(state, bytes.data(), size);
            return 1;
        }
        std::size_t len = 0;
        const char* data = luaL_checklstring(state, kThirdArgIdx, &len);
        if (len != size)
        {
            luaL_error(state, "byte length mismatch");
        }
        self.Queue(state, ptr, data, size);
        return 0;
    }

    static int LuaMenuRegister(lua_State* state)
    {
        auto& self = Self(state);
        std::size_t length = 0;
        const char* text = luaL_checklstring(state, 1, &length);
        if (!self.m_in_load || !self.m_menu.append || length > kMaxTransfer ||
            !self.m_menu.append({text, length}))
        {
            luaL_error(state, "invalid, duplicate or late menu registration");
        }
        return 0;
    }

    static int SettingInput(lua_State* state, const Setting& spec)
    {
        if (spec.type == SettingType::Bool)
        {
            luaL_checktype(state, 2, LUA_TBOOLEAN);
            return lua_toboolean(state, 2);
        }
        if (spec.type == SettingType::Choice)
        {
            luaL_checktype(state, 2, LUA_TSTRING);
            const auto option = std::ranges::find(spec.choices, Text(state, 2));
            if (option == spec.choices.end())
            {
                luaL_error(state, "unknown option");
            }
            return static_cast<int>(option - spec.choices.begin());
        }
        const int value = Integer(state, 2, spec.min, spec.max);
        if ((static_cast<std::int64_t>(value) - spec.min) % spec.step != 0 && value != spec.initial)
        {
            luaL_error(state, "value is off step");
        }
        return value;
    }

    static void PushSetting(lua_State* state, const Setting& spec, int value)
    {
        if (spec.type == SettingType::Bool)
        {
            lua_pushboolean(state, value);
        }
        else if (spec.type == SettingType::Choice)
        {
            lua_pushstring(state, spec.choices[static_cast<std::size_t>(value)].c_str());
        }
        else
        {
            lua_pushinteger(state, value);
        }
    }

    static int SyncSetting(lua_State* state)
    {
        auto& self = Self(state);
        const auto i = *static_cast<std::size_t*>(lua_touserdata(state, 1));
        const auto rows = self.m_menu.rows();
        if (i < rows.size() && rows[i].IsValue())
        {
            lua_getref(state, self.m_settings_ref);
            lua_rawgetfield(state, -1, rows[i].key.c_str());
            if (lua_isnil(state, -1))
            {
                return 0;
            }
            lua_pop(state, 1);
            lua_pushstring(state, rows[i].key.c_str());
            PushSetting(state, rows[i], self.m_menu.get(i));
            lua_setreadonly(state, -kThirdArgIdx, 0);
            lua_rawset(state, -kThirdArgIdx);
            lua_setreadonly(state, -1, 1);
        }
        return 0;
    }

    static int LuaSetting(lua_State* state)
    {
        auto& self = Self(state);
        const auto rows = self.m_menu.rows();
        const auto it = std::ranges::find(rows, Text(state, 1), &Setting::key);
        if (it == rows.end())
        {
            luaL_error(state, "unknown menu key");
        }
        const auto index = static_cast<std::size_t>(it - rows.begin());
        if (lua_gettop(state) > 1)
        {
            if (!it->IsValue())
            {
                luaL_error(state, "expected editable setting");
            }
            const int value = SettingInput(state, *it);
            self.m_pending.SetSetting(index, value);
        }
        const int* change = self.m_pending.FindSetting(index);
        PushSetting(state, *it, change == nullptr ? self.m_menu.get(index) : *change);
        lua_pushinteger(state, static_cast<int>(index));
        lua_pushboolean(state, it->type == SettingType::Action);
        return kThirdArgIdx;
    }

    static int LuaText(lua_State* state)
    {
        auto& self = Self(state);
        const char* key = Text(state, 1);
        if (lua_gettop(state) == 1)
        {
            if (!self.HasCapability("text.read"))
            {
                luaL_error(state, "text.get requires text.read");
            }
            const auto it = self.m_text.find(key);
            const auto value =
                it == self.m_text.end() ? self.m_lookup(key) : std::string_view(it->second);
            lua_pushlstring(state, value.data(), value.size());
            return 1;
        }
        const char* value = Text(state, 2);
        if (!self.HasCapability("text.write") ||
            (!self.m_in_load && !self.m_in_data_stage && !self.m_limits.allow_runtime_hooks))
        {
            luaL_error(state, "text.patch requires text.write during load");
        }
        constexpr std::size_t kMaxScriptTextEntries = 65536U;
        if (!self.m_valid_text(key, value) || self.m_text.size() >= kMaxScriptTextEntries)
        {
            luaL_error(state, "invalid translation or catalog limit reached");
        }
        self.m_text[key] = value;
        return 0;
    }

    static void RegisterRecordExtensions(lua_State* state, const Impl& self)
    {
        constexpr std::array kFunctions{luaL_Reg{"read", LuaRead},
                                        luaL_Reg{"patch", LuaPatch},
                                        luaL_Reg{"table_info", LuaDataTableInfo},
                                        luaL_Reg{"inventory", LuaInventory},
                                        luaL_Reg{"command", LuaCommand},
                                        luaL_Reg{"draw", LuaDraw},
                                        luaL_Reg{nullptr, nullptr}};
        luaL_register(state, nullptr, kFunctions.data());
        if (self.HasInternal("memory") || self.HasInternal("ram") || self.HasInternal("symbols") ||
            self.HasInternal("unrestricted"))
        {
            lua_pushcfunction(state, LuaMemory, "memory");
            lua_setfield(state, -2, "memory");
            lua_pushcfunction(state, LuaSymbol, "symbol");
            lua_setfield(state, -2, "symbol");
            lua_pushcfunction(state, LuaSymbols, "symbols");
            lua_setfield(state, -2, "symbols");
        }
    }

    static int RegisterExtensions(lua_State* state)
    {
        auto& self = Self(state);
        lua_newtable(state);
        lua_pushcfunction(state, LuaDataStage, "data_stage");
        lua_setfield(state, -2, "data_stage");
        lua_pushcfunction(state, LuaProtoGet, "proto_get");
        lua_setfield(state, -2, "proto_get");
        lua_pushcfunction(state, LuaProtoSet, "proto_set");
        lua_setfield(state, -2, "proto_set");
        if (self.m_lookup && self.m_valid_text)
        {
            lua_pushcfunction(state, LuaText, "text");
            lua_setfield(state, -2, "text");
        }
        if (self.m_menu.rows)
        {
            lua_pushcfunction(state, LuaSetting, "setting");
            lua_setfield(state, -2, "setting");
            lua_pushcfunction(state, LuaMenuRegister, "register");
            lua_setfield(state, -2, "register");
        }
        if (self.m_actions)
        {
            lua_pushcfunction(state, LuaDrawEx, "draw_ex");
            lua_setfield(state, -2, "draw_ex");
            lua_pushcfunction(state, LuaDevRoomAddRecord, "dev_add_record");
            lua_setfield(state, -2, "dev_add_record");
            lua_pushcfunction(state, LuaDevRoomAddStation, "dev_add_station");
            lua_setfield(state, -2, "dev_add_station");
        }
        if (self.m_records)
        {
            RegisterRecordExtensions(state, self);
        }
        lua_setreadonly(state, -1, 1);
        lua_setglobal(state, "_bindings");
        lua_newtable(state);
        lua_setglobal(state, "_modules");
        return 0;
    }

    static int LoadModule(lua_State* state)
    {
        const auto& chunk = *static_cast<Chunk*>(lua_touserdata(state, 1));
        lua_getglobal(state, "_modules");
        if (luau_load(state, chunk.name, chunk.code, chunk.length, 0) != LUA_OK)
        {
            lua_error(state);
        }
        lua_setfield(state, -2, chunk.name + 1);
        return 0;
    }

    std::expected<void, std::string>
    LoadHelperModules(const std::map<std::string, std::string>* scripts)
    {
        if (scripts == nullptr)
        {
            return {};
        }
        constexpr std::string_view kSuffix = ".luau";
        for (const auto& [file, source] : *scripts)
        {
            if (file == "control.luau" || file == "mod.luau" || file == "data.luau" ||
                file == "data-updates.luau" || file == "data-final-fixes.luau" ||
                !file.ends_with(kSuffix))
            {
                continue;
            }
            if (auto loaded =
                    CompileAndRun(file.substr(0, file.size() - kSuffix.size()), source, true);
                !loaded)
            {
                return loaded;
            }
        }
        return {};
    }

    std::expected<void, std::string> Extensions(const VmConfig& config)
    {
        m_records = config.records;
        m_extended = config.extended;
        if (auto setup = Protected(RegisterExtensions, nullptr); !setup)
        {
            return setup;
        }
        for (const auto& [mod_name, mod_source] : kSdkModules)
        {
            if (auto loaded = CompileAndRun(mod_name, mod_source, true); !loaded)
            {
                return loaded;
            }
        }
        if (auto helpers = LoadHelperModules(config.scripts); !helpers)
        {
            return helpers;
        }
        m_in_load = true;
        auto result = CompileAndRun("bof3", kAPILibrary);
        m_in_load = false;
        return result;
    }

    const ModRecords* m_records = nullptr;
    const ExtendedSdkOps* m_extended = nullptr;
    ModRecord m_view{};
    Pending m_pending;
    Pending m_load_writes;
    std::vector<std::function<void()>> m_load_actions;
    bool m_defer = false;

    unsigned m_depth = 0;
    bool m_overflow = false;
    MenuBindings m_menu;
    Catalog m_text;
    std::function<std::string_view(std::string_view)> m_lookup;
    bool (*m_valid_text)(std::string_view, std::string_view) = nullptr;
    std::string m_id;
    Limits m_limits;
    IModActions* m_actions = nullptr;
    static constexpr std::size_t kMaxStructuredListeners = 64U;

    struct StructuredListener
    {
        int handle = 0;
        int ref = LUA_NOREF;
        std::string kind;
        bool active = false;
    };

    std::array<StructuredListener, kMaxStructuredListeners> m_structured_listeners{};
    std::size_t m_structured_listener_count = 0U;
    std::size_t m_events_dispatched_this_frame = 0U;
    int m_next_event_handle = 1;
    std::uint64_t m_rng_state = 1U;
    std::uint64_t m_rng_base_seed = 1U;
    StringMap<Xoshiro256PlusPlus> m_domain_rngs;
    StringMap<std::vector<int>> m_custom_events;
    CustomEventCallback m_custom_callback;
    HooksChangedCallback m_hooks_changed;
    RuntimeQueriesCallback m_runtime_queries;
    ExportCallCallback m_export_call;
    unsigned m_custom_depth = 0U;
    bool m_internals_consent = false;
    bool m_in_data_stage = false;
    DataStageState* m_data_stage = nullptr;
    DataStageState m_own_data_stage{};
    std::string m_stage = "control";
    bool m_mem_failed = false;
    std::size_t m_heap_used = 0;
    std::uint32_t m_interrupts_left = 0;
    int m_failures = 0;
    int m_next_handle = 1;
    int m_next_callback_id = 1;
    std::unordered_map<int, HookHandle> m_handles;
    std::unordered_map<int, int> m_callbacks;
    StringMap<int> m_exports;
    int m_storage_ref = LUA_NOREF;
    int m_settings_ref = LUA_NOREF;
    int m_original_ref = LUA_NOREF;
    const OriginalFunc* m_active_original = nullptr;
    std::vector<std::string> m_capabilities;
    std::vector<std::string> m_internals;
    std::vector<std::pair<std::string, SettingValue>> m_settings;
    StringMap<SpecCopy> m_specs;
    StringMap<std::vector<int>> m_events;
    StringMap<std::vector<int>> m_filters;
    StringMap<FuncRefs> m_funcs;
    StringMap<bool> m_toggles;
    StringMap<std::int64_t> m_caps;
    std::unordered_map<int, std::vector<int>> m_script_opcodes;
    StringMap<std::vector<RowOverride>> m_data_overrides;
    std::vector<std::function<void()>> m_staged;
    lua_State* m_state = nullptr;
    lua_State* m_thread = nullptr;
    bool m_in_load = false;
};

Vm::Vm(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}

Vm::~Vm() = default;

std::expected<std::unique_ptr<Vm>, std::string> Vm::Create(const VmConfig& config)
{
    auto impl = std::make_unique<Impl>(config);
    impl->m_extended = config.extended;
    impl->m_state = lua_newstate(Impl::Allocate, impl.get());
    if (impl->m_state == nullptr)
    {
        return std::unexpected(
            std::format("memory limit of {} bytes exceeded", config.limits.heap_bytes));
    }
    lua_callbacks(impl->m_state)->userdata = impl.get();
    lua_callbacks(impl->m_state)->interrupt = Impl::Interrupt;
    impl->m_interrupts_left = config.limits.interrupts;
    const int status = lua_cpcall(impl->m_state, Impl::Open, impl.get());
    if (status != LUA_OK || lua_cpcall(impl->m_thread, Impl::OpenThread, impl.get()) != LUA_OK)
    {
        return std::unexpected(
            std::format("memory limit of {} bytes exceeded", config.limits.heap_bytes));
    }
    if (config.scripts || config.records || config.menu.rows)
    {
        if (auto ready = impl->Extensions(config); !ready)
        {
            return std::unexpected(std::move(ready.error()));
        }
    }
    auto vm = std::unique_ptr<Vm>(new Vm(std::move(impl)));
    if (!config.storage.empty() && !vm->RestoreStorage(config.storage))
    {
        return std::unexpected("could not restore script storage");
    }
    return vm;
}

std::expected<void, std::string> Vm::Load(std::string_view chunk, std::string_view source)
{
    m_impl->m_stage = "control";
    m_impl->m_in_data_stage = false;
    m_impl->m_in_load = true;
    m_impl->SyncDataStageGlobal();
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_in_load = false;
    return result;
}

void Vm::SetDataStage(DataStageState* state, std::string_view stage)
{
    m_impl->m_data_stage = state;
    m_impl->m_stage = std::string(stage);
    m_impl->SyncDataStageGlobal();
}

std::expected<void, std::string> Vm::RunStageChunk(std::string_view chunk, std::string_view source,
                                                   std::string_view stage)
{
    const bool is_data = (stage != "control");
    const std::string prev_stage = std::exchange(m_impl->m_stage, std::string(stage));
    const bool prev_data = std::exchange(m_impl->m_in_data_stage, is_data);
    const bool prev_load = std::exchange(m_impl->m_in_load, !is_data);
    m_impl->SyncDataStageGlobal();
    std::optional<DataStageState> snapshot;
    if (is_data)
    {
        snapshot = m_impl->ActiveDataStage();
    }
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_stage = prev_stage;
    m_impl->m_in_data_stage = prev_data;
    m_impl->m_in_load = prev_load;
    m_impl->SyncDataStageGlobal();
    if (!result && snapshot)
    {
        m_impl->ActiveDataStage() = std::move(*snapshot);
    }
    return result;
}

void Vm::ClearDataOverrides()
{
    m_impl->m_data_overrides.clear();
}

const DataStageState& Vm::DataStage() const
{
    return m_impl->ActiveDataStage();
}

std::expected<void, std::string> Vm::LoadPack(const std::string& id, std::string_view data,
                                              std::string_view control,
                                              std::string_view data_updates,
                                              std::string_view data_final_fixes)
{
    struct DataPass
    {
        std::string_view file;
        std::string_view src;
        std::string_view stage;
    };

    const bool own_stage = (m_impl->m_data_stage == nullptr);
    const DataStageState snapshot = m_impl->ActiveDataStage();
    m_impl->m_defer = !control.empty();
    const std::array<DataPass, 3> passes{
        {{"/data.luau", data, "data"},
         {"/data-updates.luau", data_updates, "data-updates"},
         {"/data-final-fixes.luau", data_final_fixes, "data-final-fixes"}}};
    for (const auto& pass : passes)
    {
        if (pass.src.empty())
        {
            continue;
        }
        if (auto loaded = RunStageChunk(id + std::string(pass.file), pass.src, pass.stage); !loaded)
        {
            m_impl->m_defer = false;
            m_impl->m_load_actions.clear();
            m_impl->m_load_writes = {};
            m_impl->ActiveDataStage() = snapshot;
            ClearDataOverrides();
            return loaded;
        }
    }
    m_impl->m_defer = false;
    if (own_stage)
    {
        m_impl->ActiveDataStage().frozen = true;
    }
    return control.empty() ? std::expected<void, std::string>{}
                           : RunStageChunk(id + "/control.luau", control, "control");
}

std::expected<void, std::string> Vm::LoadData(std::string_view chunk, std::string_view source)
{
    return RunStageChunk(chunk, source, "data");
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view api, std::int64_t value,
                                                    std::span<const std::int64_t> args,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_filters.find(api);
    if (it == m_impl->m_filters.end())
    {
        return value;
    }
    const std::vector<int> refs = it->second;
    std::int64_t current = value;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args, .value = current};
        if (auto run = m_impl->Dispatch(call, api, min, max); !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        current = call.result.value_or(current);
    }
    return current;
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view function, std::int64_t value,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    if (m_impl->m_filters.contains(function))
    {
        return Filter(function, value, {}, min, max);
    }
    const std::string name(function);
    Impl::Call call{.global = name.c_str(), .args = {}, .value = value};
    if (auto run = m_impl->Dispatch(call, function, min, max); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return call.result.value_or(value);
}

std::expected<bool, std::string> Vm::Notify(std::string_view api,
                                            std::span<const std::int64_t> args, bool allow_cancel)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    if (api == "settings.change" && m_impl->m_menu.rows && args.size() == 1)
    {
        auto index = static_cast<std::size_t>(args.front());
        if (auto synced = m_impl->Protected(Impl::SyncSetting, &index); !synced)
        {
            return std::unexpected(std::move(synced.error()));
        }
    }
    if (args.size() > Impl::kMaxArgs)
    {
        return std::unexpected("too many arguments");
    }
    const auto it = m_impl->m_events.find(api);
    if (it == m_impl->m_events.end())
    {
        return false;
    }
    const std::vector<int> refs = it->second;
    bool cancelled = false;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args};
        if (auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                           [] { return std::expected<void, std::string>{}; });
            !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const bool ret_false = call.type == LUA_TBOOLEAN && !call.flag;
        cancelled |= ret_false;
    }
    return allow_cancel && cancelled;
}

std::expected<FuncCallResult, std::string> Vm::CallFuncPre(std::string_view api,
                                                           std::span<const std::int64_t> args)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.pre == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    Impl::Call call{.ref = it->second.pre, .args = args};
    if (auto run = m_impl->Dispatch(call, api, INT32_MIN, INT32_MAX, true); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return FuncCallResult{.handled = call.result.has_value() || call.flag,
                          .value =
                              static_cast<std::int32_t>(call.result.value_or(call.flag ? 1 : 0))};
}

std::expected<FuncCallResult, std::string> Vm::CallFuncReplace(std::string_view api,
                                                               std::span<const std::int64_t> args,
                                                               const OriginalFunc& original)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.replace == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    Impl::Call call{.ref = it->second.replace, .args = args, .original = &original};
    if (auto run = m_impl->Dispatch(call, api); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return FuncCallResult{.handled = true,
                          .value = static_cast<std::int32_t>(call.result.value_or(0))};
}

std::expected<std::int32_t, std::string> Vm::CallFuncPost(std::string_view api, std::int32_t result,
                                                          std::span<const std::int64_t> args)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.post == LUA_NOREF)
    {
        return result;
    }
    Impl::Call call{.ref = it->second.post, .args = args, .value = result};
    if (auto run = m_impl->Dispatch(call, api, INT32_MIN, INT32_MAX, false, true); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return static_cast<std::int32_t>(call.result.value_or(result));
}

bool Vm::HasFilter(std::string_view api) const
{
    return m_impl->m_filters.contains(api);
}

bool Vm::HasEvent(std::string_view api) const
{
    return m_impl->m_events.contains(api);
}

bool Vm::HasFuncPre(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.pre != LUA_NOREF;
}

bool Vm::HasFuncReplace(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.replace != LUA_NOREF;
}

bool Vm::HasFuncPost(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.post != LUA_NOREF;
}

namespace
{
template <typename Map> void CollectNonEmptyKeys(const Map& map, std::vector<std::string_view>& out)
{
    out.reserve(map.size());
    for (const auto& [api, refs] : map)
    {
        if (!refs.empty())
        {
            out.emplace_back(api);
        }
    }
}
} // namespace

RegisteredHookSummary Vm::RegisteredHooks() const
{
    RegisteredHookSummary summary;
    CollectNonEmptyKeys(m_impl->m_filters, summary.filters);
    CollectNonEmptyKeys(m_impl->m_events, summary.events);
    for (const auto& [api, entry] : m_impl->m_funcs)
    {
        if (entry.pre != LUA_NOREF)
        {
            summary.func_pre.emplace_back(api);
        }
        if (entry.replace != LUA_NOREF)
        {
            summary.func_replace.emplace_back(api);
        }
        if (entry.post != LUA_NOREF)
        {
            summary.func_post.emplace_back(api);
        }
    }
    for (const auto& [op, refs] : m_impl->m_script_opcodes)
    {
        if (!refs.empty())
        {
            summary.script_opcodes.push_back(op);
        }
    }
    std::ranges::sort(summary.filters);
    std::ranges::sort(summary.events);
    std::ranges::sort(summary.func_pre);
    std::ranges::sort(summary.func_replace);
    std::ranges::sort(summary.func_post);
    std::ranges::sort(summary.script_opcodes);
    return summary;
}

std::optional<bool> Vm::Toggle(std::string_view api) const
{
    const auto it = m_impl->m_toggles.find(api);
    return it == m_impl->m_toggles.end() ? std::nullopt : std::optional<bool>(it->second);
}

std::optional<std::int64_t> Vm::Cap(std::string_view name) const
{
    const auto it = m_impl->m_caps.find(name);
    return it == m_impl->m_caps.end() ? std::nullopt : std::optional<std::int64_t>(it->second);
}

std::expected<bool, std::string> Vm::CallScriptOpcode(int op, std::uint32_t ctx_addr)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_script_opcodes.find(op);
    if (it == m_impl->m_script_opcodes.end() || it->second.empty())
    {
        return false;
    }
    const std::array<std::int64_t, 2> args{op, static_cast<std::int64_t>(ctx_addr)};
    const std::vector<int> refs = it->second;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args};
        if (auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                           [] { return std::expected<void, std::string>{}; });
            !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const bool handled =
            (call.type == LUA_TBOOLEAN && call.flag) || (call.result && *call.result != 0);
        if (handled)
        {
            return true;
        }
    }
    return false;
}

std::span<const RowOverride> Vm::DataOverrides(std::string_view table_api) const
{
    const auto it = m_impl->m_data_overrides.find(table_api);
    if (it == m_impl->m_data_overrides.end())
    {
        return {};
    }
    return it->second;
}

std::uint64_t Vm::RngState() const
{
    return m_impl->m_rng_state;
}

void Vm::SetRngState(std::uint64_t state)
{
    m_impl->m_rng_state = state;
}

std::string Vm::SerializeStorage() const
{
    return SerializeStorageTable(m_impl->m_thread, m_impl->m_storage_ref,
                                 m_impl->m_limits.max_storage_entries,
                                 m_impl->m_limits.max_storage_bytes);
}

bool Vm::RestoreStorage(std::string_view encoded)
{
    std::vector<StorageLine> entries;
    if (!ParseStorageBlob(encoded, entries, m_impl->m_limits.max_storage_entries,
                          m_impl->m_limits.max_storage_bytes))
    {
        return false;
    }
    const auto restore = [](lua_State* state)
    {
        const auto& rows = *static_cast<std::vector<StorageLine>*>(lua_touserdata(state, 1));
        lua_getref(state, Impl::Self(state).m_storage_ref);
        lua_cleartable(state, -1);
        for (const auto& [key, value] : rows)
        {
            lua_pushlstring(state, key.data(), key.size());
            PushStorageValue(state, value);
            lua_rawset(state, -kThirdArgIdx);
        }
        return 0;
    };
    return m_impl->Protected(restore, &entries).has_value();
}

namespace
{
struct ReplEvalCtx
{
    const char* code = nullptr;
    std::size_t len = 0;
    std::string output;
};

struct ReplLoadProbe
{
    const char* code = nullptr;
    std::size_t len = 0;
};

int RunReplEvalChunk(lua_State* state)
{
    auto& ctx = *static_cast<ReplEvalCtx*>(lua_touserdata(state, 1));
    const int base = lua_gettop(state);
    if (luau_load(state, "=repl", ctx.code, ctx.len, 0) != LUA_OK)
    {
        lua_error(state);
    }
    lua_call(state, 0, LUA_MULTRET);
    const int nret = lua_gettop(state) - base;
    for (int i = 1; i <= nret; ++i)
    {
        if (i > 1)
        {
            ctx.output += "\t";
        }
        ctx.output += FormatLuaValue(state, base + i);
    }
    lua_settop(state, base);
    return 0;
}

int ProbeReplLoad(lua_State* state)
{
    const auto& probe = *static_cast<const ReplLoadProbe*>(lua_touserdata(state, 1));
    const int rc = luau_load(state, "=repl", probe.code, probe.len, 0);
    if (rc == LUA_OK)
    {
        lua_pop(state, 1);
        return 0;
    }
    lua_error(state);
}

void PushStructuredEventTable(lua_State* state, const StructuredEvent& event)
{
    constexpr int kEventFieldCount = 15;
    lua_createtable(state, 0, kEventFieldCount);
    lua_pushlstring(state, event.kind.data(), event.kind.size());
    lua_setfield(state, -2, "kind");
    lua_pushinteger(state, static_cast<int>(event.cue));
    lua_setfield(state, -2, "cue");
    lua_pushinteger(state, static_cast<int>(event.category));
    lua_setfield(state, -2, "category");
    lua_pushinteger(state, static_cast<int>(event.style));
    lua_setfield(state, -2, "style");
    lua_pushnumber(state, static_cast<double>(event.intensity));
    lua_setfield(state, -2, "intensity");
    lua_pushinteger(state, static_cast<int>(event.spell_id));
    lua_setfield(state, -2, "spell_id");
    lua_pushinteger(state, static_cast<int>(event.element_mask));
    lua_setfield(state, -2, "element_mask");
    lua_pushinteger(state, static_cast<int>(event.ability_category));
    lua_setfield(state, -2, "ability_category");
    lua_pushinteger(state, static_cast<int>(event.power));
    lua_setfield(state, -2, "power");
    lua_pushinteger(state, static_cast<int>(event.combo_step));
    lua_setfield(state, -2, "combo_step");
    lua_pushinteger(state, static_cast<int>(event.actor_slot));
    lua_setfield(state, -2, "actor_slot");
    lua_pushinteger(state, static_cast<int>(event.surface_type));
    lua_setfield(state, -2, "surface_type");
    lua_pushboolean(state, event.aoe ? 1 : 0);
    lua_setfield(state, -2, "aoe");
    lua_pushboolean(state, event.boss_flag ? 1 : 0);
    lua_setfield(state, -2, "boss_flag");
    lua_pushnumber(state, static_cast<double>(event.damage_ratio));
    lua_setfield(state, -2, "damage_ratio");
}
} // namespace

std::expected<std::string, std::string> Vm::Eval(std::string_view code)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected("vm disabled");
    }
    constexpr std::array<const char*, kThirdArgIdx> kMutable{"mod", "mods", nullptr};
    lua_CompileOptions options{};
    options.optimizationLevel = 1;
    options.debugLevel = 1;
    options.mutableGlobals = kMutable.data();
    const std::string expr_src = "return " + std::string(code);
    std::size_t length = 0;
    const std::unique_ptr<char, decltype(&std::free)> expr_bc(
        luau_compile(expr_src.data(), expr_src.size(), &options, &length), &std::free);
    ReplLoadProbe probe{expr_bc.get(), length};
    const bool is_expr = expr_bc != nullptr && m_impl->Protected(ProbeReplLoad, &probe).has_value();
    const std::string_view chosen = is_expr ? std::string_view(expr_src) : code;
    std::size_t len = 0;
    const std::unique_ptr<char, decltype(&std::free)> bc(
        luau_compile(chosen.data(), chosen.size(), &options, &len), &std::free);
    if (bc == nullptr)
    {
        return std::unexpected("compile OOM");
    }
    ReplEvalCtx ctx{bc.get(), len, {}};
    const auto res = m_impl->Transaction(RunReplEvalChunk, &ctx, nullptr,
                                         [] { return std::expected<void, std::string>{}; });
    if (!res)
    {
        return std::unexpected(res.error());
    }
    return ctx.output;
}

std::expected<bool, std::string> Vm::InvokeCallback(int callback_id,
                                                    std::span<const std::int64_t> args)
{
    const auto it = m_impl->m_callbacks.find(callback_id);
    if (it == m_impl->m_callbacks.end())
    {
        return std::unexpected("unknown callback");
    }
    Impl::Call call{.ref = it->second, .args = args};
    auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                   [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return call.type == LUA_TNIL ? true : call.flag;
}

std::expected<std::string, std::string> Vm::InvokeConsoleCommand(int callback_id,
                                                                 std::string_view arg_line)
{
    const auto it = m_impl->m_callbacks.find(callback_id);
    if (it == m_impl->m_callbacks.end())
    {
        return std::unexpected("unknown console command callback");
    }

    struct CmdCtx
    {
        int ref;
        std::string_view arg;
        std::string result;
    } ctx{it->second, arg_line, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<CmdCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            lua_pushlstring(state, c.arg.data(), c.arg.size());
            lua_call(state, 1, 1);
            if (!lua_isnil(state, -1))
            {
                c.result = FormatLuaValue(state, -1);
            }
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.result;
}

std::expected<std::string, std::string> Vm::CallExport(std::string_view name,
                                                       std::string_view encoded_args)
{
    const auto it = m_impl->m_exports.find(name);
    if (it == m_impl->m_exports.end())
    {
        return std::unexpected(std::format("mod export '{}' not found", name));
    }

    struct RpcCtx
    {
        int ref;
        std::string_view args;
        std::size_t max_bytes;
        std::string result;
    } ctx{it->second, encoded_args, m_impl->m_limits.max_custom_payload_bytes, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<RpcCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            int argc = 0;
            if (!c.args.empty() && DecodeValue(state, c.args) && lua_type(state, -1) == LUA_TTABLE)
            {
                const int tbl = lua_gettop(state);
                const int n = lua_objlen(state, tbl);
                for (int i = 1; i <= n; ++i)
                {
                    lua_rawgeti(state, tbl, i);
                }
                lua_remove(state, tbl);
                argc = n;
            }
            else if (!c.args.empty())
            {
                lua_pop(state, 1);
            }
            lua_call(state, argc, 1);
            if (!EncodeValue(state, -1, c.result, c.max_bytes))
            {
                luaL_error(state, "export return value could not be serialized");
            }
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.result;
}

void Vm::SetHooksChangedCallback(HooksChangedCallback callback)
{
    m_impl->m_hooks_changed = std::move(callback);
}

void Vm::SetRuntimeQueriesCallback(RuntimeQueriesCallback callback)
{
    m_impl->m_runtime_queries = std::move(callback);
}

void Vm::SetExportCallCallback(ExportCallCallback callback)
{
    m_impl->m_export_call = std::move(callback);
}

const Vm::Catalog& Vm::Translations() const
{
    return m_impl->m_text;
}

void Vm::SetCustomEventCallback(CustomEventCallback callback)
{
    m_impl->m_custom_callback = std::move(callback);
}

void Vm::DeliverCustom(std::string_view event, std::string_view payload)
{
    m_impl->DeliverCustomImpl(event, payload);
}

void Vm::BeginEventFrame() noexcept
{
    m_impl->m_events_dispatched_this_frame = 0U;
}

std::size_t Vm::StructuredListenerCount() const noexcept
{
    return m_impl->m_structured_listener_count;
}

namespace
{
void FlushStagedRange(std::vector<std::function<void()>>& staged, std::size_t begin_idx)
{
    const std::size_t end_idx = staged.size();
    for (std::size_t s = begin_idx; s < end_idx; ++s)
    {
        if (auto fn = std::move(staged[s]))
        {
            fn();
        }
    }
    staged.resize(begin_idx);
}

bool InvokeStructuredSlot(lua_State* state, int ref, const StructuredEvent& event,
                          std::vector<std::function<void()>>& staged, bool& overflow,
                          IModActions* actions)
{
    const int base = lua_gettop(state);
    lua_getref(state, ref);
    PushStructuredEventTable(state, event);
    const std::size_t staged_before = staged.size();
    const bool overflow_before = overflow;
    if (lua_pcall(state, 1, 0, 0) != LUA_OK)
    {
        const char* err = lua_tostring(state, -1);
        if (actions != nullptr)
        {
            actions->Log(LogSeverity::Error, err != nullptr ? err : "events.on listener error");
        }
        staged.resize(staged_before);
        overflow = overflow_before;
        lua_settop(state, base);
        return false;
    }
    if (overflow)
    {
        staged.resize(staged_before);
        overflow = overflow_before;
    }
    else if (staged.size() > staged_before)
    {
        FlushStagedRange(staged, staged_before);
    }
    lua_settop(state, base);
    return true;
}
} // namespace

std::size_t Vm::DispatchStructuredEvent(const StructuredEvent& event)
{
    if (m_impl->IsDisabled() || m_impl->m_structured_listener_count == 0U ||
        m_impl->m_events_dispatched_this_frame >= m_impl->m_limits.max_events_per_frame)
    {
        return 0U;
    }
    ++m_impl->m_events_dispatched_this_frame;
    std::size_t invoked = 0U;
    for (std::size_t i = 0U; i < Impl::kMaxStructuredListeners; ++i)
    {
        const auto& slot = m_impl->m_structured_listeners[i];
        if (!slot.active || slot.ref == LUA_NOREF || (slot.kind != "*" && slot.kind != event.kind))
        {
            continue;
        }
        m_impl->m_interrupts_left = m_impl->m_limits.interrupts;
        m_impl->m_mem_failed = false;
        if (InvokeStructuredSlot(m_impl->m_thread, slot.ref, event, m_impl->m_staged,
                                 m_impl->m_overflow, m_impl->m_actions))
        {
            ++invoked;
        }
    }
    return invoked;
}

bool Vm::Disabled() const
{
    return m_impl->IsDisabled();
}

int Vm::Failures() const
{
    return m_impl->m_failures;
}

void Vm::ResetFailures() noexcept
{
    m_impl->m_failures = 0;
    m_impl->m_mem_failed = false;
}

}
