#include "features/mods/v1/manifest.h"
#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace
{
using namespace modding::v1;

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

bool NestedCalls()
{
    std::array<int, 2> values{};
    Manifest menu;
    const VmConfig config{.menu = {[&]() -> std::span<const Setting> { return menu.settings; },
                                   [&](std::size_t key) { return values.at(key); },
                                   [&](std::size_t key, int value) { values.at(key) = value; },
                                   [&](std::string_view text)
                                   { return AppendSetting(menu, text); }}};
    auto vm = Vm::Create(config);
    if (!vm)
    {
        return false;
    }
    auto loaded = (*vm)->Load("callback", kCallbacks);
    if (!loaded)
    {
        std::fprintf(stderr, "%s\n", loaded.error().c_str());
        return false;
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
    return result && result->value == 4 && calls == 1 && values[0] == 1 &&
           (*vm)->Notify("menu.action", std::array<std::int64_t, 1>{1}, false) &&
           (*vm)->SerializeStorage() == "clicked=b:1\n";
}

bool Storage()
{
    auto vm = Vm::Create({});
    if (!vm || !(*vm)->Load("keys", R"(mods.storage["a\\=b\0c"]="x\ny"; mods.storage.loads=1)"))
    {
        return false;
    }
    const auto encoded = (*vm)->SerializeStorage();
    return (*vm)->RestoreStorage(encoded) && (*vm)
                                                 ->Load("roundtrip", R"(
            assert(mods.storage["a\\=b\0c"]=="x\ny")
            mods.storage.loads += 1
            assert(mods.storage.loads==2)
        )")
                                                 .has_value();
}

bool AllocationLimits()
{
    constexpr auto kQuota = 512UZ * 1024;
    const VmConfig config{.limits = {kQuota, 10000}};
    const std::string large(kQuota * 2, 'A');
    auto global = Vm::Create(config);
    auto restore = Vm::Create(config);
    auto replace = Vm::Create(config);
    return global && restore && replace && !(*global)->Filter(large, 1, 0, 10) &&
           (*global)->Disabled() && !(*restore)->RestoreStorage("key=s:" + large) &&
           (*restore)->Disabled() && (*replace)->Load("quota", R"(
            for i=1,64 do mods.on("x",function() end) end
            assert(not pcall(mods.on,"x",function() end))
            mods.func("oom",{replace=function() return #string.rep("x",1048576) end})
        )") &&
           !(*replace)->CallFuncReplace("oom", {}, {}) && (*replace)->Disabled();
}

bool Reload()
{
    const std::map<std::string, std::string> modules{{"a.luau", "return require('a')"}};
    CModRuntime runtime;
    ModLoadRequest request{.id = "test",
                           .control_source = R"(
        assert(not pcall(require,"a"))
        mod.filter("scale",function(value) return value*2 end)
    )",
                           .config = {.scripts = &modules}};
    if (!runtime.AddMod(request))
    {
        return false;
    }
    request.control_source = "error('invalid edit')";
    return !runtime.ReloadMod(request) && runtime.Filter("scale", 2, {}, 0, 10) == 4;
}
}

bool CheckPlacementRejections()
{
    Manifest bad;
    return !AppendSetting(bad, R"(key="bad1"
type="toggle"
label="Bad"
placement="../bad")") &&
           !AppendSetting(bad, R"(key="bad2"
type="toggle"
label="Bad"
placement="page:audio"
menu_group="audio")") &&
           !AppendSetting(bad, R"(key="bad3"
type="toggle"
label="Bad"
placement="page:audio"
order=100001)") &&
           !AppendSetting(bad, R"(key="bad4"
type="toggle"
label="Bad"
parent="placed"
placement="page:audio")") &&
           !AppendSetting(bad, R"(key="bad5"
type="toggle"
label="Bad"
menu_group="page:audio")") &&
           !AppendSetting(bad, R"(key="bad6"
type="toggle"
label="Bad"
section="")");
}

bool CheckPlacementManifestFields()
{
    Manifest info;
    if (!AppendSetting(info, R"(key="placed"
type="toggle"
label="Placed"
default=false
placement="page:audio"
order=7
section="Mod Extras"
help="Placed row help")"))
    {
        return false;
    }
    if (!AppendSetting(info, R"(key="alias"
type="toggle"
label="Alias"
default=true
menu_group="audio"
order=-3
visible_when={placed=true})"))
    {
        return false;
    }
    if (info.settings.size() != 2U)
    {
        return false;
    }
    const Setting& placed = info.settings[0];
    const Setting& alias = info.settings[1];
    if (placed.placement != "page:audio" || placed.order != 7 || placed.section != "Mod Extras" ||
        placed.help != "Placed row help" || alias.placement != "menu_group:audio" ||
        alias.order != -3 || !alias.visible_when || alias.visible_when->index != 0U)
    {
        return false;
    }
    return CheckPlacementRejections();
}

bool CheckPlacementLuaFields()
{
    Manifest menu;
    std::array<int, 8> values{};
    const VmConfig config{.menu = {[&]() -> std::span<const Setting> { return menu.settings; },
                                   [&](std::size_t key) { return values.at(key); },
                                   [&](std::size_t key, int value) { values.at(key) = value; },
                                   [&](std::string_view text)
                                   { return AppendSetting(menu, text); }}};
    auto vm = Vm::Create(config);
    if (!vm)
    {
        return false;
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
    if (!loaded || menu.settings.size() != 2U)
    {
        if (!loaded)
        {
            std::fprintf(stderr, "%s\n", loaded.error().c_str());
        }
        return false;
    }
    const Setting& lua_placed = menu.settings[0];
    const Setting& lua_alias = menu.settings[1];
    return lua_placed.label == "Lua Placed" && lua_placed.placement == "page:audio" &&
           lua_placed.order == 12 && lua_placed.section == "Lua Extras" &&
           lua_placed.help == "Lua placement help" && lua_alias.placement == "menu_group:audio" &&
           lua_alias.order == -2 && lua_alias.visible_when && lua_alias.visible_when->index == 0U;
}

bool PlacementFields()
{
    return CheckPlacementManifestFields() && CheckPlacementLuaFields();
}

int main()
{
    const std::array tests{NestedCalls, Storage, AllocationLimits, Reload, PlacementFields};
    for (std::size_t i = 0; i < tests.size(); ++i)
    {
        if (!tests[i]())
        {
            std::fprintf(stderr, "script test %zu failed\n", i);
            return 1;
        }
    }
    return 0;
}
