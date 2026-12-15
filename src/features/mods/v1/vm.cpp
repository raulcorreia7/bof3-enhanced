#include "features/mods/v1/vm.h"

#include "features/mods/v1/manifest.h"
#include "features/mods/v1/records.h"
#include "mod_library.h"
#include "sdk_modules.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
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
constexpr unsigned kRngFloatShift = 11U;
constexpr unsigned kRngU32Shift = 32U;
constexpr double kRngFloatScale = 0x1p-53;
constexpr std::uint64_t kFnvOffset = 0xCBF29CE484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001B3ULL;
constexpr std::size_t kXoshiroWords = 4U;
constexpr std::size_t kRngMethodCount = 4U;
constexpr int kXoshiroRotA = 23;
constexpr unsigned kXoshiroShiftB = 17U;
constexpr int kXoshiroRotC = 45;
constexpr int kMaxRumbleMs = 5000;
constexpr int kMaxSeId = 65535;
constexpr std::size_t kMaxCustomEventLen = 128U;
constexpr std::size_t kMaxCustomPayloadBytes = 4096U;
constexpr std::size_t kMaxCustomKeys = 32U;
constexpr unsigned kMaxCustomDepth = 8U;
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

std::string EscapeToken(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch == '\\' || ch == '\n' || ch == '=' || ch == '\0')
        {
            out.push_back('\\');
            const char token = ch == '\0' ? '0' : ch;
            out.push_back(ch == '\n' ? 'n' : token);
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
            const char token = next == '0' ? '\0' : next;
            out.push_back(next == 'n' ? '\n' : token);
        }
        else
        {
            out.push_back(input[i]);
        }
    }
    return out;
}

struct Xoshiro256PlusPlus
{
    std::array<std::uint64_t, kXoshiroWords> state{};

    static Xoshiro256PlusPlus Seed(std::uint64_t base_seed, std::string_view domain) noexcept
    {
        std::uint64_t hash = kFnvOffset ^ base_seed;
        for (const char ch : domain)
        {
            hash ^= static_cast<std::uint8_t>(ch);
            hash *= kFnvPrime;
        }
        Xoshiro256PlusPlus rng{};
        for (std::uint64_t& word : rng.state)
        {
            word = NextRng(hash);
        }
        return rng;
    }

    std::uint64_t Next() noexcept
    {
        auto& [s0, s1, s2, s3] = state;
        const std::uint64_t result = std::rotl(s0 + s3, kXoshiroRotA) + s0;
        const std::uint64_t shifted = s1 << kXoshiroShiftB;
        s2 ^= s0;
        s3 ^= s1;
        s1 ^= s2;
        s0 ^= s3;
        s2 ^= shifted;
        s3 = std::rotl(s3, kXoshiroRotC);
        return result;
    }
};

bool IsValidCustomEvent(std::string_view name) noexcept
{
    if (name.empty() || name.size() > kMaxCustomEventLen)
    {
        return false;
    }
    return std::ranges::all_of(name,
                               [](char ch)
                               {
                                   const bool lower = ch >= 'a' && ch <= 'z';
                                   const bool digit = ch >= '0' && ch <= '9';
                                   return lower || digit || ch == '_' || ch == '.' || ch == ':' ||
                                          ch == '-';
                               });
}

std::optional<std::string> EncodeScalar(lua_State* state, int index, std::size_t max_bytes)
{
    const int kind = lua_type(state, index);
    if (kind == LUA_TNIL || kind == LUA_TNONE)
    {
        return std::string("z:");
    }
    if (kind == LUA_TBOOLEAN)
    {
        return lua_toboolean(state, index) != 0 ? "b:1" : "b:0";
    }
    if (kind == LUA_TNUMBER)
    {
        const double num = lua_tonumber(state, index);
        if (!std::isfinite(num))
        {
            return std::nullopt;
        }
        return std::format("n:{:.17g}", num);
    }
    if (kind == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, index, &len);
        std::string encoded = "s:" + EscapeToken({data, len});
        return encoded.size() <= max_bytes ? std::optional(std::move(encoded)) : std::nullopt;
    }
    return std::nullopt;
}

bool AppendCustomTableEntry(lua_State* state, std::vector<std::pair<std::string, std::string>>& out,
                            std::size_t& bytes)
{
    if (out.size() >= kMaxCustomKeys || lua_type(state, -2) != LUA_TSTRING)
    {
        return false;
    }
    std::size_t key_len = 0;
    const char* key_ptr = lua_tolstring(state, -2, &key_len);
    std::string key = EscapeToken({key_ptr, key_len});
    const auto val = EncodeScalar(state, -1, kMaxCustomPayloadBytes);
    if (!val || key.size() + val->size() + 2U > kMaxCustomPayloadBytes - bytes)
    {
        return false;
    }
    bytes += key.size() + val->size() + 2U;
    out.emplace_back(std::move(key), *val);
    return true;
}

std::string EncodeCustomPayload(lua_State* state, int index)
{
    if (lua_type(state, index) != LUA_TTABLE)
    {
        if (auto scalar = EncodeScalar(state, index, kMaxCustomPayloadBytes))
        {
            return *scalar;
        }
        luaL_error(state, "custom event payload must be nil, bool, finite number, string or table");
    }
    std::vector<std::pair<std::string, std::string>> rows;
    std::size_t bytes = 2U;
    lua_pushnil(state);
    while (lua_next(state, index) != 0)
    {
        if (!AppendCustomTableEntry(state, rows, bytes))
        {
            lua_pop(state, 2);
            luaL_error(state, "custom event table payload must be flat scalars within limits");
        }
        lua_pop(state, 1);
    }
    std::ranges::sort(rows);
    std::string out = "t:";
    for (const auto& [k, v] : rows)
    {
        out.append(k);
        out.push_back('=');
        out.append(v);
        out.push_back('\n');
    }
    return out;
}

bool PushDecodedScalar(lua_State* state, std::string_view token)
{
    if (token.empty() || token == "z:")
    {
        lua_pushnil(state);
        return true;
    }
    if (token == "b:1" || token == "b:0")
    {
        lua_pushboolean(state, token.back() == '1' ? 1 : 0);
        return true;
    }
    if (token.starts_with("s:"))
    {
        const std::string text = UnescapeToken(token.substr(2));
        lua_pushlstring(state, text.data(), text.size());
        return true;
    }
    if (!token.starts_with("n:") || token.size() <= 2U)
    {
        return false;
    }
    const std::string buf(token.substr(2));
    char* end = nullptr;
    errno = 0;
    const double val = std::strtod(buf.c_str(), &end);
    if (errno != 0 || end != buf.c_str() + buf.size() || !std::isfinite(val))
    {
        return false;
    }
    lua_pushnumber(state, val);
    return true;
}

std::size_t FindUnescapedEquals(std::string_view line) noexcept
{
    std::size_t eq = 0U;
    while (eq < line.size() && line[eq] != '=')
    {
        eq += line[eq] == '\\' ? 2U : 1U;
    }
    return eq;
}

void DecodeCustomTableLine(lua_State* state, std::string_view line, std::size_t& count)
{
    const std::size_t eq = FindUnescapedEquals(line);
    if (eq >= line.size())
    {
        return;
    }
    const std::string key = UnescapeToken(line.substr(0, eq));
    lua_pushlstring(state, key.data(), key.size());
    if (!PushDecodedScalar(state, line.substr(eq + 1U)))
    {
        lua_pushnil(state);
    }
    lua_rawset(state, -kThirdArgIdx);
    ++count;
}

void DecodeCustomPayload(lua_State* state, std::string_view payload)
{
    if (!payload.starts_with("t:"))
    {
        if (!PushDecodedScalar(state, payload))
        {
            lua_pushlstring(state, payload.data(), payload.size());
        }
        return;
    }
    lua_newtable(state);
    std::string_view rest = payload.substr(2);
    std::size_t count = 0U;
    while (!rest.empty() && count < kMaxCustomKeys)
    {
        const std::string_view line = rest.substr(0, rest.find('\n'));
        rest.remove_prefix(std::min(line.size() + 1U, rest.size()));
        DecodeCustomTableLine(state, line, count);
    }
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

    void Stage(std::function<void()> commit)
    {
        constexpr std::size_t kMaxActions = 1024;
        if (m_staged.size() >= kMaxActions)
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
            m_failures = kMaxFailures;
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
        m_failures = std::min(kMaxFailures, m_failures + 1);
        if (m_actions && !m_id.empty())
        {
            const LogSeverity severity =
                m_failures >= kMaxFailures ? LogSeverity::Error : LogSeverity::Warn;
            m_actions->Log(severity,
                           std::format("pack={} failures={} status={} error={}", m_id, m_failures,
                                       m_failures >= kMaxFailures ? "disabled" : "rejected",
                                       message));
        }
    }

    template <class F>
    std::expected<void, std::string> Transaction(lua_CFunction function, void* context,
                                                 const OriginalFunc* original, F validate)
    {
        constexpr unsigned kDepthLimit = 8;
        if (m_depth >= kDepthLimit || m_failures >= kMaxFailures)
        {
            return std::unexpected(m_depth >= kDepthLimit ? "nested callback limit exceeded"
                                                          : "disabled after 3 failures");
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

    static int LuaApiHas(lua_State* state)
    {
        const auto& self = Self(state);
        const char* name = Text(state, kMinArgIdx);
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
        if (self.m_events.size() + self.m_filters.size() >= kMaxRegisteredFuncs)
        {
            luaL_error(state, "hook name limit reached");
        }
        const char* api = Text(state, kMinArgIdx);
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
        if (self.m_events.size() + self.m_filters.size() >= kMaxRegisteredFuncs)
        {
            luaL_error(state, "hook name limit reached");
        }
        const char* api = Text(state, kMinArgIdx);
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
        if (!self.m_in_load)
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
        if (existing == self.m_funcs.end() && self.m_funcs.size() >= kMaxRegisteredFuncs)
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
            return 0;
        }
        self.m_funcs.emplace(api, refs);
        return 0;
    }

    static int LuaModsToggle(lua_State* state)
    {
        auto& self = Self(state);
        const char* api = Text(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
        if (!self.m_in_load || self.m_toggles.size() >= kMaxRegisteredFuncs)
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
        return 0;
    }

    static int LuaModsCap(lua_State* state)
    {
        auto& self = Self(state);
        const char* name = Text(state, kMinArgIdx);
        const double raw = luaL_checknumber(state, kSecondArgIdx);
        if (!self.m_in_load || self.m_caps.size() >= kMaxRegisteredFuncs)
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

    static int LuaModsOpcode(lua_State* state)
    {
        auto& self = Self(state);
        const int op = Integer(state, kMinArgIdx);
        luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
        constexpr int kMaxOpcode = 256;
        if (!self.m_in_load || self.m_script_opcodes.size() >= kMaxRegisteredFuncs)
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
        return 0;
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
        if (self.m_domain_rngs.size() >= kMaxRegisteredFuncs)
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
            self.m_domain_rngs.size() >= kMaxRegisteredFuncs)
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
        if (!self.m_in_load)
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
            self.m_custom_events.size() >= kMaxRegisteredFuncs)
        {
            luaL_error(state, "custom event name limit reached");
        }
        auto& hooks = self.m_custom_events[std::string(event)];
        if (hooks.size() >= kMaxHooksPerApi)
        {
            luaL_error(state, "too many custom event listeners");
        }
        lua_pushvalue(state, kSecondArgIdx);
        const int ref = lua_ref(state, -1);
        lua_pop(state, 1);
        hooks.push_back(ref);
        return 0;
    }

    static int LuaModsEmit(lua_State* state)
    {
        auto& self = Self(state);
        const std::string_view event = Text(state, kMinArgIdx);
        if (!IsValidCustomEvent(event))
        {
            luaL_error(state, "invalid custom event name");
        }
        std::string payload = EncodeCustomPayload(state, kSecondArgIdx);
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
        const int id = Integer(state, kMinArgIdx, 0, kMaxSeId);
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

    static int LuaUiToast(lua_State* state)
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
        if (m_failures >= kMaxFailures || m_custom_depth >= kMaxCustomDepth)
        {
            return;
        }
        const auto it = m_custom_events.find(event);
        if (it == m_custom_events.end() || it->second.empty())
        {
            return;
        }
        ++m_custom_depth;
        for (const int ref : it->second)
        {
            if (m_failures >= kMaxFailures)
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
        if (!self.m_in_data_stage)
        {
            luaL_error(state, "data.override is only allowed during scripts/data.luau");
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
        if (len > kMaxTransfer || idx < 0 || idx >= kMaxExpandedRows)
        {
            luaL_error(state, "row index out of range");
        }
        if (spec != nullptr && spec->row_size > 0U && len != spec->row_size)
        {
            luaL_error(state, "row size %u does not match table size %u",
                       static_cast<unsigned>(len), static_cast<unsigned>(spec->row_size));
        }
        self.StageRowOverride(std::string(table), static_cast<std::uint16_t>(idx), ptr, len);
        return 0;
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

    void RegisterHostTables(lua_State* state) const
    {
        constexpr std::array kData{luaL_Reg{"has", LuaDataHas},
                                   luaL_Reg{"override", LuaDataOverride},
                                   luaL_Reg{nullptr, nullptr}};
        constexpr std::array kParty{luaL_Reg{"level_locked", LuaPartyLevelLocked},
                                    luaL_Reg{"set_level_locked", LuaPartySetLevelLocked},
                                    luaL_Reg{"restore", LuaPartyRestore},
                                    luaL_Reg{nullptr, nullptr}};
        constexpr std::array kInventory{luaL_Reg{"grant", LuaInventoryGrant},
                                        luaL_Reg{nullptr, nullptr}};
        constexpr std::array kGame{luaL_Reg{"message", LuaGameMessage}, luaL_Reg{"cue", LuaGameCue},
                                   luaL_Reg{"set_flag", LuaGameSetFlag},
                                   luaL_Reg{"victory", LuaGameVictory}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kInput{luaL_Reg{"rumble", LuaInputRumble}, luaL_Reg{nullptr, nullptr}};
        constexpr std::array kAudio{luaL_Reg{"play_se", LuaAudioPlaySe},
                                    luaL_Reg{nullptr, nullptr}};
        constexpr std::array kUi{luaL_Reg{"toast", LuaUiToast}, luaL_Reg{nullptr, nullptr}};
        RegisterGlobalTable(state, "data", kData.data());
        RegisterGlobalTable(state, "party", kParty.data());
        RegisterGlobalTable(state, "inventory", kInventory.data());
        RegisterGlobalTable(state, "game", kGame.data());
        RegisterGlobalTable(state, "input", kInput.data());
        RegisterGlobalTable(state, "audio", kAudio.data());
        RegisterGlobalTable(state, "ui", kUi.data());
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
        lua_pushinteger(thread, kApiVersion);
        lua_setfield(thread, -2, "revision");
        lua_pushcfunction(thread, LuaApiHas, "has");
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
            luaL_Reg{"on", LuaModsOn},     luaL_Reg{"filter", LuaModsFilter},
            luaL_Reg{"func", LuaModsFunc}, luaL_Reg{"toggle", LuaModsToggle},
            luaL_Reg{"cap", LuaModsCap},   luaL_Reg{"opcode", LuaModsOpcode},
            luaL_Reg{"rng", LuaModsRng},   luaL_Reg{"log", LuaModsLog},
            luaL_Reg{"emit", LuaModsEmit}, luaL_Reg{"on_custom", LuaModsOnCustom},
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
        std::map<std::pair<int, int>, int> counts;
        std::map<std::size_t, int> settings;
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
        constexpr std::size_t kTextLimit = 1024;
        std::size_t size = 0;
        const char* text = luaL_checklstring(state, index, &size);
        if (size > kTextLimit || std::string_view(text, size).contains('\0'))
        {
            luaL_error(state, "expected at most 1024 bytes without NUL");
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
        if (m_pending.writes.size() >= kMaxWrites)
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
            self.m_view.count > MOD_MAX_FIELDS || self.m_view.size > kMaxTransfer)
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
            if (count >= changes.size() || start + count >= kMaxWrites)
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
            std::array<std::uint8_t, kMaxTransfer> bytes{};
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
            const auto it = self.m_pending.counts.find(key);
            lua_pushinteger(state, it == self.m_pending.counts.end() ? current : it->second);
            return 1;
        }
        if (!self.HasCapability("inventory.write"))
        {
            luaL_error(state, "inventory change requires inventory.write");
        }
        constexpr int kStack = 99;
        constexpr int kKeyItems = 4;
        self.m_pending.counts[key] =
            Integer(state, kThirdArgIdx, 0, category == kKeyItems ? 1 : kStack);
        return 0;
    }

    static int LuaCommand(lua_State* state)
    {
        auto& self = Self(state);
        const char* action = Text(state, 1);
        const std::string_view name = action;
        const auto* cap =
            name == "encounter" || name == "swap_turns" ? "battle.write" : "party.write";
        if (name != "sfx" && !self.HasCapability(cap))
        {
            luaL_error(state, "%s requires %s", action, cap);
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
        constexpr int kMaxCoordinate = 1920;
        constexpr int kRgb = 0xffffff;
        auto& self = Self(state);
        const int x = Integer(state, 1, 0, kMaxCoordinate);
        const int y = Integer(state, 2, 0, kMaxCoordinate);
        const int w = Integer(state, kThirdArgIdx, 0, kMaxCoordinate);
        const int h = Integer(state, kFourth, 1, kMaxCoordinate);
        const auto color = static_cast<std::uint32_t>(Integer(state, kFifth, 0, kRgb));
        const auto* label = Text(state, kSixth);
        self.Stage(
            [&self, command = DrawCommand{x, y, w, h, color, label}]
            {
                if (self.m_actions)
                {
                    self.m_actions->Draw(command);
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

    static int LuaMemory(lua_State* state)
    {
        auto& self = Self(state);
        const auto address = CheckExactInt(state, 1, 0, UINT32_MAX);
        const auto size = static_cast<std::uint32_t>(Integer(state, 2, 1, kMaxTransfer));
        auto* ptr =
            address ? self.m_records->memory(static_cast<std::uint32_t>(*address), size) : nullptr;
        if (!ptr)
        {
            luaL_error(state, "outside permitted guest data");
        }
        if (lua_gettop(state) == 2)
        {
            std::array<char, kMaxTransfer> bytes{};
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
            self.m_pending.settings[index] = value;
        }
        const auto change = self.m_pending.settings.find(index);
        PushSetting(state, *it,
                    change == self.m_pending.settings.end() ? self.m_menu.get(index)
                                                            : change->second);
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
        if (!self.HasCapability("text.write") || (!self.m_in_load && !self.m_in_data_stage))
        {
            luaL_error(state, "text.patch requires text.write during load");
        }
        constexpr std::size_t kMaxScriptTextEntries = 8192U;
        if (!self.m_valid_text(key, value) || self.m_text.size() >= kMaxScriptTextEntries)
        {
            luaL_error(state, "invalid translation or catalog limit reached");
        }
        self.m_text[key] = value;
        return 0;
    }

    static int RegisterExtensions(lua_State* state)
    {
        auto& self = Self(state);
        lua_newtable(state);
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
        if (self.m_records)
        {
            constexpr std::array kFunctions{
                luaL_Reg{"read", LuaRead},           luaL_Reg{"patch", LuaPatch},
                luaL_Reg{"inventory", LuaInventory}, luaL_Reg{"command", LuaCommand},
                luaL_Reg{"draw", LuaDraw},           luaL_Reg{nullptr, nullptr}};
            luaL_register(state, nullptr, kFunctions.data());
            if (self.HasCapability(kInternalsCapability) &&
                std::ranges::contains(self.m_internals, "memory"))
            {
                lua_pushcfunction(state, LuaMemory, "memory");
                lua_setfield(state, -2, "memory");
                lua_pushcfunction(state, LuaSymbol, "symbol");
                lua_setfield(state, -2, "symbol");
            }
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
            if (file == "control.luau" || file == "data.luau" || !file.ends_with(kSuffix))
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
        auto result = CompileAndRun("bof3", kApiLibrary);
        m_in_load = false;
        return result;
    }

    const ModRecords* m_records = nullptr;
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
    std::uint64_t m_rng_state = 1U;
    std::uint64_t m_rng_base_seed = 1U;
    std::map<std::string, Xoshiro256PlusPlus, std::less<>> m_domain_rngs;
    std::map<std::string, std::vector<int>, std::less<>> m_custom_events;
    CustomEventCallback m_custom_callback;
    unsigned m_custom_depth = 0U;
    bool m_internals_consent = false;
    bool m_in_data_stage = false;
    std::size_t m_heap_used = 0;
    std::uint32_t m_interrupts_left = 0;
    int m_failures = 0;
    int m_storage_ref = LUA_NOREF;
    int m_settings_ref = LUA_NOREF;
    int m_original_ref = LUA_NOREF;
    const OriginalFunc* m_active_original = nullptr;
    std::vector<std::string> m_capabilities;
    std::vector<std::string> m_internals;
    std::vector<std::pair<std::string, SettingValue>> m_settings;
    std::map<std::string, SpecCopy, std::less<>> m_specs;
    std::map<std::string, std::vector<int>, std::less<>> m_events;
    std::map<std::string, std::vector<int>, std::less<>> m_filters;
    std::map<std::string, FuncRefs, std::less<>> m_funcs;
    std::map<std::string, bool, std::less<>> m_toggles;
    std::map<std::string, std::int64_t, std::less<>> m_caps;
    std::map<int, std::vector<int>> m_script_opcodes;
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
    m_impl->m_in_load = true;
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_in_load = false;
    return result;
}

std::expected<void, std::string> Vm::LoadPack(const std::string& id, std::string_view data,
                                              std::string_view control)
{
    if (!data.empty())
    {
        m_impl->m_defer = !control.empty();
        auto loaded = LoadData(id + "/data.luau", data);
        m_impl->m_defer = false;
        if (!loaded)
        {
            return loaded;
        }
    }
    if (!control.empty())
    {
        return Load(id + "/control.luau", control);
    }
    return {};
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
    const std::span<const int> refs(it->second);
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
    const std::span<const int> refs(it->second);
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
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
    if (m_impl->m_failures >= kMaxFailures)
    {
        return std::unexpected(std::format("disabled after {} failures", kMaxFailures));
    }
    const auto it = m_impl->m_script_opcodes.find(op);
    if (it == m_impl->m_script_opcodes.end() || it->second.empty())
    {
        return false;
    }
    const std::array<std::int64_t, 2> args{op, static_cast<std::int64_t>(ctx_addr)};
    for (const int ref : it->second)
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

bool AppendStorageEntry(lua_State* thread, std::size_t max_entries, std::size_t& remaining,
                        std::vector<std::pair<std::string, std::string>>& entries)
{
    if (lua_type(thread, -2) != LUA_TSTRING)
    {
        return true;
    }
    const int key_len = lua_objlen(thread, -2);
    const int val_len = lua_objlen(thread, -1);
    if (key_len < 0 || val_len < 0)
    {
        return false;
    }
    const auto size = static_cast<std::size_t>(key_len) + static_cast<std::size_t>(val_len);
    if (entries.size() >= max_entries || size > remaining)
    {
        return false;
    }
    remaining -= size;
    if (auto encoded = EncodeStorageValue(thread); encoded)
    {
        std::size_t len = 0;
        const char* key = lua_tolstring(thread, -2, &len);
        entries.emplace_back(std::string(key, len), std::move(*encoded));
    }
    return true;
}
}

std::string Vm::SerializeStorage() const
{
    constexpr std::size_t kMaxEntries = 16384;
    constexpr std::size_t kMaxStorage = 2UZ * 1024 * 1024;
    std::size_t remaining = kMaxStorage;
    lua_getref(m_impl->m_thread, m_impl->m_storage_ref);
    std::vector<std::pair<std::string, std::string>> entries;
    lua_pushnil(m_impl->m_thread);
    while (lua_next(m_impl->m_thread, -2) != 0)
    {
        if (!AppendStorageEntry(m_impl->m_thread, kMaxEntries, remaining, entries))
        {
            lua_pop(m_impl->m_thread, kThirdArgIdx);
            return {};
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
struct StorageLine
{
    std::string key;
    std::variant<bool, double, std::string> value;
};

bool ParseStorageLine(std::string_view line, StorageLine& out)
{
    std::size_t eq = 0;
    while (eq < line.size() && line[eq] != '=')
    {
        eq += line[eq] == '\\' ? 2U : 1U;
    }
    if (eq >= line.size())
    {
        return false;
    }
    out.key = UnescapeToken(line.substr(0, eq));
    const auto typed = line.substr(eq + 1);
    if (typed == "b:1" || typed == "b:0")
    {
        out.value = typed.back() == '1';
        return true;
    }
    if (typed.starts_with("s:"))
    {
        out.value = UnescapeToken(typed.substr(2));
        return true;
    }
    if (!typed.starts_with("n:"))
    {
        return false;
    }
    const auto number = typed.substr(2);
    if (number.empty())
    {
        return false;
    }
    const std::string buf(number);
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(buf.c_str(), &end);
    out.value = value;
    return errno == 0 && end == buf.c_str() + buf.size() && std::isfinite(value);
}

void PushStorageValue(lua_State* state, const std::variant<bool, double, std::string>& value)
{
    if (const auto* str = std::get_if<std::string>(&value))
    {
        lua_pushlstring(state, str->data(), str->size());
    }
    else if (const auto* num = std::get_if<double>(&value))
    {
        lua_pushnumber(state, *num);
    }
    else
    {
        lua_pushboolean(state, std::get<bool>(value));
    }
}

bool ParseStorageBlob(std::string_view encoded, std::vector<StorageLine>& entries)
{
    constexpr std::size_t kMaxEntries = 16384;
    constexpr std::size_t kMaxStorage = 2UZ * 1024 * 1024;
    if (encoded.size() > kMaxStorage)
    {
        return false;
    }
    while (!encoded.empty())
    {
        const auto line = encoded.substr(0, encoded.find('\n'));
        if (!line.empty() &&
            (entries.size() >= kMaxEntries || !ParseStorageLine(line, entries.emplace_back())))
        {
            return false;
        }
        encoded.remove_prefix(std::min(line.size() + 1, encoded.size()));
    }
    return true;
}
}

bool Vm::RestoreStorage(std::string_view encoded)
{
    std::vector<StorageLine> entries;
    if (!ParseStorageBlob(encoded, entries))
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

bool Vm::Disabled() const
{
    return m_impl->m_failures >= kMaxFailures;
}

int Vm::Failures() const
{
    return m_impl->m_failures;
}

}
