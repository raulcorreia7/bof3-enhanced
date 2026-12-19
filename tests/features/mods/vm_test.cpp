#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding::v1::test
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

    [[nodiscard]] bool AssistsLocked() const override { return assists_locked; }

    struct RumbleCall
    {
        float low = 0.0F;
        float high = 0.0F;
        std::uint32_t ms = 0U;
    };

    std::vector<RumbleCall> rumbles;
    std::vector<int> played_se;
    std::vector<std::pair<std::string, std::string>> toasts;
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
    auto vm = Vm::Create({});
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
                     "  if os or io or debug or math.random or loadstring then return -1 end\n"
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
        CModRuntime runtime;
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
        CModRuntime runtime;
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
        CModRuntime runtime;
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
        CModRuntime runtime;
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
    CModRuntime runtime;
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
    for (int i = 0; i < 6000; ++i)
    {
        huge_storage += "k" + std::to_string(i) + "=s:" + std::string(128U, 'z') + "\n";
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

TEST_CASE("modding vm: storage cap and log severity")
{
    CFakeActions actions;
    auto vm = Vm::Create(VmConfig{.specs = kDefaultSpecs, .actions = &actions, .id = "logtest"});
    CHECK(vm.has_value());
    if (!vm)
    {
        return;
    }
    constexpr std::size_t kOversizedStorage = (2UZ * 1024UZ * 1024UZ) + 16UZ;
    const std::string huge_blob(kOversizedStorage, 'a');
    CHECK(!(*vm)->RestoreStorage(huge_blob));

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

constexpr std::string_view kSdkAndHostApiSource = R"luau(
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
    CModRuntime rt;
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
    CModRuntime moved(std::move(rt));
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
    CHECK((*vm_a)->Load("sdk_a", kSdkAndHostApiSource).has_value());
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
        CHECK((*vm_b)->Load("sdk_b", kSdkAndHostApiSource).has_value());
        CHECK((*vm_a)->SerializeStorage() == (*vm_b)->SerializeStorage());
    }
    const auto storage = (*vm_a)->SerializeStorage();
    CHECK(storage.find("r_loot=") != std::string::npos);
    CHECK(storage.find("r_crit=") != std::string::npos);
    TestCustomEventsAcrossMovedRuntime(actions);
}
} // namespace
} // namespace modding::v1::test
