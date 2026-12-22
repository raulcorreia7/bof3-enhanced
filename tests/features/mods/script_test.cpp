#include "features/mods/script/manifest.h"
#include "features/mods/script/runtime.h"
#include "features/mods/script/vm.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace modding;

constexpr std::string_view kCallbacks = R"(
        ui.menu.toggle({key="visible",label="Visible",default=false})
        ui.menu.button({key="test",label="Test",enabled_when={visible=true}},function()
            mod.storage.clicked=mod.settings.get("visible")
        end)
        assert(not pcall(ui.menu.page,{key="loop",label="loop",parent="loop"}))
        local function late()
            assert(not pcall(mod.on,"inner",late))
            assert(not pcall(mod.filter,"adjust",late))
            assert(not pcall(mod.func,"wrap",{pre=late}))
        end
        mod.on("inner", late)
        mod.filter("adjust",function(x) late() return x+1 end)
        for i=1,2000 do
            mod.func("wrap",{pre=function() return i end})
        end
        mod.func("wrap",{replace=function(original)
            late()
            mod.settings.set("visible",true)
            for _,x in {0/0, math.huge,-math.huge,2^63,1.5} do
                assert(not pcall(original,x))
            end
            return original(2)+1
        end})
    )";

TEST_CASE("mods script: nested calls")
{
    std::array<int, 2> values{};
    Manifest menu;
    const VmConfig config{.menu = {[&]() -> std::span<const Setting> { return menu.settings; },
                                   [&](std::size_t key) { return values.at(key); },
                                   [&](std::size_t key, int value) { values.at(key) = value; },
                                   [&](std::string_view text)
                                   { return AppendSetting(menu, text); }}};
    auto vm = Vm::Create(config);
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    auto loaded = (*vm)->Load("callback", kCallbacks);
    if (!loaded)
    {
        CHECK_MESSAGE(loaded.has_value(), loaded.error());
        return;
    }
    int calls = 0;
    const auto result = (*vm)->CallFuncReplace(
        "wrap", {},
        [&](auto args)
        {
            ++calls;
            if (!(*vm)->Notify("inner", {}, false) || values[0] != 0)
            {
                return -1;
            }
            return static_cast<int>((*vm)->Filter("adjust", args[0], 0, 10).value_or(-1));
        });
    CHECK(result.has_value());
    if (!result)
    {
        return;
    }
    CHECK(result->value == 4);
    CHECK(calls == 1);
    CHECK(values[0] == 1);
    CHECK((*vm)->Notify("menu.action", std::array<std::int64_t, 1>{1}, false));
    CHECK((*vm)->SerializeStorage() == "clicked=b:1\n");
}

TEST_CASE("mods script: storage")
{
    auto vm = Vm::Create({});
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    const auto loaded =
        (*vm)->Load("keys", R"(mods.storage["a\\=b\0c"]="x\ny"; mods.storage.loads=1)");
    CHECK(loaded.has_value());
    if (!loaded)
    {
        return;
    }
    const auto encoded = (*vm)->SerializeStorage();
    const bool restored = (*vm)->RestoreStorage(encoded);
    CHECK(restored);
    if (!restored)
    {
        return;
    }
    const auto roundtrip = (*vm)->Load("roundtrip", R"(
            assert(mods.storage["a\\=b\0c"]=="x\ny")
            mods.storage.loads += 1
            assert(mods.storage.loads==2)
        )");
    CHECK(roundtrip.has_value());
}

TEST_CASE("mods script: allocation limits")
{
    constexpr auto kQuota = 512UZ * 1024;
    const VmConfig config{.limits = {kQuota, 10000}};
    const std::string large(kQuota * 2, 'A');
    auto global = Vm::Create(config);
    auto restore = Vm::Create(config);
    auto replace = Vm::Create(config);
    CHECK(global.has_value());
    CHECK(restore.has_value());
    CHECK(replace.has_value());
    if (!global || !restore || !replace)
    {
        return;
    }
    CHECK(!(*global)->Filter(large, 1, 0, 10));
    CHECK((*global)->Disabled());
    CHECK(!(*restore)->RestoreStorage("key=s:" + large));
    CHECK((*restore)->Disabled());
    const auto loaded = (*replace)->Load("quota", R"(
            for i=1,64 do mods.on("x",function() end) end
            assert(not pcall(mods.on,"x",function() end))
            mods.func("oom",{replace=function() return #string.rep("x",1048576) end})
        )");
    CHECK(loaded.has_value());
    if (!loaded)
    {
        return;
    }
    CHECK(!(*replace)->CallFuncReplace("oom", {}, {}));
    CHECK((*replace)->Disabled());
}

TEST_CASE("mods script: reload")
{
    const std::map<std::string, std::string> modules{{"a.luau", "return require('a')"}};
    CModRuntime runtime;
    ModLoadRequest request{.id = "test",
                           .control_source = R"(
        assert(not pcall(require,"a"))
        mod.filter("scale",function(value) return value*2 end)
    )",
                           .config = {.scripts = &modules}};
    const bool added = static_cast<bool>(runtime.AddMod(request));
    CHECK(added);
    if (!added)
    {
        return;
    }
    request.control_source = "error('invalid edit')";
    CHECK(!runtime.ReloadMod(request));
    CHECK(runtime.Filter("scale", 2, {}, 0, 10) == 4);
}

void CheckPlacementRejections()
{
    Manifest bad;
    CHECK(!AppendSetting(bad, R"(key="bad1"
type="toggle"
label="Bad"
placement="../bad")"));
    CHECK(!AppendSetting(bad, R"(key="bad2"
type="toggle"
label="Bad"
placement="page:audio"
menu_group="audio")"));
    CHECK(!AppendSetting(bad, R"(key="bad3"
type="toggle"
label="Bad"
placement="page:audio"
order=100001)"));
    CHECK(!AppendSetting(bad, R"(key="bad4"
type="toggle"
label="Bad"
parent="placed"
placement="page:audio")"));
    CHECK(!AppendSetting(bad, R"(key="bad5"
type="toggle"
label="Bad"
menu_group="page:audio")"));
    CHECK(!AppendSetting(bad, R"(key="bad6"
type="toggle"
label="Bad"
section="")"));
}

TEST_CASE("mods script: manifest placement fields")
{
    Manifest info;
    const bool placed_added = AppendSetting(info, R"(key="placed"
type="toggle"
label="Placed"
default=false
placement="page:audio"
order=7
section="Mod Extras"
help="Placed row help")");
    CHECK(placed_added);
    if (!placed_added)
    {
        return;
    }
    const bool alias_added = AppendSetting(info, R"(key="alias"
type="toggle"
label="Alias"
default=true
menu_group="audio"
order=-3
visible_when={placed=true})");
    CHECK(alias_added);
    if (!alias_added)
    {
        return;
    }
    CHECK(info.settings.size() == 2U);
    if (info.settings.size() != 2U)
    {
        return;
    }
    const Setting& placed = info.settings[0];
    const Setting& alias = info.settings[1];
    CHECK(placed.placement == "page:audio");
    CHECK(placed.order == 7);
    CHECK(placed.section == "Mod Extras");
    CHECK(placed.help == "Placed row help");
    CHECK(alias.placement == "menu_group:audio");
    CHECK(alias.order == -3);
    CHECK(alias.visible_when.has_value());
    if (alias.visible_when)
    {
        CHECK(alias.visible_when->index == 0U);
    }
    CheckPlacementRejections();
}

TEST_CASE("mods script: lua placement fields")
{
    Manifest menu;
    std::array<int, 8> values{};
    const VmConfig config{.menu = {[&]() -> std::span<const Setting> { return menu.settings; },
                                   [&](std::size_t key) { return values.at(key); },
                                   [&](std::size_t key, int value) { values.at(key) = value; },
                                   [&](std::string_view text)
                                   { return AppendSetting(menu, text); }}};
    auto vm = Vm::Create(config);
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    const auto loaded = (*vm)->Load("placement", R"(
        ui.menu.toggle({key="placed",label="Lua Placed",default=false,
            placement="page:audio",order=12,section="Lua Extras",
            help="Lua placement help"})
        ui.menu.toggle({key="alias",label="Lua Alias",default=true,menu_group="audio",
            visible_when={placed=true},order=-2})
        assert(not pcall(ui.menu.toggle,{key="bad",label="Bad",placement="../bad"}))
        assert(mod.settings.get("placed")==false)
    )");
    if (!loaded)
    {
        CHECK_MESSAGE(loaded.has_value(), loaded.error());
        return;
    }
    CHECK(menu.settings.size() == 2U);
    if (menu.settings.size() != 2U)
    {
        return;
    }
    const Setting& lua_placed = menu.settings[0];
    const Setting& lua_alias = menu.settings[1];
    CHECK(lua_placed.label == "Lua Placed");
    CHECK(lua_placed.placement == "page:audio");
    CHECK(lua_placed.order == 12);
    CHECK(lua_placed.section == "Lua Extras");
    CHECK(lua_placed.help == "Lua placement help");
    CHECK(lua_alias.placement == "menu_group:audio");
    CHECK(lua_alias.order == -2);
    CHECK(lua_alias.visible_when.has_value());
    if (lua_alias.visible_when)
    {
        CHECK(lua_alias.visible_when->index == 0U);
    }
}

TEST_CASE("mods script: full api.luau two-stage lifecycle and data:extend")
{
    const std::map<std::string, std::string> scripts{
        {"helper.luau", "return 40"},
    };
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "full",
            .version = "1.0",
            .control_source = R"(
                assert(data.stage == "control")
                assert(data.raw.items[10].price == 42)
                assert(not pcall(function() data.raw.items[10] = { price = 1 } end))
                mod.filter("scale", function() return data.raw.items[10].price end)
            )",
            .data_source = R"(
                assert(data.stage == "data")
                local base = require("helper")
                data:extend({
                    { type = "items", id = 10, price = base },
                })
            )",
            .data_updates_source = R"(
                assert(data.stage == "data-updates")
                data.raw.items[10] = { price = data.raw.items[10].price + 1 }
            )",
            .data_final_fixes_source = R"(
                assert(data.stage == "data-final-fixes")
                data.raw.items[10] = { price = data.raw.items[10].price + 1 }
            )",
            .config = {.scripts = &scripts},
        },
    };
    CModRuntime runtime;
    const auto errors = runtime.LoadAll(requests);
    CHECK(errors.empty());
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 42);
}
} // namespace
