#include "engine/modding/script/runtime.h"
#include "engine/modding/script/vm.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding::test
{
namespace
{
constexpr std::size_t kSmallHeapBytes = 512UZ * 1024;
constexpr std::int64_t kRangeTen = 10;
constexpr std::int64_t kRangeHundred = 100;
constexpr std::int64_t kRangeThousand = 1000;
constexpr std::int64_t kSampleValue = 21;
constexpr std::int64_t kExpectedDouble = 42;
constexpr std::int64_t kArgFive = 5;
constexpr std::int64_t kArgSix = 6;
constexpr std::int64_t kArgSeven = 7;
constexpr std::uint64_t kSeed = 1337U;
constexpr std::size_t kPartySlots = 8;
constexpr int kRowSize = 4;
constexpr int kRowCount = 16;
constexpr int kArgThree = 3;
constexpr int kArgNine = 9;
constexpr int kHpHalf = 50;
constexpr int kApQuarter = 25;
constexpr std::int32_t kExpectedReplaced = 28;
constexpr std::int32_t kExpectedPreShort = 154;

class CFakeActions final : public IModActions
{
public:
    [[nodiscard]] bool LevelLocked(int character) const override
    {
        return character >= 0 && std::cmp_less(character, m_locked.size()) &&
               m_locked[static_cast<std::size_t>(character)];
    }

    void SetLevelLocked(int character, bool locked) override
    {
        if (character >= 0 && std::cmp_less(character, m_locked.size()))
        {
            m_locked[static_cast<std::size_t>(character)] = locked;
        }
    }

    void RestoreParty(int hp_percent, int ap_percent) override
    {
        last_hp = hp_percent;
        last_ap = ap_percent;
    }

    void GrantItem(int category, int item, int count) override
    {
        granted_category = category;
        granted_item = item;
        granted_count += count;
    }

    void Message(std::string_view text) override { messages.emplace_back(text); }

    void Cue(std::string_view id) override { cues.emplace_back(id); }

    void SetFlag(int flag, bool value) override
    {
        last_flag = flag;
        last_flag_value = value;
    }

    [[nodiscard]] VictoryFacts Victory() const override { return victory; }

    void Log(LogSeverity severity, std::string_view message) override
    {
        log_severities.push_back(severity);
        logs.emplace_back(message);
    }

    void Rumble(float low, float high, std::uint32_t ms) override
    {
        rumbles.push_back({low, high, ms});
    }

    void PlaySe(int id) override { played_se.push_back(id); }

    void Toast(std::string_view text, std::string_view style) override
    {
        toasts.emplace_back(std::string(text), std::string(style));
    }

    void Draw(const DrawCommand& command) override { draws.push_back(command); }

    [[nodiscard]] bool AssistsLocked() const override { return assists_locked; }

    [[nodiscard]] std::optional<std::string> ReadAsset(std::string_view /*mod_id*/,
                                                       std::string_view path) const override
    {
        if (path == "media/hello.txt")
        {
            return std::string("hello-asset");
        }
        return std::nullopt;
    }

    [[nodiscard]] std::vector<std::string> ListAssets(std::string_view /*mod_id*/,
                                                      std::string_view /*prefix*/) const override
    {
        return {"media/hello.txt"};
    }

    [[nodiscard]] std::optional<std::string> HostSettingGet(std::string_view id) const override
    {
        const auto it = host_settings.find(std::string(id));
        return it != host_settings.end() ? std::optional<std::string>(it->second) : std::nullopt;
    }

    bool HostSettingSet(std::string_view id, std::string_view value) override
    {
        if (assists_locked)
        {
            return false;
        }
        host_settings[std::string(id)] = std::string(value);
        return true;
    }

    [[nodiscard]] std::vector<std::string> HostSettingList() const override
    {
        std::vector<std::string> out;
        out.reserve(host_settings.size());
        for (const auto& [k, _] : host_settings)
        {
            out.push_back(k);
        }
        return out;
    }

    [[nodiscard]] HostInfo GetHostInfo() const override
    {
        return HostInfo{.version = "0.6.4",
                        .region = "US",
                        .serial = "SLUS-00422",
                        .developer_mode = true,
                        .vanilla = false,
                        .hardcore = assists_locked};
    }

    void SuppressInput(std::uint16_t mask) override { suppressed_mask |= mask; }

    void InjectInput(std::uint16_t mask) override { injected_mask |= mask; }

    bool RegisterDevRoomRecord(std::string_view /*mod_id*/, const DevRoomRecordSpec& spec,
                               int /*callback_id*/) override
    {
        dev_records.push_back(spec.id);
        return true;
    }

    bool RegisterDevRoomStation(std::string_view /*mod_id*/, const DevRoomStationSpec& spec,
                                int /*callback_id*/) override
    {
        dev_stations.push_back(spec.id);
        return true;
    }

    bool RegisterConsoleCommand(std::string_view /*mod_id*/, std::string_view name,
                                std::string_view /*help*/, int callback_id) override
    {
        console_cmds[std::string(name)] = callback_id;
        return true;
    }

    void RenderSetSpellRule(std::uint16_t module_id, const RenderSpellRuleSpec& rule) override
    {
        spell_rules[module_id] = rule;
    }

    void RenderClearSpellRule(std::uint16_t module_id) override { spell_rules.erase(module_id); }

    void RenderClearSpellRules() override { spell_rules.clear(); }

    void RenderSetGlowColors(const std::array<int, 4>& colors) override { glow_colors = colors; }

    [[nodiscard]] RenderAtmosphereSpec RenderGetAtmosphere() const override { return atmosphere; }

    void RenderSetAtmosphereOverride(const RenderAtmosphereSpec& patch) override
    {
        atmosphere = patch;
    }

    void RenderClearAtmosphereOverride() override { atmosphere = {}; }

    void RenderSetAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereSpec& patch) override
    {
        area_atmosphere[area_id] = patch;
    }

    void RenderClearAreaAtmosphere(std::uint16_t area_id) override
    {
        area_atmosphere.erase(area_id);
    }

    std::uint32_t RenderUpsertLight(const RenderDynamicLightSpec& light) override
    {
        const std::uint32_t id = light.id != 0U ? light.id : next_light_id++;
        dynamic_lights[id] = light;
        dynamic_lights[id].id = id;
        return id;
    }

    bool RenderRemoveLight(std::uint32_t id) override { return dynamic_lights.erase(id) > 0U; }

    void RenderClearLights() override { dynamic_lights.clear(); }

    std::uint32_t RenderAddVRAMLightRule(const RenderVRAMLightRuleSpec& rule) override
    {
        vram_rules.push_back(rule);
        return static_cast<std::uint32_t>(vram_rules.size());
    }

    void RenderClearVRAMLightRules() override { vram_rules.clear(); }

    void RenderSetMaterialProfile(std::string_view key, const RenderMaterialSpec& mat) override
    {
        materials[std::string(key)] = mat;
    }

    void RenderClearMaterialProfile(std::string_view key) override
    {
        materials.erase(std::string(key));
    }

    void RenderClearMaterialProfiles() override { materials.clear(); }

    void RenderReloadOverrides() override { ++render_reload_count; }

    std::map<std::uint16_t, RenderSpellRuleSpec> spell_rules;
    std::array<int, 4> glow_colors{-1, -1, -1, -1};
    RenderAtmosphereSpec atmosphere;
    std::map<std::uint16_t, RenderAtmosphereSpec> area_atmosphere;
    std::map<std::uint32_t, RenderDynamicLightSpec> dynamic_lights;
    std::uint32_t next_light_id = 1U;
    std::vector<RenderVRAMLightRuleSpec> vram_rules;
    std::map<std::string, RenderMaterialSpec> materials;
    int render_reload_count = 0;

    struct RumbleCall
    {
        float low = 0.0F;
        float high = 0.0F;
        std::uint32_t ms = 0U;
    };

    std::vector<RumbleCall> rumbles;
    std::vector<int> played_se;
    std::vector<std::pair<std::string, std::string>> toasts;
    std::vector<DrawCommand> draws;
    std::map<std::string, std::string> host_settings{{"video.scale", "2"}};
    std::vector<std::string> dev_records;
    std::vector<std::string> dev_stations;
    std::map<std::string, int> console_cmds;
    std::uint16_t suppressed_mask = 0U;
    std::uint16_t injected_mask = 0U;
    bool assists_locked = false;

    std::array<bool, kPartySlots> m_locked{};
    int last_hp = 0;
    int last_ap = 0;
    int granted_category = -1;
    int granted_item = -1;
    int granted_count = 0;
    int last_flag = -1;
    bool last_flag_value = false;
    VictoryFacts victory{.fallen = 1,
                         .wounded = 2,
                         .turns = static_cast<int>(kArgFive),
                         .battle_count = kArgNine,
                         .enemy_count = kArgThree};
    std::vector<std::string> messages;
    std::vector<std::string> cues;
    std::vector<std::string> logs;
    std::vector<LogSeverity> log_severities;
};

constexpr std::array kDefaultSpecs{
    HookSpec{.api = "reward.exp", .kind = HookKind::Value},
    HookSpec{.api = "battle.end", .kind = HookKind::Event, .cancel = false},
    HookSpec{.api = "field.interact", .kind = HookKind::Event, .cancel = true},
    HookSpec{.api = "game.saved", .kind = HookKind::Event, .cancel = false},
    HookSpec{.api = "battle.calc_damage", .kind = HookKind::Func},
    HookSpec{.api = "fixes.item_rollback", .kind = HookKind::Fix},
    HookSpec{.api = "features.always_run", .kind = HookKind::Feature},
    HookSpec{
        .api = "data.items", .kind = HookKind::Table, .row_size = kRowSize, .row_count = kRowCount},
};

bool ContainsText(const std::string& text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

TEST_CASE("modding vm: heap cap")
{
    auto vm = Vm::Create(VmConfig{.limits = Limits{.heap_bytes = kSmallHeapBytes}});
    CHECK(vm.has_value());
    const auto loaded = (*vm)->Load("heap", "local s = string.rep('x', 1024 * 1024)");
    CHECK_FALSE(static_cast<bool>(loaded));
    if (!loaded)
    {
        CHECK(ContainsText(loaded.error(), "memory limit of 524288 bytes"));
    }
}

TEST_CASE("modding vm: runaway loop interrupted")
{
    auto vm = Vm::Create(VmConfig{.limits = {.interrupts = 10000}});
    CHECK(vm.has_value());
    CHECK((*vm)
              ->Load("loop", "function spin(v) while true do pcall(function() end) end end\n"
                             "function same(v) return v end")
              .has_value());
    const auto spun = (*vm)->Filter("spin", 1, 0, kRangeTen);
    CHECK_FALSE(static_cast<bool>(spun));
    if (!spun)
    {
        CHECK(ContainsText(spun.error(), "interrupt budget of 10000 exceeded"));
    }
    CHECK((*vm)->Filter("same", kArgSeven, 0, kRangeTen) == kArgSeven);
}

TEST_CASE("modding vm: host libraries absent")
{
    auto vm = Vm::Create({});
    CHECK(vm.has_value());
    CHECK((*vm)
              ->Load("absent",
                     "function probe(v)\n"
                     "  if os or io or debug or math.random or loadstring or getfenv or setfenv "
                     "then return -1 end\n"
                     "  return v\n"
                     "end")
              .has_value());
    CHECK((*vm)->Filter("probe", kArgThree, 0, kRangeTen) == kArgThree);
}

TEST_CASE("modding vm: failed handler leaves value unchanged")
{
    CFakeActions actions;
    auto vm = Vm::Create(VmConfig{.actions = &actions});
    CHECK(vm.has_value());
    CHECK((*vm)
              ->Load("tx", "function boom(v) mods.log('a') error('boom') end\n"
                           "function wide(v) mods.log('b') return 1000 end\n"
                           "function double(v) mods.log('c') return v * 2 end")
              .has_value());
    CHECK(!(*vm)->Filter("boom", kArgFive, 0, kRangeHundred));
    CHECK(!(*vm)->Filter("wide", kArgSix, 0, kRangeHundred));
    CHECK(actions.logs.empty());
    CHECK((*vm)->Filter("double", kSampleValue, 0, kRangeHundred) == kExpectedDouble);
    CHECK(actions.logs.size() == 1U);
    if (!actions.logs.empty())
    {
        CHECK(actions.logs.front() == "c");
    }
}

TEST_CASE("modding vm: disabled after failures")
{
    auto vm = Vm::Create({});
    CHECK(vm.has_value());
    CHECK((*vm)
              ->Load("fail", "function boom(v) error('boom') end\n"
                             "function huge(v) return 2 ^ 63 end\n"
                             "function same(v) return v end")
              .has_value());
    CHECK(!(*vm)->Filter("boom", 1, 0, kRangeTen));
    CHECK(!(*vm)->Filter("huge", 1, INT64_MIN, INT64_MAX));
    CHECK((*vm)->Filter("same", 1, 0, kRangeTen) == 1);
    CHECK(!(*vm)->Filter("boom", 1, 0, kRangeTen));
    const auto disabled = (*vm)->Filter("same", 1, 0, kRangeTen);
    CHECK_FALSE(static_cast<bool>(disabled));
    if (!disabled)
    {
        CHECK(ContainsText(disabled.error(), "disabled after 3 failures"));
    }
}

TEST_CASE("modding vm: internals need consent")
{
    constexpr std::array<std::string_view, 1> kInternals{kInternalsCapability};
    constexpr std::array<std::string_view, 1> kPaths{"party.gold"};
    const std::string_view probe =
        "function has_internals(v) return internals and internals.has('party.gold') and 1 or 0 end";
    auto refused =
        Vm::Create(VmConfig{.grants = Grants{.capabilities = kInternals, .internals = kPaths}});
    auto consented = Vm::Create(VmConfig{
        .grants =
            Grants{.capabilities = kInternals, .internals_consent = true, .internals = kPaths}});
    CHECK(refused.has_value());
    CHECK(consented.has_value());
    if (!refused || !consented)
    {
        return;
    }
    CHECK((*refused)->Load("internals", probe).has_value());
    CHECK((*consented)->Load("internals", probe).has_value());
    CHECK((*refused)->Filter("has_internals", 0, 0, 1) == 0);
    CHECK((*consented)->Filter("has_internals", 0, 0, 1) == 1);
}

TEST_CASE("modding vm: events pre post and determinism")
{
    constexpr std::string_view kScript =
        "mods.on('battle.end', function(res) mods.log('end:' .. tostring(res)) return false end)\n"
        "mods.on('field.interact', function(target) return target ~= 5 end)\n"
        "mods.on('game.saved', function() mods.log('saved') end)\n";
    auto run_once = [&]()
    {
        CFakeActions actions;
        ModScriptRuntime runtime;
        CHECK(runtime
                  .AddMod(ModLoadRequest{.id = "ev",
                                         .version = "1.0",
                                         .control_source = std::string(kScript),
                                         .config =
                                             VmConfig{.specs = kDefaultSpecs, .actions = &actions}})
                  .has_value());
        const std::array<std::int64_t, 1> win{1};
        const std::array<std::int64_t, 1> blocked_target{kArgFive};
        const std::array<std::int64_t, 1> allowed_target{2};
        CHECK(!runtime.Notify("battle.end", win, false));
        CHECK(runtime.Notify("field.interact", blocked_target, true));
        CHECK(!runtime.Notify("field.interact", allowed_target, true));
        CHECK(!runtime.Notify("game.saved", {}, false));
        return actions.logs;
    };
    const auto first = run_once();
    const auto second = run_once();
    CHECK(first == second);
    CHECK(first.size() == 2U);
    if (first.size() == 2U)
    {
        CHECK(first[0] == "end:1");
        CHECK(first[1] == "saved");
    }
}

TEST_CASE("modding vm: filters load order and determinism")
{
    auto run_once = [&]()
    {
        ModScriptRuntime runtime;
        CHECK(runtime
                  .AddMod(ModLoadRequest{
                      .id = "first",
                      .version = "1.0",
                      .control_source =
                          "mods.filter('reward.exp', function(v, src) return v + src end)",
                      .config = VmConfig{.specs = kDefaultSpecs}})
                  .has_value());
        CHECK(runtime
                  .AddMod(ModLoadRequest{
                      .id = "second",
                      .version = "1.0",
                      .control_source =
                          "mods.filter('reward.exp', function(v, src) return v * 2 end)",
                      .config = VmConfig{.specs = kDefaultSpecs}})
                  .has_value());
        const std::array<std::int64_t, 1> args{kArgFive};
        return runtime.Filter("reward.exp", kRangeTen, args, 0, kRangeThousand);
    };
    const std::int64_t expected = (kRangeTen + kArgFive) * 2;
    const std::int64_t first = run_once();
    CHECK(first == expected);
    if (first == expected)
    {
        CHECK(run_once() == expected);
    }
}

TEST_CASE("modding vm: func hooks pre replace post")
{
    auto run_once = [&](std::int64_t attacker)
    {
        ModScriptRuntime runtime;
        CHECK(runtime
                  .AddMod(ModLoadRequest{
                      .id = "func-a",
                      .version = "1.0",
                      .control_source =
                          "mods.func('battle.calc_damage', {\n"
                          "  pre = function(a, t, e) if a == 9 then return 77 end return nil end,\n"
                          "  replace = function(orig, a, t, e) return orig(a, t, e) + 10 end,\n"
                          "  post = function(res, a, t, e) return res * 2 end,\n"
                          "})",
                      .config = VmConfig{.specs = kDefaultSpecs}})
                  .has_value());
        const std::array<std::int64_t, 3> args{attacker, 2, 1};
        const auto original = [](std::span<const std::int64_t> a)
        { return static_cast<std::int32_t>(a[0] + a[1] + a[2]); };
        return runtime.FuncCall("battle.calc_damage", args, original);
    };
    const auto replaced = run_once(1);
    const auto replaced_again = run_once(1);
    const auto pre_short = run_once(kArgNine);
    CHECK(replaced.handled);
    if (replaced.handled)
    {
        CHECK(replaced.value == kExpectedReplaced);
        CHECK(replaced_again.value == kExpectedReplaced);
    }
    CHECK(pre_short.handled);
    if (pre_short.handled)
    {
        CHECK(pre_short.value == kExpectedPreShort);
    }
}

TEST_CASE("modding vm: data stage and determinism")
{
    auto run_once = [&]()
    {
        ModScriptRuntime runtime;
        CHECK(runtime
                  .AddMod(ModLoadRequest{.id = "d1",
                                         .version = "1.0",
                                         .data_source = "data.override('data.items', 2, 'ABCD')",
                                         .config = VmConfig{.specs = kDefaultSpecs}})
                  .has_value());
        CHECK(runtime
                  .AddMod(ModLoadRequest{.id = "d2",
                                         .version = "1.0",
                                         .data_source = "data.override('data.items', 2, 'WXYZ')",
                                         .config = VmConfig{.specs = kDefaultSpecs}})
                  .has_value());
        CHECK(
            !runtime
                 .AddMod(ModLoadRequest{.id = "bad-stage",
                                        .version = "1.0",
                                        .control_source = "data.override('data.items', 0, 'AAAA')",
                                        .config = VmConfig{.specs = kDefaultSpecs}})
                 .has_value());
        const auto rows = runtime.Rows("data.items");
        CHECK(rows.size() == 1U);
        if (rows.size() == 1U)
        {
            CHECK(rows[0].index == 2U);
            CHECK(rows[0].bytes.size() == kRowSize);
            if (rows[0].bytes.size() == kRowSize)
            {
                CHECK(rows[0].bytes[0] == 'W');
            }
        }
        return runtime.ActiveModDigest();
    };
    const std::string first = run_once();
    const std::string second = run_once();
    CHECK(!first.empty());
    CHECK(first == second);
}

TEST_CASE("modding vm: toggles and unload baseline")
{
    ModScriptRuntime runtime;
    CHECK(runtime.Toggle("fixes.item_rollback") == -1);
    CHECK(runtime
              .AddMod(ModLoadRequest{.id = "t1",
                                     .version = "1.0",
                                     .control_source = "mods.toggle('fixes.item_rollback', true)",
                                     .config = VmConfig{.specs = kDefaultSpecs}})
              .has_value());
    CHECK(runtime
              .AddMod(ModLoadRequest{.id = "t2",
                                     .version = "1.0",
                                     .control_source = "mods.toggle('fixes.item_rollback', false)",
                                     .config = VmConfig{.specs = kDefaultSpecs}})
              .has_value());
    CHECK(runtime.Toggle("fixes.item_rollback") == 0);
    CHECK(runtime.RemoveMod("t2"));
    CHECK(runtime.Toggle("fixes.item_rollback") == 1);
    CHECK(runtime.RemoveMod("t1"));
    CHECK(runtime.Toggle("fixes.item_rollback") == -1);
    CHECK(runtime.ActiveModDigest().empty());
}

TEST_CASE("modding vm: accessors storage and rng determinism")
{
    constexpr std::array<std::string_view, 2> kCaps{"party.write", "inventory.write"};
    const std::array<SettingEntry, 1> settings{SettingEntry{"rate", std::int64_t{kSampleValue}}};
    CFakeActions actions;
    auto vm = Vm::Create(VmConfig{.grants = Grants{.capabilities = kCaps},
                                  .specs = kDefaultSpecs,
                                  .actions = &actions,
                                  .rng_seed = kSeed,
                                  .settings = settings});
    CHECK(vm.has_value());
    CHECK((*vm)
              ->Load("acc", "mods.on('battle.end', function()\n"
                            "  local v = game.victory()\n"
                            "  mods.storage.turns = v.turns\n"
                            "  mods.storage.roll = mods.rng(1, 100)\n"
                            "  mods.storage.rate = mods.settings.rate\n"
                            "  party.set_level_locked(0, not party.level_locked(0))\n"
                            "  party.restore(50, 25)\n"
                            "  inventory.grant(0, 3, 2)\n"
                            "  game.message('hi')\n"
                            "  game.cue('chime')\n"
                            "end)")
              .has_value());
    CHECK((*vm)->Notify("battle.end", {}, false).has_value());
    CHECK(actions.LevelLocked(0));
    CHECK(actions.last_hp == kHpHalf);
    CHECK(actions.last_ap == kApQuarter);
    CHECK(actions.granted_item == kArgThree);
    CHECK(actions.granted_count == 2);
    CHECK(actions.messages.size() == 1U);
    CHECK(actions.cues.size() == 1U);

    const std::string saved_storage = (*vm)->SerializeStorage();
    const std::uint64_t saved_rng = (*vm)->RngState();
    auto vm2 = Vm::Create(VmConfig{.grants = Grants{.capabilities = kCaps},
                                   .specs = kDefaultSpecs,
                                   .actions = &actions,
                                   .rng_seed = kSeed,
                                   .settings = settings});
    CHECK(vm2.has_value());
    if (!vm2)
    {
        return;
    }
    CHECK((*vm2)->RestoreStorage(saved_storage));
    (*vm2)->SetRngState(saved_rng);
    CHECK((*vm2)->SerializeStorage() == saved_storage);
    CHECK((*vm2)->RngState() == saved_rng);
}

TEST_CASE("modding vm: storage escapes and oom")
{
    auto vm = Vm::Create(VmConfig{.specs = kDefaultSpecs, .rng_seed = kSeed});
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    const std::string encoded = "a\\=b\\\\c\\nd\\0e=s:x\\=y\\\\z\\nw\\0v\n";
    CHECK((*vm)->RestoreStorage(encoded));
    CHECK((*vm)->SerializeStorage() == encoded);

    auto tight = Vm::Create(VmConfig{
        .limits = Limits{.heap_bytes = kSmallHeapBytes},
        .specs = kDefaultSpecs,
    });
    CHECK(tight.has_value());
    if (!tight)
    {
        return;
    }
    std::string huge_storage;
    const std::string payload(2048U, 'z');
    huge_storage.reserve(500U * (payload.size() + 24U));
    for (int i = 0; i < 500; ++i)
    {
        huge_storage += "k" + std::to_string(i) + "=s:" + std::to_string(i) + payload + "\n";
    }
    CHECK(!(*tight)->RestoreStorage(huge_storage));
    CHECK((*tight)->Disabled());
    CHECK(!(*tight)->Filter("reward.exp", kSampleValue, {}, 0, kSampleValue * 2).has_value());
}

TEST_CASE("modding vm: trampoline validation and reentrancy")
{
    CFakeActions actions;
    auto vm = Vm::Create(VmConfig{.specs = kDefaultSpecs, .actions = &actions, .id = "logtest"});
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    CHECK((*vm)
              ->Load("tramp", "mods.on('battle.end', function() game.cue('inner') end)\n"
                              "mods.func('battle.calc_damage', { replace = function(orig, mode)\n"
                              "  game.cue('outer')\n"
                              "  return orig(mode) + 1\n"
                              "end })")
              .has_value());
    const std::array<std::int64_t, 1> reenter_arg{10};
    const auto nested =
        (*vm)->CallFuncReplace("battle.calc_damage", reenter_arg,
                               [&](std::span<const std::int64_t> args) -> std::int32_t
                               {
                                   CHECK((*vm)->Notify("battle.end", {}, false).has_value());
                                   return static_cast<std::int32_t>(args[0] * 2);
                               });
    CHECK(nested.has_value());
    if (nested)
    {
        CHECK(nested->handled);
        if (nested->handled)
        {
            CHECK(nested->value == 21);
        }
    }
    CHECK(actions.cues.size() == 2U);
    if (actions.cues.size() == 2U)
    {
        CHECK(actions.cues[0] == "inner");
        CHECK(actions.cues[1] == "outer");
    }

    constexpr std::array<const char*, 4> kBadExprs{"0 / 0", "math.huge", "-math.huge", "1e30"};
    for (const char* expr : kBadExprs)
    {
        auto guard_vm = Vm::Create(VmConfig{.specs = kDefaultSpecs});
        const std::string src =
            std::string("mods.func('battle.calc_damage', { replace = function(orig) return orig(") +
            expr + ") end })";
        CHECK(guard_vm.has_value());
        if (guard_vm)
        {
            CHECK((*guard_vm)->Load("bad", src).has_value());
            const auto res = (*guard_vm)->CallFuncReplace(
                "battle.calc_damage", {},
                [](std::span<const std::int64_t>) -> std::int32_t { return 0; });
            CHECK(!res.has_value());
        }
    }
}

TEST_CASE("modding vm: large storage and log severity")
{
    CFakeActions actions;
    auto vm = Vm::Create(VmConfig{.specs = kDefaultSpecs, .actions = &actions, .id = "logtest"});
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    constexpr std::size_t kStorageSize = (2UZ * 1024UZ * 1024UZ) + 16UZ;
    const std::string huge_blob(kStorageSize, 'a');
    CHECK(!(*vm)->RestoreStorage(huge_blob));
    const auto encoded = "key=s:" + huge_blob + "\n";
    CHECK((*vm)->RestoreStorage(encoded));
    CHECK((*vm)->SerializeStorage() == encoded);

    CHECK((*vm)
              ->Load("logtest", "mods.on('field.interact', function()\n"
                                "  mods.log('hi')\n"
                                "  mods.log('careful', 'warn')\n"
                                "  mods.log('broken', 'error')\n"
                                "end)\n"
                                "mods.on('battle.end', function() error('boom') end)\n")
              .has_value());
    CHECK((*vm)->Notify("field.interact", {}, false).has_value());
    CHECK(!(*vm)->Notify("battle.end", {}, false).has_value());
    CHECK(actions.log_severities.size() == 4U);
    if (actions.log_severities.size() == 4U)
    {
        CHECK(actions.log_severities[0] == LogSeverity::Info);
        CHECK(actions.log_severities[1] == LogSeverity::Warn);
        CHECK(actions.log_severities[2] == LogSeverity::Error);
        CHECK(actions.log_severities[3] == LogSeverity::Warn);
    }
}

constexpr std::string_view kSdkAndHostAPISource = R"luau(
local Scaling = require("bof3/scaling")
local Rules = require("bof3/rules")
local Rng = require("bof3/rng")
local Haptics = require("bof3/haptics")
local State = require("bof3/state")
local Events = require("bof3/events")
local UI = require("bof3/ui")

assert(Scaling.percent(200, 125) == 250)
assert(Scaling.clamp_stat(999, 100) == 100)
assert(Rules.get_bool("missing", true) == true)
assert(State.increment("hits", 2) == 2)
assert(Events.has("input.rumble") == true)
assert(Events.has("audio.play_se") == true)
assert(Events.has("ui.toast") == true)
assert(Events.has("mod.emit") == true)

local s1 = Rng.stream("loot")
local s2 = Rng.stream("crit")
mods.storage.r_loot = s1:int(1, 1000000)
mods.storage.r_crit = s2:int(1, 1000000)
assert(s1:chance(0) == false and s1:chance(1) == true)

mods.on("battle.end", function()
    input.rumble(0.5, 2.0, 200)
    Haptics.play("crit", 0.5)
    audio.play_se(42)
    UI.warn("Watch out")
    mods.emit("demo:ping", { score = 99, tag = "ok", flag = true })
end)
)luau";

void TestCustomEventsAcrossMovedRuntime(CFakeActions& actions)
{
    ModScriptRuntime rt;
    CHECK(
        rt.AddMod(ModLoadRequest{
                      .id = "sender",
                      .version = "1.0.0",
                      .control_source = "mods.on('field.interact', function() "
                                        "mods.emit('bus:hello', { count = 7, label = 'hi' }) end)",
                      .config = {.specs = kDefaultSpecs, .actions = &actions, .id = "sender"},
                  })
            .has_value());
    CHECK(rt.AddMod(ModLoadRequest{
                        .id = "receiver",
                        .version = "1.0.0",
                        .control_source = "mods.on_custom('bus:hello', function(p) "
                                          "if p and p.count == 7 and p.label == 'hi' then "
                                          "ui.toast('got-it', 'success') end end)",
                        .config = {.specs = kDefaultSpecs, .actions = &actions, .id = "receiver"},
                    })
              .has_value());
    ModScriptRuntime moved(std::move(rt));
    CHECK(!moved.Notify("field.interact", {}, false));
    CHECK(actions.toasts.size() == 2U);
    if (actions.toasts.size() == 2U)
    {
        CHECK(actions.toasts[1].first == "got-it");
        CHECK(actions.toasts[1].second == "success");
    }
}

TEST_CASE("modding vm: host apis rng custom and sdk")
{
    CFakeActions actions;
    const std::map<std::string, std::string> empty_scripts;
    const VmConfig cfg{
        .specs = kDefaultSpecs,
        .actions = &actions,
        .rng_seed = kSeed,
        .scripts = &empty_scripts,
        .id = "sdk_a",
    };
    auto vm_a = Vm::Create(cfg);
    CHECK(vm_a.has_value());
    if (!vm_a)
    {
        return;
    }
    CHECK((*vm_a)->Load("sdk_a", kSdkAndHostAPISource).has_value());
    CHECK((*vm_a)->Notify("battle.end", {}, false).has_value());
    CHECK(actions.rumbles.size() == 2U);
    if (!actions.rumbles.empty())
    {
        CHECK(actions.rumbles[0].high <= 1.0F);
        CHECK(actions.rumbles[0].ms == 200U);
    }
    CHECK(actions.played_se.size() == 1U);
    if (actions.played_se.size() == 1U)
    {
        CHECK(actions.played_se[0] == 42);
    }
    CHECK(actions.toasts.size() == 1U);
    if (actions.toasts.size() == 1U)
    {
        CHECK(actions.toasts[0].first == "Watch out");
        CHECK(actions.toasts[0].second == "warn");
    }

    actions.assists_locked = true;
    CHECK((*vm_a)->Notify("battle.end", {}, false).has_value());
    CHECK(actions.rumbles.size() == 2U);
    CHECK(actions.played_se.size() == 1U);
    CHECK(actions.toasts.size() == 1U);
    actions.assists_locked = false;

    auto vm_b = Vm::Create(cfg);
    CHECK(vm_b.has_value());
    if (vm_b)
    {
        CHECK((*vm_b)->Load("sdk_b", kSdkAndHostAPISource).has_value());
        CHECK((*vm_a)->SerializeStorage() == (*vm_b)->SerializeStorage());
    }
    const auto storage = (*vm_a)->SerializeStorage();
    CHECK(storage.find("r_loot=") != std::string::npos);
    CHECK(storage.find("r_crit=") != std::string::npos);
    TestCustomEventsAcrossMovedRuntime(actions);
}

TEST_CASE("modding vm v2: dynamic hooks, chained replace, ipc, repl, canvas, host")
{
    CFakeActions actions;
    ModScriptRuntime runtime;
    const std::map<std::string, std::string> empty_scripts;
    static constexpr std::array<std::string_view, 1> kUnrestricted{"unrestricted"};
    const VmConfig cfg{
        .limits = Limits::Unblocked(),
        .grants = {kUnrestricted, true, kUnrestricted},
        .specs = kDefaultSpecs,
        .actions = &actions,
        .rng_seed = kSeed,
        .scripts = &empty_scripts,
    };

    // Mod A exports a function and registers a chained func.replace wrapper.
    const auto added_a = runtime.AddMod(ModLoadRequest{
        .id = "mod_a",
        .version = "1.0",
        .control_source = R"(
                      mod.export("add_mul", function(a, b) return (a + b) * 3 end)
                      mod.func("battle.calc_damage", {
                          replace = function(orig, a, t, e)
                              return orig(a, t, e) + 10
                          end
                      })
                      local h = mod.filter("reward.exp", function(v) return v + 50 end)
                      assert(type(h) == "number" and h > 0)
                      assert(mod.off(h))
                      assert(not mod.off(h))
                      assert(mod.read_asset("media/hello.txt") == "hello-asset")
                      assert(#mod.list_assets("") == 1)
                      assert(host.info().serial == "SLUS-00422")
                      assert(host.settings.get("video.scale") == "2")
                      assert(host.settings.set("video.scale", "4"))
                      assert(host.settings.get("video.scale") == "4")
                      input.suppress(0x0040)
                      input.inject(0x0800)
                      ui.border(10, 20, 100, 40, 0xE5C07B, 2, 6, 200)
                      ui.gradient(10, 20, 100, 40, 0x111111, 0x222222, 0x333333, 0x444444, 180)
                      ui.line(0, 0, 100, 100, 0xFFFFFF, 1.5, 255)
                      ui.circle(50, 50, 12, 0x98C379, 220)
                      ui.triangle(1, 2, 3, 4, 5, 6, 0xE06C75, 220)
                      ui.clip_push(0, 0, 200, 200)
                      ui.clip_pop()
                      assert(ui.dev_room.add_record({id="rec1", label="Custom"}, function() end))
                      assert(ui.dev_room.add_station({id="st1", x=10, y=10, label="Pad"}, function() end))
                      assert(console.register("ping", "Ping test", function(args) return "pong:" .. args end))
                  )",
        .config = cfg,
    });
    CHECK_MESSAGE(added_a.has_value(), added_a.error_or(""));
    if (!added_a)
    {
        return;
    }

    // Mod B calls Mod A's export and wraps battle.calc_damage on top of Mod A.
    const auto added_b = runtime.AddMod(ModLoadRequest{
        .id = "mod_b",
        .version = "2.0",
        .control_source = R"(
                      assert(mod.call("mod_a", "add_mul", 4, 6) == 30)
                      mod.func("battle.calc_damage", {
                          replace = function(orig, a, t, e)
                              return orig(a, t, e) * 2
                          end
                      })
                      mod.storage.nested = {hp = 123, tags = {"dragon", "ryu"}}
                  )",
        .config = cfg,
    });
    CHECK_MESSAGE(added_b.has_value(), added_b.error_or(""));
    if (!added_b)
    {
        return;
    }

    // reward.exp hook was unregistered via mod.off(h).
    CHECK(runtime.Filter("reward.exp", 100, {}, 0, 1000) == 100);

    // Chained func.replace: base (1+2+3=6) -> mod_a (+10=16) -> mod_b (*2=32).
    const std::array<std::int64_t, 3> dmg_args{1, 2, 3};
    const auto chained =
        runtime.FuncCall("battle.calc_damage", dmg_args, [](std::span<const std::int64_t> a)
                         { return static_cast<std::int32_t>(a[0] + a[1] + a[2]); });
    CHECK(chained.handled);
    CHECK(chained.value == 32);

    // Canvas, host, input, dev_room, console checks.
    CHECK(actions.draws.size() == 7U);
    if (actions.draws.size() != 7U)
    {
        return;
    }
    CHECK(actions.draws[0].kind == DrawKind::Border);
    CHECK(actions.draws[1].kind == DrawKind::Gradient);
    CHECK(actions.draws[2].kind == DrawKind::Line);
    CHECK(actions.draws[3].kind == DrawKind::Circle);
    CHECK(actions.draws[4].kind == DrawKind::Triangle);
    CHECK(actions.draws[5].kind == DrawKind::ClipPush);
    CHECK(actions.draws[6].kind == DrawKind::ClipPop);
    CHECK(actions.suppressed_mask == 0x0040U);
    CHECK(actions.injected_mask == 0x0800U);
    CHECK(actions.dev_records.size() == 1U);
    CHECK(actions.dev_stations.size() == 1U);
    CHECK(actions.console_cmds.contains("ping"));

    // Console command invocation.
    auto* vm_a = runtime.FindVm("mod_a");
    CHECK(vm_a != nullptr);
    if (vm_a != nullptr)
    {
        const auto cmd_res = vm_a->InvokeConsoleCommand(actions.console_cmds.at("ping"), "hi");
        CHECK(cmd_res.has_value());
        CHECK(cmd_res.value_or("") == "pong:hi");
    }

    // Nested table storage round-trip.
    auto* vm_b = runtime.FindVm("mod_b");
    CHECK(vm_b != nullptr);
    if (vm_b != nullptr)
    {
        const std::string saved = vm_b->SerializeStorage();
        auto restored_vm = Vm::Create(cfg);
        CHECK(restored_vm.has_value());
        if (restored_vm)
        {
            CHECK((*restored_vm)->RestoreStorage(saved));
            const auto check_nested =
                (*restored_vm)
                    ->Eval("return mod.storage.nested.hp .. ':' .. mod.storage.nested.tags[2]");
            CHECK(check_nested.has_value());
            CHECK(check_nested.value_or("") == "123:ryu");
        }
    }

    // AssistsLocked blocks host.settings writes.
    actions.assists_locked = true;
    CHECK(!actions.HostSettingSet("video.scale", "1"));
    CHECK(actions.host_settings.at("video.scale") == "4");

    // Vm::Eval persistent state.
    auto repl = Vm::Create(cfg);
    CHECK(repl.has_value());
    if (repl)
    {
        CHECK((*repl)->Eval("x = 40").has_value());
        const auto out = (*repl)->Eval("return x + 2");
        CHECK(out.has_value());
        CHECK(out.value_or("") == "42");
    }

    // Read-only render.atmosphere.get works without render.write; writes fail closed.
    CFakeActions ro_actions;
    VmConfig ro_cfg;
    ro_cfg.specs = kDefaultSpecs;
    ro_cfg.actions = &ro_actions;
    ro_cfg.scripts = &empty_scripts;
    ModScriptRuntime ro_rt;
    const auto ro_res = ro_rt.AddMod({
        .id = "ro_render",
        .control_source = "assert(mod.api.has('render'))\n"
                          "assert(mod.api.has('render.lighting'))\n"
                          "assert(mod.api.has('render.atmosphere'))\n"
                          "assert(mod.api.has('render.lights'))\n"
                          "assert(mod.api.has('render.materials'))\n"
                          "local a = render.atmosphere.get()\n"
                          "assert(type(a) == 'table')\n"
                          "local ok = pcall(function() render.lights.add_emitter({x=1,y=2}) end)\n"
                          "assert(not ok)\n",
        .config = ro_cfg,
    });
    CHECK_MESSAGE(ro_res.has_value(), ro_res.error_or(""));

    // Full render.* round-trip with render.write capability.
    CFakeActions r_actions;
    const std::array<std::string_view, 1> r_caps{"render.write"};
    VmConfig r_cfg;
    r_cfg.limits = Limits::Unblocked();
    r_cfg.grants = {.capabilities = r_caps};
    r_cfg.specs = kDefaultSpecs;
    r_cfg.actions = &r_actions;
    r_cfg.scripts = &empty_scripts;
    ModScriptRuntime r_rt;
    const auto loaded = r_rt.AddMod({
        .id = "rw_render",
        .control_source =
            "render.lighting.set_spell_rule(0x16d, {suppress=false, gain=1.8, tint=0x88ccff})\n"
            "render.lighting.set_glow_colors({0xff0000, 0x00ff00})\n"
            "render.atmosphere.override({region='woods', fog_density=0.25, fog_color=0x223344})\n"
            "local atmo = render.atmosphere.get()\n"
            "assert(atmo.region == 2 and atmo.fog_color == 0x223344)\n"
            "render.atmosphere.set_area_profile(7, {day_phase=0.41, weather=2})\n"
            "local id = render.lights.add_emitter({space='world', x=10, y=20, radius=48, "
            "intensity=1.5, color=0xffaa44})\n"
            "assert(id == 1)\n"
            "assert(render.lights.update_emitter(id, {space='actor', x=5, y=6, radius=32, "
            "intensity=2.0}))\n"
            "local rid = render.lights.add_vram_rule({page=0x35, clut=-1, color=0x00ff88, "
            "gain=1.2})\n"
            "assert(rid == 1)\n"
            "render.materials.set_profile('ground', {roughness=0.4, metallic=0.25, "
            "normal_strength=0.9, specular_strength=0.6})\n"
            "render.materials.reload()\n",
        .config = r_cfg,
    });
    CHECK_MESSAGE(loaded.has_value(), loaded.error_or(""));
    CHECK(r_actions.spell_rules.contains(0x16DU));
    if (const auto it = r_actions.spell_rules.find(0x16DU); it != r_actions.spell_rules.end())
    {
        CHECK(it->second.suppress.has_value());
        if (it->second.suppress.has_value())
        {
            CHECK(!*it->second.suppress);
        }
    }
    CHECK(r_actions.glow_colors[0] == 0xFF0000);
    CHECK(r_actions.glow_colors[1] == 0x00FF00);
    CHECK(r_actions.area_atmosphere.contains(7U));
    CHECK(r_actions.dynamic_lights.contains(1U));
    if (r_actions.dynamic_lights.contains(1U))
    {
        CHECK(r_actions.dynamic_lights.at(1U).space == 2);
    }
    CHECK(r_actions.vram_rules.size() == 1U);
    CHECK(r_actions.materials.contains("ground"));
    CHECK(r_actions.render_reload_count == 1);
}

TEST_CASE("modding vm: two-stage lifecycle ordering, rollback, and read-only control")
{
    ModScriptRuntime runtime;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "base",
            .version = "1.0",
            .control_source = R"(
                assert(data.stage == "control")
                local item = data.raw.items[1]
                assert(item ~= nil)
                assert(item.price == 250)
                assert(item.tier == "final")
                assert(data.raw.weapons["iron_blade"].power == 35)
                assert(not pcall(function() data.raw.items[1] = { price = 1 } end))
                assert(not pcall(function() data.extend({{ type = "items", id = 9, price = 1 }}) end))
                mods.filter("reward.exp", function() return item.price end)
            )",
            .data_source = R"(
                assert(data.stage == "data")
                data.raw.items[1] = { name = "Herb", price = 100 }
                data.extend({
                    { type = "weapons", id = "iron_blade", power = 20, element = "none" },
                })
                assert(data.raw.items[1].price == 100)
            )",
            .data_final_fixes_source = R"(
                assert(data.stage == "data-final-fixes")
                local item = data.raw.items[1]
                assert(item.price == 200)
                data.raw.items[1] = { price = 250, tier = "final" }
                data.raw.weapons["iron_blade"] = { power = data.raw.weapons["iron_blade"].power + 15 }
            )",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
        ModLoadRequest{
            .id = "patcher",
            .version = "1.0",
            .control_source = R"(
                assert(data.stage == "control")
                assert(data.raw.items[1].price == 250)
            )",
            .data_updates_source = R"(
                assert(data.stage == "data-updates")
                local item = data.raw.items[1]
                assert(item.price == 100)
                data.raw.items[1] = { price = 200 }
                data.raw.items[1] = { updated = true }
            )",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
    };
    const auto errors = runtime.LoadAll(requests);
    for (const auto& err : errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(errors.empty());
    CHECK(runtime.ModCount() == 2U);
    CHECK(runtime.DataStage().frozen);
    CHECK(runtime.Filter("reward.exp", 0, {}, 0, 1000) == 250);

    // Atomic per-mod rollback on failure in data-updates.luau.
    ModScriptRuntime rollback_rt;
    const std::vector<ModLoadRequest> rb_requests{
        ModLoadRequest{
            .id = "healthy",
            .version = "1.0",
            .control_source = R"(
                assert(data.raw.items[1].price == 50)
                assert(data.raw.items[2] == nil)
                mods.filter("reward.exp", function() return data.raw.items[1].price end)
            )",
            .data_source = R"(
                data.raw.items[1] = { price = 50 }
                data.override("data.items", 1, "GOOD")
            )",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
        ModLoadRequest{
            .id = "broken",
            .version = "1.0",
            .control_source = "mods.filter('reward.exp', function() return 999 end)",
            .data_updates_source = R"(
                data.raw.items[1] = { price = 999 }
                data.raw.items[2] = { price = 777 }
                data.override("data.items", 1, "BAD!")
                error("boom in data-updates")
            )",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
    };
    const auto rb_errors = rollback_rt.LoadAll(rb_requests);
    for (const auto& err : rb_errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(rb_errors.size() == 1U);
    if (rb_errors.size() == 1U)
    {
        CHECK(rb_errors[0].id == "broken");
        CHECK(rb_errors[0].stage == "data-updates");
    }
    CHECK(rollback_rt.ModCount() == 1U);
    CHECK(rollback_rt.FindVm("healthy") != nullptr);
    CHECK(rollback_rt.FindVm("broken") == nullptr);
    CHECK(rollback_rt.Filter("reward.exp", 0, {}, 0, 1000) == 50);
    const auto rows = rollback_rt.Rows("data.items");
    CHECK(rows.size() == 1U);
    if (rows.size() == 1U && rows[0].bytes.size() == kRowSize)
    {
        CHECK(rows[0].bytes[0] == 'G');
    }
}

TEST_CASE("extended limits SDK requires provider and stays single-surface")
{
    auto vm = Vm::Create(VmConfig{.specs = kDefaultSpecs});
    CHECK(vm.has_value());
    if (vm.has_value())
    {
        const auto err = (*vm)->Load("no_ext.luau", R"lua(
            game.limits.get("hp", 999)
        )lua");
        CHECK(!err.has_value());
    }
}

TEST_CASE("CallExport rejects malformed args and stale func handle does not erase replacement")
{
    const std::array specs = {
        HookSpec{.api = "combat.damage", .kind = HookKind::Func, .cancel = false},
    };
    auto vm = Vm::Create(VmConfig{.specs = specs});
    CHECK(vm.has_value());
    if (!vm.has_value())
    {
        return;
    }
    const auto loaded = (*vm)->Load("regression.luau", R"lua(
        mods.export("echo", function(x) return x or 42 end)
        local h1 = mods.func("combat.damage", {
            replace = function(orig, v) return v + 10 end
        })
        local h2 = mods.func("combat.damage", {
            replace = function(orig, v) return v + 20 end
        })
        mods.off(h1)
    )lua");
    CHECK(loaded.has_value());
    const auto bad = (*vm)->CallExport("echo", "\xFF\xFF\xFF");
    CHECK(!bad.has_value());
    CHECK((*vm)->HasFuncReplace("combat.damage"));
}

TEST_CASE(
    "RunFuncReplace nil declines to inner replacer and unmatched structured events save budget")
{
    const std::array specs = {
        HookSpec{.api = "combat.damage", .kind = HookKind::Func, .cancel = false},
    };
    ModScriptRuntime runtime;
    CHECK(runtime
              .AddMod(ModLoadRequest{
                  .id = "inner",
                  .version = "1.0",
                  .control_source = R"lua(
                      mods.func("combat.damage", {
                          replace = function(orig, v) return orig(v) + 5 end
                      })
                  )lua",
                  .config = VmConfig{.specs = specs},
              })
              .has_value());
    CHECK(runtime
              .AddMod(ModLoadRequest{
                  .id = "outer",
                  .version = "1.0",
                  .control_source = R"lua(
                      mods.func("combat.damage", {
                          replace = function(orig, v) return nil end
                      })
                  )lua",
                  .config = VmConfig{.specs = specs},
              })
              .has_value());
    const int hook_id = runtime.ResolveHookId("combat.damage");
    const std::array<std::int64_t, 1> args{10};
    const auto res =
        runtime.FuncCallById(hook_id, "combat.damage", args, [](std::span<const std::int64_t> a)
                             { return static_cast<std::int32_t>(a[0] * 2); });
    CHECK(res.handled);
    CHECK(res.value == 25);

    Limits limits{};
    limits.max_events_per_frame = 1U;
    auto vm = Vm::Create(VmConfig{.limits = limits});
    CHECK(vm.has_value());
    if (vm.has_value())
    {
        CHECK((*vm)
                  ->Load("budget.luau", R"lua(
                      events.on("battle.hit", function(ev) end)
                  )lua")
                  .has_value());
        (*vm)->BeginEventFrame();
        // Unmatched events must not consume the per-frame budget.
        CHECK((*vm)->DispatchStructuredEvent(StructuredEvent{.kind = "field.step"}) == 0U);
        CHECK((*vm)->DispatchStructuredEvent(StructuredEvent{.kind = "field.step"}) == 0U);
        CHECK((*vm)->DispatchStructuredEvent(StructuredEvent{.kind = "battle.hit"}) == 1U);
        CHECK((*vm)->DispatchStructuredEvent(StructuredEvent{.kind = "battle.hit"}) == 0U);
    }
}

TEST_CASE(
    "modding live: PrototypeGraph 3-stage startup, live control CRUD, rollback, and on_change")
{
    const std::array<std::string_view, 1> kDataCaps{"data.write"};
    ModScriptRuntime runtime;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "core_pack",
            .version = "1.0",
            .control_source = R"lua(
                local events = {}
                local h = data.on_change(function(ev)
                    table.insert(events, ev.kind .. ":" .. ev.category .. ":" .. ev.id)
                end)
                mods.export("events_count", function() return #events end)
                mods.export("last_event", function() return events[#events] or "" end)
                mods.export("unsub", function() return mods.off(h) end)
            )lua",
            .data_source = R"lua(
                data.extend({
                    {
                        type = "items",
                        id = "phoenix_down",
                        price = 100,
                        meta = { tier = 1, tags = { "revive", "rare" } },
                    },
                    { type = "items", id = 5, price = 50 },
                })
            )lua",
            .data_updates_source = R"lua(
                assert(data.patch("items", "phoenix_down", { price = 150, meta = { tier = 2 } }))
            )lua",
            .data_final_fixes_source = R"lua(
                local p = data.get("items", "phoenix_down")
                assert(p ~= nil and p.price == 150 and p.meta.tier == 2 and p.meta.tags[1] == "revive")
                data.patch("items", "phoenix_down", { price = 200 })
            )lua",
            .config = VmConfig{.grants = {.capabilities = kDataCaps}, .specs = kDefaultSpecs},
        },
        ModLoadRequest{
            .id = "live_editor",
            .version = "1.0",
            .control_source = R"lua(
                local gen0 = data.generation()
                assert(gen0 > 0)
                assert(data.count("items") == 2)
                assert(data.count() == 2)
                local cats = data.categories()
                assert(#cats == 1 and cats[1] == "items")
                local ids = data.ids("items")
                assert(#ids == 2 and ids[1] == "5" and ids[2] == "phoenix_down")

                -- Live extend + deep-merge patch in control stage.
                data.extend({
                    { type = "weapons", id = "flame_blade", power = 40, stats = { fire = 10, crit = 5 } },
                })
                assert(data.generation() == gen0 + 1)
                assert(data.patch("weapons", "flame_blade", { stats = { fire = 25 } }))
                local wb = data.get("weapons", "flame_blade")
                assert(wb ~= nil and wb.power == 40 and wb.stats.fire == 25 and wb.stats.crit == 5)
                assert(data.patch("weapons", "nonexistent", { power = 1 }) == false)

                -- Live patch + restore to startup base snapshot.
                assert(data.patch("items", "phoenix_down", { price = 999 }))
                assert(data.get("items", "phoenix_down").price == 999)
                assert(data.restore("items", "phoenix_down") == true)
                assert(data.get("items", "phoenix_down").price == 200)

                -- Live remove with tombstone and nil assignment via data.raw.
                assert(data.remove("weapons", "flame_blade") == true)
                assert(data.get("weapons", "flame_blade") == nil)
                assert(data.remove("weapons", "flame_blade") == false)

                data.raw.items[5] = nil
                assert(data.raw.items[5] == nil)
                assert(data.restore("items", 5) == true)
                assert(data.raw.items[5].price == 50)
            )lua",
            .config = VmConfig{.grants = {.capabilities = kDataCaps}, .specs = kDefaultSpecs},
        },
    };
    const auto errors = runtime.LoadAll(requests);
    for (const auto& err : errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(errors.empty());
    CHECK(runtime.Prototypes() != nullptr);

    // Cross-mod data.on_change listener observed live mutations from live_editor.
    Vm* core_vm = runtime.FindVm("core_pack");
    CHECK(core_vm != nullptr);
    if (core_vm != nullptr)
    {
        const auto count_str = core_vm->Eval("mods.call('core_pack', 'events_count')");
        CHECK_MESSAGE(count_str.has_value(), count_str.error_or(""));
        CHECK(count_str.value_or("") != "0");
    }

    // Validator-driven atomic rollback on batch extend and patch.
    auto* graph = runtime.Prototypes();
    graph->SetValidator(
        [](std::string_view /*cat*/, std::string_view /*id*/,
           const PrototypeTable& fields) -> std::expected<void, std::string>
        {
            if (const auto it = fields.find("price"); it != fields.end())
            {
                if (const auto* val = std::get_if<std::int64_t>(&it->second.data);
                    val != nullptr && *val < 0)
                {
                    return std::unexpected("negative price rejected");
                }
            }
            return {};
        });
    const std::uint64_t gen_before = graph->Generation();
    Vm* editor_vm = runtime.FindVm("live_editor");
    CHECK(editor_vm != nullptr);
    if (editor_vm != nullptr)
    {
        const auto bad_extend = editor_vm->Eval(R"lua(
            data.extend({
                { type = "items", id = "valid_first", price = 10 },
                { type = "items", id = "invalid_second", price = -5 },
            })
        )lua");
        CHECK(!bad_extend.has_value());
        CHECK(graph->Generation() == gen_before);
        CHECK(!graph->Contains("items", "valid_first"));
        CHECK(!graph->Contains("items", "invalid_second"));

        const auto bad_patch = editor_vm->Eval(R"lua(
            data.patch("items", "phoenix_down", { price = -99 })
        )lua");
        CHECK(!bad_patch.has_value());
        CHECK(graph->Generation() == gen_before);
        const PrototypeTable* intact = graph->Get("items", "phoenix_down");
        CHECK(intact != nullptr);
        if (intact != nullptr)
        {
            CHECK(std::get<std::int64_t>(intact->at("price").data) == 200);
        }
    }
    graph->SetValidator({});
}

TEST_CASE("modding live: rules pipeline stages, priority, cancellation, param/tag, and live edit")
{
    ModScriptRuntime runtime;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "mod_a",
            .version = "1.0",
            .control_source = R"lua(
                local trace = {}
                rules.add("combat.damage", "b_high", "before", 20, function(v, c)
                    table.insert(trace, "before20:" .. (rules.tag() or ""))
                    return v + (rules.param("bonus") or 0), c
                end)
                rules.add("combat.damage", "b_low", "before", 10, function(v, c)
                    table.insert(trace, "before10")
                    return v * 2, c
                end)
                rules.add("combat.damage", "res", "resolve", 0, function(v, c)
                    table.insert(trace, "resolve")
                    return v + 5, c
                end)
                rules.add("combat.damage", "aft", "after", 0, function(v, c)
                    table.insert(trace, "after:" .. tostring(c))
                    return v + 1, c
                end)
                mods.export("trace", function() return table.concat(trace, ",") end)
                mods.export("reset", function() table.clear(trace) end)
            )lua",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
        ModLoadRequest{
            .id = "mod_b",
            .version = "1.0",
            .control_source = R"lua(
                local v, c = rules.execute("combat.damage", 10, "fire", { bonus = 7 })
                assert(v == 33 and c == false)
                local pipes = rules.list()
                assert(#pipes == 1 and pipes[1] == "combat.damage")
                local entries = rules.list("combat.damage")
                assert(#entries == 4 and entries[1].id == "b_low" and entries[2].id == "b_high")

                -- Add a live cancelling rule in 'before' stage: skips remaining before/resolve,
                -- but 'after' still runs with cancelled == true.
                mods.call("mod_a", "reset")
                rules.add("combat.damage", "shield", "before", 15, function(val, _)
                    return 0, true
                end)
                local v2, c2 = rules.execute("combat.damage", 10, "ice", { bonus = 7 })
                assert(v2 == 1 and c2 == true)
                assert(mods.call("mod_a", "trace") == "before10,after:true")

                -- Remove cancelling rule live without restart.
                assert(rules.remove("combat.damage", "shield") == true)
                assert(rules.remove("combat.damage", "shield") == false)
                local v3, c3 = rules.execute("combat.damage", 10, "fire", { bonus = 7 })
                assert(v3 == 33 and c3 == false)
            )lua",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
    };
    const auto errors = runtime.LoadAll(requests);
    for (const auto& err : errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(errors.empty());
    CHECK(runtime.RemoveMod("mod_a"));
    CHECK(runtime.Rules()->ListPipelines().empty());
}

TEST_CASE("modding live: remote RPC, commands, script lifecycle, util.deepcopy, and mods.reload")
{
    ModScriptRuntime runtime;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "provider",
            .version = "1.0",
            .control_source = R"lua(
                local init_hits = 0
                local load_hits = 0
                local cfg_hits = 0
                local last_new_ver = ""
                local tick_sum = 0
                local control_runs = (mods.storage.runs or 0) + 1
                mods.storage.runs = control_runs

                remote.add_interface("calc", {
                    pair = function(a, b) return a + b, a * b end,
                    echo_tbl = function(t) return { sum = t.x + t.y } end,
                })
                commands.add_command("ping", "Ping the provider", function(cmd)
                    return "pong:" .. cmd.name .. ":" .. cmd.parameter
                end)
                script.on_init(function() init_hits += 1 end)
                script.on_load(function() load_hits += 1 end)
                script.on_configuration_changed(function(ev)
                    cfg_hits += 1
                    if ev.mod_changes["provider"] then
                        last_new_ver = ev.mod_changes["provider"].new_version or ""
                    end
                end)
                script.on_nth_tick(3, function(ev)
                    tick_sum += ev.tick
                    assert(ev.nth_tick == 3)
                end)
                mods.export("stats", function()
                    return {
                        init = init_hits,
                        load = load_hits,
                        cfg = cfg_hits,
                        ver = last_new_ver,
                        ticks = tick_sum,
                        runs = control_runs,
                    }
                end)
                mods.export("clear_tick", function() script.on_nth_tick(3, nil) end)
            )lua",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
        ModLoadRequest{
            .id = "caller",
            .version = "1.0",
            .control_source = R"lua(
                local ifaces = remote.interfaces()
                assert(ifaces.calc ~= nil and ifaces.calc.pair == true)
                local s, p = remote.call("calc", "pair", 6, 7)
                assert(s == 13 and p == 42)
                local echoed = remote.call("calc", "echo_tbl", { x = 4, y = 9 })
                assert(echoed.sum == 13)

                local cmds = commands.list()
                assert(cmds.ping == "Ping the provider")
                assert(commands.call("ping", "hello") == "pong:ping:hello")

                -- util.deepcopy handles nested tables and cyclic references cleanly.
                local orig = { a = { b = 10 } }
                orig.self = orig
                local copy = util.deepcopy(orig)
                assert(copy ~= orig and copy.a ~= orig.a and copy.self == copy)
                copy.a.b = 99
                assert(orig.a.b == 10)
            )lua",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
    };
    const auto errors = runtime.LoadAll(requests);
    for (const auto& err : errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(errors.empty());

    // C++ ExecuteCommand & lifecycle hooks.
    const auto cmd_out = runtime.ExecuteCommand("ping", "cli");
    CHECK(cmd_out.has_value());
    CHECK(cmd_out.value_or("") == "pong:ping:cli");

    runtime.DispatchOnInit();
    runtime.DispatchOnLoad();
    ConfigurationChangeEvent cfg_ev{};
    cfg_ev.mod_changes["provider"] = ModVersionChange{.old_version = "1.0", .new_version = "1.1"};
    runtime.DispatchConfigurationChanged(cfg_ev);
    for (std::uint64_t t = 1U; t <= 9U; ++t)
    {
        runtime.Tick(t);
    }

    Vm* caller = runtime.FindVm("caller");
    CHECK(caller != nullptr);
    if (caller != nullptr)
    {
        const auto check_stats = caller->Eval(R"lua(
            local st = mods.call("provider", "stats")
            assert(st.init == 1 and st.load == 1 and st.cfg == 1 and st.ver == "1.1")
            assert(st.ticks == 18 and st.runs == 1)
            mods.call("provider", "clear_tick")
            return "ok"
        )lua");
        CHECK_MESSAGE(check_stats.has_value(), check_stats.error_or(""));
        CHECK(check_stats.value_or("") == "ok");
    }

    // After unregistering on_nth_tick(3, nil), further ticks do not accumulate.
    runtime.Tick(12U);
    if (caller != nullptr)
    {
        const auto after_unreg = caller->Eval("mods.call('provider', 'stats').ticks");
        CHECK(after_unreg.value_or("") == "18");

        // mods.reload("provider") re-syncs provider live without full session restart.
        const auto reloaded = caller->Eval("mods.reload('provider')");
        CHECK_MESSAGE(reloaded.has_value(), reloaded.error_or(""));
        CHECK(reloaded.value_or("") == "true");
        const auto runs = caller->Eval("mods.call('provider', 'stats').runs");
        CHECK(runs.value_or("") == "2");
    }

    // Removing provider cleans up its remote interfaces and commands.
    CHECK(runtime.RemoveMod("provider"));
    CHECK(runtime.ListRemoteInterfaces().empty());
    CHECK(runtime.ListCommands().empty());
    CHECK(!runtime.ExecuteCommand("ping", "x").has_value());
}

TEST_CASE("modding hardening: O(K) Extend rollback, depth-8 drop counter, and util.sorted_pairs")
{
    // 1. PrototypeGraph O(K) atomic rollback and intra-batch merge.
    PrototypeGraph graph;
    for (int i = 0; i < 64; ++i)
    {
        PrototypeTable row;
        row["val"] = PrototypeValue(std::int64_t{i});
        CHECK(graph.Upsert("items", std::to_string(i), row).has_value());
    }
    graph.SetValidator(
        [](std::string_view, std::string_view,
           const PrototypeTable& fields) -> std::expected<void, std::string>
        {
            if (const auto it = fields.find("val"); it != fields.end() && it->second.IsInt())
            {
                if (std::get<std::int64_t>(it->second.data) < 0)
                {
                    return std::unexpected("negative value rejected");
                }
            }
            return {};
        });

    const std::uint64_t gen0 = graph.Generation();
    std::array<PrototypeEntrySpec, 2> failing_batch{{
        {.category = "items",
         .id = "0",
         .fields = PrototypeTable{{"val", PrototypeValue(std::int64_t{999})}}},
        {.category = "items",
         .id = "1",
         .fields = PrototypeTable{{"val", PrototypeValue(std::int64_t{-1})}}},
    }};
    CHECK(!graph.Extend(failing_batch).has_value());
    CHECK(graph.Generation() == gen0);
    CHECK(std::get<std::int64_t>(graph.Get("items", "0")->at("val").data) == 0);
    CHECK(std::get<std::int64_t>(graph.Get("items", "1")->at("val").data) == 1);

    // Intra-batch merge on the same (category, id) commits atomically.
    std::array<PrototypeEntrySpec, 2> merging_batch{{
        {.category = "items",
         .id = "0",
         .fields = PrototypeTable{{"val", PrototypeValue(std::int64_t{42})}}},
        {.category = "items",
         .id = "0",
         .fields = PrototypeTable{{"tag", PrototypeValue(std::string("ok"))}}},
    }};
    CHECK(graph.Extend(merging_batch).has_value());
    CHECK(graph.Generation() == gen0 + 1U);
    CHECK(std::get<std::int64_t>(graph.Get("items", "0")->at("val").data) == 42);
    CHECK(std::get<std::string>(graph.Get("items", "0")->at("tag").data) == "ok");

    // 2. Depth-8 notification limit increments DroppedNotifications and fires overflow callback.
    graph.SetValidator({});
    std::size_t overflow_cb_hits = 0U;
    std::size_t last_dropped = 0U;
    graph.SetOverflowCallback(
        [&](std::size_t dropped)
        {
            ++overflow_cb_hits;
            last_dropped = dropped;
        });
    int recurse_steps = 0;
    const auto sub = graph.Subscribe(
        [&](const PrototypeChange&)
        {
            if (recurse_steps < 12)
            {
                ++recurse_steps;
                PrototypeTable row;
                row["step"] = PrototypeValue(std::int64_t{recurse_steps});
                (void)graph.Upsert("items", "chain", row);
            }
        });
    CHECK(sub != 0U);
    CHECK(graph.DroppedNotifications() == 0U);
    PrototypeTable seed;
    seed["step"] = PrototypeValue(std::int64_t{0});
    CHECK(graph.Upsert("items", "chain", seed).has_value());
    CHECK(graph.DroppedNotifications() > 0U);
    CHECK(overflow_cb_hits == graph.DroppedNotifications());
    CHECK(last_dropped == graph.DroppedNotifications());
    CHECK(graph.Unsubscribe(sub));

    // 3. Deterministic util.sorted_pairs(tbl): integer keys ascending, then remaining by string.
    ModScriptRuntime runtime;
    const std::vector<ModLoadRequest> requests{
        ModLoadRequest{
            .id = "sorted_mod",
            .version = "1.0",
            .control_source = R"lua(
                local mixed = {
                    zeta = "z",
                    alpha = "a",
                    mid = "m",
                    [10] = "ten",
                    [2] = "two",
                    [1] = "one",
                    [-3] = "neg",
                }
                local keys = {}
                local vals = {}
                for k, v in util.sorted_pairs(mixed) do
                    table.insert(keys, tostring(k))
                    table.insert(vals, tostring(v))
                end
                assert(table.concat(keys, ",") == "-3,1,2,10,alpha,mid,zeta")
                assert(table.concat(vals, ",") == "neg,one,two,ten,a,m,z")
                assert(type(util.sorted_pairs) == "function")
            )lua",
            .config = VmConfig{.specs = kDefaultSpecs},
        },
    };
    const auto errors = runtime.LoadAll(requests);
    for (const auto& err : errors)
    {
        MESSAGE(err.id, " [", err.stage, "]: ", err.message);
    }
    CHECK(errors.empty());
}

TEST_CASE("modding live: PrototypeGraph canonical SHA-256 and live diff round-trip")
{
    PrototypeGraph base_graph;
    PrototypeTable herb;
    herb["price"] = PrototypeValue(std::int64_t{10});
    herb["name"] = PrototypeValue(std::string("Healing Herb"));
    base_graph.SeedBase("items", "herb", herb);

    PrototypeTable sword;
    sword["power"] = PrototypeValue(std::int64_t{12});
    base_graph.SeedBase("weapons", "iron_sword", sword);
    base_graph.CaptureBaseSnapshot();

    const std::string base_sha = base_graph.ComputeCanonicalSha256();
    CHECK(base_sha.size() == 64U);
    CHECK(base_sha == base_graph.ComputeCanonicalSha256());

    // Mutate: patch existing, add new, remove existing (tombstone).
    PrototypeTable herb_patch;
    herb_patch["price"] = PrototypeValue(std::int64_t{25});
    CHECK(base_graph.Patch("items", "herb", herb_patch).has_value());

    PrototypeTable elixir;
    elixir["price"] = PrototypeValue(std::int64_t{500});
    elixir["rare"] = PrototypeValue(true);
    CHECK(base_graph.Upsert("items", "elixir", elixir).has_value());
    CHECK(base_graph.Remove("weapons", "iron_sword"));

    const std::string mutated_sha = base_graph.ComputeCanonicalSha256();
    CHECK(mutated_sha != base_sha);

    const std::vector<std::uint8_t> diff = base_graph.SerializeLiveDiff();
    CHECK(!diff.empty());

    // Reconstruct a fresh graph from identical base and replay the live diff.
    PrototypeGraph restored;
    restored.SeedBase("items", "herb", herb);
    restored.SeedBase("weapons", "iron_sword", sword);
    restored.CaptureBaseSnapshot();
    CHECK(restored.ComputeCanonicalSha256() == base_sha);

    CHECK(restored.ApplyLiveDiff(diff).has_value());
    CHECK(restored.ComputeCanonicalSha256() == mutated_sha);
    CHECK(restored.Contains("items", "elixir"));
    CHECK(restored.IsTombstoned("weapons", "iron_sword"));
    CHECK(!restored.Contains("weapons", "iron_sword"));
    if (const PrototypeTable* h = restored.Get("items", "herb"))
    {
        CHECK(std::get<std::int64_t>(h->at("price").data) == 25);
    }

    // Corrupt diff rejected without mutating live graph.
    const std::array<std::uint8_t, 8> bad_diff = {'B', 'A', 'D', '!', 1, 0, 0, 0};
    CHECK(!restored.ApplyLiveDiff(bad_diff).has_value());
    CHECK(restored.ComputeCanonicalSha256() == mutated_sha);
}
} // namespace
} // namespace modding::test
