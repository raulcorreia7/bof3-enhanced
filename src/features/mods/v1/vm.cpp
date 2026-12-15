#include "features/mods/v1/vm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <lua.h>
#include <luacode.h>
#include <lualib.h>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace modding::v1
{
namespace
{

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
constexpr std::uint64_t kRngStep = 0x9E3779B97F4A7C15ULL;
constexpr std::uint64_t kRngMulA = 0xBF58476D1CE4E5B9ULL;
constexpr std::uint64_t kRngMulB = 0x94D049BB133111EBULL;
constexpr std::uint64_t kRngMask31 = 0x7FFFFFFFULL;
constexpr unsigned kRngShiftA = 30U;
constexpr unsigned kRngShiftB = 27U;
constexpr unsigned kRngShiftC = 31U;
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

std::uint64_t NextRng(std::uint64_t& state)
{
    state += kRngStep;
    std::uint64_t z = state;
    z = (z ^ (z >> kRngShiftA)) * kRngMulA;
    z = (z ^ (z >> kRngShiftB)) * kRngMulB;
    return z ^ (z >> kRngShiftC);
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
    if (!fits || std::trunc(raw) != raw)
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

std::string EscapeToken(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch == '\\' || ch == '\n' || ch == '=')
        {
            out.push_back('\\');
            out.push_back(ch == '\n' ? 'n' : ch);
        }
        else
        {
            out.push_back(ch);
        }
    }
    return out;
}

std::string UnescapeToken(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] == '\\' && i + 1 < input.size())
        {
            const char next = input[++i];
            out.push_back(next == 'n' ? '\n' : next);
        }
        else
        {
            out.push_back(input[i]);
        }
    }
    return out;
}

}

struct Vm::Impl
{
    explicit Impl(const VmConfig& config)
        : m_limits(config.limits), m_actions(config.actions),
          m_rng_state(config.rng_seed == 0U ? 1U : config.rng_seed),
          m_internals_consent(config.grants.internals_consent)
    {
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
        if (capability == kInternalsCapability && !m_internals_consent)
        {
            return false;
        }
        return std::ranges::contains(m_capabilities, capability);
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
        if (gc >= 0 || self.m_interrupts_left-- > 0)
        {
            return;
        }
        self.m_interrupts_left = 0;
        luaL_error(state, "interrupt budget of %u exceeded", self.m_limits.interrupts);
    }

    void Stage(std::function<void()> commit) { m_staged.push_back(std::move(commit)); }

    void Commit()
    {
        auto staged = std::exchange(m_staged, {});
        for (auto& commit : staged)
        {
            commit();
        }
    }

    std::expected<void, std::string> Run(int args, int results)
    {
        m_staged.clear();
        m_interrupts_left = m_limits.interrupts;
        const int status = lua_pcall(m_thread, args, results, 0);
        if (status == LUA_OK)
        {
            return {};
        }
        m_staged.clear();
        std::string message =
            status == LUA_ERRMEM
                ? std::format("memory limit of {} bytes exceeded", m_limits.heap_bytes)
                : std::string(lua_isstring(m_thread, -1) ? lua_tostring(m_thread, -1)
                                                         : "error object is not a string");
        lua_settop(m_thread, 0);
        return std::unexpected(std::move(message));
    }

    static int LuaApiHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* name = luaL_checkstring(state, kMinArgIdx);
        lua_pushboolean(state, self.FindSpec(name) != nullptr ? 1 : 0);
        return 1;
    }

    static constexpr std::size_t kMaxHooksPerApi = 64U;
    static constexpr std::size_t kMaxRegisteredFuncs = 256U;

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

    static int LuaModsOn(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_in_load)
        {
            luaL_error(state, "mods.on can only be called during script load");
        }
        const char* api = luaL_checkstring(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
        if (!self.SpecMatches(api, HookKind::Event))
        {
            luaL_error(state, "unknown event hook: %s", api);
        }
        auto& hooks = self.m_events[std::string(api)];
        if (hooks.size() >= kMaxHooksPerApi)
        {
            luaL_error(state, "too many event hooks for %s", api);
        }
        lua_pushvalue(state, kSecondArgIdx);
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        hooks.push_back(ref);
        return 0;
    }

    static int LuaModsFilter(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_in_load)
        {
            luaL_error(state, "mods.filter can only be called during script load");
        }
        const char* api = luaL_checkstring(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
        if (!self.SpecMatches(api, HookKind::Value))
        {
            luaL_error(state, "unknown filter hook: %s", api);
        }
        auto& hooks = self.m_filters[std::string(api)];
        if (hooks.size() >= kMaxHooksPerApi)
        {
            luaL_error(state, "too many filter hooks for %s", api);
        }
        lua_pushvalue(state, kSecondArgIdx);
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        hooks.push_back(ref);
        return 0;
    }

    static int RefOptionalFunc(lua_State* state, int table_idx, const char* field)
    {
        lua_getfield(state, table_idx, field);
        if (lua_isnil(state, -1))
        {
            lua_pop(state, 1);
            return LUA_NOREF;
        }
        if (!lua_isfunction(state, -1))
        {
            lua_pop(state, 1);
            luaL_error(state, "func hook field %s must be a function", field);
        }
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        return ref;
    }

    static int LuaModsFunc(lua_State* state)
    {
        auto& self = Self(state);
        if (!self.m_in_load)
        {
            luaL_error(state, "mods.func can only be called during script load");
        }
        const char* api = luaL_checkstring(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);
        if (!self.SpecMatches(api, HookKind::Func))
        {
            luaL_error(state, "unknown func hook: %s", api);
        }
        const std::string key(api);
        const auto existing = self.m_funcs.find(key);
        if (existing == self.m_funcs.end() && self.m_funcs.size() >= kMaxRegisteredFuncs)
        {
            luaL_error(state, "too many func hooks registered");
        }
        FuncRefs refs;
        refs.pre = RefOptionalFunc(state, kSecondArgIdx, "pre");
        refs.replace = RefOptionalFunc(state, kSecondArgIdx, "replace");
        refs.post = RefOptionalFunc(state, kSecondArgIdx, "post");
        if (refs.pre == LUA_NOREF && refs.replace == LUA_NOREF && refs.post == LUA_NOREF)
        {
            luaL_error(state, "func hook %s needs pre, replace or post", api);
        }
        if (existing != self.m_funcs.end())
        {
            UnrefFuncRefs(state, existing->second);
            existing->second = refs;
            return 0;
        }
        self.m_funcs.emplace(key, refs);
        return 0;
    }

    static int LuaModsToggle(lua_State* state)
    {
        auto& self = Self(state);
        const char* api = luaL_checkstring(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
        const bool ok =
            self.SpecMatches(api, HookKind::Fix) || self.SpecMatches(api, HookKind::Feature);
        if (!ok)
        {
            luaL_error(state, "unknown toggle: %s", api);
        }
        const bool enabled = lua_toboolean(state, kSecondArgIdx) != 0;
        self.m_toggles[std::string(api)] = enabled;
        return 0;
    }

    static int LuaModsRng(lua_State* state)
    {
        auto& self = Self(state);
        const int argc = lua_gettop(state);
        const std::uint64_t raw = NextRng(self.m_rng_state);
        if (argc == 0)
        {
            lua_pushnumber(state, static_cast<double>(raw & kRngMask31));
            return 1;
        }
        const auto first = static_cast<std::int64_t>(luaL_checkinteger(state, kMinArgIdx));
        std::int64_t low = 1;
        std::int64_t high = first;
        if (argc >= kSecondArgIdx)
        {
            low = first;
            high = static_cast<std::int64_t>(luaL_checkinteger(state, kSecondArgIdx));
        }
        if (low > high)
        {
            luaL_error(state, "rng range is empty");
        }
        const auto span = static_cast<std::uint64_t>(high - low) + 1U;
        lua_pushnumber(state, static_cast<double>(low + static_cast<std::int64_t>(raw % span)));
        return 1;
    }

    static int LuaModsLog(lua_State* state)
    {
        auto& self = Self(state);
        std::string text = luaL_checkstring(state, kMinArgIdx);
        self.Stage(
            [&self, msg = std::move(text)]
            {
                if (self.m_actions != nullptr)
                {
                    self.m_actions->Log(msg);
                }
            });
        return 0;
    }

    static int LuaDataHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* table = luaL_checkstring(state, kMinArgIdx);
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
        if (!self.m_in_data_stage)
        {
            luaL_error(state, "data.override is only allowed during scripts/data.luau");
        }
        const char* table = luaL_checkstring(state, kMinArgIdx);
        const int idx = luaL_checkinteger(state, kSecondArgIdx);
        std::size_t len = 0;
        const char* ptr = luaL_checklstring(state, kThirdArgIdx, &len);
        const SpecCopy* spec = self.FindSpec(table);
        if (!self.m_specs.empty() && (spec == nullptr || spec->kind != HookKind::Table))
        {
            luaL_error(state, "unknown data table: %s", table);
        }
        if (idx < 0 || std::cmp_greater(idx, std::numeric_limits<std::uint16_t>::max()))
        {
            luaL_error(state, "row index out of range");
        }
        if (spec != nullptr && spec->row_count > 0U && std::cmp_greater_equal(idx, spec->row_count))
        {
            luaL_error(state, "row index %d exceeds table count", idx);
        }
        if (spec != nullptr && spec->row_size > 0U && len != spec->row_size)
        {
            luaL_error(state, "row size %zu does not match table size %zu", len, spec->row_size);
        }
        self.StageRowOverride(std::string(table), static_cast<std::uint16_t>(idx), ptr, len);
        return 0;
    }

    static int LuaPartyLevelLocked(lua_State* state)
    {
        const auto& self = Self(state);
        const int character = luaL_checkinteger(state, kMinArgIdx);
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
        const int character = luaL_checkinteger(state, kMinArgIdx);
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
        const int hp_pct = std::clamp(luaL_checkinteger(state, kMinArgIdx), 0, kMaxPercent);
        const int ap_pct = std::clamp(luaL_checkinteger(state, kSecondArgIdx), 0, kMaxPercent);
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
        const int category = luaL_checkinteger(state, kMinArgIdx);
        const int item = luaL_checkinteger(state, kSecondArgIdx);
        const int count = luaL_checkinteger(state, kArgThird);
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
        std::string text = luaL_checkstring(state, kMinArgIdx);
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
        std::string id = luaL_checkstring(state, kMinArgIdx);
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
        const int flag = luaL_checkinteger(state, kMinArgIdx);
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
        const char* path = luaL_checkstring(state, kMinArgIdx);
        lua_pushboolean(state, std::ranges::contains(self.m_internals, path) ? 1 : 0);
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
        std::vector<std::int64_t> args;
        args.reserve(static_cast<std::size_t>(argc));
        for (int i = 1; i <= argc; ++i)
        {
            args.push_back(static_cast<std::int64_t>(luaL_checknumber(state, i)));
        }
        const std::int32_t ret = (*self.m_active_original)(args);
        lua_pushinteger(state, ret);
        return 1;
    }

    void PushSettingsTable(lua_State* state) const
    {
        lua_newtable(state);
        for (const auto& [key, val] : m_settings)
        {
            if (std::holds_alternative<bool>(val))
            {
                lua_pushboolean(state, std::get<bool>(val) ? 1 : 0);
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

    void RegisterHostTables(lua_State* state) const
    {
        constexpr std::array kDataFuncs{
            luaL_Reg{"has", LuaDataHas},
            luaL_Reg{"override", LuaDataOverride},
            luaL_Reg{nullptr, nullptr},
        };
        luaL_register(state, "data", kDataFuncs.data());
        lua_pop(state, 1);

        constexpr std::array kPartyFuncs{
            luaL_Reg{"level_locked", LuaPartyLevelLocked},
            luaL_Reg{"set_level_locked", LuaPartySetLevelLocked},
            luaL_Reg{"restore", LuaPartyRestore},
            luaL_Reg{nullptr, nullptr},
        };
        luaL_register(state, "party", kPartyFuncs.data());
        lua_pop(state, 1);

        constexpr std::array kInventoryFuncs{
            luaL_Reg{"grant", LuaInventoryGrant},
            luaL_Reg{nullptr, nullptr},
        };
        luaL_register(state, "inventory", kInventoryFuncs.data());
        lua_pop(state, 1);

        constexpr std::array kGameFuncs{
            luaL_Reg{"message", LuaGameMessage},  luaL_Reg{"cue", LuaGameCue},
            luaL_Reg{"set_flag", LuaGameSetFlag}, luaL_Reg{"victory", LuaGameVictory},
            luaL_Reg{nullptr, nullptr},
        };
        luaL_register(state, "game", kGameFuncs.data());
        lua_pop(state, 1);

        if (HasCapability(kInternalsCapability))
        {
            constexpr std::array kInternalsFuncs{
                luaL_Reg{"has", LuaInternalsHas},
                luaL_Reg{nullptr, nullptr},
            };
            luaL_register(state, "internals", kInternalsFuncs.data());
            lua_pop(state, 1);
        }
    }

    void RegisterModsOnThread(lua_State* thread)
    {
        lua_newtable(thread);

        lua_newtable(thread);
        lua_pushinteger(thread, kApiVersion);
        lua_setfield(thread, -2, "revision");
        lua_pushcfunction(thread, LuaApiHas, "has");
        lua_setfield(thread, -2, "has");
        lua_setreadonly(thread, -1, 1);
        lua_setfield(thread, -2, "api");

        PushSettingsTable(thread);
        lua_setfield(thread, -2, "settings");

        lua_newtable(thread);
        lua_pushvalue(thread, -1);
        m_storage_ref = lua_ref(thread, -1);
        lua_pop(thread, 1);
        lua_setfield(thread, -2, "storage");

        constexpr std::array kModFuncs{
            luaL_Reg{"on", LuaModsOn},     luaL_Reg{"filter", LuaModsFilter},
            luaL_Reg{"func", LuaModsFunc}, luaL_Reg{"toggle", LuaModsToggle},
            luaL_Reg{"rng", LuaModsRng},   luaL_Reg{"log", LuaModsLog},
            luaL_Reg{nullptr, nullptr},
        };
        luaL_register(thread, nullptr, kModFuncs.data());
        lua_setreadonly(thread, -1, 1);
        lua_setglobal(thread, "mods");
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
        luaL_sandboxthread(self.m_thread);
        self.RegisterModsOnThread(self.m_thread);
        return 0;
    }

    std::expected<void, std::string> CompileAndRun(std::string_view chunk, std::string_view source)
    {
        std::size_t length = 0;
        const std::unique_ptr<char, decltype(&std::free)> bytecode(
            luau_compile(source.data(), source.size(), nullptr, &length), &std::free);
        if (bytecode == nullptr)
        {
            return std::unexpected("out of memory compiling " + std::string(chunk));
        }
        const std::string name = "=" + std::string(chunk);
        if (luau_load(m_thread, name.c_str(), bytecode.get(), length, 0) != LUA_OK)
        {
            std::string message = lua_tostring(m_thread, -1);
            lua_settop(m_thread, 0);
            return std::unexpected(std::move(message));
        }
        auto result = Run(0, 0);
        if (result)
        {
            Commit();
        }
        return result;
    }

    std::expected<std::int64_t, std::string> InvokeFilterRef(int ref, std::int64_t value,
                                                             std::span<const std::int64_t> args,
                                                             std::int64_t low, std::int64_t high,
                                                             std::string_view label)
    {
        lua_getref(m_thread, ref);
        lua_pushnumber(m_thread, static_cast<double>(value));
        for (const std::int64_t arg : args)
        {
            lua_pushnumber(m_thread, static_cast<double>(arg));
        }
        if (auto run = Run(1 + static_cast<int>(args.size()), 1); !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const auto checked = CheckExactInt(m_thread, -1, low, high);
        lua_settop(m_thread, 0);
        if (!checked)
        {
            m_staged.clear();
            return std::unexpected(
                std::format("{} must return an integer in [{}, {}]", label, low, high));
        }
        Commit();
        return *checked;
    }

    std::expected<std::int64_t, std::string> InvokeGlobalFilter(std::string_view function,
                                                                std::int64_t value,
                                                                std::int64_t low, std::int64_t high)
    {
        const std::string name(function);
        lua_getglobal(m_thread, name.c_str());
        if (!lua_isfunction(m_thread, -1))
        {
            lua_settop(m_thread, 0);
            return std::unexpected(name + " is not a function");
        }
        lua_pushnumber(m_thread, static_cast<double>(value));
        if (auto run = Run(1, 1); !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const auto checked = CheckExactInt(m_thread, -1, low, high);
        lua_settop(m_thread, 0);
        if (!checked)
        {
            m_staged.clear();
            return std::unexpected(
                std::format("{} must return an integer in [{}, {}]", name, low, high));
        }
        Commit();
        return *checked;
    }

    Limits m_limits;
    IModActions* m_actions = nullptr;
    std::uint64_t m_rng_state = 1U;
    bool m_internals_consent = false;
    bool m_in_data_stage = false;
    std::size_t m_heap_used = 0;
    std::uint32_t m_interrupts_left = 0;
    int m_failures = 0;
    int m_storage_ref = LUA_NOREF;
    const OriginalFunc* m_active_original = nullptr;
    std::vector<std::string> m_capabilities;
    std::vector<std::string> m_internals;
    std::vector<std::pair<std::string, SettingValue>> m_settings;
    std::map<std::string, SpecCopy, std::less<>> m_specs;
    std::map<std::string, std::vector<int>, std::less<>> m_events;
    std::map<std::string, std::vector<int>, std::less<>> m_filters;
    std::map<std::string, FuncRefs, std::less<>> m_funcs;
    std::map<std::string, bool, std::less<>> m_toggles;
    std::map<std::string, std::vector<RowOverride>, std::less<>> m_data_overrides;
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
    if (status != LUA_OK)
    {
        return std::unexpected(
            std::format("memory limit of {} bytes exceeded", config.limits.heap_bytes));
    }
    return std::unique_ptr<Vm>(new Vm(std::move(impl)));
}

std::expected<void, std::string> Vm::Load(std::string_view chunk, std::string_view source)
{
    m_impl->m_in_load = true;
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_in_load = false;
    return result;
}

std::expected<void, std::string> Vm::LoadData(std::string_view chunk, std::string_view source)
{
    m_impl->m_in_data_stage = true;
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_in_data_stage = false;
    return result;
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view api, std::int64_t value,
                                                    std::span<const std::int64_t> args,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
        auto next = m_impl->InvokeFilterRef(ref, current, args, min, max, api);
        if (!next)
        {
            ++m_impl->m_failures;
            return std::unexpected(std::move(next.error()));
        }
        current = *next;
    }
    return current;
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view function, std::int64_t value,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
    }
    if (m_impl->m_filters.contains(function))
    {
        return Filter(function, value, {}, min, max);
    }
    auto result = m_impl->InvokeGlobalFilter(function, value, min, max);
    if (!result)
    {
        ++m_impl->m_failures;
    }
    return result;
}

std::expected<bool, std::string> Vm::Notify(std::string_view api,
                                            std::span<const std::int64_t> args, bool allow_cancel)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
        lua_getref(m_impl->m_thread, ref);
        for (const std::int64_t arg : args)
        {
            lua_pushnumber(m_impl->m_thread, static_cast<double>(arg));
        }
        if (auto run = m_impl->Run(static_cast<int>(args.size()), 1); !run)
        {
            ++m_impl->m_failures;
            return std::unexpected(std::move(run.error()));
        }
        const bool ret_false = lua_type(m_impl->m_thread, -1) == LUA_TBOOLEAN &&
                               lua_toboolean(m_impl->m_thread, -1) == 0;
        lua_settop(m_impl->m_thread, 0);
        m_impl->Commit();
        if (allow_cancel && ret_false)
        {
            cancelled = true;
        }
    }
    return cancelled;
}

std::expected<FuncCallResult, std::string> Vm::CallFuncPre(std::string_view api,
                                                           std::span<const std::int64_t> args)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.pre == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    lua_getref(m_impl->m_thread, it->second.pre);
    for (const std::int64_t arg : args)
    {
        lua_pushnumber(m_impl->m_thread, static_cast<double>(arg));
    }
    if (auto run = m_impl->Run(static_cast<int>(args.size()), 1); !run)
    {
        ++m_impl->m_failures;
        return std::unexpected(std::move(run.error()));
    }
    if (lua_isnil(m_impl->m_thread, -1))
    {
        lua_settop(m_impl->m_thread, 0);
        m_impl->Commit();
        return FuncCallResult{};
    }
    if (lua_type(m_impl->m_thread, -1) == LUA_TBOOLEAN)
    {
        const bool skip = lua_toboolean(m_impl->m_thread, -1) != 0;
        lua_settop(m_impl->m_thread, 0);
        m_impl->Commit();
        return FuncCallResult{.handled = skip, .value = skip ? 1 : 0};
    }
    const auto checked =
        CheckExactInt(m_impl->m_thread, -1, std::numeric_limits<std::int32_t>::min(),
                      std::numeric_limits<std::int32_t>::max());
    lua_settop(m_impl->m_thread, 0);
    if (!checked)
    {
        m_impl->m_staged.clear();
        ++m_impl->m_failures;
        return std::unexpected(std::format("{} pre must return nil, bool or int32", api));
    }
    m_impl->Commit();
    return FuncCallResult{.handled = true, .value = static_cast<std::int32_t>(*checked)};
}

std::expected<FuncCallResult, std::string> Vm::CallFuncReplace(std::string_view api,
                                                               std::span<const std::int64_t> args,
                                                               const OriginalFunc& original)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.replace == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    const OriginalFunc* previous = std::exchange(m_impl->m_active_original, &original);
    lua_getref(m_impl->m_thread, it->second.replace);
    lua_pushcfunction(m_impl->m_thread, Impl::LuaOriginalTrampoline, "original");
    for (const std::int64_t arg : args)
    {
        lua_pushnumber(m_impl->m_thread, static_cast<double>(arg));
    }
    auto run = m_impl->Run(1 + static_cast<int>(args.size()), 1);
    m_impl->m_active_original = previous;
    if (!run)
    {
        ++m_impl->m_failures;
        return std::unexpected(std::move(run.error()));
    }
    if (lua_isnil(m_impl->m_thread, -1))
    {
        lua_settop(m_impl->m_thread, 0);
        m_impl->Commit();
        return FuncCallResult{.handled = true, .value = 0};
    }
    const auto checked =
        CheckExactInt(m_impl->m_thread, -1, std::numeric_limits<std::int32_t>::min(),
                      std::numeric_limits<std::int32_t>::max());
    lua_settop(m_impl->m_thread, 0);
    if (!checked)
    {
        m_impl->m_staged.clear();
        ++m_impl->m_failures;
        return std::unexpected(std::format("{} replace must return nil or int32", api));
    }
    m_impl->Commit();
    return FuncCallResult{.handled = true, .value = static_cast<std::int32_t>(*checked)};
}

std::expected<std::int32_t, std::string> Vm::CallFuncPost(std::string_view api, std::int32_t result,
                                                          std::span<const std::int64_t> args)
{
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.post == LUA_NOREF)
    {
        return result;
    }
    lua_getref(m_impl->m_thread, it->second.post);
    lua_pushinteger(m_impl->m_thread, result);
    for (const std::int64_t arg : args)
    {
        lua_pushnumber(m_impl->m_thread, static_cast<double>(arg));
    }
    if (auto run = m_impl->Run(1 + static_cast<int>(args.size()), 1); !run)
    {
        ++m_impl->m_failures;
        return std::unexpected(std::move(run.error()));
    }
    if (lua_isnil(m_impl->m_thread, -1))
    {
        lua_settop(m_impl->m_thread, 0);
        m_impl->Commit();
        return result;
    }
    const auto checked =
        CheckExactInt(m_impl->m_thread, -1, std::numeric_limits<std::int32_t>::min(),
                      std::numeric_limits<std::int32_t>::max());
    lua_settop(m_impl->m_thread, 0);
    if (!checked)
    {
        m_impl->m_staged.clear();
        ++m_impl->m_failures;
        return std::unexpected(std::format("{} post must return nil or int32", api));
    }
    m_impl->Commit();
    return static_cast<std::int32_t>(*checked);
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

std::optional<bool> Vm::Toggle(std::string_view api) const
{
    const auto it = m_impl->m_toggles.find(api);
    return it == m_impl->m_toggles.end() ? std::nullopt : std::optional<bool>(it->second);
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

namespace
{
std::optional<std::string> EncodeStorageValue(lua_State* state)
{
    const int value_type = lua_type(state, -1);
    if (value_type == LUA_TBOOLEAN)
    {
        return lua_toboolean(state, -1) != 0 ? "b:1" : "b:0";
    }
    if (value_type == LUA_TNUMBER)
    {
        return std::format("n:{:.17g}", lua_tonumber(state, -1));
    }
    if (value_type == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, -1, &len);
        return "s:" + EscapeToken({data, len});
    }
    return std::nullopt;
}
}

std::string Vm::SerializeStorage() const
{
    lua_getref(m_impl->m_thread, m_impl->m_storage_ref);
    std::vector<std::pair<std::string, std::string>> entries;
    lua_pushnil(m_impl->m_thread);
    while (lua_next(m_impl->m_thread, -2) != 0)
    {
        if (lua_type(m_impl->m_thread, -2) == LUA_TSTRING)
        {
            if (auto encoded = EncodeStorageValue(m_impl->m_thread); encoded)
            {
                entries.emplace_back(lua_tostring(m_impl->m_thread, -2), std::move(*encoded));
            }
        }
        lua_pop(m_impl->m_thread, 1);
    }
    lua_pop(m_impl->m_thread, 1);
    std::ranges::sort(entries);
    std::string out;
    for (const auto& [key, val] : entries)
    {
        out += EscapeToken(key) + "=" + val + "\n";
    }
    return out;
}

namespace
{
bool PushStorageValue(lua_State* state, std::string_view typed)
{
    if (typed == "b:1" || typed == "b:0")
    {
        lua_pushboolean(state, typed.back() == '1' ? 1 : 0);
        return true;
    }
    if (typed.starts_with("n:"))
    {
        const std::string num_str(typed.substr(kSecondArgIdx));
        char* tail = nullptr;
        const double num = std::strtod(num_str.c_str(), &tail);
        if (tail == num_str.c_str() || *tail != '\0')
        {
            return false;
        }
        lua_pushnumber(state, num);
        return true;
    }
    if (typed.starts_with("s:"))
    {
        const std::string val = UnescapeToken(typed.substr(kSecondArgIdx));
        lua_pushlstring(state, val.data(), val.size());
        return true;
    }
    return false;
}

bool ApplyStorageLine(lua_State* state, std::string_view line)
{
    if (line.empty())
    {
        return true;
    }
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos || eq + kSecondArgIdx >= line.size())
    {
        return false;
    }
    const std::string key = UnescapeToken(line.substr(0, eq));
    if (!PushStorageValue(state, line.substr(eq + 1)))
    {
        return false;
    }
    lua_setfield(state, -2, key.c_str());
    return true;
}
}

bool Vm::RestoreStorage(std::string_view encoded)
{
    lua_getref(m_impl->m_thread, m_impl->m_storage_ref);
    lua_cleartable(m_impl->m_thread, -1);
    std::size_t pos = 0;
    while (pos < encoded.size())
    {
        const std::size_t end = encoded.find('\n', pos);
        const std::string_view line =
            encoded.substr(pos, end == std::string_view::npos ? encoded.size() - pos : end - pos);
        pos = end == std::string_view::npos ? encoded.size() : end + 1;
        if (!ApplyStorageLine(m_impl->m_thread, line))
        {
            lua_pop(m_impl->m_thread, 1);
            return false;
        }
    }
    lua_pop(m_impl->m_thread, 1);
    return true;
}

bool Vm::Disabled() const
{
    return m_impl->m_failures >= kMaxFailures;
}

int Vm::Failures() const
{
    return m_impl->m_failures;
}

}
