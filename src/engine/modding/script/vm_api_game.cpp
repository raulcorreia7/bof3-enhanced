#include "engine/modding/script/detail/vm_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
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
void PushSetting(lua_State* state, const Setting& spec, int value);

int LuaInputRumble(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const double low = luaL_checknumber(state, kMinArgIdx);
    const double high = luaL_checknumber(state, kSecondArgIdx);
    if (!std::isfinite(low) || !std::isfinite(high))
    {
        luaL_error(state, "input.rumble requires finite motor values");
    }
    const auto ms =
        static_cast<std::uint32_t>(VmImpl::Integer(state, kThirdArgIdx, 0, kMaxRumbleMs));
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

int LuaAudioPlaySe(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int id = VmImpl::Integer(state, kMinArgIdx, 0, kMaxSeID);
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

DrawCommand ParseDrawCommand(lua_State* state, int idx);

void StageToastUpsert(VmImpl& self, std::string key, std::string text, std::string style,
                      int duration)
{
    self.Stage(
        [&self, k = std::move(key), msg = std::move(text), kind = std::move(style), duration]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->UpsertToast(k, msg, kind, duration);
            }
        });
}

int ReadToastDuration(lua_State* state, int arg_idx)
{
    constexpr int kDefaultToastTicks = 180;
    constexpr int kMaxToastTicks = 60 * 60;
    return lua_isnoneornil(state, arg_idx) ? kDefaultToastTicks
                                           : VmImpl::Integer(state, arg_idx, 1, kMaxToastTicks);
}

int LuaUIToast(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::string text = VmImpl::Text(state, kMinArgIdx);
    std::string style = lua_isnoneornil(state, kSecondArgIdx)
                            ? std::string("info")
                            : std::string(VmImpl::Text(state, kSecondArgIdx));
    if (!lua_isnoneornil(state, kThirdArgIdx))
    {
        StageToastUpsert(self, VmImpl::Text(state, kThirdArgIdx), std::move(text), std::move(style),
                         ReadToastDuration(state, VmImpl::kFourth));
        return 0;
    }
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

int LuaUIToastUpsert(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::string key = VmImpl::Text(state, kMinArgIdx);
    std::string text = VmImpl::Text(state, kSecondArgIdx);
    std::string style = lua_isnoneornil(state, kThirdArgIdx)
                            ? std::string("info")
                            : std::string(VmImpl::Text(state, kThirdArgIdx));
    StageToastUpsert(self, std::move(key), std::move(text), std::move(style),
                     ReadToastDuration(state, VmImpl::kFourth));
    return 0;
}

int LuaUIToastDismiss(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::string key = VmImpl::Text(state, kMinArgIdx);
    self.Stage(
        [&self, k = std::move(key)]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->DismissToast(k);
            }
        });
    return 0;
}

int LuaUILayerSet(lua_State* state)
{
    constexpr int kMinLayerZ = -1000;
    constexpr int kMaxLayerZ = 1000;
    auto& self = VmImpl::Self(state);
    std::string layer_id = VmImpl::Text(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TTABLE);
    const int z_order = lua_isnoneornil(state, kThirdArgIdx)
                            ? 0
                            : VmImpl::Integer(state, kThirdArgIdx, kMinLayerZ, kMaxLayerZ);
    const std::size_t count = static_cast<std::size_t>(lua_objlen(state, kSecondArgIdx));
    std::vector<DrawCommand> commands;
    commands.reserve(count);
    for (std::size_t i = 1U; i <= count; ++i)
    {
        lua_rawgeti(state, kSecondArgIdx, static_cast<int>(i));
        if (lua_type(state, -1) == LUA_TTABLE)
        {
            commands.push_back(ParseDrawCommand(state, lua_gettop(state)));
        }
        lua_pop(state, 1);
    }
    self.Stage(
        [&self, id = std::move(layer_id), z_order, cmds = std::move(commands)]() mutable
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->SetOverlayLayer(self.m_id, id, z_order, std::move(cmds));
            }
        });
    return 0;
}

int LuaUILayerClear(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (lua_isnoneornil(state, kMinArgIdx))
    {
        self.Stage(
            [&self]
            {
                if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
                {
                    self.m_actions->ClearOverlayLayers(self.m_id);
                }
            });
        return 0;
    }
    std::string layer_id = VmImpl::Text(state, kMinArgIdx);
    self.Stage(
        [&self, id = std::move(layer_id)]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                self.m_actions->ClearOverlayLayer(self.m_id, id);
            }
        });
    return 0;
}

int LuaPartyLevelLocked(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const int character = VmImpl::Integer(state, kMinArgIdx);
    const bool locked = self.m_actions != nullptr && self.m_actions->LevelLocked(character);
    lua_pushboolean(state, locked ? 1 : 0);
    return 1;
}

template <typename ActionFn>
int LuaStageIndexedBoolWrite(lua_State* state, const char* capability, const char* error_msg,
                             ActionFn&& action)
{
    auto& self = VmImpl::Self(state);
    if (!self.HasCapability(capability))
    {
        luaL_error(state, "%s", error_msg);
    }
    const int id = VmImpl::Integer(state, kMinArgIdx);
    luaL_checktype(state, kSecondArgIdx, LUA_TBOOLEAN);
    const bool value = lua_toboolean(state, kSecondArgIdx) != 0;
    self.Stage(
        [&self, id, value, fn = std::forward<ActionFn>(action)]
        {
            if (self.m_actions != nullptr)
            {
                fn(*self.m_actions, id, value);
            }
        });
    return 0;
}

int LuaPartySetLevelLocked(lua_State* state)
{
    return LuaStageIndexedBoolWrite(state, "party.write",
                                    "party.set_level_locked requires party.write capability",
                                    [](IModActions& actions, int character, bool locked)
                                    { actions.SetLevelLocked(character, locked); });
}

int LuaPartyRestore(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (!self.HasCapability("party.write"))
    {
        luaL_error(state, "party.restore requires party.write capability");
    }
    const int hp_pct = std::clamp(VmImpl::Integer(state, kMinArgIdx), 0, kMaxPercent);
    const int ap_pct = std::clamp(VmImpl::Integer(state, kSecondArgIdx), 0, kMaxPercent);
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

int LuaInventoryGrant(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    if (!self.HasCapability("inventory.write"))
    {
        luaL_error(state, "inventory.grant requires inventory.write capability");
    }
    const int category = VmImpl::Integer(state, kMinArgIdx);
    const int item = VmImpl::Integer(state, kSecondArgIdx);
    const int count = VmImpl::Integer(state, kArgThird);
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

template <void (IModActions::*ActionFn)(std::string_view)> int LuaStageActionText(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::string text = VmImpl::Text(state, kMinArgIdx);
    self.Stage(
        [&self, value = std::move(text)]
        {
            if (self.m_actions != nullptr)
            {
                (self.m_actions->*ActionFn)(value);
            }
        });
    return 0;
}

int LuaGameMessage(lua_State* state)
{
    return LuaStageActionText<&IModActions::Message>(state);
}

int LuaGameCue(lua_State* state)
{
    return LuaStageActionText<&IModActions::Cue>(state);
}

int LuaGameSetFlag(lua_State* state)
{
    return LuaStageIndexedBoolWrite(
        state, "party.write", "game.set_flag requires party.write capability",
        [](IModActions& actions, int flag, bool value) { actions.SetFlag(flag, value); });
}

int LuaGameVictory(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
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

} // namespace

int VmImpl::LuaInternalsHas(lua_State* state)
{
    const auto& self = Self(state);
    const char* path = Text(state, kMinArgIdx);
    lua_pushboolean(state, self.HasInternal(path) ? 1 : 0);
    return 1;
}

int VmImpl::LuaOriginalTrampoline(lua_State* state)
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

void VmImpl::PushSettingsTable(lua_State* state) const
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

namespace
{
template <typename ActionFn>
int LuaStageInputMask(lua_State* state, const char* error_msg, ActionFn&& action)
{
    auto& self = VmImpl::Self(state);
    if (!self.HasCapability("input.write"))
    {
        luaL_error(state, "%s", error_msg);
    }
    const auto mask = static_cast<std::uint16_t>(VmImpl::Integer(state, kMinArgIdx, 0, UINT16_MAX));
    self.Stage(
        [&self, mask, fn = std::forward<ActionFn>(action)]
        {
            if (self.m_actions != nullptr && !self.m_actions->AssistsLocked())
            {
                fn(*self.m_actions, mask);
            }
        });
    return 0;
}

int LuaInputSuppress(lua_State* state)
{
    return LuaStageInputMask(state, "input.suppress requires input.write capability",
                             [](IModActions& actions, std::uint16_t mask)
                             { actions.SuppressInput(mask); });
}

int LuaInputInject(lua_State* state)
{
    return LuaStageInputMask(state, "input.inject requires input.write capability",
                             [](IModActions& actions, std::uint16_t mask)
                             { actions.InjectInput(mask); });
}

int LuaUIViewport(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const ViewportInfo vp = self.m_actions != nullptr ? self.m_actions->Viewport() : ViewportInfo{};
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

int LuaUIMeasureText(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view text = VmImpl::Text(state, kMinArgIdx);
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

int LuaHostSettingGet(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const std::string_view id = VmImpl::Text(state, kMinArgIdx);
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

int LuaHostSettingSet(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    if (!self.HasCapability("settings.write"))
    {
        luaL_error(state, "host.settings.set requires settings.write capability");
    }
    const std::string_view id = VmImpl::Text(state, kMinArgIdx);
    const std::string val = lua_isboolean(state, kSecondArgIdx)
                                ? (lua_toboolean(state, kSecondArgIdx) != 0 ? "true" : "false")
                                : std::string(luaL_checkstring(state, kSecondArgIdx));
    const bool ok = self.m_actions != nullptr && !self.m_actions->AssistsLocked() &&
                    self.m_actions->HostSettingSet(id, val);
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaHostSettingList(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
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

int LuaHostInfo(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
    const HostInfo info = self.m_actions != nullptr ? self.m_actions->GetHostInfo() : HostInfo{};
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

std::string TableOptStr(lua_State* state, int table_idx, const char* key)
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

int LuaDevRoomAddRecord(lua_State* state)
{
    auto& self = VmImpl::Self(state);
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
    const bool ok =
        self.m_actions != nullptr && self.m_actions->RegisterDevRoomRecord(self.m_id, spec, cb_id);
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaDevRoomAddStation(lua_State* state)
{
    auto& self = VmImpl::Self(state);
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
    const bool ok =
        self.m_actions != nullptr && self.m_actions->RegisterDevRoomStation(self.m_id, spec, cb_id);
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaConsoleRegister(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const std::string_view name = VmImpl::Text(state, kMinArgIdx);
    const std::string_view help = VmImpl::Text(state, kSecondArgIdx);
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

std::string_view ViewText(lua_State* state, int idx)
{
    std::size_t len = 0U;
    const char* s = luaL_checklstring(state, idx, &len);
    return {s, len};
}

const ExtendedSdkOps* RequireExtended(lua_State* state, const VmImpl& self)
{
    if (self.m_extended == nullptr)
    {
        luaL_error(state, "extended limits SDK unavailable");
    }
    return self.m_extended;
}

double ReadOptNumber(lua_State* state, int table_idx, const char* key, double fallback)
{
    lua_getfield(state, table_idx, key);
    const double out = lua_isnumber(state, -1) != 0 ? lua_tonumber(state, -1) : fallback;
    lua_pop(state, 1);
    return out;
}

std::int64_t ReadOptI64(lua_State* state, int table_idx, const char* key, std::int64_t fallback)
{
    lua_getfield(state, table_idx, key);
    const std::int64_t out = lua_isnumber(state, -1) != 0
                                 ? static_cast<std::int64_t>(lua_tonumber(state, -1))
                                 : fallback;
    lua_pop(state, 1);
    return out;
}

ExtendedStatScaleSpec ParseStatScaleField(lua_State* state, int table_idx, const char* key)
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

ExtendedEnemyScaleSpec ParseEnemyScaleTable(lua_State* state, int idx)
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

void PushStatScale(lua_State* state, const char* key, const ExtendedStatScaleSpec& s)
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

void PushEnemyCombatMultipliers(lua_State* state, const ExtendedEnemyScaleSpec& s)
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

void PushEnemyScaleTable(lua_State* state, const ExtendedEnemyScaleSpec& s)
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

void PushEntityTable(lua_State* state, const ExtendedEntitySnapshot& e, const ExtendedSdkOps* ops)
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

template <typename T>
int LuaExtendedLookupNumber(lua_State* state, T (*ExtendedSdkOps::*getter)(std::string_view, T))
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::string_view key = ViewText(state, 1);
    const T def = lua_gettop(state) >= 2 && lua_isnumber(state, 2) != 0
                      ? static_cast<T>(lua_tonumber(state, 2))
                      : T{0};
    const auto fn = ops->*getter;
    const T val = fn != nullptr ? fn(key, def) : def;
    lua_pushnumber(state, static_cast<double>(val));
    return 1;
}

int LuaGameLimitsGet(lua_State* state)
{
    return LuaExtendedLookupNumber<std::int64_t>(state, &ExtendedSdkOps::get_limit);
}

int LuaGameLimitsSet(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::string_view key = ViewText(state, 1);
    const auto val = static_cast<std::int64_t>(luaL_checknumber(state, 2));
    if (ops->set_limit != nullptr)
    {
        ops->set_limit(key, val);
    }
    return 0;
}

int LuaGameLimitsClear(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::string_view key = (lua_gettop(state) >= 1 && lua_isstring(state, 1) != 0)
                                     ? ViewText(state, 1)
                                     : std::string_view{};
    if (ops->clear_limit != nullptr)
    {
        ops->clear_limit(key);
    }
    return 0;
}

int LuaGameLimitsAll(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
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

int LuaGameTablesCount(lua_State* state)
{
    return LuaExtendedLookupNumber<std::uint32_t>(state, &ExtendedSdkOps::table_count);
}

int LuaGameTablesSetCount(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::string_view key = ViewText(state, 1);
    const auto count = static_cast<std::uint32_t>(luaL_checknumber(state, 2));
    if (ops->set_table_count != nullptr)
    {
        ops->set_table_count(key, count);
    }
    return 0;
}

int LuaGameTablesHas(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::string_view key = ViewText(state, 1);
    lua_pushboolean(state, (ops->has_table_count != nullptr && ops->has_table_count(key)) ? 1 : 0);
    return 1;
}

int LuaGameEntitiesGet(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    ExtendedEntitySnapshot snap{};
    if (ops->get_entity == nullptr || !ops->get_entity(ViewText(state, 1), snap))
    {
        lua_pushnil(state);
        return 1;
    }
    PushEntityTable(state, snap, ops);
    return 1;
}

int LuaGameEntitiesSet(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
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

int LuaGameEntitiesRemove(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const bool ok = ops->remove_entity != nullptr && ops->remove_entity(ViewText(state, 1));
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaGameEntitiesCount(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::size_t n = ops->entity_count != nullptr ? ops->entity_count() : 0U;
    lua_pushnumber(state, static_cast<double>(n));
    return 1;
}

int LuaGameEntitiesList(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));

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

int LuaGameEntitiesClear(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    if (ops->clear_entities != nullptr)
    {
        ops->clear_entities();
    }
    return 0;
}

int LuaBattleScaleEnemy(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::int32_t enemy_id =
        lua_isnumber(state, 1) != 0 ? static_cast<std::int32_t>(lua_tonumber(state, 1)) : -1;
    const ExtendedEnemyScaleSpec spec = ParseEnemyScaleTable(state, 2);
    if (ops->set_enemy_scale != nullptr)
    {
        ops->set_enemy_scale(enemy_id, spec);
    }
    return 0;
}

int LuaBattleGetEnemyScale(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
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

int LuaBattleClearEnemyScale(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::int32_t enemy_id = (lua_gettop(state) >= 1 && lua_isnumber(state, 1) != 0)
                                      ? static_cast<std::int32_t>(lua_tonumber(state, 1))
                                      : -1;
    const bool ok = ops->clear_enemy_scale != nullptr && ops->clear_enemy_scale(enemy_id);
    lua_pushboolean(state, ok ? 1 : 0);
    return 1;
}

int LuaBattleSpawnEnemy(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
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
    const std::size_t count = ops->queue_enemy_spawn != nullptr ? ops->queue_enemy_spawn(req) : 0U;
    lua_pushnumber(state, static_cast<double>(count));
    return 1;
}

int LuaBattlePendingSpawns(lua_State* state)
{
    const auto* ops = RequireExtended(state, VmImpl::Self(state));
    const std::size_t count = ops->pending_spawn_count != nullptr ? ops->pending_spawn_count() : 0U;
    lua_pushnumber(state, static_cast<double>(count));
    return 1;
}

} // namespace

void VmImpl::RegisterGameSubtables(lua_State* state)
{
    constexpr std::array kGameLimits{luaL_Reg{"get", LuaGameLimitsGet},
                                     luaL_Reg{"set", LuaGameLimitsSet},
                                     luaL_Reg{"clear", LuaGameLimitsClear},
                                     luaL_Reg{"all", LuaGameLimitsAll}, luaL_Reg{nullptr, nullptr}};
    constexpr std::array kGameTables{luaL_Reg{"count", LuaGameTablesCount},
                                     luaL_Reg{"set_count", LuaGameTablesSetCount},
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

void VmImpl::RegisterCoreHostTables(lua_State* state)
{
    constexpr std::array kData{
        luaL_Reg{"has", LuaDataHas},
        luaL_Reg{"override", LuaDataOverride},
        luaL_Reg{"extend", LuaDataExtend},
        luaL_Reg{"patch", LuaDataPatch},
        luaL_Reg{"remove", LuaDataRemove},
        luaL_Reg{"restore", LuaDataRestore},
        luaL_Reg{"get", LuaDataGet},
        luaL_Reg{"ids", LuaDataIds},
        luaL_Reg{"categories", LuaDataCategories},
        luaL_Reg{"count", LuaDataCount},
        luaL_Reg{"generation", LuaDataGeneration},
        luaL_Reg{"on_change", LuaDataOnChange},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kParty{luaL_Reg{"level_locked", LuaPartyLevelLocked},
                                luaL_Reg{"set_level_locked", LuaPartySetLevelLocked},
                                luaL_Reg{"restore", LuaPartyRestore}, luaL_Reg{nullptr, nullptr}};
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

void VmImpl::RegisterPlatformHostTables(lua_State* state)
{
    constexpr std::array kInput{luaL_Reg{"rumble", LuaInputRumble},
                                luaL_Reg{"suppress", LuaInputSuppress},
                                luaL_Reg{"inject", LuaInputInject}, luaL_Reg{nullptr, nullptr}};
    constexpr std::array kAudio{luaL_Reg{"play_se", LuaAudioPlaySe}, luaL_Reg{nullptr, nullptr}};
    constexpr std::array kUI{
        luaL_Reg{"toast", LuaUIToast},
        luaL_Reg{"toast_upsert", LuaUIToastUpsert},
        luaL_Reg{"toast_dismiss", LuaUIToastDismiss},
        luaL_Reg{"layer_set", LuaUILayerSet},
        luaL_Reg{"layer_clear", LuaUILayerClear},
        luaL_Reg{"viewport", LuaUIViewport},
        luaL_Reg{"measure_text", LuaUIMeasureText},
        luaL_Reg{nullptr, nullptr},
    };
    constexpr std::array kHost{
        luaL_Reg{"info", LuaHostInfo}, luaL_Reg{"setting_get", LuaHostSettingGet},
        luaL_Reg{"setting_set", LuaHostSettingSet}, luaL_Reg{"setting_list", LuaHostSettingList},
        luaL_Reg{nullptr, nullptr}};
    constexpr std::array kConsole{luaL_Reg{"register", LuaConsoleRegister},
                                  luaL_Reg{nullptr, nullptr}};
    RegisterGlobalTable(state, "input", kInput.data());
    RegisterGlobalTable(state, "audio", kAudio.data());
    RegisterGlobalTable(state, "ui", kUI.data());
    RegisterGlobalTable(state, "host", kHost.data());
    RegisterGlobalTable(state, "console", kConsole.data());
}

namespace
{
int LuaRead(lua_State* state)
{
    const auto& view = VmImpl::View(state);
    lua_createtable(state, 0, static_cast<int>(view.count));
    for (const auto& field : std::span(view.fields, view.count))
    {
        if (field.width != 1U && field.width != 2U && field.width != sizeof(std::uint32_t))
        {
            luaL_error(state, "invalid field width for %s", field.name);
        }
        std::uint32_t value = 0;
        VmImpl::Self(state).Read(&value, field.address, field.width);
        lua_pushnumber(state, VmImpl::DecodeFieldNumber(field, value));
        lua_setfield(state, -2, field.name);
    }
    return 1;
}

struct Change
{
    const ModField* field;
    std::uint32_t bits;
};

Change PatchField(lua_State* state, const ModRecord& view)
{
    luaL_checktype(state, -2, LUA_TSTRING);
    const char* key = VmImpl::Text(state, -2);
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

int LuaPatch(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const auto& view = VmImpl::View(state);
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

int LuaInventory(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const int category = VmImpl::Integer(state, 1);
    const int item = VmImpl::Integer(state, 2);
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
        key, VmImpl::Integer(state, kThirdArgIdx, 0, category == kKeyItems ? 1 : kStack));
    return 0;
}

const char* CommandCapability(std::string_view name) noexcept
{
    if (name == "sfx" || name == "se" || name == "bgm" || name == "bgm_stop" || name == "bgm_mute")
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

int LuaCommand(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* action = VmImpl::Text(state, 1);
    const std::string_view name = action;
    const std::string_view cap = CommandCapability(name);
    const bool warp_ok = name == "warp" && self.HasCapability("field.write");
    if (!cap.empty() && !warp_ok && !self.HasCapability(cap))
    {
        luaL_error(state, "%s requires %.*s", action, static_cast<int>(cap.size()), cap.data());
    }
    const auto arg = [&](int i)
    { return lua_isnoneornil(state, i) ? 0 : VmImpl::Integer(state, i); };
    const int a = arg(2);
    const int b = arg(kThirdArgIdx);
    const int c = arg(VmImpl::kFourth);
    const int d = arg(VmImpl::kFifth);
    const auto command = self.m_records->command;
    if (!command(action, a, b, c, d, 0))
    {
        luaL_error(state, "invalid or unavailable command %s", action);
    }
    self.Stage([=, key = std::string(name)] { command(key.c_str(), a, b, c, d, 1); });
    return 0;
}

int LuaDraw(lua_State* state)
{
    constexpr int kMinCoordinate = -4096;
    constexpr int kMaxCoordinate = 8192;
    constexpr int kRgb = 0xffffff;
    auto& self = VmImpl::Self(state);
    const int x = VmImpl::Integer(state, 1, kMinCoordinate, kMaxCoordinate);
    const int y = VmImpl::Integer(state, 2, kMinCoordinate, kMaxCoordinate);
    const int w = VmImpl::Integer(state, kThirdArgIdx, 0, kMaxCoordinate);
    const int h = VmImpl::Integer(state, VmImpl::kFourth, 1, kMaxCoordinate);
    const auto color = static_cast<std::uint32_t>(VmImpl::Integer(state, VmImpl::kFifth, 0, kRgb));
    const auto* label = VmImpl::Text(state, VmImpl::kSixth);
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

DrawKind ParseDrawKind(std::string_view kind_str) noexcept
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

DrawCommand ParseDrawCommand(lua_State* state, int idx)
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
    cmd.color2 =
        static_cast<std::uint32_t>(TableOptInt(state, idx, "color2", static_cast<int>(cmd.color))) &
        kRenderRgbMask;
    cmd.color3 =
        static_cast<std::uint32_t>(TableOptInt(state, idx, "color3", static_cast<int>(cmd.color))) &
        kRenderRgbMask;
    cmd.color4 =
        static_cast<std::uint32_t>(TableOptInt(state, idx, "color4", static_cast<int>(cmd.color))) &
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

int LuaDrawEx(lua_State* state)
{
    auto& self = VmImpl::Self(state);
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

int LuaSymbol(lua_State* state)
{
    const auto addr = VmImpl::Self(state).m_records->symbol(VmImpl::Text(state, 1));
    if (addr == 0)
    {
        luaL_error(state, "unavailable data symbol");
    }
    lua_pushnumber(state, addr);
    return 1;
}

int LuaSymbols(lua_State* state)
{
    const auto& self = VmImpl::Self(state);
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

int LuaMemory(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const auto address = CheckExactInt(state, 1, 0, UINT32_MAX);
    const auto size = static_cast<std::uint32_t>(
        VmImpl::Integer(state, 2, 1,
                        static_cast<int>(std::min<std::size_t>(self.m_limits.max_transfer,
                                                               std::numeric_limits<int>::max()))));
    const int full_ram = (self.HasInternal("ram") || self.HasInternal("unrestricted")) ? 1 : 0;
    std::uint8_t* ptr = nullptr;
    if (address)
    {
        const auto addr = static_cast<std::uint32_t>(*address);
        ptr = self.m_records->memory_ex != nullptr ? self.m_records->memory_ex(addr, size, full_ram)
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

int LuaMenuRegister(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    std::size_t length = 0;
    const char* text = luaL_checklstring(state, 1, &length);
    if (!self.m_in_load || !self.m_menu.append || length > self.m_limits.max_transfer ||
        !self.m_menu.append({text, length}))
    {
        luaL_error(state, "invalid, duplicate or late menu registration");
    }
    return 0;
}

int SettingInput(lua_State* state, const Setting& spec)
{
    if (spec.type == SettingType::Bool)
    {
        luaL_checktype(state, 2, LUA_TBOOLEAN);
        return lua_toboolean(state, 2);
    }
    if (spec.type == SettingType::Choice)
    {
        luaL_checktype(state, 2, LUA_TSTRING);
        const auto option = std::ranges::find(spec.choices, VmImpl::Text(state, 2));
        if (option == spec.choices.end())
        {
            luaL_error(state, "unknown option");
        }
        return static_cast<int>(option - spec.choices.begin());
    }
    const int value = VmImpl::Integer(state, 2, spec.min, spec.max);
    if ((static_cast<std::int64_t>(value) - spec.min) % spec.step != 0 && value != spec.initial)
    {
        luaL_error(state, "value is off step");
    }
    return value;
}

void PushSetting(lua_State* state, const Setting& spec, int value)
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

} // namespace

int VmImpl::SyncSetting(lua_State* state)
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

namespace
{
int LuaSetting(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const auto rows = self.m_menu.rows();
    const auto it = std::ranges::find(rows, VmImpl::Text(state, 1), &Setting::key);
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

int LuaText(lua_State* state)
{
    auto& self = VmImpl::Self(state);
    const char* key = VmImpl::Text(state, 1);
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
    const char* value = VmImpl::Text(state, 2);
    if (!self.HasCapability("text.write") ||
        (!self.m_in_load && !self.m_in_data_stage && !self.m_limits.allow_runtime_hooks))
    {
        luaL_error(state, "text.patch requires text.write during load");
    }
    if (!self.m_valid_text(key, value))
    {
        luaL_error(state, "invalid translation");
    }
    self.m_text[key] = value;
    return 0;
}

void RegisterRecordExtensions(lua_State* state, const VmImpl& self)
{
    constexpr std::array kFunctions{luaL_Reg{"read", LuaRead},
                                    luaL_Reg{"patch", LuaPatch},
                                    luaL_Reg{"table_info", VmImpl::LuaDataTableInfo},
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

} // namespace

int VmImpl::RegisterExtensions(lua_State* state)
{
    auto& self = Self(state);
    lua_newtable(state);
    lua_pushcfunction(state, LuaDataStage, "data_stage");
    lua_setfield(state, -2, "data_stage");
    lua_pushcfunction(state, LuaProtoGet, "proto_get");
    lua_setfield(state, -2, "proto_get");
    lua_pushcfunction(state, LuaProtoSet, "proto_set");
    lua_setfield(state, -2, "proto_set");
    lua_pushcfunction(state, LuaProtoPatch, "proto_patch");
    lua_setfield(state, -2, "proto_patch");
    lua_pushcfunction(state, LuaProtoRemove, "proto_remove");
    lua_setfield(state, -2, "proto_remove");
    lua_pushcfunction(state, LuaProtoRestore, "proto_restore");
    lua_setfield(state, -2, "proto_restore");
    lua_pushcfunction(state, LuaProtoIds, "proto_ids");
    lua_setfield(state, -2, "proto_ids");
    lua_pushcfunction(state, LuaProtoCategories, "proto_categories");
    lua_setfield(state, -2, "proto_categories");
    lua_pushcfunction(state, LuaProtoCount, "proto_count");
    lua_setfield(state, -2, "proto_count");
    lua_pushcfunction(state, LuaProtoGeneration, "proto_generation");
    lua_setfield(state, -2, "proto_generation");
    lua_pushcfunction(state, LuaProtoOnChange, "proto_on_change");
    lua_setfield(state, -2, "proto_on_change");
    lua_pushcfunction(state, LuaProtoIsTombstoned, "proto_is_tombstoned");
    lua_setfield(state, -2, "proto_is_tombstoned");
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

} // namespace modding
