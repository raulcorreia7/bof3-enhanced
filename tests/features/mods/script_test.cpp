#include "engine/modding/script/manifest.h"
#include "engine/modding/script/runtime.h"
#include "engine/modding/script/vm.h"
#include "engine/modding/script_session.h"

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
    const VmConfig config{
        .limits = {.heap_bytes = kQuota, .interrupts = 10000, .max_hooks_per_api = 64U}};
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
    ModScriptRuntime runtime;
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
    ModScriptRuntime runtime;
    const auto errors = runtime.LoadAll(requests);
    for (const auto& e : errors)
    {
        MESSAGE("settings test err: ", e.id, "/", e.stage, ": ", e.message);
    }
    CHECK(errors.empty());
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 42);
}

TEST_CASE("mods script: structured events, haptics, lighting, error isolation and budget")
{
    struct RecordingActions final : public IModActions
    {
        [[nodiscard]] bool LevelLocked(int /*level*/) const override { return false; }

        void SetLevelLocked(int /*level*/, bool /*locked*/) override {}

        void RestoreParty(int /*hp_pct*/, int /*ap_pct*/) override {}

        void GrantItem(int /*category*/, int /*id*/, int /*count*/) override {}

        void Message(std::string_view /*text*/) override {}

        void Cue(std::string_view /*name*/) override {}

        void SetFlag(int /*id*/, bool /*value*/) override {}

        [[nodiscard]] VictoryFacts Victory() const override { return {}; }

        void Log(LogSeverity sev, std::string_view msg) override
        {
            if (sev == LogSeverity::Error)
            {
                errors.emplace_back(msg);
            }
        }

        void HapticsPlay(std::string_view profile, float intensity) override
        {
            profiles.emplace_back(profile);
            profile_scales.push_back(intensity);
        }

        void HapticsPlayEnvelope(const HapticEnvelopeSpec& spec) override
        {
            envelopes.push_back(spec);
        }

        std::uint32_t RenderTriggerImpulse(const RenderLightImpulseSpec& spec) override
        {
            impulses.push_back(spec);
            return static_cast<std::uint32_t>(impulses.size());
        }

        std::vector<std::string> errors;
        std::vector<std::string> profiles;
        std::vector<float> profile_scales;
        std::vector<HapticEnvelopeSpec> envelopes;
        std::vector<RenderLightImpulseSpec> impulses;
    };

    RecordingActions actions;
    Limits limits{};
    limits.max_events_per_frame = 2U;
    auto vm = Vm::Create(VmConfig{.limits = limits, .actions = &actions});
    CHECK(vm.has_value());
    if (!vm.has_value())
    {
        return;
    }

    const auto loaded = (*vm)->Load("sdk_events", R"(
        assert(events ~= nil and haptics ~= nil and lighting ~= nil)

        local seen = 0
        local last_spell = 0
        local last_elem = 0
        local last_boss = false

        local bad_handle = events.on("battle.spell_cast", function(ev)
            error("intentional listener fault")
        end)
        local good_handle = events.on("battle.spell_cast", function(ev)
            seen += 1
            last_spell = ev.spell_id
            last_elem = ev.element_mask
            last_boss = ev.boss_flag
            haptics.play("fire_crackle", 0.8)
            haptics.play({
                priority = 6,
                cooldown_ms = 40,
                duck_background = true,
                keyframes = {
                    { low = 0.7, high = 0.3, ms = 30 },
                    { low = 0.2, high = 0.1, ms = 40 },
                },
            })
            local id = lighting.pulse({ preset = "fire", x = 160, y = 120, scale = 1.25 })
            assert(id > 0)
        end)
        assert(bad_handle > 0 and good_handle > bad_handle)

        local removable = events.on("*", function(ev) end)
        assert(events.off(removable) == true)
        assert(events.off(removable) == false)

        mods.storage.get_seen = function() return seen end
        mods.storage.get_spell = function() return last_spell end
        mods.storage.get_elem = function() return last_elem end
        mods.storage.get_boss = function() return last_boss end
    )");
    if (!loaded.has_value())
    {
        CHECK_MESSAGE(loaded.has_value(), loaded.error());
        return;
    }
    CHECK((*vm)->StructuredListenerCount() == 2U);

    StructuredEvent ev{
        .kind = "battle.spell_cast",
        .cue = 0U,
        .category = 0U,
        .style = 1U,
        .intensity = 0.9F,
        .spell_id = 42U,
        .element_mask = 0x04U,
        .ability_category = 2U,
        .power = 85U,
        .combo_step = 3U,
        .actor_slot = 0U,
        .surface_type = 1U,
        .aoe = true,
        .boss_flag = true,
        .damage_ratio = 0.5F,
    };

    (*vm)->BeginEventFrame();
    CHECK((*vm)->DispatchStructuredEvent(ev) == 1U);
    CHECK((*vm)->DispatchStructuredEvent(ev) == 1U);
    // Third event hits per-frame budget of 2.
    CHECK((*vm)->DispatchStructuredEvent(ev) == 0U);
    CHECK(actions.errors.size() == 2U);
    CHECK(actions.profiles.size() == 2U);
    CHECK(actions.profiles[0] == "fire_crackle");
    CHECK(actions.profile_scales[0] == doctest::Approx(0.8F));
    CHECK(actions.envelopes.size() == 2U);
    CHECK(actions.envelopes[0].keyframe_count == 2U);
    CHECK(actions.envelopes[0].duck_background);
    CHECK(actions.impulses.size() == 2U);
    CHECK(actions.impulses[0].preset == "fire");
    CHECK(actions.impulses[0].x == doctest::Approx(160.0F));
    CHECK(actions.impulses[0].scale == doctest::Approx(1.25F));

    // New frame resets the budget cleanly.
    (*vm)->BeginEventFrame();
    CHECK((*vm)->DispatchStructuredEvent(ev) == 1U);
}

TEST_CASE("mods script: weather and particles SDK hooks and render.write gate")
{
    struct WeatherActions final : public IModActions
    {
        [[nodiscard]] bool LevelLocked(int /*level*/) const override { return false; }

        void SetLevelLocked(int /*level*/, bool /*locked*/) override {}

        void RestoreParty(int /*hp_pct*/, int /*ap_pct*/) override {}

        void GrantItem(int /*category*/, int /*id*/, int /*count*/) override {}

        void Message(std::string_view /*text*/) override {}

        void Cue(std::string_view /*name*/) override {}

        void SetFlag(int /*id*/, bool /*value*/) override {}

        [[nodiscard]] VictoryFacts Victory() const override { return {}; }

        void Log(LogSeverity /*sev*/, std::string_view /*msg*/) override {}

        void WeatherSet(const WeatherSpec& spec) override { global_weather = spec; }

        void WeatherClear() override { global_weather = {}; }

        [[nodiscard]] WeatherSpec WeatherGet(std::uint16_t area_id) const override
        {
            return area_id == 7U ? area_weather : global_weather;
        }

        void WeatherSetArea(std::uint16_t area_id, const WeatherSpec& spec) override
        {
            if (area_id == 7U)
            {
                area_weather = spec;
            }
        }

        void WeatherClearArea(std::uint16_t area_id) override
        {
            if (area_id == 7U)
            {
                area_weather = {};
            }
        }

        std::size_t ParticlesEmit(const ParticleEmitSpec& spec) override
        {
            last_emit = spec;
            particle_count += spec.count;
            return spec.count;
        }

        void ParticlesClear() override { particle_count = 0U; }

        [[nodiscard]] std::size_t ParticlesCount() const override { return particle_count; }

        WeatherSpec global_weather{};
        WeatherSpec area_weather{};
        ParticleEmitSpec last_emit{};
        std::size_t particle_count = 0U;
    };

    WeatherActions actions;
    // Without render.write capability, read-only calls succeed and mutators fail loudly.
    auto ro_vm = Vm::Create(VmConfig{.actions = &actions});
    CHECK(ro_vm.has_value());
    if (!ro_vm.has_value())
    {
        return;
    }
    const auto ro_load = (*ro_vm)->Load("weather_ro", R"(
        assert(weather.get().preset == "clear")
        assert(particles.count() == 0)
        local ok1 = pcall(function() weather.set("rain") end)
        local ok2 = pcall(function() particles.emit({kind="ember", count=3}) end)
        assert(not ok1 and not ok2)
    )");
    if (!ro_load.has_value())
    {
        CHECK_MESSAGE(ro_load.has_value(), ro_load.error());
    }

    // With render.write capability, all weather and particle calls round-trip cleanly.
    constexpr std::array<std::string_view, 1> kRenderCaps = {"render.write"};
    auto rw_vm =
        Vm::Create(VmConfig{.grants = Grants{.capabilities = kRenderCaps}, .actions = &actions});
    CHECK(rw_vm.has_value());
    if (!rw_vm.has_value())
    {
        return;
    }
    const auto rw_load = (*rw_vm)->Load("weather_rw", R"(
        assert(weather ~= nil and particles ~= nil)
        weather.set({preset="storm", intensity=1.4, wind_x=-0.2, tint_rgb=0x90B0FF, light_gain=1.2})
        assert(weather.get().preset == "storm")
        assert(weather.get().enabled == true)
        weather.set_area(7, "snow")
        assert(weather.get(7).preset == "snow")
        local n = particles.emit({kind="chrysm_sparkle", layer="effect_front", count=12, emissive=1.5, color=0x50E0FF})
        assert(n == 12 and particles.count() == 12)
        weather.clear_area(7)
        assert(weather.get(7).preset == "clear")
        particles.clear()
        assert(particles.count() == 0)
        weather.clear()
        assert(weather.get().preset == "clear")
    )");
    if (!rw_load.has_value())
    {
        CHECK_MESSAGE(rw_load.has_value(), rw_load.error());
    }
    CHECK(actions.last_emit.kind == "chrysm_sparkle");
    CHECK(actions.last_emit.layer == "effect_front");
    CHECK(actions.last_emit.color_rgb == 0x50E0FFU);
}

TEST_CASE("mods script: settings.luau stage runs before data.luau")
{
    const std::map<std::string, std::string> empty_scripts;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "cfg_mod",
            .version = "1.0",
            .control_source = R"(
                assert(data.stage == "control")
                assert(data.raw.settings["exp_rate"].value == 3)
                assert(data.raw.items["sword"].power == 30)
                mod.filter("scale", function() return data.raw.items["sword"].power end)
            )",
            .settings_source = R"(
                assert(data.stage == "settings")
                data:extend({
                    { type = "settings", id = "exp_rate", value = 3 },
                })
            )",
            .data_source = R"(
                assert(data.stage == "data")
                local mult = data.raw.settings["exp_rate"].value
                data:extend({
                    { type = "items", id = "sword", power = 10 * mult },
                })
            )",
            .config = {.scripts = &empty_scripts},
        },
    };
    ModScriptRuntime runtime;
    const auto errors = runtime.LoadAll(requests);
    CHECK(errors.empty());
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 30);
}

TEST_CASE("mods script: cross-mod RPC discovery (has_export, list_exports)")
{
    const std::map<std::string, std::string> empty_scripts;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "provider",
            .version = "1.0",
            .control_source = R"(
                mod.export("beta", function(x) return x + 1 end)
                mod.export("alpha", function(x) return x * 2 end)
            )",
            .config = {.scripts = &empty_scripts},
        },
        ModLoadRequest{
            .id = "consumer",
            .version = "1.0",
            .control_source = R"(
                assert(mod.api.has("mod.has_export"))
                assert(mod.api.has("mod.list_exports"))
                assert(mod.has_export("provider", "alpha") == true)
                assert(mod.has_export("provider", "beta") == true)
                assert(mod.has_export("provider", "missing") == false)
                assert(mod.has_export("absent", "alpha") == false)
                local names = mod.list_exports("provider")
                assert(#names == 2)
                assert(names[1] == "alpha")
                assert(names[2] == "beta")
                local empty = mod.list_exports("absent")
                assert(#empty == 0)
                mod.filter("scale", function(v) return mod.call("provider", "alpha", v) end)
            )",
            .config = {.scripts = &empty_scripts},
        },
    };
    ModScriptRuntime runtime;
    const auto errors = runtime.LoadAll(requests);
    CHECK(errors.empty());
    CHECK(runtime.HasModExport("provider", "alpha"));
    CHECK(!runtime.HasModExport("provider", "nope"));
    CHECK(runtime.ListModExports("provider") == std::vector<std::string>{"alpha", "beta"});
    CHECK(runtime.Filter("scale", 7, {}, 0, 100) == 14);
}

TEST_CASE("mods script: ReloadMod prevents cross-mod data-updates desync")
{
    const std::map<std::string, std::string> empty_scripts;
    ModLoadRequest mod_a{
        .id = "mod_a",
        .version = "1.0",
        .control_source = R"(
            mod.filter("scale", function() return data.raw.items["blade"].power end)
        )",
        .data_source = R"(
            data:extend({{ type = "items", id = "blade", power = 10 }})
        )",
        .config = {.scripts = &empty_scripts},
    };
    ModLoadRequest mod_b{
        .id = "mod_b",
        .version = "1.0",
        .data_updates_source = R"(
            local cur = data.raw.items["blade"].power
            data.raw.items["blade"] = { power = cur + 5 }
        )",
        .config = {.scripts = &empty_scripts},
    };
    ModScriptRuntime runtime;
    CHECK(runtime.LoadAll({mod_a, mod_b}).empty());
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 15);
    CHECK(runtime.DataStage().frozen);

    // Control-only edit takes fast path without unfreezing data stage.
    mod_a.control_source = R"(
        mod.filter("scale", function() return data.raw.items["blade"].power * 2 end)
    )";
    CHECK(!runtime.NeedsFullReload(mod_a));
    CHECK(runtime.ReloadMod(mod_a).has_value());
    CHECK(runtime.DataStage().frozen);
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 30);

    // Data-stage edit requires full reload and must not desync mod_b's data-updates.
    mod_a.data_source = R"(
        data:extend({{ type = "items", id = "blade", power = 20 }})
    )";
    CHECK(runtime.NeedsFullReload(mod_a));
    CHECK(!runtime.ReloadMod(mod_a).has_value());
    CHECK(runtime.DataStage().frozen);
    // Still coherent with previous data-updates state until LoadAll runs.
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 30);

    // Full reload re-runs data-updates across all mods in load order.
    CHECK(runtime.LoadAll({mod_a, mod_b}).empty());
    CHECK(runtime.Filter("scale", 0, {}, 0, 100) == 50);
}

TEST_CASE("mods script: ScriptSession slot storage serialization round-trips and rejects bad blobs")
{
    const ScriptBridge bridge{
        .specs = []() -> std::vector<HookSpec> { return {}; },
        .bind = [](IModRuntime*) { return true; },
        .records = {},
        .victory = []() { return VictoryFacts{}; },
    };
    ScriptSession session(bridge);
    const auto empty_blob = session.SerializeModStorage();
    CHECK(empty_blob.size() == 12UZ);
    CHECK(session.RestoreModStorage(empty_blob));
    std::array<std::byte, 4> bad{std::byte{'B'}, std::byte{'A'}, std::byte{'D'}, std::byte{'!'}};
    CHECK(!session.RestoreModStorage(bad));
    CHECK(session.RestoreModStorage({}));
}
} // namespace
