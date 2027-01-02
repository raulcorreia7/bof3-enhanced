#include "engine/cheats/cheats.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/data/data_loaders.h"
#include "engine/features/feature_registry.h"
#include "engine/features/registry.h"
#include "engine/saves/saves.h"
#include "engine/scaling/formulas.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine_test_common.h"
#include "hosts/enhanced/session.h"
#include "sdk/runtime/encounter_tier_overrides.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

namespace runtime::test
{
namespace fs = std::filesystem;

namespace
{
struct CheatHookSpy
{
    int resets = 0;
    bool no_enc = false;
    bool fast_run = false;
    int restore = 0;
    int zenny_req = 0;
    int leveling = 0;
    int zenny = 0;
    int drop = 0;
    int item = 0;
    int story_on = 0;
    int story_off = 0;
};

CheatHookSpy& ActiveCheatSpy()
{
    static CheatHookSpy s_spy;
    return s_spy;
}

constexpr runtime::Gameplay kSpyGameplay{
    .apply_cheats =
        [](const runtime::CheatFrame& frame)
    {
        auto& spy = ActiveCheatSpy();
        spy.no_enc = frame.no_random_encounters;
        spy.fast_run = frame.fast_run;
        spy.restore += frame.restore_party ? 1 : 0;
        spy.zenny_req += frame.max_currency ? 1 : 0;
        spy.leveling = frame.leveling_speed;
        spy.zenny = frame.currency_multiplier;
        spy.drop = frame.drop_rate_multiplier;
        spy.item = frame.item_multiplier;
    },
    .apply_message_speed = [](int multiplier)
    { multiplier != 1 ? ++ActiveCheatSpy().story_on : ++ActiveCheatSpy().story_off; },
    .reset = []() { ++ActiveCheatSpy().resets; },
};

void CheckCheatFeatureHooks()
{
    CheatHookSpy& spy = ActiveCheatSpy();
    spy = CheatHookSpy{};
    CheatSystem cheats;
    cheats.BindApply(kSpyGameplay.apply_cheats);
    FastStoryController fast_story;
    fast_story.BindApply(kSpyGameplay.apply_message_speed);
    FeatureRegistry reg;
    CHECK(reg.Register(cheats));
    CHECK(reg.Register(fast_story));

    Settings s{};
    s.message_speed = kInstantMessageSpeed;
    s.cheats = CheatSettings{.no_random_encounters = true,
                             .fast_run = true,
                             .leveling_speed = 99999,
                             .zenny_multiplier = 3,
                             .drop_rate_multiplier = 0,
                             .item_multiplier = 4};
    CHECK(reg.EnableAll(false));
    reg.OnSettingsAll(s, false);
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();

    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 1, .vsync = 1U, .presented = true, .before_step = false});
    CHECK(spy.story_on == 0);
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 2, .vsync = 2U, .presented = true, .before_step = true});
    CHECK((spy.no_enc && spy.fast_run && spy.restore == 1 && spy.zenny_req == 1 &&
           spy.story_on == 1));
    CHECK((spy.leveling == 500 && spy.zenny == 3 && spy.drop == 0 && spy.item == 4));
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 3, .vsync = 3U, .presented = true, .before_step = true});
    CHECK((spy.restore == 1 && spy.zenny_req == 1));
    reg.OnSettingsAll(s, true);
    CHECK((!spy.no_enc && spy.story_off == 1));
    reg.DisableAll();
}

void CheckCrashBackupRecovery(const fs::path& tmp)
{
    CrashBackupSystem backup;
    backup.Configure(tmp / "bak");
    backup.Enable();
    backup.ScratchBuffer().assign(32768U, 0xA5U);
    CHECK((backup.CommitCapture(nullptr, 100U, 1U) && backup.HeapBytes() == 0U &&
           fs::exists(backup.BackupPath())));
    Settings minutely{};
    minutely.crash_backup_minutes = 1;
    backup.OnSettings(minutely);
    std::ofstream(backup.MarkerPath()) << "x";
    fs::last_write_time(backup.MarkerPath(),
                        fs::last_write_time(backup.BackupPath()) + std::chrono::seconds(2));
    backup.BeginSession(true, false);
    CHECK((!backup.HasPendingPrompt() && fs::exists(backup.MarkerPath())));
    fs::last_write_time(backup.BackupPath(),
                        fs::last_write_time(backup.MarkerPath()) + std::chrono::seconds(2));
    backup.BeginSession(false, false);
    CHECK((!backup.HasPendingPrompt() && !backup.ShouldCapture(1000000U, 1U)));
    backup.EndSession();
    CHECK(fs::exists(backup.MarkerPath()));
    const auto crashed_marker = fs::last_write_time(backup.MarkerPath());
    backup.BeginSession(true, false);
    CHECK(backup.HasPendingPrompt());
    backup.OnSettings(minutely);
    CHECK((fs::last_write_time(backup.MarkerPath()) == crashed_marker &&
           !backup.ShouldCapture(1000000U, 1U) && !backup.MarkerUnwritable()));
    backup.ResolvePendingRecovery();
    backup.RecordCapture(1000000U, 1U);
    CHECK(!backup.ShouldCapture(1000U, 1U));
    CHECK(backup.ShouldCapture(1000U + CrashBackupSystem::kVBlanksPerMinute, 1U));
    const fs::path kept = backup.SetAsideFailedBackup();
    CHECK((!kept.empty() && fs::exists(kept) && !fs::exists(backup.BackupPath())));
    std::ofstream(backup.BackupPath()) << "second";
    CHECK((backup.SetAsideFailedBackup().empty() && fs::exists(backup.BackupPath())));
    CHECK(!backup.ShouldCapture(1000U + (2U * CrashBackupSystem::kVBlanksPerMinute), 1U));
    backup.OnSettings(Settings{});
    CHECK(!fs::exists(backup.MarkerPath()));
    backup.OnSettings(minutely);
    CHECK(fs::exists(backup.MarkerPath()));
    backup.EndSession();
    CHECK(!fs::exists(backup.MarkerPath()));
}

void CheckAreaAutoSaveAndBackup()
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        return;
    }
    const std::array<runtime::ProgramImage, 2> imgs = {{
        MakeBossImage("emi/world00/area024/14", {}, kFirstWordA, kFirstWordA),
        MakeBossImage("emi/battle/battle/03", {}, kTable, kFirstWordB),
    }};
    runtime::OverlayRegistry ov(imgs);
    BattleFastForwardController battle_ff;
    battle_ff.ConfigurePrefixes("emi/battle/", "emi/boss/");
    Settings s{};
    s.battle_fast_forward = true;
    s.fast_forward_speed = kMaxFastForwardSpeed;
    s.auto_save_area = true;
    battle_ff.OnSettings(s);
    ov.Activate(imgs[0]);
    battle_ff.OnImagesChanged(ov);
    CHECK((!battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == 0U));
    ov.Activate(imgs[1]);
    battle_ff.OnImagesChanged(ov);
    CHECK((battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == kMaxFastForwardSpeed));
    battle_ff.TogglePauseForBattle();
    CHECK((battle_ff.IsInBattle() && battle_ff.IsPausedForBattle() && !battle_ff.IsBattleActive() &&
           battle_ff.ActiveSteps() == 0U));
    battle_ff.TogglePauseForBattle();
    CHECK((battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == kMaxFastForwardSpeed));
    battle_ff.TogglePauseForBattle();
    CHECK(battle_ff.IsPausedForBattle());
    ov.ForgetAll();
    ov.Activate(imgs[0]);
    battle_ff.OnImagesChanged(ov);
    CHECK((!battle_ff.IsInBattle() && !battle_ff.IsPausedForBattle()));

    const fs::path tmp = fs::temp_directory_path() / "bof3-feat-behav-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    AutoSaveAreaSystem area_save;
    area_save.Configure(tmp / "auto", "emi/world");
    area_save.OnSettings(s);
    ov.Activate(imgs[0]);
    area_save.OnImagesChanged(ov);
    CHECK(!area_save.ShouldCapture(5000U));
    CHECK(!area_save.ShouldCapture(3000U));
    CHECK(area_save.ShouldCapture(3000U + AutoSaveAreaSystem::kAreaSettleVBlanks));
    const std::array<std::uint8_t, 4> snap_bytes = {1U, 2U, 3U, 4U};
    CHECK(area_save.Writer().Commit(area_save.SavePath(), nullptr, snap_bytes));
    area_save.MarkCaptured();
    CHECK((fs::exists(AutoSaveStatePath(tmp / "auto")) && !area_save.ShouldCapture(500U)));

    CheckCrashBackupRecovery(tmp);
    fs::remove_all(tmp);
}

void CheckCustomPresetAndHardcoreLocks()
{
    const fs::path tmp = fs::temp_directory_path() / "bof3-unbound-presets-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "presets");
    Settings s{};
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=25"));
    CHECK(s.cheats.world_tier == 20);
    CHECK(ApplySettingAssignment(s, "cheats.magic_int_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.battle_regen_percent=300"));
    CHECK(ApplySettingAssignment(s, "cheats.spell_crit_percent=35"));
    const fs::path cfg = tmp / "bof3.toml";
    CHECK(SaveSettings(cfg, s));
    const Settings loaded = ReadSettings(cfg);
    CHECK((loaded.cheats.world_tier == 20 && loaded.cheats.magic_int_scaling == -200 &&
           loaded.cheats.battle_regen_percent == 300 && loaded.cheats.spell_crit_percent == 35));

    Settings vanilla = loaded;
    ApplyVanillaSettings(vanilla);
    CHECK((vanilla.cheats.world_tier == 0 && vanilla.cheats.magic_int_scaling == 0 &&
           vanilla.cheats.spell_crit_percent == 0));

    CheatSystem cheats;
    cheats.SetHardcoreLocked(true);
    cheats.SetSettings(loaded.cheats);
    cheats.Enable();
    CHECK((cheats.IsHardcoreLocked() && !cheats.IsEnabled()));

    Settings preset_out{};
    std::string err;
    const std::string pbody = "schema = 1\n[cheats.rewards]\nitem_multiplier = 7\n";
    CHECK(core::fs::WriteFileAtomic(
        tmp / "presets" / "turbo.toml",
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pbody.data()),
                                      pbody.size())));
    const auto names = ListCustomPresets(tmp / "presets");
    CHECK((names.size() == 1U && names[0] == "turbo"));
    CHECK(LoadPresetFromDirectory(tmp / "presets", "turbo", preset_out, &err));
    CHECK(preset_out.cheats.item_multiplier == 7);
    CHECK(!LoadPresetFromDirectory(tmp / "presets", "../escape", preset_out, &err));
    CHECK(!LoadPresetToml("schema = 1\n[cheats.rewards]\nbogus_key = 1\n", {}, preset_out, &err));
    fs::remove_all(tmp);
}

void CheckTwoLayerScalingConfigStacking()
{
    const fs::path tmp = fs::temp_directory_path() / "bof3-scaling-layer-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "data");

    const std::string base_toml = R"(
[dragon_tier]
hp_base = 1.12

[[enemies]]
id = 10
hp_mult = 1.5
)";
    CHECK(core::fs::WriteFileAtomic(
        tmp / "data" / "data_scaling.toml",
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(base_toml.data()),
                                      base_toml.size())));
    CHECK(runtime::data::LoadScalingConfigOverrides(tmp));
    CHECK(runtime::HostScalingConfig().dragon_tier.hp_base == doctest::Approx(1.12));
    CHECK(runtime::ResolveHostEnemyScalingOverride(10, -1, scaling::EnemyFamily::None).hp_mult ==
          doctest::Approx(1.5));

    // Layer 2 mod stacks ON TOP of Layer 1 user config.
    const std::string_view mod_toml = R"(
[dragon_tier]
core_base = 1.09

[[enemies]]
id = 20
power_mult = 2.0
)";
    CHECK(runtime::data::ApplyModScalingConfigTOML(mod_toml));
    CHECK(runtime::HostScalingConfig().dragon_tier.hp_base == doctest::Approx(1.12));
    CHECK(runtime::HostScalingConfig().dragon_tier.core_base == doctest::Approx(1.09));
    CHECK(runtime::ResolveHostEnemyScalingOverride(10, -1, scaling::EnemyFamily::None).hp_mult ==
          doctest::Approx(1.5));
    CHECK(runtime::ResolveHostEnemyScalingOverride(20, -1, scaling::EnemyFamily::None).power_mult ==
          doctest::Approx(2.0));

    // Disabling mod cleanly restores Layer 1 user config without wiping it.
    CHECK(runtime::data::ApplyModScalingConfigTOML({}));
    CHECK(runtime::HostScalingConfig().dragon_tier.hp_base == doctest::Approx(1.12));
    CHECK(runtime::HostScalingConfig().dragon_tier.core_base ==
          doctest::Approx(scaling::kWorldTierPosCoreBase));
    CHECK(runtime::ResolveHostEnemyScalingOverride(10, -1, scaling::EnemyFamily::None).hp_mult ==
          doctest::Approx(1.5));
    CHECK(!runtime::ResolveHostEnemyScalingOverride(20, -1, scaling::EnemyFamily::None).active);

    // Reset cleanly for subsequent tests.
    CHECK(runtime::data::ApplyScalingConfigTOML({}));
    fs::remove_all(tmp);
}

} // namespace

void CheckFeatureBehaviors()
{
    CheckCheatFeatureHooks();
    CheckAreaAutoSaveAndBackup();
}

void CheckGameplayPresets()
{
    for (int preset = static_cast<int>(GameplayPreset::Off);
         preset <= static_cast<int>(GameplayPreset::Overdrive); ++preset)
    {
        Settings s{};
        ApplyGameplayPreset(s, preset);
        CHECK(DetectGameplayPreset(s) == preset);
    }
    CheckCustomPresetAndHardcoreLocks();
    CheckTwoLayerScalingConfigStacking();
}

} // namespace runtime::test
