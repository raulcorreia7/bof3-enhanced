#include "engine/modding/script/vm_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <lua.h>
#include <lualib.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{
namespace
{
constexpr unsigned kMaxPrototypeDepth = 16U;
constexpr double kMaxExactPrototypeInt = 9007199254740992.0;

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
        const double num = lua_tonumber(state, idx);
        if (!std::isfinite(num) || std::trunc(num) != num || num < -kMaxExactPrototypeInt ||
            num > kMaxExactPrototypeInt)
        {
            luaL_error(state, "numeric prototype id must be an exact integer");
        }
        return std::to_string(static_cast<std::int64_t>(num));
    }
    luaL_error(state, "prototype id must be a string or integer");
}

bool TryParseNonNegativeInt(std::string_view text, int& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    std::int64_t value = 0;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        value = (value * 10) + (ch - '0');
        if (value > INT32_MAX)
        {
            return false;
        }
    }
    out = static_cast<int>(value);
    return true;
}

bool IsBaseGameRow(const VmImpl& self, std::string_view domain, std::string_view key) noexcept
{
    if (self.m_records == nullptr || self.m_records->view == nullptr)
    {
        return false;
    }
    int row_index = 0;
    if (!TryParseNonNegativeInt(key, row_index))
    {
        return false;
    }
    const std::string name(domain);
    ModRecord view{};
    return self.m_records->view(name.c_str(), row_index, &view) != 0;
}

void PushPrototypeTable(lua_State* state, const PrototypeTable& fields);

void PushPrototypeValue(lua_State* state, const PrototypeValue& value)
{
    std::visit(
        [state](const auto& item)
        {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, std::monostate>)
            {
                lua_pushnil(state);
            }
            else if constexpr (std::is_same_v<T, bool>)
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
            else if constexpr (std::is_same_v<T, std::string>)
            {
                lua_pushlstring(state, item.data(), item.size());
            }
            else if constexpr (std::is_same_v<T, PrototypeBox<PrototypeArray>>)
            {
                const auto& arr = item.Get();
                lua_createtable(state, static_cast<int>(arr.size()), 0);
                for (std::size_t i = 0U; i < arr.size(); ++i)
                {
                    PushPrototypeValue(state, arr[i]);
                    lua_rawseti(state, -2, static_cast<int>(i + 1U));
                }
            }
            else if constexpr (std::is_same_v<T, PrototypeBox<PrototypeTable>>)
            {
                PushPrototypeTable(state, item.Get());
            }
        },
        value.data);
}

void PushPrototypeTable(lua_State* state, const PrototypeTable& fields)
{
    lua_createtable(state, 0, static_cast<int>(fields.size()));
    for (const auto& [field, value] : fields)
    {
        PushPrototypeValue(state, value);
        lua_setfield(state, -2, field.c_str());
    }
}

PrototypeValue ReadLuaPrototypeValue(lua_State* state, int idx, const char* key_hint,
                                     unsigned depth);

PrototypeTable ReadLuaPrototypeTable(lua_State* state, int table_idx, bool skip_entry_meta,
                                     unsigned depth)
{
    if (depth >= kMaxPrototypeDepth)
    {
        luaL_error(state, "prototype nesting depth limit exceeded");
    }
    const int abs_idx = table_idx < 0 ? lua_gettop(state) + table_idx + 1 : table_idx;
    PrototypeTable target;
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
            target[std::string(key)] = ReadLuaPrototypeValue(state, -1, key_ptr, depth + 1U);
        }
        lua_pop(state, 1);
    }
    return target;
}

bool IsSequentialLuaArray(lua_State* state, int abs_idx, std::size_t& out_len)
{
    std::size_t count = 0U;
    std::size_t max_index = 0U;
    bool all_positive_ints = true;
    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0)
    {
        if (lua_type(state, -2) != LUA_TNUMBER)
        {
            all_positive_ints = false;
            lua_pop(state, 2);
            break;
        }
        const double num = lua_tonumber(state, -2);
        if (!std::isfinite(num) || std::trunc(num) != num || num < 1.0 ||
            num > kMaxExactPrototypeInt)
        {
            all_positive_ints = false;
            lua_pop(state, 2);
            break;
        }
        const auto idx_val = static_cast<std::size_t>(num);
        max_index = std::max(max_index, idx_val);
        ++count;
        lua_pop(state, 1);
    }
    if (all_positive_ints && count > 0U && max_index == count)
    {
        out_len = count;
        return true;
    }
    return false;
}

PrototypeValue ReadLuaPrototypeValue(lua_State* state, int idx, const char* key_hint,
                                     unsigned depth)
{
    if (depth >= kMaxPrototypeDepth)
    {
        luaL_error(state, "prototype nesting depth limit exceeded");
    }
    const int abs_idx = idx < 0 ? lua_gettop(state) + idx + 1 : idx;
    const int vtype = lua_type(state, abs_idx);
    if (vtype == LUA_TBOOLEAN)
    {
        return PrototypeValue(lua_toboolean(state, abs_idx) != 0);
    }
    if (vtype == LUA_TNUMBER)
    {
        const double num = lua_tonumber(state, abs_idx);
        if (!std::isfinite(num))
        {
            luaL_error(state, "prototype field '%s' must be a finite number", key_hint);
        }
        if (std::trunc(num) == num && num >= -kMaxExactPrototypeInt && num <= kMaxExactPrototypeInt)
        {
            return PrototypeValue(static_cast<std::int64_t>(num));
        }
        return PrototypeValue(num);
    }
    if (vtype == LUA_TSTRING)
    {
        std::size_t val_len = 0;
        const char* val_ptr = lua_tolstring(state, abs_idx, &val_len);
        return PrototypeValue(std::string(val_ptr, val_len));
    }
    if (vtype == LUA_TTABLE)
    {
        std::size_t array_len = 0U;
        if (IsSequentialLuaArray(state, abs_idx, array_len))
        {
            PrototypeArray arr;
            arr.reserve(array_len);
            for (std::size_t i = 1U; i <= array_len; ++i)
            {
                lua_rawgeti(state, abs_idx, static_cast<int>(i));
                arr.push_back(ReadLuaPrototypeValue(state, -1, key_hint, depth + 1U));
                lua_pop(state, 1);
            }
            return PrototypeValue(std::move(arr));
        }
        return PrototypeValue(ReadLuaPrototypeTable(state, abs_idx, false, depth + 1U));
    }
    luaL_error(state, "prototype field '%s' must be a boolean, number, string, or table", key_hint);
}

void EnsurePrototypeWritable(const VmImpl& self, lua_State* state)
{
    if (!self.CanMutatePrototypes())
    {
        luaL_error(state, "data.raw is read-only during %s stage", self.m_stage.c_str());
    }
}

int PushPrototypeEntry(lua_State* state, const char* domain, int key_idx)
{
    const auto& self = VmImpl::Self(state);
    const std::string key = PrototypeIDKey(state, key_idx);
    const PrototypeTable* entry = self.ActiveDataStage().graph.Get(domain, key);
    if (entry == nullptr)
    {
        lua_pushnil(state);
        return 1;
    }
    PushPrototypeTable(state, *entry);
    return 1;
}

int WriteOrRemovePrototypeEntry(lua_State* state, const char* domain, int key_idx, int val_idx)
{
    auto& self = VmImpl::Self(state);
    EnsurePrototypeWritable(self, state);
    if (domain[0] == '\0')
    {
        luaL_error(state, "prototype domain cannot be empty");
    }
    bool has_error = false;
    {
        const std::string key = PrototypeIDKey(state, key_idx);
        if (lua_isnil(state, val_idx))
        {
            const bool is_base = IsBaseGameRow(self, domain, key);
            (void)self.ActiveDataStage().graph.Remove(domain, key, is_base);
            return 0;
        }
        luaL_checktype(state, val_idx, LUA_TTABLE);
        const PrototypeTable fields = ReadLuaPrototypeTable(state, val_idx, false, 0U);
        if (auto res = self.ActiveDataStage().graph.Upsert(domain, key, fields); !res)
        {
            lua_pushlstring(state, res.error().data(), res.error().size());
            has_error = true;
        }
    }
    if (has_error)
    {
        lua_error(state);
    }
    return 0;
}

} // namespace

int VmImpl::LuaDataStage(lua_State* state)
{
    const auto& self = Self(state);
    lua_pushlstring(state, self.m_stage.data(), self.m_stage.size());
    return 1;
}

int VmImpl::LuaProtoGet(lua_State* state)
{
    return PushPrototypeEntry(state, Text(state, kMinArgIdx), kSecondArgIdx);
}

int VmImpl::LuaProtoSet(lua_State* state)
{
    return WriteOrRemovePrototypeEntry(state, Text(state, kMinArgIdx), kSecondArgIdx, kThirdArgIdx);
}

int VmImpl::LuaProtoPatch(lua_State* state)
{
    auto& self = Self(state);
    EnsurePrototypeWritable(self, state);
    const char* domain = Text(state, kMinArgIdx);
    luaL_checktype(state, kThirdArgIdx, LUA_TTABLE);
    bool has_error = false;
    bool patched = false;
    {
        const std::string key = PrototypeIDKey(state, kSecondArgIdx);
        const bool allow_create =
            (lua_gettop(state) >= kFourth && lua_toboolean(state, kFourth) != 0) ||
            IsBaseGameRow(self, domain, key);
        const PrototypeTable delta = ReadLuaPrototypeTable(state, kThirdArgIdx, false, 0U);
        auto res = self.ActiveDataStage().graph.Patch(domain, key, delta, allow_create);
        if (!res)
        {
            lua_pushlstring(state, res.error().data(), res.error().size());
            has_error = true;
        }
        else
        {
            patched = *res;
        }
    }
    if (has_error)
    {
        lua_error(state);
    }
    lua_pushboolean(state, patched ? 1 : 0);
    return 1;
}

int VmImpl::LuaProtoRemove(lua_State* state)
{
    auto& self = Self(state);
    EnsurePrototypeWritable(self, state);
    const char* domain = Text(state, kMinArgIdx);
    const std::string key = PrototypeIDKey(state, kSecondArgIdx);
    const bool is_base = IsBaseGameRow(self, domain, key);
    const bool removed = self.ActiveDataStage().graph.Remove(domain, key, is_base);
    lua_pushboolean(state, removed ? 1 : 0);
    return 1;
}

int VmImpl::LuaProtoRestore(lua_State* state)
{
    auto& self = Self(state);
    EnsurePrototypeWritable(self, state);
    const char* domain = Text(state, kMinArgIdx);
    const std::string key = PrototypeIDKey(state, kSecondArgIdx);
    const bool restored = self.ActiveDataStage().graph.Restore(domain, key);
    lua_pushboolean(state, restored ? 1 : 0);
    return 1;
}

int VmImpl::LuaProtoIds(lua_State* state)
{
    const auto& self = Self(state);
    const char* domain = Text(state, kMinArgIdx);
    const auto ids = self.ActiveDataStage().graph.Ids(domain);
    lua_createtable(state, static_cast<int>(ids.size()), 0);
    for (std::size_t i = 0U; i < ids.size(); ++i)
    {
        lua_pushlstring(state, ids[i].data(), ids[i].size());
        lua_rawseti(state, -2, static_cast<int>(i + 1U));
    }
    return 1;
}

int VmImpl::LuaProtoCategories(lua_State* state)
{
    const auto& self = Self(state);
    const auto cats = self.ActiveDataStage().graph.Categories();
    lua_createtable(state, static_cast<int>(cats.size()), 0);
    for (std::size_t i = 0U; i < cats.size(); ++i)
    {
        lua_pushlstring(state, cats[i].data(), cats[i].size());
        lua_rawseti(state, -2, static_cast<int>(i + 1U));
    }
    return 1;
}

int VmImpl::LuaProtoCount(lua_State* state)
{
    const auto& self = Self(state);
    const std::string_view domain =
        lua_isnoneornil(state, kMinArgIdx) ? std::string_view{} : std::string_view(Text(state, 1));
    const std::size_t count = self.ActiveDataStage().graph.Count(domain);
    lua_pushnumber(state, static_cast<double>(count));
    return 1;
}

int VmImpl::LuaProtoGeneration(lua_State* state)
{
    const auto& self = Self(state);
    lua_pushnumber(state, static_cast<double>(self.ActiveDataStage().graph.Generation()));
    return 1;
}

int VmImpl::LuaProtoOnChange(lua_State* state)
{
    auto& self = Self(state);
    luaL_checktype(state, kMinArgIdx, LUA_TFUNCTION);
    if (self.m_proto_change_listeners.size() >= self.m_limits.max_hooks_per_api)
    {
        luaL_error(state, "too many data.on_change listeners");
    }
    lua_pushvalue(state, kMinArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    const int handle = self.RecordHookHandle(HookHandleKind::PrototypeChange, {}, -1, ref);
    self.m_proto_change_listeners.emplace_back(handle, ref);
    self.ResubscribePrototypeGraph();
    lua_pushinteger(state, handle);
    return 1;
}

int VmImpl::LuaProtoIsTombstoned(lua_State* state)
{
    const auto& self = Self(state);
    const char* domain = Text(state, kMinArgIdx);
    const std::string key = PrototypeIDKey(state, kSecondArgIdx);
    lua_pushboolean(state, self.ActiveDataStage().graph.IsTombstoned(domain, key) ? 1 : 0);
    return 1;
}

int VmImpl::LuaDataPatch(lua_State* state)
{
    return LuaProtoPatch(state);
}

int VmImpl::LuaDataRemove(lua_State* state)
{
    return LuaProtoRemove(state);
}

int VmImpl::LuaDataRestore(lua_State* state)
{
    return LuaProtoRestore(state);
}

int VmImpl::LuaDataGet(lua_State* state)
{
    return LuaProtoGet(state);
}

int VmImpl::LuaDataIds(lua_State* state)
{
    return LuaProtoIds(state);
}

int VmImpl::LuaDataCategories(lua_State* state)
{
    return LuaProtoCategories(state);
}

int VmImpl::LuaDataCount(lua_State* state)
{
    return LuaProtoCount(state);
}

int VmImpl::LuaDataGeneration(lua_State* state)
{
    return LuaProtoGeneration(state);
}

int VmImpl::LuaDataOnChange(lua_State* state)
{
    return LuaProtoOnChange(state);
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
    bool has_error = false;
    {
        std::vector<PrototypeEntrySpec> specs;
        specs.reserve(static_cast<std::size_t>(count));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(state, list_idx, i);
            if (!lua_istable(state, -1))
            {
                lua_pushfstring(state, "data.extend entry %d must be a table", i);
                has_error = true;
                break;
            }
            const int entry_idx = lua_gettop(state);
            lua_getfield(state, entry_idx, "type");
            if (lua_type(state, -1) != LUA_TSTRING)
            {
                lua_pushfstring(state, "data.extend entry %d requires a string type", i);
                has_error = true;
                break;
            }
            std::size_t dom_len = 0;
            const char* dom_ptr = lua_tolstring(state, -1, &dom_len);
            if (dom_len == 0)
            {
                lua_pushfstring(state, "data.extend entry %d type cannot be empty", i);
                has_error = true;
                break;
            }
            std::string domain(dom_ptr, dom_len);
            lua_pop(state, 1);

            lua_getfield(state, entry_idx, "id");
            std::string key = PrototypeIDKey(state, -1);
            lua_pop(state, 1);

            PrototypeTable fields = ReadLuaPrototypeTable(state, entry_idx, true, 0U);
            specs.push_back(PrototypeEntrySpec{
                .category = std::move(domain),
                .id = std::move(key),
                .fields = std::move(fields),
            });
            lua_pop(state, 1);
        }
        if (!has_error)
        {
            if (auto res = self.ActiveDataStage().graph.Extend(specs); !res)
            {
                lua_pushlstring(state, res.error().data(), res.error().size());
                has_error = true;
            }
        }
    }
    if (has_error)
    {
        lua_error(state);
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
    return WriteOrRemovePrototypeEntry(state, lua_tostring(state, lua_upvalueindex(1)),
                                       kSecondArgIdx, kThirdArgIdx);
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

namespace
{
void DeepCopyImpl(lua_State* state, int val_idx, int seen_idx)
{
    const int abs_idx = val_idx < 0 ? lua_gettop(state) + val_idx + 1 : val_idx;
    if (lua_type(state, abs_idx) != LUA_TTABLE)
    {
        lua_pushvalue(state, abs_idx);
        return;
    }
    lua_pushvalue(state, abs_idx);
    lua_rawget(state, seen_idx);
    if (!lua_isnil(state, -1))
    {
        return;
    }
    lua_pop(state, 1);

    lua_newtable(state);
    const int copy_idx = lua_gettop(state);
    lua_pushvalue(state, abs_idx);
    lua_pushvalue(state, copy_idx);
    lua_rawset(state, seen_idx);

    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0)
    {
        const int v_idx = lua_gettop(state);
        const int k_idx = v_idx - 1;
        DeepCopyImpl(state, k_idx, seen_idx);
        DeepCopyImpl(state, v_idx, seen_idx);
        lua_rawset(state, copy_idx);
        lua_pop(state, 1);
    }
}

int LuaRulesAdd(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string pipeline = VmImpl::Text(state, kMinArgIdx);
    const std::string rule_id = VmImpl::Text(state, kSecondArgIdx);
    const std::string_view stage_str = VmImpl::Text(state, kThirdArgIdx);
    const auto parsed_stage = ParseRuleStage(stage_str);
    if (!parsed_stage)
    {
        luaL_error(state, "rules.add stage must be 'before', 'resolve', or 'after'");
    }
    const int priority = VmImpl::Integer(state, VmImpl::kFourth);
    luaL_checktype(state, VmImpl::kFifth, LUA_TFUNCTION);

    if (self.m_rule_refs.size() >= self.m_limits.max_registered_funcs &&
        !self.m_rule_refs.contains({pipeline, rule_id}))
    {
        luaL_error(state, "too many rules registered");
    }

    lua_pushvalue(state, VmImpl::kFifth);
    const int fn_ref = lua_ref(state, -1);
    lua_pop(state, 1);

    auto executor = [&self, fn_ref](double value,
                                    bool cancelled) -> std::expected<RuleResult, std::string>
    {
        if (self.IsDisabled())
        {
            return std::unexpected("vm disabled");
        }
        struct RuleCallCtx
        {
            int ref;
            double value;
            bool cancelled;
            RuleResult out;
            std::string error;
        } ctx{fn_ref, value, cancelled, RuleResult{.value = value, .cancelled = cancelled}, {}};

        const auto run = self.Transaction(
            [](lua_State* lstate)
            {
                auto& c = *static_cast<RuleCallCtx*>(lua_touserdata(lstate, 1));
                lua_getref(lstate, c.ref);
                lua_pushnumber(lstate, c.value);
                lua_pushboolean(lstate, c.cancelled ? 1 : 0);
                lua_call(lstate, 2, 2);
                const int r1_type = lua_type(lstate, -2);
                const int r2_type = lua_type(lstate, -1);
                if (r1_type == LUA_TNUMBER)
                {
                    const double next_val = lua_tonumber(lstate, -2);
                    if (!std::isfinite(next_val))
                    {
                        luaL_error(lstate, "rule callback returned non-finite number");
                    }
                    c.out.value = next_val;
                }
                else if (r1_type != LUA_TNIL)
                {
                    luaL_error(lstate, "rule callback first return must be a number or nil");
                }
                if (r2_type == LUA_TBOOLEAN)
                {
                    c.out.cancelled = lua_toboolean(lstate, -1) != 0;
                }
                else if (r2_type != LUA_TNIL)
                {
                    luaL_error(lstate, "rule callback second return must be a boolean or nil");
                }
                return 0;
            },
            &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
        if (!run)
        {
            return std::unexpected(run.error());
        }
        return ctx.out;
    };

    const auto added = self.ActiveRules().Add(pipeline, self.OwnerId(), rule_id, *parsed_stage,
                                              priority, executor);
    if (!added)
    {
        lua_unref(state, fn_ref);
        luaL_error(state, "%s", added.error().c_str());
    }
    const auto key = std::pair{pipeline, rule_id};
    if (const auto prev = self.m_rule_refs.find(key); prev != self.m_rule_refs.end())
    {
        lua_unref(state, prev->second);
        prev->second = fn_ref;
    }
    else
    {
        self.m_rule_refs.emplace(key, fn_ref);
    }
    return 0;
}

int LuaRulesRemove(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string pipeline = VmImpl::Text(state, kMinArgIdx);
    const std::string rule_id = VmImpl::Text(state, kSecondArgIdx);
    const bool removed = self.ActiveRules().Remove(pipeline, self.OwnerId(), rule_id);
    if (const auto it = self.m_rule_refs.find({pipeline, rule_id}); it != self.m_rule_refs.end())
    {
        lua_unref(state, it->second);
        self.m_rule_refs.erase(it);
    }
    lua_pushboolean(state, removed ? 1 : 0);
    return 1;
}

int LuaRulesExecute(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string_view pipeline = VmImpl::Text(state, kMinArgIdx);
    const double initial_value = luaL_checknumber(state, kSecondArgIdx);
    if (!std::isfinite(initial_value))
    {
        luaL_error(state, "rules.execute value must be a finite number");
    }
    std::string_view tag{};
    if (!lua_isnoneornil(state, kThirdArgIdx))
    {
        tag = VmImpl::Text(state, kThirdArgIdx);
    }
    std::map<std::string, double, std::less<>> params;
    if (!lua_isnoneornil(state, VmImpl::kFourth))
    {
        luaL_checktype(state, VmImpl::kFourth, LUA_TTABLE);
        lua_pushnil(state);
        while (lua_next(state, VmImpl::kFourth) != 0)
        {
            if (lua_type(state, -2) != LUA_TSTRING || lua_type(state, -1) != LUA_TNUMBER)
            {
                luaL_error(state, "rules.execute params must map string keys to numbers");
            }
            const double num = lua_tonumber(state, -1);
            if (!std::isfinite(num))
            {
                luaL_error(state, "rules.execute param values must be finite numbers");
            }
            std::size_t klen = 0U;
            const char* kptr = lua_tolstring(state, -2, &klen);
            params.emplace(std::string(kptr, klen), num);
            lua_pop(state, 1);
        }
    }
    const auto res = self.ActiveRules().Execute(pipeline, initial_value, tag, params);
    if (!res)
    {
        luaL_error(state, "%s", res.error().c_str());
    }
    lua_pushnumber(state, res->value);
    lua_pushboolean(state, res->cancelled ? 1 : 0);
    return 2;
}

int LuaRulesList(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    if (lua_isnoneornil(state, kMinArgIdx))
    {
        const auto pipelines = self.ActiveRules().ListPipelines();
        lua_createtable(state, static_cast<int>(pipelines.size()), 0);
        for (std::size_t i = 0U; i < pipelines.size(); ++i)
        {
            lua_pushlstring(state, pipelines[i].data(), pipelines[i].size());
            lua_rawseti(state, -2, static_cast<int>(i + 1U));
        }
        return 1;
    }
    const std::string_view pipeline = VmImpl::Text(state, kMinArgIdx);
    const auto list = self.ActiveRules().ListRules(pipeline);
    lua_createtable(state, static_cast<int>(list.size()), 0);
    for (std::size_t i = 0U; i < list.size(); ++i)
    {
        lua_createtable(state, 0, 4);
        lua_pushlstring(state, list[i].rule_id.data(), list[i].rule_id.size());
        lua_setfield(state, -2, "id");
        const std::string_view sname = RuleStageName(list[i].stage);
        lua_pushlstring(state, sname.data(), sname.size());
        lua_setfield(state, -2, "stage");
        lua_pushinteger(state, list[i].priority);
        lua_setfield(state, -2, "priority");
        lua_pushlstring(state, list[i].owner.data(), list[i].owner.size());
        lua_setfield(state, -2, "owner");
        lua_rawseti(state, -2, static_cast<int>(i + 1U));
    }
    return 1;
}

int LuaRulesParam(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view name = VmImpl::Text(state, kMinArgIdx);
    const auto value = self.ActiveRules().ActiveParam(name);
    if (!value)
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushnumber(state, *value);
    return 1;
}

int LuaRulesTag(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const auto tag = self.ActiveRules().ActiveTag();
    if (!tag)
    {
        lua_pushnil(state);
        return 1;
    }
    lua_pushlstring(state, tag->data(), tag->size());
    return 1;
}

int LuaRemoteAddInterface(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string name = VmImpl::Text(state, kMinArgIdx);
    if (name.empty())
    {
        luaL_error(state, "remote interface name cannot be empty");
    }
    luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);

    std::map<std::string, int, std::less<>> methods;
    std::vector<std::string> method_names;
    lua_pushnil(state);
    while (lua_next(state, kSecondArgIdx) != 0)
    {
        if (lua_type(state, -2) != LUA_TSTRING || lua_type(state, -1) != LUA_TFUNCTION)
        {
            for (const auto& [_, ref] : methods)
            {
                lua_unref(state, ref);
            }
            luaL_error(state, "remote interface methods must map string names to functions");
        }
        std::size_t klen = 0U;
        const char* kptr = lua_tolstring(state, -2, &klen);
        if (klen == 0U)
        {
            for (const auto& [_, ref] : methods)
            {
                lua_unref(state, ref);
            }
            luaL_error(state, "remote interface method name cannot be empty");
        }
        const int ref = lua_ref(state, -1);
        std::string mname(kptr, klen);
        method_names.push_back(mname);
        methods.emplace(std::move(mname), ref);
        lua_pop(state, 1);
    }
    std::ranges::sort(method_names);

    if (self.m_remote_register)
    {
        const auto reg = self.m_remote_register(self.OwnerId(), name, method_names);
        if (!reg)
        {
            for (const auto& [_, ref] : methods)
            {
                lua_unref(state, ref);
            }
            luaL_error(state, "%s", reg.error().c_str());
        }
    }

    if (const auto prev = self.m_remote_interfaces.find(name);
        prev != self.m_remote_interfaces.end())
    {
        for (const auto& [_, ref] : prev->second)
        {
            lua_unref(state, ref);
        }
        prev->second = std::move(methods);
    }
    else
    {
        self.m_remote_interfaces.emplace(name, std::move(methods));
    }
    return 0;
}

int LuaRemoteRemoveInterface(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string name = VmImpl::Text(state, kMinArgIdx);
    bool removed = false;
    if (self.m_remote_remove)
    {
        removed = self.m_remote_remove(self.OwnerId(), name);
    }
    if (const auto it = self.m_remote_interfaces.find(name); it != self.m_remote_interfaces.end())
    {
        for (const auto& [_, ref] : it->second)
        {
            lua_unref(state, ref);
        }
        self.m_remote_interfaces.erase(it);
        removed = true;
    }
    lua_pushboolean(state, removed ? 1 : 0);
    return 1;
}

int LuaRemoteCall(lua_State* state)
{
    constexpr unsigned kMaxRemoteDepth = 16U;
    auto& self = VmImpl::Self(state);
    if (self.m_remote_depth >= kMaxRemoteDepth)
    {
        luaL_error(state, "remote.call recursion depth limit exceeded");
    }
    const std::string_view iface = VmImpl::Text(state, kMinArgIdx);
    const std::string_view fn_name = VmImpl::Text(state, kSecondArgIdx);
    const int top = lua_gettop(state);
    const int argc = std::max(0, top - kSecondArgIdx);

    lua_createtable(state, argc, 1);
    lua_pushinteger(state, argc);
    lua_setfield(state, -2, "n");
    for (int i = 1; i <= argc; ++i)
    {
        lua_pushvalue(state, kSecondArgIdx + i);
        lua_rawseti(state, -2, i);
    }
    std::string encoded;
    if (!EncodeValue(state, lua_gettop(state), encoded, self.m_limits.max_custom_payload_bytes))
    {
        lua_pop(state, 1);
        luaL_error(state, "remote.call arguments could not be serialized");
    }
    lua_pop(state, 1);

    ++self.m_remote_depth;
    std::expected<std::string, std::string> result;
    if (self.m_remote_call)
    {
        result = self.m_remote_call(iface, fn_name, encoded);
    }
    else
    {
        const auto it = self.m_remote_interfaces.find(iface);
        if (it == self.m_remote_interfaces.end())
        {
            --self.m_remote_depth;
            luaL_error(state, "remote interface '%s' not found", std::string(iface).c_str());
        }
        const auto fn_it = it->second.find(fn_name);
        if (fn_it == it->second.end())
        {
            --self.m_remote_depth;
            luaL_error(state, "remote method '%s.%s' not found", std::string(iface).c_str(),
                       std::string(fn_name).c_str());
        }
        const int base = lua_gettop(state);
        lua_getref(state, fn_it->second);
        for (int i = 1; i <= argc; ++i)
        {
            lua_pushvalue(state, kSecondArgIdx + i);
        }
        lua_call(state, argc, LUA_MULTRET);
        --self.m_remote_depth;
        return lua_gettop(state) - base;
    }
    --self.m_remote_depth;

    if (!result)
    {
        luaL_error(state, "%s", result.error().c_str());
    }
    if (result->empty() || !DecodeValue(state, *result))
    {
        return 0;
    }
    if (lua_type(state, -1) != LUA_TTABLE)
    {
        return 1;
    }
    const int ret_tbl = lua_gettop(state);
    lua_getfield(state, ret_tbl, "n");
    const int nret = lua_type(state, -1) == LUA_TNUMBER ? static_cast<int>(lua_tonumber(state, -1))
                                                        : lua_objlen(state, ret_tbl);
    lua_pop(state, 1);
    for (int i = 1; i <= nret; ++i)
    {
        lua_rawgeti(state, ret_tbl, i);
    }
    lua_remove(state, ret_tbl);
    return nret;
}

int LuaRemoteInterfaces(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    lua_newtable(state);
    if (self.m_remote_list)
    {
        for (const auto& iface : self.m_remote_list())
        {
            lua_createtable(state, 0, static_cast<int>(iface.methods.size()));
            for (const auto& method : iface.methods)
            {
                lua_pushboolean(state, 1);
                lua_setfield(state, -2, method.c_str());
            }
            lua_setfield(state, -2, iface.name.c_str());
        }
        return 1;
    }
    for (const auto& [name, methods] : self.m_remote_interfaces)
    {
        lua_createtable(state, 0, static_cast<int>(methods.size()));
        for (const auto& [method, _] : methods)
        {
            lua_pushboolean(state, 1);
            lua_setfield(state, -2, method.c_str());
        }
        lua_setfield(state, -2, name.c_str());
    }
    return 1;
}

int LuaCommandsAdd(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string name = VmImpl::Text(state, kMinArgIdx);
    const std::string help = VmImpl::Text(state, kSecondArgIdx);
    luaL_checktype(state, kThirdArgIdx, LUA_TFUNCTION);
    if (name.empty())
    {
        luaL_error(state, "command name cannot be empty");
    }
    if (self.m_command_register)
    {
        const auto reg = self.m_command_register(self.OwnerId(), name, help);
        if (!reg)
        {
            luaL_error(state, "%s", reg.error().c_str());
        }
    }
    lua_pushvalue(state, kThirdArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    if (const auto prev = self.m_local_commands.find(name); prev != self.m_local_commands.end())
    {
        lua_unref(state, prev->second.ref);
        prev->second = VmImpl::LocalCommandEntry{.help = help, .ref = ref};
    }
    else
    {
        self.m_local_commands.emplace(name, VmImpl::LocalCommandEntry{.help = help, .ref = ref});
    }
    return 0;
}

int LuaCommandsRemove(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string name = VmImpl::Text(state, kMinArgIdx);
    bool removed = false;
    if (self.m_command_remove)
    {
        removed = self.m_command_remove(self.OwnerId(), name);
    }
    if (const auto it = self.m_local_commands.find(name); it != self.m_local_commands.end())
    {
        lua_unref(state, it->second.ref);
        self.m_local_commands.erase(it);
        removed = true;
    }
    lua_pushboolean(state, removed ? 1 : 0);
    return 1;
}

int LuaCommandsList(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    lua_newtable(state);
    if (self.m_command_list)
    {
        for (const auto& cmd : self.m_command_list())
        {
            lua_pushlstring(state, cmd.help.data(), cmd.help.size());
            lua_setfield(state, -2, cmd.name.c_str());
        }
        return 1;
    }
    for (const auto& [name, entry] : self.m_local_commands)
    {
        lua_pushlstring(state, entry.help.data(), entry.help.size());
        lua_setfield(state, -2, name.c_str());
    }
    return 1;
}

int LuaCommandsCall(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string_view name = VmImpl::Text(state, kMinArgIdx);
    const std::string_view param = lua_isnoneornil(state, kSecondArgIdx)
                                       ? std::string_view{}
                                       : std::string_view(VmImpl::Text(state, kSecondArgIdx));
    if (self.m_command_call)
    {
        const auto res = self.m_command_call(name, param);
        if (!res)
        {
            luaL_error(state, "%s", res.error().c_str());
        }
        if (res->empty())
        {
            lua_pushnil(state);
        }
        else
        {
            lua_pushlstring(state, res->data(), res->size());
        }
        return 1;
    }
    const auto it = self.m_local_commands.find(name);
    if (it == self.m_local_commands.end())
    {
        luaL_error(state, "command '%s' not found", std::string(name).c_str());
    }
    lua_getref(state, it->second.ref);
    lua_createtable(state, 0, 2);
    lua_pushlstring(state, name.data(), name.size());
    lua_setfield(state, -2, "name");
    lua_pushlstring(state, param.data(), param.size());
    lua_setfield(state, -2, "parameter");
    lua_call(state, 1, 1);
    return 1;
}

int SetOptionalLifecycleRef(lua_State* state, int& slot)
{
    if (lua_isnoneornil(state, kMinArgIdx))
    {
        if (slot != LUA_NOREF)
        {
            lua_unref(state, slot);
            slot = LUA_NOREF;
        }
        return 0;
    }
    luaL_checktype(state, kMinArgIdx, LUA_TFUNCTION);
    lua_pushvalue(state, kMinArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    if (slot != LUA_NOREF)
    {
        lua_unref(state, slot);
    }
    slot = ref;
    return 0;
}

int LuaScriptOnInit(lua_State* state)
{
    return SetOptionalLifecycleRef(state, VmImpl::Self(state).m_on_init_ref);
}

int LuaScriptOnLoad(lua_State* state)
{
    return SetOptionalLifecycleRef(state, VmImpl::Self(state).m_on_load_ref);
}

int LuaScriptOnConfigChanged(lua_State* state)
{
    return SetOptionalLifecycleRef(state, VmImpl::Self(state).m_on_config_changed_ref);
}

int LuaScriptOnNthTick(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int interval = VmImpl::Integer(state, kMinArgIdx, 1);
    const auto key = static_cast<std::uint64_t>(interval);
    if (lua_isnoneornil(state, kSecondArgIdx))
    {
        if (const auto it = self.m_nth_tick_refs.find(key); it != self.m_nth_tick_refs.end())
        {
            lua_unref(state, it->second);
            self.m_nth_tick_refs.erase(it);
        }
        return 0;
    }
    luaL_checktype(state, kSecondArgIdx, LUA_TFUNCTION);
    lua_pushvalue(state, kSecondArgIdx);
    const int ref = lua_ref(state, -1);
    lua_pop(state, 1);
    if (const auto prev = self.m_nth_tick_refs.find(key); prev != self.m_nth_tick_refs.end())
    {
        lua_unref(state, prev->second);
        prev->second = ref;
    }
    else
    {
        self.m_nth_tick_refs.emplace(key, ref);
    }
    return 0;
}

int SortedPairsNext(lua_State* state)
{
    const int next_idx = lua_tointeger(state, lua_upvalueindex(kThirdArgIdx)) + 1;
    lua_pushinteger(state, next_idx);
    lua_replace(state, lua_upvalueindex(kThirdArgIdx));
    lua_rawgeti(state, lua_upvalueindex(kSecondArgIdx), next_idx);
    if (lua_isnil(state, -1))
    {
        return 1;
    }
    lua_pushvalue(state, -1);
    lua_rawget(state, lua_upvalueindex(kMinArgIdx));
    return 2;
}
} // namespace

int VmImpl::LuaUtilDeepcopy(lua_State* state)
{
    if (lua_gettop(state) < 1)
    {
        lua_pushnil(state);
        return 1;
    }
    if (lua_type(state, 1) != LUA_TTABLE)
    {
        lua_pushvalue(state, 1);
        return 1;
    }
    lua_newtable(state);
    const int seen_idx = lua_gettop(state);
    DeepCopyImpl(state, 1, seen_idx);
    lua_remove(state, seen_idx);
    return 1;
}

int VmImpl::LuaUtilSortedPairs(lua_State* state)
{
    luaL_checktype(state, kMinArgIdx, LUA_TTABLE);

    struct KeyEntry
    {
        bool is_int = false;
        double num = 0.0;
        int lua_type = LUA_TNIL;
        std::string text;
        int raw_idx = 0;
    };

    lua_newtable(state); // scratch raw keys table at stack top
    const int raw_keys_idx = lua_gettop(state);
    std::vector<KeyEntry> entries;

    lua_pushnil(state);
    int raw_count = 0;
    while (lua_next(state, kMinArgIdx) != 0)
    {
        lua_pop(state, 1); // drop value, keep key at top
        ++raw_count;
        lua_pushvalue(state, -1);
        lua_rawseti(state, raw_keys_idx, raw_count);

        KeyEntry entry{};
        entry.raw_idx = raw_count;
        entry.lua_type = lua_type(state, -1);
        if (entry.lua_type == LUA_TNUMBER)
        {
            const double val = lua_tonumber(state, -1);
            if (std::isfinite(val) && std::trunc(val) == val)
            {
                entry.is_int = true;
                entry.num = val;
            }
            else
            {
                std::size_t len = 0U;
                const char* str = luaL_tolstring(state, -1, &len);
                entry.text.assign(str != nullptr ? str : "", len);
                lua_pop(state, 1);
            }
        }
        else if (entry.lua_type == LUA_TSTRING)
        {
            std::size_t len = 0U;
            const char* str = lua_tolstring(state, -1, &len);
            entry.text.assign(str != nullptr ? str : "", len);
        }
        else
        {
            std::size_t len = 0U;
            const char* str = luaL_tolstring(state, -1, &len);
            entry.text.assign(str != nullptr ? str : "", len);
            lua_pop(state, 1);
        }
        entries.push_back(std::move(entry));
    }

    std::ranges::sort(entries,
                      [](const KeyEntry& a, const KeyEntry& b) noexcept
                      {
                          if (a.is_int != b.is_int)
                          {
                              return a.is_int;
                          }
                          if (a.is_int)
                          {
                              return a.num < b.num;
                          }
                          if (a.text != b.text)
                          {
                              return a.text < b.text;
                          }
                          return a.lua_type < b.lua_type;
                      });

    lua_createtable(state, static_cast<int>(entries.size()), 0);
    const int sorted_keys_idx = lua_gettop(state);
    for (std::size_t i = 0U; i < entries.size(); ++i)
    {
        lua_rawgeti(state, raw_keys_idx, entries[i].raw_idx);
        lua_rawseti(state, sorted_keys_idx, static_cast<int>(i + 1U));
    }

    lua_pushvalue(state, kMinArgIdx); // upvalue 1: source table
    lua_pushvalue(state, sorted_keys_idx); // upvalue 2: sorted keys array
    lua_pushinteger(state, 0); // upvalue 3: cursor
    lua_pushcclosure(state, SortedPairsNext, "util.sorted_pairs.iter", kThirdArgIdx);
    lua_remove(state, sorted_keys_idx);
    lua_remove(state, raw_keys_idx);
    return 1;
}

void VmImpl::RegisterLiveScriptingGlobals(lua_State* state)
{
    constexpr std::array kRules{
        luaL_Reg{"add", LuaRulesAdd},         luaL_Reg{"remove", LuaRulesRemove},
        luaL_Reg{"execute", LuaRulesExecute}, luaL_Reg{"list", LuaRulesList},
        luaL_Reg{"param", LuaRulesParam},     luaL_Reg{"tag", LuaRulesTag},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kRemote{
        luaL_Reg{"add_interface", LuaRemoteAddInterface},
        luaL_Reg{"remove_interface", LuaRemoteRemoveInterface},
        luaL_Reg{"call", LuaRemoteCall},
        luaL_Reg{"interfaces", LuaRemoteInterfaces},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kCommands{
        luaL_Reg{"add_command", LuaCommandsAdd},
        luaL_Reg{"remove_command", LuaCommandsRemove},
        luaL_Reg{"list", LuaCommandsList},
        luaL_Reg{"call", LuaCommandsCall},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kScript{
        luaL_Reg{"on_init", LuaScriptOnInit},
        luaL_Reg{"on_load", LuaScriptOnLoad},
        luaL_Reg{"on_configuration_changed", LuaScriptOnConfigChanged},
        luaL_Reg{"on_nth_tick", LuaScriptOnNthTick},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kUtil{
        luaL_Reg{"deepcopy", LuaUtilDeepcopy},
        luaL_Reg{"sorted_pairs", LuaUtilSortedPairs},
        luaL_Reg{nullptr, nullptr},
    };
    RegisterGlobalTable(state, "rules", kRules.data());
    RegisterGlobalTable(state, "remote", kRemote.data());
    RegisterGlobalTable(state, "commands", kCommands.data());
    RegisterGlobalTable(state, "script", kScript.data());
    RegisterGlobalTable(state, "util", kUtil.data());
}

void VmImpl::ResubscribePrototypeGraph()
{
    PrototypeGraph* target = &ActiveDataStage().graph;
    if (m_subscribed_graph == target && m_proto_sub_handle != 0U)
    {
        return;
    }
    UnsubscribePrototypeGraph();
    if (m_proto_change_listeners.empty())
    {
        return;
    }
    m_subscribed_graph = target;
    m_proto_sub_handle = target->Subscribe([this](const PrototypeChange& change)
                                           { DispatchPrototypeChange(change); });
}

void VmImpl::UnsubscribePrototypeGraph()
{
    if (m_subscribed_graph != nullptr && m_proto_sub_handle != 0U)
    {
        m_subscribed_graph->Unsubscribe(m_proto_sub_handle);
    }
    m_subscribed_graph = nullptr;
    m_proto_sub_handle = 0U;
}

void VmImpl::DispatchPrototypeChange(const PrototypeChange& change)
{
    if (IsDisabled() || m_proto_change_listeners.empty() || m_thread == nullptr)
    {
        return;
    }
    const auto snapshot = m_proto_change_listeners;
    for (const auto& [_, ref] : snapshot)
    {
        if (IsDisabled() || ref == LUA_NOREF)
        {
            break;
        }

        struct ChangeCallCtx
        {
            int ref;
            const PrototypeChange* change;
        } ctx{ref, &change};

        std::ignore = Transaction(
            [](lua_State* lstate)
            {
                const auto& c = *static_cast<const ChangeCallCtx*>(lua_touserdata(lstate, 1));
                lua_getref(lstate, c.ref);
                lua_createtable(lstate, 0, 5);
                const std::string_view kind_name = PrototypeChangeKindName(c.change->kind);
                lua_pushlstring(lstate, kind_name.data(), kind_name.size());
                lua_setfield(lstate, -2, "kind");
                lua_pushlstring(lstate, c.change->category.data(), c.change->category.size());
                lua_setfield(lstate, -2, "category");
                lua_pushlstring(lstate, c.change->id.data(), c.change->id.size());
                lua_setfield(lstate, -2, "id");
                lua_pushnumber(lstate, static_cast<double>(c.change->generation));
                lua_setfield(lstate, -2, "generation");
                if (c.change->fields != nullptr)
                {
                    PushPrototypeTable(lstate, *c.change->fields);
                }
                else
                {
                    lua_pushnil(lstate);
                }
                lua_setfield(lstate, -2, "fields");
                lua_call(lstate, 1, 0);
                return 0;
            },
            &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    }
}

void VmImpl::ClearLiveRegistrationsImpl()
{
    UnsubscribePrototypeGraph();
    const std::string_view owner = OwnerId();
    for (const auto& [key, ref] : m_rule_refs)
    {
        ActiveRules().Remove(key.first, owner, key.second);
        if (m_thread != nullptr && ref != LUA_NOREF)
        {
            lua_unref(m_thread, ref);
        }
    }
    m_rule_refs.clear();

    for (const auto& [name, methods] : m_remote_interfaces)
    {
        if (m_remote_remove)
        {
            (void)m_remote_remove(owner, name);
        }
        if (m_thread != nullptr)
        {
            for (const auto& [_, ref] : methods)
            {
                if (ref != LUA_NOREF)
                {
                    lua_unref(m_thread, ref);
                }
            }
        }
    }
    m_remote_interfaces.clear();

    for (const auto& [name, entry] : m_local_commands)
    {
        if (m_command_remove)
        {
            (void)m_command_remove(owner, name);
        }
        if (m_thread != nullptr && entry.ref != LUA_NOREF)
        {
            lua_unref(m_thread, entry.ref);
        }
    }
    m_local_commands.clear();

    if (m_thread != nullptr)
    {
        for (const auto& [_, ref] : m_proto_change_listeners)
        {
            if (ref != LUA_NOREF)
            {
                lua_unref(m_thread, ref);
            }
        }
        for (const auto& [_, refs] : m_events)
        {
            for (const int ref : refs)
            {
                lua_unref(m_thread, ref);
            }
        }
        for (const auto& [_, refs] : m_filters)
        {
            for (const int ref : refs)
            {
                lua_unref(m_thread, ref);
            }
        }
        for (const auto& [_, refs] : m_funcs)
        {
            ReleaseFuncRefs(m_thread, refs);
        }
        for (const auto& [_, refs] : m_custom_events)
        {
            for (const int ref : refs)
            {
                lua_unref(m_thread, ref);
            }
        }
        for (const auto& [_, refs] : m_script_opcodes)
        {
            for (const int ref : refs)
            {
                lua_unref(m_thread, ref);
            }
        }
        if (m_on_init_ref != LUA_NOREF)
        {
            lua_unref(m_thread, m_on_init_ref);
        }
        if (m_on_load_ref != LUA_NOREF)
        {
            lua_unref(m_thread, m_on_load_ref);
        }
        if (m_on_config_changed_ref != LUA_NOREF)
        {
            lua_unref(m_thread, m_on_config_changed_ref);
        }
        for (const auto& [_, ref] : m_nth_tick_refs)
        {
            lua_unref(m_thread, ref);
        }
    }
    m_proto_change_listeners.clear();
    m_events.clear();
    m_filters.clear();
    m_funcs.clear();
    m_custom_events.clear();
    m_script_opcodes.clear();
    m_handles.clear();
    m_on_init_ref = LUA_NOREF;
    m_on_load_ref = LUA_NOREF;
    m_on_config_changed_ref = LUA_NOREF;
    m_nth_tick_refs.clear();
    NotifyHooksChanged();
}

} // namespace modding
