#include "app/enhanced/session.h"
#include "console/cdrom/disc.h"

#include "base/fs/fs.h"
#include "engine/feature_flags.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine_test_common.h"
#include "features/cheats/cheats.h"
#include "features/feature_registry.h"
#include "features/registry.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
#include "runtime/scaling_constants.h"
#include "runtime/scaling_math.h"
#include "runtime/scaling_system.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

void CheckGameplayReset()
{
    class CEmptyDisc final : public psx::IDiscSource
    {
    public:
        std::optional<psx::DiscFile> Find(std::string_view /*path*/) override
        {
            return std::nullopt;
        }

        bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

        [[nodiscard]] std::string Describe() const override { return {}; }
    };

    CEmptyDisc disc;
    runtime::Game game{};
    game.main = []() {};
    const bool headless = platform::IsHeadlessMode();
    platform::SetHeadlessMode(true);
    auto app = std::make_unique<Session>();
    app->game = &game;
    game.gameplay = kSpyGameplay;
    ActiveCheatSpy().resets = 0;
    CHECK(CreateOrResetMachine(*app, disc, platform::gfx::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 1);
    CHECK(CreateOrResetMachine(*app, disc, platform::gfx::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 2);
    game.gameplay = {};
    CHECK(CreateOrResetMachine(*app, disc, platform::gfx::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 2);
    app.reset();
    platform::SetHeadlessMode(headless);
}

void CheckFastRunSpeedSettings()
{
    Settings speed_settings{};
    CHECK(speed_settings.cheats.fast_run_speed == 150);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=175"));
    CHECK(speed_settings.cheats.fast_run_speed == 175);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=250"));
    CHECK(speed_settings.cheats.fast_run_speed == 250);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=300"));
    CHECK(speed_settings.cheats.fast_run_speed == 300);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=9999"));
    CHECK(speed_settings.cheats.fast_run_speed == 300);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=0"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=10"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=50"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    Settings balanced{};
    ApplyGameplayPreset(balanced, static_cast<int>(GameplayPreset::Balanced));
    CHECK((balanced.message_speed == 2 && balanced.cheats.fast_run && balanced.cheats.always_run &&
           balanced.cheats.always_sort && balanced.cheats.master_learn_all &&
           balanced.cheats.fast_run_speed == 125 && balanced.vibration_strength == 75));
    Settings off_haptic{};
    off_haptic.vibration_strength = 90;
    ApplyGameplayPreset(off_haptic, static_cast<int>(GameplayPreset::Off));
    CHECK(off_haptic.vibration_strength == 0);
}

void CheckAreaScalingPresetsSecondary()
{
    Settings dynamic{};
    ApplyGameplayPreset(dynamic, static_cast<int>(GameplayPreset::Dynamic));
    CHECK((dynamic.cheats.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial &&
           dynamic.cheats.monster_level_scaling == runtime::kAreaScalingOff &&
           dynamic.cheats.world_tier == 2 &&
           dynamic.cheats.dragon_trial_director == runtime::kDirectorStandard &&
           dynamic.cheats.boss_scaling_mode == runtime::detail::kBossScalingTiered &&
           dynamic.cheats.enemy_pack_scaling == runtime::detail::kEnemyPackAdaptive));
    Settings overdrive{};
    ApplyGameplayPreset(overdrive, static_cast<int>(GameplayPreset::Overdrive));
    CHECK((overdrive.cheats.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial &&
           overdrive.cheats.monster_level_scaling == runtime::kAreaScalingOff &&
           overdrive.cheats.world_tier == 4 &&
           overdrive.cheats.scaling_curve ==
               static_cast<int>(runtime::detail::ScaleCurve::Overdrive) &&
           overdrive.cheats.dragon_trial_director == runtime::kDirectorStandard &&
           overdrive.cheats.boss_scaling_mode == runtime::detail::kBossScalingTiered &&
           overdrive.cheats.enemy_pack_scaling == runtime::detail::kEnemyPackAdaptive));
}

void CheckAreaScalingPresets()
{
    Settings off{};
    ApplyGameplayPreset(off, static_cast<int>(GameplayPreset::Off));
    CHECK((off.cheats.leveling_speed == 100 &&
           off.cheats.monster_level_scaling == runtime::kAreaScalingOff &&
           off.cheats.monster_level_offset == 0 && off.cheats.monster_level_target == 0 &&
           off.cheats.world_tier == runtime::detail::kWorldTierNeutral));
    Settings balanced{};
    ApplyGameplayPreset(balanced, static_cast<int>(GameplayPreset::Balanced));
    CHECK(
        (balanced.cheats.monster_level_scaling == runtime::kAreaScalingOff &&
         balanced.cheats.monster_level_offset == 0 && balanced.cheats.monster_level_target == 0 &&
         balanced.cheats.world_tier == runtime::detail::kWorldTierNeutral &&
         balanced.cheats.max_level == runtime::detail::kMaxLevelUnlocked &&
         balanced.cheats.scaling_curve == static_cast<int>(runtime::detail::ScaleCurve::Balanced) &&
         balanced.cheats.magic_int_scaling == 100 && balanced.cheats.healing_int_scaling == 100 &&
         balanced.cheats.skill_pwr_scaling == 100 &&
         balanced.cheats.spell_crit_percent == runtime::detail::kSpellCritDefaultModern));
    CheckAreaScalingPresetsSecondary();
}

void CheckAreaScalingSettings()
{
    Settings s{};
    CHECK((s.cheats.leveling_speed == 150 &&
           s.cheats.monster_level_scaling == runtime::kAreaScalingDefault));
    CHECK((s.cheats.field_step_regen == runtime::kFieldStepRegenLight &&
           s.cheats.field_step_regen_percent == 50));
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=300"));
    CHECK(s.cheats.leveling_speed == 300);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=400"));
    CHECK(s.cheats.leveling_speed == 400);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=500"));
    CHECK(s.cheats.leveling_speed == 500);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=99999"));
    CHECK(s.cheats.leveling_speed == 500);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=-100"));
    CHECK(s.cheats.leveling_speed == 0);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=0"));
    CHECK(s.cheats.leveling_speed == 0);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=1"));
    CHECK(s.cheats.leveling_speed == 1);
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_scaling=hard"));
    CHECK((s.cheats.monster_level_scaling == runtime::kAreaScalingHard &&
           s.cheats.monster_level_offset == 4 && s.cheats.monster_level_target == 0));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_scaling=under"));
    CHECK((s.cheats.monster_level_scaling == runtime::kAreaScalingUnder &&
           s.cheats.monster_level_offset == -2 && s.cheats.monster_level_target == 0));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_offset=-50"));
    CHECK((s.cheats.monster_level_scaling == runtime::kAreaScalingCustom &&
           s.cheats.monster_level_offset == -50));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_target=255"));
    CHECK((s.cheats.monster_level_scaling == runtime::kAreaScalingCustom &&
           s.cheats.monster_level_target == 255));
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=16"));
    CHECK(s.cheats.world_tier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=-5"));
    CHECK(s.cheats.world_tier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.magic_int_scaling=-200"));
    CHECK(s.cheats.magic_int_scaling == -200);
    CHECK(ApplySettingAssignment(s, "cheats.battle_regen_percent=300"));
    CHECK(s.cheats.battle_regen_percent == 300);
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen_percent=-200"));
    CHECK((s.cheats.field_step_regen == runtime::kFieldStepRegenCustom &&
           s.cheats.field_step_regen_percent == -200));
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen=strong"));
    CHECK((s.cheats.field_step_regen == runtime::kFieldStepRegenStrong &&
           s.cheats.field_step_regen_percent == 200));
    CHECK(!ApplySettingAssignment(s, "cheats.monster_level_scaling=bogus"));
    CHECK(!ApplySettingAssignment(s, "cheats.exp_multiplier=2"));
    CHECK(!ApplySettingAssignment(s, "cheats.area_exp_scaling=75"));
    CheckAreaScalingPresets();
}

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

void CheckScalingRateSettingsAndHardcoreLock()
{
    namespace sc = runtime::detail;
    Settings rate_settings{};
    CHECK(ApplySettingAssignment(rate_settings, "cheats.rng_mode=lucky"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.learn_rate_mode=fast"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.escape_rate_mode=pity"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.learn_rate_percent=250"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.steal_rate_percent=300"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.escape_rate_percent=175"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.scaling_curve=balanced"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.enemy_pack_scaling=swarm"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.boss_scaling_mode=tiered"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.max_level=200"));
    CHECK((rate_settings.rng_mode == runtime::RngMode::Lucky &&
           rate_settings.cheats.learn_rate_mode == 4 &&
           rate_settings.cheats.escape_rate_mode == 3 &&
           rate_settings.cheats.learn_rate_percent == 250 &&
           rate_settings.cheats.steal_rate_percent == 300 &&
           rate_settings.cheats.escape_rate_percent == 175 &&
           rate_settings.cheats.scaling_curve == 1 &&
           rate_settings.cheats.enemy_pack_scaling == sc::kEnemyPackSwarm &&
           rate_settings.cheats.boss_scaling_mode == sc::kBossScalingTiered &&
           rate_settings.cheats.max_level == 200));
    CheatSystem rng_cheats;
    rng_cheats.OnSettings(rate_settings);
    CHECK(rng_cheats.RngMode() == static_cast<int>(runtime::RngMode::Lucky));
    rng_cheats.SetHardcoreLocked(true);
    rng_cheats.OnSettings(rate_settings);
    CHECK(rng_cheats.RngMode() == 0);

    std::uint64_t acc = 0U;
    CHECK(sc::StepFixedPointPool(acc, 55000U, sc::kFixedPointScale, 10U, 100U, true, 1U) == 5U);
    CHECK(sc::StepFixedPointPool(acc, 55000U, sc::kFixedPointScale, 15U, 100U, true, 1U) == 6U);
    acc = 0U;
    CHECK(sc::StepFixedPointPool(acc, 999999U, sc::kFixedPointScale, 5U, 100U, false, 1U) == 4U);
    CHECK(sc::StepFixedPointPool(acc, 999999U, sc::kFixedPointScale, 5U, 100U, false, 0U) == 5U);

    CHECK(sc::AreaPresetOffset(sc::kAreaScalingHard) == 4);
    CHECK(sc::FieldRegenModeForPercent(200) == sc::kFieldStepRegenStrong);
    CHECK(sc::FieldRegenModeForPercent(-100) == sc::kFieldStepRegenCustom);
    CHECK(sc::EffectiveFieldRegenPercent(sc::kFieldStepRegenOff, 50) == 0);
    CHECK(sc::EffectiveFieldRegenPercent(sc::kFieldStepRegenCustom, -250) == -250);
    CHECK((NextLevelingSpeed(150) == 175 && NextLevelingSpeed(1000) == 50));
}

void CheckScalingCurveAndRetailHelpers()
{
    namespace sc = runtime::detail;
    CHECK((sc::EvalEffectiveStat(0, 200, sc::ScaleCurve::Dynamic) == 0 &&
           sc::EvalEffectiveStat(-50, 200, sc::ScaleCurve::Dynamic) == 0 &&
           sc::EvalEffectiveStat(150, 200, sc::ScaleCurve::Dynamic) == 150 &&
           sc::EvalEffectiveStat(200, 200, sc::ScaleCurve::Dynamic) == 200));
    CHECK(sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Overdrive) >
          sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Dynamic));
    CHECK(sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Dynamic) >
          sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Balanced));
    CHECK((sc::EvalEffectiveGrowthLevel(1.0) == 3.0 && sc::EvalEffectiveGrowthLevel(40.0) == 42.0 &&
           sc::EvalEffectiveGrowthLevel(99.0) > sc::EvalEffectiveGrowthLevel(40.0) &&
           sc::EvalEffectiveGrowthLevel(255.0) > sc::EvalEffectiveGrowthLevel(99.0)));
    CHECK((sc::EvalTrueHit2RN(90) == 98 && sc::EvalTrueHit2RN(50) == 50 &&
           sc::EvalTrueHit2RN(10) == 2));
    CHECK(sc::EvalRationalMitigation(100.0, 100.0) == 0.5);
    CHECK(sc::EvalComebackBonusPct(100, 1000, true, sc::ScaleCurve::Balanced) > 0);
    CHECK(sc::EvalComebackBonusPct(500, 1000, true, sc::ScaleCurve::Balanced) == 0);
    CHECK(sc::EvalComebackBonusPct(100, 1000, true, sc::ScaleCurve::Overdrive) >
          sc::EvalComebackBonusPct(100, 1000, true, sc::ScaleCurve::Balanced));
    CHECK(std::abs(sc::EvalHyperbolicCap(100.0, 40.0, 100.0) - 20.0) < 1e-9);
    CHECK(sc::EvalHyperbolicCap(0.0, 40.0, 100.0) == 0.0);
    CHECK(sc::ComposeScaleMultipliers(100, 120, 125) == 150);
    CHECK((sc::EvalRetailDamageVariance(100, 0) == 85 &&
           sc::EvalRetailDamageVariance(100, 3) == 100 &&
           sc::EvalRetailDamageVariance(100, 7) == 120));
    CHECK(sc::EvalRetailPhysicalDamage(120, 80, 3) == 32);
    CHECK(sc::EvalRetailPhysicalDamage(120, 80, 0) < sc::EvalRetailPhysicalDamage(120, 80, 3));
    CHECK(sc::EvalRetailPhysicalDamage(120, 80, 7) > sc::EvalRetailPhysicalDamage(120, 80, 3));
    CHECK(sc::EvalRetailMagicDamage(100, 100, 0, 3) == 200);
    CHECK(sc::EvalRetailMagicDamage(100, 100, 100, 3) == 160);
    CHECK(sc::EvalRetailMagicDamage(100, 100, 500, 3) == 100);
    CHECK((sc::EvalRetailMagicDamage(100, 100, 0, 0) == 170 &&
           sc::EvalRetailMagicDamage(100, 100, 0, 7) == 240));
    CHECK((static_cast<int>(sc::EnemyFamily::Dragon) == 1 &&
           static_cast<int>(sc::EnemyFamily::Demon) == 4));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 5,
                              .effective_level = 50,
                              .tier = sc::EnemyEncounterTier::ScriptedEvent}) == 100);
    CHECK((sc::EvalLearnDenomSmooth(48, 0) == 32 && sc::EvalLearnDenomSmooth(48, 4) == 1));
    CHECK((sc::EvalLearnDenomPity(48, 0) == 8 && sc::EvalLearnDenomPity(48, 3) == 1));
    CHECK((sc::EvalLearnDenomFast(48, 0) == 4 && sc::EvalLearnDenomFast(48, 2) == 1));
    CHECK((sc::ApplyLearnRatePercent(48, 0) == 0 && sc::ApplyLearnRatePercent(48, 1) == 255));
    CHECK((sc::ApplyEscapeRatePercent(32, 0) == -1 && sc::ApplyEscapeRatePercent(40, 200) == 64));
    CHECK((sc::ApplyStealRatePercent(16, 0) == 0 && sc::ApplyStealRatePercent(200, 200) == 256));
}

void CheckScalingMathPrimitives()
{
    namespace sc = runtime::detail;
    CHECK((sc::SoftCap(500, 200) == 350 && sc::SoftCap(150, 200) == 150));
    CHECK(sc::SafeScale(100, 1.5, 1, 999) == 150);
    CHECK(sc::SafeScale(100, std::numeric_limits<double>::quiet_NaN(), 1, 999) == 1);
    CHECK(sc::SafeScale(100, std::numeric_limits<double>::infinity(), 1, 999) == 999);
    CHECK(sc::SafeScale(100, -5.0, 1, 999) == 1);
    CHECK(sc::SafeScale(-10, 2.0, 1, 999) == -10);
    CHECK(sc::EvalHyperbolicBonus(200.0, 40.0, 200.0, 100) == doctest::Approx(20.0));
    CHECK(sc::EvalHyperbolicBonus(-10.0, 40.0, 200.0, 100) == 0.0);
    CHECK((sc::EvalOpposedRatio(200.0, 200.0, 100, 80, 125) == 100 &&
           sc::EvalOpposedRatio(400.0, 100.0, 100, 80, 125) > 100 &&
           sc::EvalOpposedRatio(100.0, 400.0, 100, 80, 125) < 100));
    CHECK(sc::ScalePercentRoundPositive(200, 0, 32767) == 1);
    CHECK(sc::ScalePercentRoundPositive(200, 100000, 32767) == 32767);
    CHECK(sc::ScalePercentRound(200, 0, 32767) == 0);
    CHECK(sc::MultiplyCapped(200, 0, 32767) == 0);
    CHECK(sc::MultiplyCapped(INT64_MAX / 2, 10, sc::kSafeRewardCeiling) == sc::kSafeRewardCeiling);
    CHECK(sc::ScalePowerLaw(100, 9999, 1, 5.0, 1, sc::kEnemyExpCap) == sc::kEnemyExpCap);
    CHECK(sc::ScalePowerLaw(100, 1, 9999, 5.0, 1, sc::kEnemyExpCap) == 1);
    CheckScalingCurveAndRetailHelpers();
    CheckScalingRateSettingsAndHardcoreLock();
}

void CheckHarmonicSpeedCadence()
{
    namespace sc = runtime::detail;
    constexpr std::array<int, 6> kRates = {0, 1, 2, 4, 8, 16};
    for (const int base_idx : {3, 4})
    {
        const double base_frames =
            16.0 / static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        const double min_pct = 100.0 * static_cast<double>(kRates[1]) /
                               static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        const double max_pct = 100.0 * static_cast<double>(kRates[5]) /
                               static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        for (int speed_pct = sc::kFastRunSpeedMinPercent; speed_pct <= sc::kFastRunSpeedMaxPercent;
             speed_pct += 5)
        {
            int accum = 0;
            double total_frames = 0.0;
            constexpr int kSteps = 20000;
            for (int step = 0; step < kSteps; ++step)
            {
                const int idx = sc::SelectHarmonicSpeedIndex(base_idx, speed_pct, accum);
                CHECK((idx >= 1 && idx <= 5));
                total_frames += 16.0 / static_cast<double>(kRates[static_cast<std::size_t>(idx)]);
            }
            const double actual_pct =
                100.0 * (static_cast<double>(kSteps) * base_frames) / total_frames;
            const double expected_pct =
                std::clamp(static_cast<double>(speed_pct), min_pct, max_pct);
            const double rel_err = std::abs(actual_pct - expected_pct) / expected_pct;
            CHECK(rel_err < 0.0005);
        }
    }
}

void CheckEncounterPackScalingMath()
{
    namespace sc = runtime::detail;
    // Axis 5: enemy_pack_scaling is the SINGLE authoritative knob for pack size.
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingOff, 10, 0, 20, 16, sc::kEnemyPackOff) ==
          sc::kRetailEncounterSpawnChances);
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingHard, 0, 0, 20, 16, sc::kEnemyPackOff) ==
          sc::kRetailEncounterSpawnChances);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingHard, 0, 0, 20, 16,
                                               sc::kEnemyPackOff) == 0);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 0, 50, 20, 16,
                                               sc::kEnemyPackOff) == 0);
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingOff, 0, 0, 20, 0,
                                           sc::kEnemyPackAdaptive) ==
          sc::kRetailEncounterSpawnChances);
    const auto adaptive_pos =
        sc::ComputeEncounterSpawnChances(sc::kAreaScalingOff, 0, 0, 20, 6, sc::kEnemyPackAdaptive);
    const auto adaptive_max =
        sc::ComputeEncounterSpawnChances(sc::kAreaScalingOff, 0, 0, 20, 10, sc::kEnemyPackAdaptive);
    CHECK((adaptive_pos[0] == 0x10U && adaptive_pos[3] >= 0x0CU &&
           adaptive_pos[7] > sc::kRetailEncounterSpawnChances[7]));
    for (const std::uint8_t chance : adaptive_max)
    {
        CHECK(chance > 0U);
    }
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 0,
                                               sc::kEnemyPackSubtle) == 1);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 0,
                                               sc::kEnemyPackBalanced) == 2);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 0,
                                               sc::kEnemyPackSwarm) == 3);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 0,
                                               sc::kEnemyPackAdaptive) == 0);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 8,
                                               sc::kEnemyPackAdaptive) == 2);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, 16,
                                               sc::kEnemyPackAdaptive) == 3);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 0, 0, 20, -5,
                                               sc::kEnemyPackAdaptive) == 0);
    CHECK(sc::ScaleEnemyAbilityPower(100, 10, 10, 0, sc::kDamageCapUncapped) == 100);
    CHECK(sc::ScaleEnemyAbilityPower(0, 10, 40, 0, sc::kDamageCapUncapped) == 0);
    CHECK(sc::ScaleEnemyAbilityPower(100, 0, 40, 0, sc::kDamageCapUncapped) == 100);
    CHECK(sc::ScaleEnemyAbilityPower(100, 10, 40, 0, sc::kDamageCapUncapped) > 150);
    CHECK(sc::ScaleEnemyAbilityPower(100, 40, 10, 0, sc::kDamageCapUncapped) < 70);
    CHECK(sc::ScaleEnemyAbilityPower(30000, 10, 40, 0, sc::kDamageCapUncapped) ==
          sc::kDamageCapUncapped);
}

void CheckUnifiedEnemyStatExponents()
{
    namespace sc = runtime::detail;
    const auto norm = sc::GetEnemyTierExponents(sc::EnemyEncounterTier::Normal);
    const auto mini = sc::GetEnemyTierExponents(sc::EnemyEncounterTier::MiniBoss);
    const auto major = sc::GetEnemyTierExponents(sc::EnemyEncounterTier::MajorBoss);
    const auto super = sc::GetEnemyTierExponents(sc::EnemyEncounterTier::SuperBoss);
    CHECK((norm.defense < norm.power && mini.defense < mini.power && major.defense < major.power &&
           super.defense < super.power));
    CHECK((major.hp > norm.hp && major.ap > norm.ap && major.power > norm.power &&
           major.agility > norm.agility && major.ability > norm.ability));
    using K = sc::EnemyStatKind;
    const auto sc_stat = [](std::int64_t val, K k, int base, int eff)
    {
        return sc::ScaleEnemyStat(
            {.value = val, .kind = k, .base_level = base, .effective_level = eff});
    };
    CHECK((sc_stat(100, K::Hp, 20, 20) == 100 && sc_stat(100, K::Hp, 10, 20) == 192 &&
           sc_stat(100, K::Hp, 10, 60) == 443));
    CHECK((sc_stat(100, K::Ap, 10, 20) == 162 && sc_stat(100, K::Power, 10, 20) == 168));
    CHECK(sc_stat(100, K::Defense, 10, 20) < sc_stat(100, K::Power, 10, 20));
    CHECK(sc_stat(100, K::Agility, 10, 20) == 135);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = K::Hp,
                              .base_level = 10,
                              .effective_level = 20,
                              .tier = sc::EnemyEncounterTier::MajorBoss,
                              .boss_scaling_mode = sc::kBossScalingNative}) == 100);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = K::Hp,
                              .base_level = 10,
                              .effective_level = 20,
                              .tier = sc::EnemyEncounterTier::MajorBoss,
                              .boss_scaling_mode = sc::kBossScalingMatched}) ==
          sc_stat(100, K::Hp, 10, 20));
    CHECK(sc::ScaleEnemyStat({.value = 65535,
                              .kind = K::Hp,
                              .base_level = 10,
                              .effective_level = 40,
                              .at_sentinel = true}) == 65535);
}

void CheckLoweredCritAndAdditivePlan()
{
    namespace sc = runtime::detail;
    // Lowered physical and spell crit bounds (Lv 15 / Lv 35 Nina Modern profile).
    CHECK((sc::kCritAgiMaxBonusPct == 8.0 && sc::kCritAgiHalfK == 300.0));
    CHECK(sc::GetScaleCurveProfile(sc::ScaleCurve::Off).crit_cap_pct == 6.0);
    CHECK(sc::GetScaleCurveProfile(sc::ScaleCurve::Balanced).crit_cap_pct == 8.0);
    CHECK((sc::kSpellCritDefaultModern == 5 && sc::kSpellCritIntDivisor == 45 &&
           sc::kSpellCritPhysicalShareDivisor == 6 && sc::kSpellCritMaxNonGuaranteedPct == 45));
    const std::int32_t nina_lv15 = sc::EvalSpellCritChancePct({
        .base_pct = sc::kSpellCritDefaultModern,
        .caster_int = 45,
        .target_int = 25,
        .caster_phys_crit = 12,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
        .rng_bonus_pct = sc::kSpellCritSmoothBonus,
    });
    const std::int32_t nina_lv35 = sc::EvalSpellCritChancePct({
        .base_pct = sc::kSpellCritDefaultModern,
        .caster_int = 110,
        .target_int = 45,
        .caster_phys_crit = 18,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
        .rng_bonus_pct = sc::kSpellCritSmoothBonus,
    });
    CHECK((nina_lv15 >= 6 && nina_lv15 <= 12));
    CHECK((nina_lv35 >= 10 && nina_lv35 <= 16));
    // Negative scaling never grants a positive party edge, and combined edge caps at 15%.
    CHECK(sc::PartyEdgePercent(-100) == 0);
    CHECK(sc::EffectivePartyEdgeForCurve(sc::ScaleCurve::Balanced, -100) == 0);
    CHECK(sc::ResolvePartyEdgePct(sc::ScaleCurve::Balanced, -100, 10, 10) == 0);
    CHECK(sc::ResolvePartyEdgePct(sc::ScaleCurve::Overdrive, 125, 10, 10) ==
          sc::kPartyEdgeHardCapPct);
    // Combat modifier slots compose additively in ResolveOnce while crit stays multiplicative.
    const sc::ScalingPlan additive_plan =
        sc::ScalingPlan{
            .base_value = 100,
            .outcome = sc::OutcomeKind::Damage,
            .is_party = true,
        }
            .WithStatAxis(1.10)
            .WithCurveEdge(1.10)
            .WithFormation(1.10)
            .WithElemental(1.20)
            .WithCrit(1.50);
    CHECK(sc::ScalingSystem::ResolveOnce(additive_plan) == 225);
}

void CheckSpellCritChanceAndDamage()
{
    namespace sc = runtime::detail;
    // Spell crit chance and 1.5x damage cap rules.
    CHECK(sc::EvalSpellCritChancePct({.base_pct = 0, .caster_int = 200, .is_party = true}) == 0);
    CHECK(sc::EvalSpellCritChancePct({.base_pct = 100, .caster_int = 1, .is_party = false}) == 100);
    const std::int32_t party_spell_crit = sc::EvalSpellCritChancePct({
        .base_pct = 10,
        .caster_int = 200,
        .target_int = 100,
        .caster_phys_crit = 16,
        .is_party = true,
        .curve = sc::ScaleCurve::Balanced,
    });
    const std::int32_t enemy_spell_crit = sc::EvalSpellCritChancePct({
        .base_pct = 10,
        .caster_int = 200,
        .target_int = 100,
        .caster_phys_crit = 16,
        .is_party = false,
        .curve = sc::ScaleCurve::Balanced,
    });
    CHECK(party_spell_crit > enemy_spell_crit);
    CHECK(party_spell_crit <= sc::kSpellCritMaxNonGuaranteedPct);
    const std::int32_t modern_bonus = sc::EvalSpellCritChancePct({
        .base_pct = 10,
        .caster_int = 100,
        .target_int = 100,
        .is_party = true,
        .rng_bonus_pct = sc::kSpellCritSmoothBonus,
    });
    const std::int32_t lucky_bonus = sc::EvalSpellCritChancePct({
        .base_pct = 10,
        .caster_int = 100,
        .target_int = 100,
        .is_party = true,
        .rng_bonus_pct = sc::kSpellCritLuckyBonus,
    });
    CHECK(lucky_bonus == modern_bonus + (sc::kSpellCritLuckyBonus - sc::kSpellCritSmoothBonus));
    CheckLoweredCritAndAdditivePlan();
    CHECK(sc::ApplySpellCritDamage(100) == 150);
    CHECK(sc::ApplySpellCritDamage(30000, sc::kDamageCapUncapped) == sc::kDamageCapUncapped);
    CHECK(sc::ApplySpellCritDamage(0) == 0);
}

void CheckClosedLoopOpposedFactors()
{
    namespace sc = runtime::detail;
    // 2. Closed-loop opposed factor, triage urgency, and encounter difficulty.
    CHECK(sc::EvalOpposedFactorPct(200, 200, 100, sc::ScaleCurve::Off) == 100);
    CHECK(sc::EvalOpposedFactorPct(200, 0, 100, sc::ScaleCurve::Off) == 100);
    CHECK(sc::EvalOpposedFactorPct(500, 100, 200, sc::ScaleCurve::Off) <= sc::kOpposedMaxPct);
    CHECK(sc::EvalOpposedFactorPct(100, 500, 200, sc::ScaleCurve::Off) >= sc::kOpposedMinPct);
    CHECK(sc::EvalTriageUrgencyPct(500, 1000) == 100);
    CHECK(sc::EvalTriageUrgencyPct(100, 1000) > 100);
    CHECK(sc::EvalEncounterDifficultyPct(0, 0) == 100);
    CHECK(sc::EvalEncounterDifficultyPct(12, 0) == 100); // No level double-dip.
    CHECK(sc::EvalEncounterDifficultyPct(0, 1) == 106);
    CHECK(sc::EvalEncounterDifficultyPct(0, 4) == 124);
    CHECK(sc::EvalEncounterDifficultyPct(0, 10) == 124);
}

void CheckTypedMagicAndHealEntrypoints(const runtime::detail::CombatStatBlock& mage,
                                       const runtime::detail::CombatStatBlock& tank)
{
    namespace sc = runtime::detail;
    using Cat = sc::AbilityScaleCategory;
    const std::int64_t mag_enemy = sc::ScaleAbilityDamage({.value = 500,
                                                           .category = Cat::MagicAttack,
                                                           .attacker = mage,
                                                           .defender = tank,
                                                           .magic_int_scaling = 100,
                                                           .enemy_base_level = 10,
                                                           .enemy_effective_level = 10,
                                                           .is_party = false});
    const std::int64_t mag_party = sc::ScaleAbilityDamage({.value = 500,
                                                           .category = Cat::MagicAttack,
                                                           .attacker = mage,
                                                           .defender = tank,
                                                           .magic_int_scaling = 100,
                                                           .is_party = true});
    CHECK(mag_enemy < mag_party);
    const std::int64_t heal_low = sc::ScaleHealAmount({.value = 200,
                                                       .caster_int = 200,
                                                       .target_hp = 100,
                                                       .target_max_hp = 1000,
                                                       .healing_int_scaling = 100,
                                                       .is_party = true});
    const std::int64_t heal_high = sc::ScaleHealAmount({.value = 200,
                                                        .caster_int = 200,
                                                        .target_hp = 900,
                                                        .target_max_hp = 1000,
                                                        .healing_int_scaling = 100,
                                                        .is_party = true});
    CHECK(heal_low > heal_high);
}

void CheckTypedAbilityAndHealEntrypoints()
{
    namespace sc = runtime::detail;
    using Cat = sc::AbilityScaleCategory;
    const sc::CombatStatBlock mage{
        .max_hp = 1200, .power = 100, .defense = 100, .intelligence = 300};
    const sc::CombatStatBlock tank{
        .max_hp = 2000, .power = 200, .defense = 350, .agility = 100, .intelligence = 80};
    for (const Cat fixed_cat : {Cat::PercentHp, Cat::InstantDeath, Cat::Breath})
    {
        CHECK(sc::ScaleAbilityDamage({.value = 500,
                                      .category = fixed_cat,
                                      .attacker = mage,
                                      .enemy_base_level = 10,
                                      .enemy_effective_level = 40}) == 500);
    }
    const std::int64_t phys_def = sc::ScaleAbilityDamage({.value = 500,
                                                          .category = Cat::PhysicalAttack,
                                                          .attacker = mage,
                                                          .defender = tank,
                                                          .skill_pwr_scaling = 100,
                                                          .is_party = true});
    const std::int64_t phys_raw = sc::ScaleAbilityDamage({.value = 500,
                                                          .category = Cat::PhysicalAttack,
                                                          .attacker = mage,
                                                          .skill_pwr_scaling = 100,
                                                          .is_party = true});
    CHECK(phys_def < phys_raw);
    CheckTypedMagicAndHealEntrypoints(mage, tank);
}

void CheckTypedItemAndWorldEntrypoints()
{
    namespace sc = runtime::detail;
    CHECK(sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .target_max_pool = 999,
                               .healing_int_scaling = 0}) == 100);
    CHECK(sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .target_max_pool = 3996,
                               .healing_int_scaling = 0}) == 200);
    CHECK(sc::ScaleRegenStep(
              {.kind = sc::RegenKind::Equipment, .value = 1, .max_pool = 999, .percent = 0}) == 1);
    CHECK(sc::ScaleRegenStep(
              {.kind = sc::RegenKind::Equipment, .value = 1, .max_pool = 2000, .percent = 0}) == 2);
    CHECK(sc::ScaleHazardDamage({.value = 10, .max_hp = 999, .enemy_scaling_active = true}) == 10);
    CHECK(sc::ScaleHazardDamage({.value = 10, .max_hp = 3996, .enemy_scaling_active = true}) == 20);
    CHECK(sc::ScaleEconomyPrice({.kind = sc::EconomyKind::InnCost, .value = 200, .percent = 100}) ==
          200);
    CHECK(sc::ScaleAdventureRate(
              {.kind = sc::AdventureKind::FishingBiteChance, .value = 7, .factor = 3}) == 16);
}

void CheckDebuffCaps()
{
    namespace sc = runtime::detail;
    const auto buff_mid = sc::EvalStatChangeDelta(
        {.delta = 10, .atk_int = 120, .is_party_caster = true, .scaling_active = true});
    const auto buff_od = sc::EvalStatChangeDelta({.delta = 10,
                                                  .atk_int = 300,
                                                  .is_party_caster = true,
                                                  .scaling_active = true,
                                                  .curve = sc::ScaleCurve::Overdrive});
    CHECK((buff_mid >= 10 && buff_mid <= 15 && buff_od >= buff_mid && buff_od <= 15));
    CHECK(sc::EvalStatChangeDelta(
              {.delta = 48, .atk_int = 400, .is_party_caster = true, .scaling_active = true}) ==
          sc::kBuffStepCapPct);
    const auto debuff_norm = sc::EvalStatChangeDelta({.delta = -20,
                                                      .atk_int = 300,
                                                      .def_int = 20,
                                                      .is_party_caster = true,
                                                      .is_boss_target = false,
                                                      .scaling_active = true});
    const auto debuff_boss = sc::EvalStatChangeDelta({.delta = -20,
                                                      .atk_int = 300,
                                                      .def_int = 20,
                                                      .is_party_caster = true,
                                                      .is_boss_target = true,
                                                      .scaling_active = true});
    CHECK((debuff_norm >= sc::kDebuffCapNormal && debuff_norm <= -1 &&
           debuff_boss >= sc::kDebuffCapBoss && debuff_boss <= -1));
}

void CheckStatusAndStatChangeDeltas()
{
    namespace sc = runtime::detail;
    CHECK(sc::EvalStatusAbilityHitChancePct({.base_hit_pct = 50,
                                             .atk_int = 20,
                                             .def_int = 400,
                                             .resistance_pct = 50,
                                             .same_side_helpful = true}) == 100);
    CHECK(sc::EvalStatusAbilityHitChancePct({.base_hit_pct = 90,
                                             .atk_int = 200,
                                             .def_int = 10,
                                             .resistance_pct = 0,
                                             .is_party_caster = true,
                                             .modern_rng = true}) == 0);
    const auto high_int_status = sc::EvalStatusAbilityHitChancePct({.base_hit_pct = 70,
                                                                    .atk_int = 40,
                                                                    .def_int = 400,
                                                                    .resistance_pct = 100,
                                                                    .is_party_caster = true,
                                                                    .modern_rng = true});
    const auto maxed_status = sc::EvalStatusAbilityHitChancePct({.base_hit_pct = 100,
                                                                 .atk_int = 400,
                                                                 .def_int = 10,
                                                                 .resistance_pct = 100,
                                                                 .is_party_caster = true,
                                                                 .lucky_rng = true});
    CHECK((high_int_status >= sc::kStatusMinPct && high_int_status <= sc::kStatusMaxPct &&
           maxed_status == sc::kStatusMaxPct));
    CHECK((static_cast<int>(sc::HitChanceMode::StatChangeDelta) == 4 &&
           sc::EvalStatChangeDelta({.delta = 10, .atk_int = 200, .scaling_active = false}) == 10));
    CheckDebuffCaps();
}

void CheckHitAndStatChangeContracts()
{
    namespace sc = runtime::detail;
    const sc::CombatStatBlock strong_enemy{.power = 400, .intelligence = 400};
    const sc::CombatStatBlock weak_party{.defense = 50, .intelligence = 50};
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::PhysicalAttack,
                                  .attacker = strong_enemy,
                                  .defender = weak_party,
                                  .skill_pwr_scaling = 125,
                                  .is_party = false}) <= 100);
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::MagicAttack,
                                  .attacker = strong_enemy,
                                  .defender = weak_party,
                                  .magic_int_scaling = 125,
                                  .is_party = false}) <= 112);
    CHECK((static_cast<int>(sc::HitChanceMode::Revive) == 2 &&
           static_cast<int>(sc::HitChanceMode::StatusOrAbility) == 3));
    CHECK(sc::EvalReviveHitChancePct({.raw_hit_pct = 75, .is_party_target = true}) == 75);
    CHECK(sc::EvalReviveHitChancePct(
              {.raw_hit_pct = 75, .is_party_target = true, .modern_rng = true}) == 100);
    CHECK(sc::EvalReviveHitChancePct(
              {.raw_hit_pct = 75, .is_party_target = true, .lucky_rng = true}) == 100);
    CHECK(sc::EvalReviveHitChancePct(
              {.raw_hit_pct = 75, .is_party_target = true, .scaling_active = true}) == 100);
    CHECK(sc::EvalReviveHitChancePct(
              {.raw_hit_pct = 75, .is_party_target = false, .modern_rng = true}) == 75);
    CheckStatusAndStatChangeDeltas();
}

void CheckWorldTierAndHyperbolicCap()
{
    namespace sc = runtime::detail;
    CHECK(sc::EvalHyperbolicCap(0.0, 1.0, sc::kMagicWardHalfK) == 0.0);
    CHECK(sc::EvalHyperbolicCap(250.0, 1.0, sc::kMagicWardHalfK) == 0.5);
    CHECK(sc::EvalHyperbolicCap(100000.0, 1.0, sc::kMagicWardHalfK) < 1.0);
    const sc::WorldTierProfile std99 = sc::EvalWorldTierProfile(0, 99, 99);
    const sc::WorldTierProfile std200 = sc::EvalWorldTierProfile(0, 200, 255);
    CHECK((std99.hp_mult == 1.0 && std99.exp_mult == 1.0 && std99.pack_delta == 0));
    CHECK((std200.hp_mult == 1.0 && std200.core_mult == 1.0 && std200.rate_bonus_pct == 0));
    const sc::WorldTierProfile dt0 = sc::EvalWorldTierProfile(0, 30, 99);
    const sc::WorldTierProfile dt5 = sc::EvalWorldTierProfile(5, 30, 99);
    const sc::WorldTierProfile dt8_30 = sc::EvalWorldTierProfile(8, 30, 99);
    const sc::WorldTierProfile dt8_99 = sc::EvalWorldTierProfile(8, 99, 99);
    const sc::WorldTierProfile dt10_180 = sc::EvalWorldTierProfile(10, 180, 255);
    CHECK((dt0.hp_mult == 1.0 && dt0.exp_mult == 1.0 && dt0.rate_bonus_pct == 0 &&
           dt0.party_offense_mult == 1.0 && dt0.party_defense_mult == 1.0 &&
           dt0.party_heal_mult == 1.0 && dt0.party_growth_bonus_pct == 0 &&
           dt0.party_ap_cost_mult == 1.0));
    CHECK((dt5.hp_mult > 1.5 && dt5.exp_mult > 3.0 && dt5.pack_delta == 1 &&
           dt5.rate_bonus_pct == 100 && dt5.party_offense_mult > dt5.def_mult &&
           dt5.party_defense_mult > 1.0 && dt5.party_heal_mult > 1.0 &&
           dt5.party_growth_bonus_pct > 0 && dt5.party_ap_cost_mult < 1.0));
    CHECK((dt8_30.hp_mult > 2.0 && dt8_30.def_mult < dt8_30.hp_mult && dt8_30.pack_delta == 2 &&
           dt8_30.rate_bonus_pct == 160 && dt8_30.party_offense_mult > dt8_30.def_mult));
    CHECK((dt8_99.hp_mult == dt8_30.hp_mult && dt8_99.exp_mult == dt8_30.exp_mult));
    CHECK((dt10_180.hp_mult > dt8_99.hp_mult && dt10_180.exp_mult > dt8_99.exp_mult));
    // Dragon Tier encompasses smooth monotonic party-level scaling alongside Diablo tier
    // multipliers.
    CHECK(sc::EvalDragonTrialTargetLevel(3, 30, 0) == 3);
    CHECK(sc::EvalDragonTrialTargetLevel(3, 30, 1) == 31);
    CHECK(sc::EvalDragonTrialTargetLevel(3, 30, 2) == 32);
    CHECK(sc::EvalDragonTrialTargetLevel(3, 30, 8) == 38);
    CHECK(sc::EvalDragonTrialTargetLevel(30, 30, 2) == 32);
    CHECK(sc::EvalDragonTrialTargetLevel(40, 15, 2) == 40);
    CHECK(sc::EvalDragonTrialTargetLevel(30, 10, -5) == 30);
    // Director tuning widens drift and responsiveness across Gentle / Standard / Aggressive.
    CHECK((sc::GetDirectorModeTuning(sc::kDirectorGentle).max_drift == 3 &&
           sc::GetDirectorModeTuning(sc::kDirectorStandard).max_drift == 5 &&
           sc::GetDirectorModeTuning(sc::kDirectorAggressive).max_drift == 10));
    CHECK((sc::EvalDirectorMomentumBonusPct(-1) == 0 && sc::EvalDirectorMomentumBonusPct(0) == 0 &&
           sc::EvalDirectorMomentumBonusPct(1) == 8 && sc::EvalDirectorMomentumBonusPct(2) == 16 &&
           sc::EvalDirectorMomentumBonusPct(3) == 24 && sc::EvalDirectorMomentumBonusPct(5) == 24));
    CHECK(sc::EvalEffectiveGrowthLevel(40.0) == 42.0);
    CHECK(std::abs(sc::EvalEffectiveGrowthLevel(99.0) - 58.52) < 1e-6);
    CHECK(std::abs(sc::EvalEffectiveGrowthLevel(255.0) - 80.36) < 1e-6);
    CHECK((sc::EvalTrueHitAboveHalf(40) == 40 && sc::EvalTrueHitAboveHalf(90) == 98));
    CHECK(sc::EvalPhysicalHitChancePct({.raw_accuracy = 90,
                                        .atk_agi = 40,
                                        .def_agi = 20,
                                        .def_evasion = 10,
                                        .atk_level = 20,
                                        .def_level = 20,
                                        .is_party_attacker = true,
                                        .modern_rng = true}) >= 90);
    CHECK(sc::EvalPhysicalEvadeChancePct({.raw_evasion = 12,
                                          .atk_agi = 20,
                                          .def_agi = 60,
                                          .atk_accuracy = 90,
                                          .is_party_defender = true,
                                          .modern_rng = true}) <= sc::kEvadeMaxPct);
    CheckHitAndStatChangeContracts();
}

void CheckOrthogonalityAndBossRewards()
{
    namespace sc = runtime::detail;
    CHECK((sc::GetScaleCurveProfile(sc::ScaleCurve::Off).enemy_stat_mult == 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Balanced).enemy_stat_mult == 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Dynamic).enemy_stat_mult == 1.0));
    CHECK((sc::GetScaleCurveProfile(sc::ScaleCurve::Off).boss_pressure_mult == 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Balanced).boss_pressure_mult == 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Dynamic).boss_pressure_mult >= 1.0));
    CHECK((sc::ScalePlayerLevelUpGain(100, sc::ScaleCurve::Off) == 100 &&
           sc::ScalePlayerLevelUpGain(100, sc::ScaleCurve::Dynamic) > 100));
    CHECK(sc::ScalePlayerLevelUpGain(10, sc::ScaleCurve::Overdrive) >
          sc::ScalePlayerLevelUpGain(10, sc::ScaleCurve::Balanced));
    const auto native_boss_exp = sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                                                  .value = 1000,
                                                  .world_tier = 8,
                                                  .curve = sc::ScaleCurve::Balanced,
                                                  .is_boss = true,
                                                  .tier = sc::EnemyEncounterTier::MajorBoss,
                                                  .boss_scaling_mode = sc::kBossScalingNative,
                                                  .party_avg_level = 50,
                                                  .max_level = 99});
    const auto tiered_boss_exp = sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                                                  .value = 1000,
                                                  .world_tier = 8,
                                                  .curve = sc::ScaleCurve::Balanced,
                                                  .is_boss = true,
                                                  .tier = sc::EnemyEncounterTier::MajorBoss,
                                                  .boss_scaling_mode = sc::kBossScalingTiered,
                                                  .party_avg_level = 50,
                                                  .max_level = 99});
    CHECK((native_boss_exp > 1000 && tiered_boss_exp > native_boss_exp));
}

void CheckItemSourceWeaponVsConsumable()
{
    namespace sc = runtime::detail;
    const auto cons_dmg = sc::ScaleItemEffect({.value = 100,
                                               .kind = sc::ItemEffectKind::Damage,
                                               .source = sc::ItemUseSource::Consumable,
                                               .user_int = 80,
                                               .user_pwr = 240,
                                               .defender_int = 50,
                                               .magic_int_scaling = 125,
                                               .is_party = true,
                                               .curve = sc::ScaleCurve::Balanced});
    const auto weap_dmg = sc::ScaleItemEffect({.value = 100,
                                               .kind = sc::ItemEffectKind::Damage,
                                               .source = sc::ItemUseSource::WeaponEffect,
                                               .user_int = 80,
                                               .user_pwr = 240,
                                               .defender_int = 50,
                                               .magic_int_scaling = 125,
                                               .is_party = true,
                                               .curve = sc::ScaleCurve::Balanced});
    CHECK(weap_dmg > cons_dmg);
    const auto armor_dmg = sc::ScaleItemEffect({.value = 100,
                                                .kind = sc::ItemEffectKind::Damage,
                                                .source = sc::ItemUseSource::ArmorEffect,
                                                .user_int = 80,
                                                .user_pwr = 80,
                                                .defender_int = 50,
                                                .magic_int_scaling = 125,
                                                .world_tier = 4,
                                                .is_party = true,
                                                .curve = sc::ScaleCurve::Dynamic});
    const auto acc_dmg = sc::ScaleItemEffect({.value = 100,
                                              .kind = sc::ItemEffectKind::Damage,
                                              .source = sc::ItemUseSource::AccessoryEffect,
                                              .user_int = 80,
                                              .user_pwr = 80,
                                              .defender_int = 50,
                                              .magic_int_scaling = 125,
                                              .world_tier = 4,
                                              .is_party = true,
                                              .curve = sc::ScaleCurve::Dynamic});
    CHECK((armor_dmg == acc_dmg && armor_dmg > cons_dmg));
    const auto heal_dt_zero_slider = sc::ScaleItemEffect({.value = 100,
                                                          .kind = sc::ItemEffectKind::HealHp,
                                                          .source = sc::ItemUseSource::Consumable,
                                                          .target_max_pool = 500,
                                                          .healing_int_scaling = 0,
                                                          .world_tier = 5,
                                                          .is_party = true,
                                                          .curve = sc::ScaleCurve::Challenge});
    CHECK(heal_dt_zero_slider > 100);
    CHECK(sc::ScaleEquipRegen(100, 600, 0, sc::ScaleCurve::Overdrive) >
          sc::ScaleEquipRegen(100, 600, 0, sc::ScaleCurve::Off));
}

void CheckCurveDiffsAndItemSources()
{
    namespace sc = runtime::detail;
    const auto bdeb_classic = sc::EvalStatChangeDelta({.delta = -20,
                                                       .atk_int = 220,
                                                       .def_int = 60,
                                                       .is_party_caster = true,
                                                       .is_boss_target = true,
                                                       .scaling_active = true,
                                                       .curve = sc::ScaleCurve::Off});
    const auto bdeb_dynamic = sc::EvalStatChangeDelta({.delta = -20,
                                                       .atk_int = 220,
                                                       .def_int = 60,
                                                       .is_party_caster = true,
                                                       .is_boss_target = true,
                                                       .scaling_active = true,
                                                       .curve = sc::ScaleCurve::Dynamic});
    CHECK((bdeb_dynamic < bdeb_classic && bdeb_dynamic >= sc::kDebuffCapBoss));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 40,
                              .curve = sc::ScaleCurve::Overdrive}) >
          sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 40,
                              .curve = sc::ScaleCurve::Off}));
    CHECK(sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 40,
                           .curve = sc::ScaleCurve::Overdrive}) >
          sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 40,
                           .curve = sc::ScaleCurve::Off}));
    CheckItemSourceWeaponVsConsumable();
}

void CheckExclusiveModesAndFormations()
{
    namespace sc = runtime::detail;
    Settings excl{};
    CHECK(ApplySettingAssignment(excl, "cheats.difficulty_scaling_mode=dragon_trial"));
    CHECK((excl.cheats.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial &&
           excl.cheats.world_tier == 1 && excl.cheats.monster_level_scaling == 0));
    CHECK(ApplySettingAssignment(excl, "cheats.monster_level_scaling=hard"));
    CHECK((excl.cheats.difficulty_scaling_mode == runtime::kDifficultyModeEnemyLevel &&
           excl.cheats.world_tier == 0 &&
           excl.cheats.monster_level_scaling == runtime::kAreaScalingHard));
    CHECK(ApplySettingAssignment(excl, "cheats.dragon_trial=6"));
    CHECK((excl.cheats.difficulty_scaling_mode == runtime::kDifficultyModeDragonTrial &&
           excl.cheats.world_tier == 6 && excl.cheats.monster_level_scaling == 0));
    CHECK(ApplySettingAssignment(excl, "cheats.difficulty_scaling_mode=off"));
    CHECK((excl.cheats.difficulty_scaling_mode == runtime::kDifficultyModeOff &&
           excl.cheats.world_tier == 0 && excl.cheats.monster_level_scaling == 0));
    CHECK((sc::kMaxScaleCurve == 4 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Off).enemy_hp_mult == 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Balanced).spell_crit_dmg_pct == 160 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Dynamic).spell_crit_dmg_pct == 170 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Challenge).spell_crit_dmg_pct == 175 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Challenge).enemy_hp_mult > 1.0 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Challenge).party_edge_pct == 4 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Overdrive).spell_crit_dmg_pct == 190 &&
           sc::GetScaleCurveProfile(sc::ScaleCurve::Overdrive).enemy_hp_mult > 1.0 &&
           sc::ApplySpellCritDamage(100, sc::kDamageCapUncapped, 190) == 190));
    CHECK((sc::EvalFormationCurveBonusPct(1, 0, true, sc::FormationBonusKind::Offense,
                                          sc::ScaleCurve::Off) == 100 &&
           sc::EvalFormationCurveBonusPct(1, 0, true, sc::FormationBonusKind::Offense,
                                          sc::ScaleCurve::Overdrive) > 100 &&
           sc::EvalFormationCurveBonusPct(2, 0, true, sc::FormationBonusKind::Defense,
                                          sc::ScaleCurve::Dynamic) < 100 &&
           sc::EvalFormationCurveBonusPct(5, 2, true, sc::FormationBonusKind::Regen,
                                          sc::ScaleCurve::Dynamic) > 100));
    CHECK((sc::ScaleElementResistanceRate(0, 1U << 0U, false, false, sc::ScaleCurve::Overdrive) ==
               0 &&
           sc::ScaleElementResistanceRate(50, 1U << 8U, false, true, sc::ScaleCurve::Overdrive) ==
               50));
    CHECK((sc::EvalElementalPropertyScalePct(0, true, false, false, sc::ScaleCurve::Overdrive) ==
               100 &&
           sc::EvalElementalPropertyScalePct(150, true, false, false, sc::ScaleCurve::Overdrive) >
               100 &&
           sc::EvalElementalPropertyScalePct(50, true, false, false, sc::ScaleCurve::Overdrive) >
               100));
}

void CheckOverdriveVsClassicCurves()
{
    namespace sc = runtime::detail;
    CHECK(sc::EvalStatChangeDelta({.delta = 10,
                                   .atk_int = 200,
                                   .is_party_caster = true,
                                   .scaling_active = true,
                                   .curve = sc::ScaleCurve::Overdrive}) >=
          sc::EvalStatChangeDelta({.delta = 10,
                                   .atk_int = 200,
                                   .is_party_caster = true,
                                   .scaling_active = true,
                                   .curve = sc::ScaleCurve::Off}));
    CHECK(sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .source = sc::ItemUseSource::ArmorEffect,
                               .user_int = 120,
                               .target_hp = 200,
                               .target_max_pool = 500,
                               .healing_int_scaling = 125,
                               .is_party = true,
                               .curve = sc::ScaleCurve::Overdrive}) >
          sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .source = sc::ItemUseSource::ArmorEffect,
                               .user_int = 120,
                               .target_hp = 200,
                               .target_max_pool = 500,
                               .healing_int_scaling = 125,
                               .is_party = true,
                               .curve = sc::ScaleCurve::Off}));
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::PercentHp,
                                  .magic_int_scaling = 125,
                                  .is_party = true,
                                  .curve = sc::ScaleCurve::Overdrive}) >
          sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::PercentHp,
                                  .magic_int_scaling = 125,
                                  .is_party = true,
                                  .curve = sc::ScaleCurve::Off}));
}

void CheckDynamicDifficultyCoupling()
{
    namespace sc = runtime::detail;
    const auto wt0 = sc::EvalWorldTierProfile(0, 50);
    const auto wt10 = sc::EvalWorldTierProfile(10, 50);
    CHECK((wt0.party_growth_bonus_pct == 0 && wt0.party_heal_mult == 1.0 &&
           wt0.party_offense_mult == 1.0 && wt0.party_defense_mult == 1.0));
    CHECK((wt10.party_growth_bonus_pct >= 25 && wt10.party_heal_mult >= 1.4 &&
           wt10.party_offense_mult >= 1.8 && wt10.party_defense_mult >= 1.6));
    CHECK(sc::ScalePlayerLevelUpGain(25, sc::ScaleCurve::Balanced, 16) >
          sc::ScalePlayerLevelUpGain(25, sc::ScaleCurve::Balanced, 0));
    CHECK(sc::ScaleHealAmount({.value = 150,
                               .caster_int = 120,
                               .target_hp = 200,
                               .target_max_hp = 500,
                               .healing_int_scaling = 125,
                               .world_tier = 16,
                               .is_party = true,
                               .curve = sc::ScaleCurve::Balanced}) >
          sc::ScaleHealAmount({.value = 150,
                               .caster_int = 120,
                               .target_hp = 200,
                               .target_max_hp = 500,
                               .healing_int_scaling = 125,
                               .world_tier = 0,
                               .is_party = true,
                               .curve = sc::ScaleCurve::Balanced}));
    CHECK(sc::ScaleEquipRegen(100, 600, 0, sc::ScaleCurve::Balanced, 16) >
          sc::ScaleEquipRegen(100, 600, 0, sc::ScaleCurve::Balanced, 0));
    CheckOverdriveVsClassicCurves();
}

void CheckExtremeInputStability()
{
    namespace sc = runtime::detail;
    constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
    constexpr double kInf = std::numeric_limits<double>::infinity();
    constexpr std::int64_t kHugeStat = std::numeric_limits<std::int64_t>::max() / 8;

    // 1. SafeScale handles 0, negative, NaN, +/-Inf, and huge factors without overflow.
    CHECK(sc::SafeScale(0, 5.0, 1, 999) == 0);
    CHECK(sc::SafeScale(-42, 5.0, 1, 999) == -42);
    CHECK(sc::SafeScale(100, kNan, 1, 999) == 1);
    CHECK(sc::SafeScale(100, kInf, 1, 999) == 999);
    CHECK(sc::SafeScale(100, -kInf, 1, 999) == 1);
    CHECK(sc::SafeScale(kHugeStat, 1e100, 1, sc::kSafeRewardCeiling) == sc::kSafeRewardCeiling);

    // 2. EvalEffectiveGrowthLevel + EvalLevelRatio stay finite and strictly monotonic.
    CHECK(sc::EvalEffectiveGrowthLevel(-50.0) == sc::EvalEffectiveGrowthLevel(0.0));
    CHECK(sc::EvalLevelRatio(0, 10, 1.2) == 1.0);
    CHECK(sc::EvalLevelRatio(10, -5, 1.2) == 1.0);
    double prev_lvl = sc::EvalEffectiveGrowthLevel(1.0);
    for (int lv : {10, 40, 60, 99, 150, 255, 1000})
    {
        const double cur = sc::EvalEffectiveGrowthLevel(static_cast<double>(lv));
        CHECK((std::isfinite(cur) && cur > prev_lvl));
        prev_lvl = cur;
    }

    // 3. EvalEffectiveStat: strictly monotonic and bounded across all 5 curves & extreme inputs.
    for (const sc::ScaleCurve c :
         {sc::ScaleCurve::Off, sc::ScaleCurve::Balanced, sc::ScaleCurve::Dynamic,
          sc::ScaleCurve::Challenge, sc::ScaleCurve::Overdrive})
    {
        CHECK((sc::EvalEffectiveStat(0, 200, c) == 0 && sc::EvalEffectiveStat(-100, 200, c) == 0));
        std::int64_t prev = 0;
        for (const std::int64_t s : {std::int64_t{50}, std::int64_t{200}, std::int64_t{400},
                                     std::int64_t{999}, std::int64_t{100000}, kHugeStat})
        {
            const std::int64_t eff = sc::EvalEffectiveStat(s, 200, c);
            CHECK((eff >= prev && eff <= std::numeric_limits<std::int64_t>::max() / 4));
            if (s > prev)
            {
                CHECK(eff > prev);
            }
            prev = eff;
        }
    }

    // 4. EvalHyperbolicBonus and EvalOpposedRatio: finite, bounded, NaN/Inf-safe.
    CHECK((sc::EvalHyperbolicBonus(kNan, 40.0, 200.0, 100) == 0.0 &&
           sc::EvalHyperbolicBonus(kInf, 40.0, 200.0, 100) == 0.0 &&
           sc::EvalHyperbolicBonus(1e12, 40.0, 200.0, 150) <= 60.0));
    CHECK((sc::EvalOpposedRatio(kNan, 100.0, 100, 80, 125) == 100 &&
           sc::EvalOpposedRatio(100.0, kInf, 100, 80, 125) == 100 &&
           sc::EvalOpposedRatio(1e9, 1.0, 150, 80, 125) == 125 &&
           sc::EvalOpposedRatio(1.0, 1e9, 150, 80, 125) == 80));

    // 5. EvalWorldTierProfile: exact identity at DT 0, strict monotonicity across DT 0..10,
    //    and safe clamping for out-of-range tiers.
    const auto wt_neg = sc::EvalWorldTierProfile(-5, 50, 255);
    const auto wt_hi = sc::EvalWorldTierProfile(99, 50, 255);
    CHECK((wt_neg.tier == 0 && wt_neg.hp_mult == 1.0 && wt_neg.party_offense_mult == 1.0));
    CHECK(wt_hi.tier == 10);
    auto prev_wt = sc::EvalWorldTierProfile(0, 50, 255);
    for (int t = 1; t <= 10; ++t)
    {
        const auto cur = sc::EvalWorldTierProfile(t, 50, 255);
        CHECK((cur.hp_mult > prev_wt.hp_mult && cur.core_mult > prev_wt.core_mult &&
               cur.exp_mult > prev_wt.exp_mult && cur.zenny_mult > prev_wt.zenny_mult &&
               cur.party_offense_mult > prev_wt.party_offense_mult &&
               cur.party_defense_mult > prev_wt.party_defense_mult &&
               cur.party_heal_mult > prev_wt.party_heal_mult &&
               cur.party_ap_cost_mult < prev_wt.party_ap_cost_mult));
        prev_wt = cur;
    }
}

void CheckBossStatScaling()
{
    namespace sc = runtime::detail;
    // 5. Harder Boss Scaling (exponents, Dragon Trial +3%/tier bonus, +25% reward, no
    // double-scale).
    constexpr std::array<sc::EnemyStatKind, 4> kKinds = {
        sc::EnemyStatKind::Hp, sc::EnemyStatKind::Ap, sc::EnemyStatKind::Power,
        sc::EnemyStatKind::Agility};
    for (const sc::EnemyStatKind kind : kKinds)
    {
        CHECK(sc::ScaleEnemyStat({.value = 100,
                                  .kind = kind,
                                  .base_level = 10,
                                  .effective_level = 20,
                                  .is_boss = true}) > sc::ScaleEnemyStat({.value = 100,
                                                                          .kind = kind,
                                                                          .base_level = 10,
                                                                          .effective_level = 20,
                                                                          .is_boss = false}));
    }
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 20,
                              .effective_level = 20,
                              .world_tier = 16,
                              .is_boss = true}) > sc::ScaleEnemyStat({.value = 100,
                                                                      .kind = sc::EnemyStatKind::Hp,
                                                                      .base_level = 20,
                                                                      .effective_level = 20,
                                                                      .world_tier = 16,
                                                                      .is_boss = false}));
}

void CheckBossAbilityAndRewardScaling()
{
    namespace sc = runtime::detail;
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::MagicAttack,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 20,
                                  .is_boss = true}) >
          sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::MagicAttack,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 20,
                                  .is_boss = false}));
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::Breath,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 40,
                                  .is_boss = true}) == 100);
    CHECK(sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 20,
                           .is_boss = true}) > sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                                                                .value = 100,
                                                                .base_level = 10,
                                                                .effective_level = 20,
                                                                .is_boss = false}));
    CHECK(sc::ScaleReward({.kind = sc::RewardKind::EnemyZenny,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 10,
                           .world_tier = 0,
                           .is_boss = true}) == 100);
}

void CheckCompleteScalingArchitecture()
{
    CheckUnifiedEnemyStatExponents();
    CheckSpellCritChanceAndDamage();
    CheckClosedLoopOpposedFactors();
    CheckTypedAbilityAndHealEntrypoints();
    CheckTypedItemAndWorldEntrypoints();
    CheckWorldTierAndHyperbolicCap();
    CheckBossStatScaling();
    CheckBossAbilityAndRewardScaling();
}

void CheckCheatsAndFastStory()
{
    CheckScalingMathPrimitives();
    CheckEncounterPackScalingMath();
    CheckCompleteScalingArchitecture();
    CheckHarmonicSpeedCadence();
    CheckFastRunSpeedSettings();
    CheckAreaScalingSettings();
    CheckCheatFeatureHooks();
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
    // A session that crashed before its first capture leaves a marker newer than the backup,
    // which belongs to an earlier session that ended cleanly: nothing is offered.
    std::ofstream(backup.MarkerPath()) << "x";
    fs::last_write_time(backup.MarkerPath(),
                        fs::last_write_time(backup.BackupPath()) + std::chrono::seconds(2));
    backup.BeginSession(true, false);
    CHECK((!backup.HasPendingPrompt() && fs::exists(backup.MarkerPath())));
    // The played session crashes after capturing; a tool run must not consume the recovery.
    fs::last_write_time(backup.BackupPath(),
                        fs::last_write_time(backup.MarkerPath()) + std::chrono::seconds(2));
    backup.BeginSession(false, false);
    CHECK((!backup.HasPendingPrompt() && !backup.ShouldCapture(1000000U, 1U)));
    backup.EndSession();
    CHECK(fs::exists(backup.MarkerPath()));
    const auto crashed_marker = fs::last_write_time(backup.MarkerPath());
    backup.BeginSession(true, false);
    CHECK(backup.HasPendingPrompt());
    // Until the recovery is decided the crashed session's marker stays, even across a settings
    // change, and nothing is captured over the backup.
    backup.OnSettings(minutely);
    CHECK((fs::last_write_time(backup.MarkerPath()) == crashed_marker &&
           !backup.ShouldCapture(1000000U, 1U) && !backup.MarkerUnwritable()));
    backup.ResolvePendingRecovery();
    // A rewind restarts the interval instead of waiting for the old clock.
    backup.RecordCapture(1000000U, 1U);
    CHECK(!backup.ShouldCapture(1000U, 1U));
    CHECK(backup.ShouldCapture(1000U + CrashBackupSystem::kVBlanksPerMinute, 1U));
    const fs::path kept = backup.SetAsideFailedBackup();
    CHECK((!kept.empty() && fs::exists(kept) && !fs::exists(backup.BackupPath())));
    // An earlier failed backup is never replaced; the new one stays and is not captured over.
    std::ofstream(backup.BackupPath()) << "second";
    CHECK((backup.SetAsideFailedBackup().empty() && fs::exists(backup.BackupPath())));
    CHECK(!backup.ShouldCapture(1000U + (2U * CrashBackupSystem::kVBlanksPerMinute), 1U));
    // Turning backups off releases the marker; turning them on mid-play claims it again.
    backup.OnSettings(Settings{});
    CHECK(!fs::exists(backup.MarkerPath()));
    backup.OnSettings(minutely);
    CHECK(fs::exists(backup.MarkerPath()));
    backup.EndSession();
    CHECK(!fs::exists(backup.MarkerPath()));
}

void CheckAreaAutoSaveAndBackup()
{
    if constexpr (!runtime::kSaveStatesEnabled)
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

void CheckVanillaLookPresetMatchesVanilla()
{
    Settings preset{};
    preset.widescreen_mode = 2;
    preset.aa_mode = 2;
    preset.post_aa_mode = 1;
    preset.display_effect = 2;
    ApplyLookPreset(preset, static_cast<int>(LookPreset::Vanilla));
    Settings vanilla{};
    vanilla.widescreen_mode = 2;
    vanilla.internal_res = 4U;
    vanilla.aa_mode = 2;
    vanilla.post_aa_mode = 1;
    vanilla.display_effect = 2;
    ApplyVanillaSettings(vanilla);
    CHECK((!preset.precise_geometry && !vanilla.precise_geometry));
    CHECK((preset.widescreen_mode == static_cast<int>(WidescreenMode::Off) &&
           vanilla.widescreen_mode == static_cast<int>(WidescreenMode::Off)));
    CHECK((preset.internal_res == vanilla.internal_res &&
           preset.aspect_mode == vanilla.aspect_mode && preset.aa_mode == vanilla.aa_mode &&
           preset.texture_scale == vanilla.texture_scale &&
           preset.tex_3d_filter == vanilla.tex_3d_filter &&
           preset.present_shader == vanilla.present_shader &&
           preset.post_aa_mode == vanilla.post_aa_mode &&
           preset.display_effect == vanilla.display_effect &&
           preset.dither_mode == vanilla.dither_mode && preset.color_24bit == vanilla.color_24bit &&
           preset.chroma_smooth == vanilla.chroma_smooth &&
           preset.linear_filter == vanilla.linear_filter &&
           preset.texture_policy == vanilla.texture_policy &&
           preset.battle_occlusion_reveal == vanilla.battle_occlusion_reveal &&
           preset.motion_interpolation == vanilla.motion_interpolation));
    CHECK(DetectLookPreset(preset) == static_cast<int>(LookPreset::Vanilla));
    // Default Settings matches LookPreset::Vanilla (battle_occlusion_reveal Off).
    CHECK(DetectLookPreset(Settings{}) == static_cast<int>(LookPreset::ModernHd));
}

void CheckLookPresetDetection()
{
    for (int preset = 0; preset <= static_cast<int>(LookPreset::ModernHd); ++preset)
    {
        Settings ps{};
        ps.widescreen_mode = 2;
        ApplyLookPreset(ps, preset);
        const int expected = preset == static_cast<int>(LookPreset::Vanilla)
                                 ? static_cast<int>(WidescreenMode::Off)
                                 : static_cast<int>(WidescreenMode::Auto);
        CHECK(ps.widescreen_mode == expected);
        CHECK(DetectLookPreset(ps) == preset);
    }
    Settings custom{};
    ApplyLookPreset(custom, static_cast<int>(LookPreset::ModernHd));
    custom.post_aa_mode = 0;
    custom.display_effect = 3;
    CHECK(DetectLookPreset(custom) == static_cast<int>(LookPreset::Custom));
    CheckVanillaLookPresetMatchesVanilla();
}

} // namespace

void CheckFeatureBehaviors()
{
    CheckGameplayReset();
    CheckCheatsAndFastStory();
    CheckAreaAutoSaveAndBackup();

    static int s_ws_extra = -1;
    static int s_tex_scale = -1;
    static int s_tex_algo = -1;
    s_ws_extra = s_tex_scale = s_tex_algo = -1;
    WidescreenController widescreen;
    widescreen.BindApply([](int /*aspect*/, int extra) { s_ws_extra = extra; });
    TextureScaleSystem tex_scale;
    tex_scale.BindApply(
        [](int scale, int algo)
        {
            s_tex_scale = scale;
            s_tex_algo = algo;
        });
    FeatureRegistry host_reg;
    CHECK(host_reg.Register(widescreen));
    CHECK(host_reg.Register(tex_scale));
    Settings s{};
    s.widescreen_mode = static_cast<int>(WidescreenMode::Aspect16x9);
    s.texture_scale = 4;
    host_reg.OnSettingsAll(s, false);
    CHECK((s_ws_extra == 53 && s_tex_scale == 4 && s_tex_algo == 1));
    s.widescreen_mode = static_cast<int>(WidescreenMode::Auto);
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == WidescreenController::kExtraColsAuto);
    s.widescreen_mode = static_cast<int>(WidescreenMode::Aspect21x9);
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == 120);
    s.widescreen_mode = static_cast<int>(WidescreenMode::Aspect32x9);
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == WidescreenController::kExtraCols32x9);
    host_reg.OnSettingsAll(s, true);
    CHECK((s_ws_extra == 0 && s_tex_scale == 0 && s_tex_algo == 1));
    CheckLookPresetDetection();
}

namespace
{
void AssignUnboundScalingCheats(Settings& s)
{
    CHECK(ApplySettingAssignment(s, "cheats.magic_int_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.battle_regen_percent=300"));
    CHECK(ApplySettingAssignment(s, "cheats.healing_int_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.skill_pwr_scaling=300"));
    CHECK(ApplySettingAssignment(s, "cheats.crit_agi_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.turn_speed_scaling=300"));
    CHECK(ApplySettingAssignment(s, "cheats.spell_crit_percent=35"));
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen_percent=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_offset=-50"));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_target=255"));
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=16"));
    CHECK(s.cheats.world_tier == 10);
    CHECK(ApplySettingAssignment(s, "qol.fairy_speed=1"));
    CHECK(s.cheats.fairy_speed == 1);
    CHECK(ApplySettingAssignment(s, "qol.fairy_speed=10"));
    CHECK(s.cheats.fairy_speed == 10);
    CHECK(ApplySettingAssignment(s, "cheats.encounter_rate=0"));
    CHECK(s.cheats.encounter_rate == 0);
    CHECK(ApplySettingAssignment(s, "cheats.encounter_rate=400"));
    CHECK(ApplySettingAssignment(s, "cheats.bench_exp_percent=0"));
    CHECK(s.cheats.bench_exp_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.bench_exp_percent=200"));
    CHECK(ApplySettingAssignment(s, "cheats.ap_cost_percent=0"));
    CHECK(s.cheats.ap_cost_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.ap_cost_percent=300"));
    CHECK(ApplySettingAssignment(s, "cheats.dragon_ap_percent=0"));
    CHECK(s.cheats.dragon_ap_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.dragon_ap_percent=300"));
}

void CheckCustomPresetTOMLLoading(const fs::path& tmp, const fs::path& cfg)
{
    const std::string_view preset_toml = R"(
schema = 1
name = "Extreme"
description = "Test unlocked values"

[cheats.rewards]
leveling_speed = 0
zenny_multiplier = 0

[gameplay.speed]
fast_forward_speed = 50
)";
    Settings preset_out{};
    std::string err;
    CHECK(LoadPresetToml(preset_toml, {}, preset_out, &err));
    CHECK((preset_out.cheats.leveling_speed == 0 && preset_out.cheats.zenny_multiplier == 0));
    CHECK(preset_out.fast_forward_speed == 50U);
    const std::string_view inline_presets = R"(
schema = 1

[presets.mega]
"cheats.zenny_multiplier" = 10
"qol.message_speed" = 16
)";
    CHECK(LoadPresetToml(inline_presets, "mega", preset_out, &err));
    CHECK((preset_out.cheats.zenny_multiplier == 10 && preset_out.message_speed == 16));
    Settings unchanged = preset_out;
    CHECK(!LoadPresetToml("schema = 2\n[cheats.rewards]\nzenny_multiplier = 9\n", {}, unchanged,
                          &err));
    CHECK(!LoadPresetToml("schema = 1\n[cheats.rewards]\nbogus_key = 1\n", {}, unchanged, &err));
    CHECK(unchanged.cheats.zenny_multiplier == 10);
    const fs::path pfile = tmp / "presets" / "turbo.toml";
    const std::string pbody = "schema = 1\n[cheats.rewards]\nitem_multiplier = 7\n";
    CHECK(core::WriteFileAtomic(
        pfile, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pbody.data()),
                                             pbody.size())));
    const auto names = ListCustomPresets(tmp / "presets");
    CHECK((names.size() == 1U && names[0] == "turbo"));
    CHECK(LoadPresetFromDirectory(tmp / "presets", "turbo", preset_out, &err));
    CHECK(preset_out.cheats.item_multiplier == 7);
    CHECK(!LoadPresetFromDirectory(tmp / "presets", "../escape", preset_out, &err));
    const std::string cfg_with_preset =
        "schema_version = 1\n\n[presets.custom_run]\n\"cheats.leveling_speed\" = 420\n";
    CHECK(core::WriteFileAtomic(
        cfg,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(cfg_with_preset.data()),
                                      cfg_with_preset.size())));
    CHECK(LoadPresetToml(cfg_with_preset, "custom_run", preset_out, &err));
    CHECK(preset_out.cheats.leveling_speed == 420);
}

void CheckUnboundTomlRoundTripAndLocks(const Settings& s)
{
    const fs::path tmp = fs::temp_directory_path() / "bof3-unbound-presets-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "presets");
    const fs::path cfg = tmp / "bof3.toml";
    CHECK(SaveSettings(cfg, s));
    const Settings loaded = ReadSettings(cfg);
    CHECK((loaded.fast_forward_speed == 77U && loaded.message_speed == 32));
    CHECK((loaded.cheats.zenny_multiplier == 10 && loaded.cheats.drop_rate_multiplier == 10));
    CHECK((loaded.cheats.item_multiplier == 0 && loaded.cheats.fish_multiplier == 10));
    CHECK((loaded.cheats.shop_buy_percent == 10 && loaded.cheats.shop_sell_percent == 300));
    CHECK((loaded.cheats.magic_int_scaling == -200 && loaded.cheats.battle_regen_percent == 300));
    CHECK(loaded.cheats.spell_crit_percent == 35);
    CHECK((loaded.cheats.monster_level_offset == -50 && loaded.cheats.monster_level_target == 255));
    CHECK(loaded.cheats.world_tier == 10);
    CHECK(loaded.cheats.fairy_speed == 10);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK((loaded.rewind_memory_mb == 4096 && loaded.crash_backup_minutes == 1440));
    }
    Settings vanilla = loaded;
    ApplyVanillaSettings(vanilla);
    CHECK((vanilla.cheats.zenny_multiplier == 1 && vanilla.cheats.leveling_speed == 100));
    CHECK((vanilla.cheats.monster_level_scaling == runtime::kAreaScalingOff &&
           vanilla.cheats.monster_level_offset == 0 && vanilla.cheats.monster_level_target == 0));
    CHECK((vanilla.cheats.shop_buy_percent == 100 && vanilla.cheats.magic_int_scaling == 0));
    CHECK(vanilla.cheats.spell_crit_percent == 0);
    CHECK(vanilla.cheats.world_tier == 0);
    CHECK((vanilla.cheats.fairy_speed == 1 && vanilla.message_speed == 1));
    CHECK(vanilla.fast_forward_speed == kDefaultFastForwardSpeed);
    CheatSystem cheats;
    cheats.SetHardcoreLocked(true);
    cheats.SetSettings(loaded.cheats);
    cheats.Enable();
    CHECK((cheats.IsHardcoreLocked() && !cheats.IsEnabled()));
    CheckCustomPresetTOMLLoading(tmp, cfg);
    fs::remove_all(tmp);
}

void CheckUnboundCheatsAndCustomPresets()
{
    Settings s{};
    CHECK(ApplySettingAssignment(s, "qol.fast_forward_speed=77"));
    CHECK(s.fast_forward_speed == 77U);
    CHECK(ApplySettingAssignment(s, "qol.message_speed=32"));
    CHECK(s.message_speed == 32);
    CHECK(ApplySettingAssignment(s, "cheats.zenny_multiplier=0"));
    CHECK(s.cheats.zenny_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.zenny_multiplier=10"));
    CHECK(s.cheats.zenny_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.drop_rate_multiplier=5"));
    CHECK(s.cheats.drop_rate_multiplier == 5);
    CHECK(ApplySettingAssignment(s, "cheats.drop_rate_multiplier=10"));
    CHECK(s.cheats.drop_rate_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.item_multiplier=0"));
    CHECK(s.cheats.item_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.fish_multiplier=0"));
    CHECK(s.cheats.fish_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.fish_multiplier=10"));
    CHECK(s.cheats.fish_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.shop_buy_percent=10"));
    CHECK(ApplySettingAssignment(s, "cheats.shop_sell_percent=300"));
    CHECK((s.cheats.shop_buy_percent == 10 && s.cheats.shop_sell_percent == 300));
    AssignUnboundScalingCheats(s);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(ApplySettingAssignment(s, "gameplay.rewind_memory_mb=0"));
        CHECK(s.rewind_memory_mb == 0);
        CHECK(ApplySettingAssignment(s, "gameplay.rewind_memory_mb=4096"));
        CHECK(s.rewind_memory_mb == 4096);
        CHECK(ApplySettingAssignment(s, "gameplay.crash_backup_minutes=1440"));
        CHECK(s.crash_backup_minutes == 1440);
    }
    CheckUnboundTomlRoundTripAndLocks(s);
}

} // namespace

namespace
{
void CheckBalancedPresetCustomTransitions()
{
    auto check_flip = [](auto mutate)
    {
        Settings s{};
        ApplyGameplayPreset(s, static_cast<int>(GameplayPreset::Balanced));
        CHECK(DetectGameplayPreset(s) == static_cast<int>(GameplayPreset::Balanced));
        mutate(s);
        CHECK(DetectGameplayPreset(s) == static_cast<int>(GameplayPreset::Custom));
    };
    check_flip([](Settings& s) { s.cheats.bench_exp_percent = 0; });
    check_flip([](Settings& s) { s.cheats.always_sort = false; });
    check_flip([](Settings& s) { s.cheats.master_learn_all = false; });
    check_flip([](Settings& s) { s.cheats.fast_run_speed = 150; });
    check_flip([](Settings& s) { s.cheats.monster_level_scaling = runtime::kAreaScalingEqual; });
    check_flip([](Settings& s) { s.cheats.world_tier = 1; });
    check_flip([](Settings& s) { s.cheats.max_level = runtime::detail::kMaxLevelRetail; });
    check_flip([](Settings& s) { s.cheats.magic_int_scaling = 125; });
    check_flip([](Settings& s) { s.cheats.spell_crit_percent = 0; });
    // Tweaking vibration_strength in Controls must NOT flip Gameplay Preset to Custom.
    Settings balanced{};
    ApplyGameplayPreset(balanced, static_cast<int>(GameplayPreset::Balanced));
    balanced.vibration_strength = 42;
    CHECK(DetectGameplayPreset(balanced) == static_cast<int>(GameplayPreset::Balanced));
}

void CheckPresetSpellCritDefaults()
{
    // Verify preset spell_crit_percent values.
    Settings pcheck{};
    ApplyGameplayPreset(pcheck, static_cast<int>(GameplayPreset::Off));
    CHECK(pcheck.cheats.spell_crit_percent == 0);
    ApplyGameplayPreset(pcheck, static_cast<int>(GameplayPreset::Balanced));
    CHECK(pcheck.cheats.spell_crit_percent == runtime::detail::kSpellCritDefaultModern);
    ApplyGameplayPreset(pcheck, static_cast<int>(GameplayPreset::Dynamic));
    CHECK(pcheck.cheats.spell_crit_percent == 10);
    ApplyGameplayPreset(pcheck, static_cast<int>(GameplayPreset::Overdrive));
    CHECK(pcheck.cheats.spell_crit_percent == 15);
}
} // namespace

namespace
{
void CheckDirectorMomentumAndDrift()
{
    namespace sc = runtime::detail;
    // Bounded drift: Gentle never climbs beyond baseline + 3.
    sc::DragonTrialDirectorState drift_st{.baseline_tier = 2, .active_tier = 5};
    drift_st.phase = sc::DirectorPhase::Steady;
    const sc::DirectorBattleSample stomp{.turns = 2, .avg_party_hp_pct = 95, .ko_count = 0};
    for (int i = 0; i < 6; ++i)
    {
        sc::StepDragonTrialDirector(drift_st, runtime::kDirectorGentle, stomp);
    }
    CHECK(drift_st.active_tier == 5);
    // Clean 4-turn wins build tension momentum without resetting (Aggressive threshold = 40).
    sc::DragonTrialDirectorState mom_st{.baseline_tier = 0, .active_tier = 0};
    mom_st.phase = sc::DirectorPhase::Steady;
    const sc::DirectorBattleSample clean{.turns = 4, .avg_party_hp_pct = 90, .ko_count = 0};
    sc::StepDragonTrialDirector(mom_st, runtime::kDirectorAggressive, clean);
    CHECK((mom_st.tension == 20 && mom_st.active_tier == 0));
    sc::StepDragonTrialDirector(mom_st, runtime::kDirectorAggressive, clean);
    CHECK((mom_st.phase == sc::DirectorPhase::Escalating && mom_st.active_tier == 1));
    // Boss fights taking 12 turns at 55% HP do not trigger grueling relief.
    const sc::DirectorBattleSample boss_win{
        .turns = 12, .avg_party_hp_pct = 55, .ko_count = 0, .is_boss = true};
    CHECK(!sc::IsGruelingWinSample(boss_win));
    CHECK(sc::EvalDirectorBattleDelta(boss_win) == 0);
}

void CheckDragonTrialDirectorFsm()
{
    namespace sc = runtime::detail;
    sc::DragonTrialDirectorState st{};
    st.baseline_tier = 2;
    const sc::DirectorBattleSample stomp{.turns = 2, .avg_party_hp_pct = 90, .ko_count = 0};
    sc::StepDragonTrialDirector(st, runtime::kDirectorOff, stomp);
    CHECK((st.phase == sc::DirectorPhase::Disabled && st.active_tier == 2));
    sc::DirectorBattleSample scripted = stomp;
    scripted.is_scripted = true;
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, scripted);
    CHECK((st.phase == sc::DirectorPhase::Disabled && st.active_tier == 2));
    // Standard escalates at tension >= 60 (2 stomps of +30 each) or stomp_streak >= 3.
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, stomp);
    CHECK((st.active_tier == 2 && st.stomp_streak == 1));
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, stomp);
    CHECK((st.phase == sc::DirectorPhase::Escalating && st.active_tier == 3 &&
           st.cooldown_battles == sc::kDirectorCooldownBattles));
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, stomp);
    CHECK((st.phase == sc::DirectorPhase::Cooldown && st.active_tier == 3 &&
           st.cooldown_battles == 1));
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, stomp);
    CHECK(
        (st.phase == sc::DirectorPhase::Steady && st.active_tier == 3 && st.cooldown_battles == 0));
    const sc::DirectorBattleSample wipe{
        .turns = 4, .avg_party_hp_pct = 0, .ko_count = 3, .party_wiped = true};
    sc::StepDragonTrialDirector(st, runtime::kDirectorStandard, wipe);
    CHECK((st.phase == sc::DirectorPhase::Relief && st.active_tier == 2 &&
           st.cooldown_battles == sc::kDirectorCooldownBattles));
    sc::StepDragonTrialDirector(st, runtime::kDirectorAggressive, stomp);
    sc::StepDragonTrialDirector(st, runtime::kDirectorAggressive, stomp);
    CHECK((st.cooldown_battles == 0 && st.active_tier == 2));
    sc::StepDragonTrialDirector(st, runtime::kDirectorAggressive, stomp);
    sc::StepDragonTrialDirector(st, runtime::kDirectorAggressive, stomp);
    CHECK((st.phase == sc::DirectorPhase::Escalating && st.active_tier == 3));
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
    // Gentle escalates at tension >= 90 (3 stomps of +30 each).
    for (int i = 0; i < 2; ++i)
    {
        sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
        CHECK(st.active_tier == 3);
    }
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
    CHECK((st.phase == sc::DirectorPhase::Escalating && st.active_tier == 4));
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, stomp);
    const sc::DirectorBattleSample grueling{.turns = 12, .avg_party_hp_pct = 20, .ko_count = 2};
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, grueling);
    CHECK((st.active_tier == 4 && st.struggle_streak == 1));
    sc::StepDragonTrialDirector(st, runtime::kDirectorGentle, grueling);
    CHECK((st.phase == sc::DirectorPhase::Relief && st.active_tier == 3));
}

} // namespace

namespace
{
void CheckDrainHpAndContextHelpers(runtime::detail::AbilityScaleRequest& drain_req)
{
    namespace sc = runtime::detail;
    drain_req.value = 120;
    drain_req.category = sc::AbilityScaleCategory::DrainHp;
    drain_req.is_party = false;
    drain_req.world_tier = 8;
    drain_req.enemy_base_level = 20;
    drain_req.enemy_effective_level = 50;
    drain_req.is_boss = true;
    drain_req.tier = sc::EnemyEncounterTier::MajorBoss;
    drain_req.curve = sc::ScaleCurve::Dynamic;
    drain_req.magic_int_scaling = 125;
    drain_req.skill_pwr_scaling = 125;
    drain_req.primary_axis = sc::AbilityStatAxis::Power;
    CHECK(sc::ScaleAbilityDamage(drain_req) < 120);
    drain_req.world_tier = 0;
    CHECK(sc::ScaleAbilityDamage(drain_req) == 120);
    drain_req.primary_axis = sc::AbilityStatAxis::Intelligence;
    CHECK(sc::ScaleAbilityDamage(drain_req) == 120);
    CHECK((sc::ShouldRouteToHealScaling(sc::OutcomeKind::Heal) &&
           sc::ShouldRouteToHealScaling(sc::OutcomeKind::RestoreAp) &&
           !sc::ShouldRouteToHealScaling(sc::OutcomeKind::Damage) &&
           !sc::ShouldRouteToHealScaling(sc::OutcomeKind::AbsorbedElement)));
    CHECK((sc::kCritAgiSoftCap == 120 && sc::kTurnSpeedAgiSoftCap == 120));
    const sc::ScalingContext ctx{.curve = sc::ScaleCurve::Dynamic,
                                 .world_tier = 4,
                                 .boss_scaling_mode = sc::kBossScalingTiered,
                                 .magic_int_scaling = 125,
                                 .skill_pwr_scaling = 125,
                                 .healing_int_scaling = 125,
                                 .monster_level_scaling = sc::kAreaScalingOff};
    CHECK(sc::ResolvePartyEdgePct(ctx, ctx.magic_int_scaling) ==
          sc::EffectivePartyEdgeForCurve(sc::ScaleCurve::Dynamic, 125));
    CHECK(sc::ResolvePartyEdgePct(sc::ScaleCurve::Off, 125) < sc::PartyEdgePercent(125));
    CHECK(sc::EvalBoundedStatBonusDelta(120, sc::kCritAgiSoftCap, 25.0, 120.0, 125,
                                        sc::ScaleCurve::Balanced) > 0);
}

void CheckNoEnemyDoubleScalingAndEconomy()
{
    namespace sc = runtime::detail;
    for (const int wt : {-2, 0, 4, 8})
    {
        sc::AbilityScaleRequest norm_req{};
        norm_req.value = 100;
        norm_req.category = sc::AbilityScaleCategory::MagicAttack;
        norm_req.enemy_base_level = 30;
        norm_req.enemy_effective_level = 30;
        norm_req.world_tier = wt;
        norm_req.curve = sc::ScaleCurve::Dynamic;
        norm_req.tier = sc::EnemyEncounterTier::Normal;
        norm_req.boss_scaling_mode = sc::kBossScalingTiered;
        norm_req.party_avg_level = 30;
        norm_req.max_level = sc::kMaxLevelUnlocked;
        sc::AbilityScaleRequest boss_req = norm_req;
        boss_req.is_boss = true;
        boss_req.tier = sc::EnemyEncounterTier::MajorBoss;
        CHECK(sc::ScaleAbilityDamage(boss_req) == sc::ScaleAbilityDamage(norm_req));
        sc::HealScaleRequest eh_full{};
        eh_full.value = 200;
        eh_full.target_hp = 1000;
        eh_full.target_max_hp = 1000;
        eh_full.healing_int_scaling = 125;
        eh_full.world_tier = wt;
        eh_full.is_boss = true;
        eh_full.tier = sc::EnemyEncounterTier::MajorBoss;
        eh_full.boss_scaling_mode = sc::kBossScalingTiered;
        eh_full.party_avg_level = 30;
        eh_full.max_level = sc::kMaxLevelUnlocked;
        sc::HealScaleRequest eh_low = eh_full;
        eh_low.target_hp = 100;
        CHECK(sc::ScaleHealAmount(eh_low) == sc::ScaleHealAmount(eh_full));
    }
    CHECK(sc::ScaleEconomyPrice({.kind = sc::EconomyKind::ApCost,
                                 .value = 40,
                                 .percent = 125,
                                 .ceiling = sc::kApCostCeiling,
                                 .curve_mult = 1.05}) == 53);
    CHECK(sc::ScaleEconomyPrice({.kind = sc::EconomyKind::ApCost,
                                 .value = 255,
                                 .percent = 100,
                                 .ceiling = sc::kApCostCeiling,
                                 .curve_mult = 1.05}) == sc::kApCostCeiling);
}

void CheckScalingPlanInvariants(const runtime::detail::AbilityScaleRequest& drain_req)
{
    namespace sc = runtime::detail;
    const sc::ScalingPlan single_pass = sc::ScalingPlan{.base_value = 100,
                                                        .outcome = sc::OutcomeKind::Damage,
                                                        .is_party = true,
                                                        .max_ceiling = sc::kDamageCapUncapped}
                                            .WithFormation(1.10)
                                            .WithFormation(2.50)
                                            .WithElemental(1.20)
                                            .WithCrit(1.50);
    CHECK(sc::ScalingSystem::ResolveOnce(single_pass) == 195);
    const sc::ScalingPlan absorbed =
        sc::ScalingSystem::BuildAbilityPlan(drain_req, true).WithTriage(1.50).WithBossPressure(2.0);
    CHECK((absorbed.outcome == sc::OutcomeKind::AbsorbedElement &&
           sc::ScalingSystem::ResolveOnce(absorbed) == 120));
    const sc::ScalingPlan enemy_baked = sc::ScalingSystem::BuildAbilityPlan(drain_req, false)
                                            .WithBaseTier(2.0)
                                            .WithBossPressure(2.0);
    CHECK((enemy_baked.enemy_stats_scaled && sc::ScalingSystem::ResolveOnce(enemy_baked) == 120));
    const sc::ScalingPlan enemy_heal =
        sc::ScalingPlan{.base_value = -200, .outcome = sc::OutcomeKind::Heal, .is_party = false}
            .WithTriage(1.50);
    CHECK(sc::ScalingSystem::ResolveOnce(enemy_heal) == -200);
    const sc::ScalingPlan ap_restore =
        sc::ScalingPlan{.base_value = -25, .outcome = sc::OutcomeKind::RestoreAp, .is_party = true}
            .WithTriage(1.50);
    CHECK(sc::ScalingSystem::ResolveOnce(ap_restore) == -25);
    const sc::ScalingPlan econ_plan =
        sc::ScalingSystem::BuildEconomyPlan({.kind = sc::EconomyKind::ApCost,
                                             .value = 40,
                                             .percent = 125,
                                             .ceiling = sc::kApCostCeiling,
                                             .curve_mult = 1.05});
    CHECK((econ_plan.economy_curve_mult == 1.05 && econ_plan.curve_edge_mult == 1.0 &&
           sc::ScalingSystem::ResolveOnce(econ_plan) == 53));
}

void CheckRewardStatAndMagicPlans()
{
    namespace sc = runtime::detail;
    const sc::ScalingPlan rew_plan =
        sc::ScalingSystem::BuildRewardPlan({.kind = sc::RewardKind::EnemyExp,
                                            .value = 100,
                                            .base_level = 10,
                                            .effective_level = 20,
                                            .world_tier = 2,
                                            .curve = sc::ScaleCurve::Balanced,
                                            .is_boss = true,
                                            .tier = sc::EnemyEncounterTier::MajorBoss,
                                            .boss_scaling_mode = sc::kBossScalingTiered});
    CHECK((rew_plan.difficulty_bonus_mult > 1.0 && rew_plan.crit_mult == 1.0 &&
           sc::ScalingSystem::ResolveOnce(rew_plan) > 100));
    const sc::ScalingPlan stat_plan =
        sc::ScalingSystem::BuildEnemyStatPlan({.value = 1000,
                                               .kind = sc::EnemyStatKind::Hp,
                                               .base_level = 10,
                                               .effective_level = 20,
                                               .world_tier = 2,
                                               .curve = sc::ScaleCurve::Overdrive,
                                               .is_boss = true,
                                               .tier = sc::EnemyEncounterTier::MajorBoss,
                                               .boss_scaling_mode = sc::kBossScalingTiered});
    CHECK((stat_plan.base_tier_mult > 1.0 && stat_plan.boss_pressure_mult > 1.0 &&
           sc::ScalingSystem::ResolveOnce(stat_plan) > 1000));
    const sc::ScalingPlan mag_plan =
        sc::ScalingSystem::BuildAbilityPlan(
            {.value = 10,
             .category = sc::AbilityScaleCategory::MagicAttack,
             .attacker = {.power = 50, .defense = 40, .agility = 40, .intelligence = 120},
             .defender = {.power = 40, .defense = 40, .agility = 40, .intelligence = 80},
             .magic_int_scaling = 125,
             .is_party = true,
             .curve = sc::ScaleCurve::Balanced})
            .WithElemental(1.25)
            .WithCrit(1.50);
    CHECK((mag_plan.stat_ratio_mult > 1.0 && mag_plan.curve_edge_mult > 1.0 &&
           sc::ScalingSystem::ResolveOnce(mag_plan) > 10));
}

void CheckUndeadTriageAndS16Caps()
{
    namespace sc = runtime::detail;
    sc::HealScaleRequest ally_heal_low{.value = 200,
                                       .caster_int = 150,
                                       .target_hp = 50,
                                       .target_max_hp = 1000,
                                       .healing_int_scaling = 125,
                                       .is_party = true,
                                       .curve = sc::ScaleCurve::Balanced};
    sc::HealScaleRequest undead_heal_dmg = ally_heal_low;
    undead_heal_dmg.value = -200;
    sc::HealScaleRequest no_triage_heal = ally_heal_low;
    no_triage_heal.allow_triage = false;
    CHECK((sc::ScalingSystem::BuildHealPlan(ally_heal_low).triage_mult > 1.0 &&
           sc::ScalingSystem::BuildHealPlan(undead_heal_dmg).triage_mult == 1.0 &&
           sc::ScalingSystem::BuildHealPlan(no_triage_heal).triage_mult == 1.0));
    static_assert(sc::kEnemyHpCap == 32767 && sc::kEnemyApCap == 32767);
    static_assert(sc::kEnemyHpSentinel == 65535 && sc::kEnemyApSentinel == 65535);
    const sc::ScalingPlan capped_hp =
        sc::ScalingSystem::BuildEnemyStatPlan({.value = 20000,
                                               .kind = sc::EnemyStatKind::Hp,
                                               .base_level = 4,
                                               .effective_level = 40,
                                               .curve = sc::ScaleCurve::Balanced});
    const sc::ScalingPlan capped_ap =
        sc::ScalingSystem::BuildEnemyStatPlan({.value = 20000,
                                               .kind = sc::EnemyStatKind::Ap,
                                               .base_level = 4,
                                               .effective_level = 40,
                                               .curve = sc::ScaleCurve::Balanced});
    const sc::ScalingPlan sentinel_hp =
        sc::ScalingSystem::BuildEnemyStatPlan({.value = sc::kEnemyHpSentinel,
                                               .kind = sc::EnemyStatKind::Hp,
                                               .base_level = 4,
                                               .effective_level = 20,
                                               .at_sentinel = true});
    const sc::ScalingPlan sentinel_ap =
        sc::ScalingSystem::BuildEnemyStatPlan({.value = sc::kEnemyApSentinel,
                                               .kind = sc::EnemyStatKind::Ap,
                                               .base_level = 4,
                                               .effective_level = 20,
                                               .at_sentinel = true});
    CHECK((sc::ScalingSystem::ResolveOnce(capped_hp) == 32767 &&
           sc::ScalingSystem::ResolveOnce(capped_ap) == 32767 &&
           sc::ScalingSystem::ResolveOnce(sentinel_hp) == sc::kEnemyHpSentinel &&
           sc::ScalingSystem::ResolveOnce(sentinel_ap) == sc::kEnemyApSentinel));
}
} // namespace

void CheckDragonApTurnStateFsm()
{
    namespace sc = runtime::detail;
    sc::DragonApTurnState st{};
    const auto drain_rev = st.ResolveUpkeep(2, 10, 8, 4);
    CHECK((drain_rev.upkeep_cost == 12 && drain_rev.clear_regen_acc &&
           st.phase == sc::DragonApTurnPhase::Reverted));
    const auto sup = st.ConsumeRegenHook(2, false, 5);
    CHECK((sup.handled && sup.clear_regen_acc && sup.value == 5));
    const auto low_ap = st.ResolveUpkeep(3, 5, 8, -10);
    CHECK((low_ap.upkeep_cost == 8 && low_ap.clear_regen_acc &&
           st.phase == sc::DragonApTurnPhase::Reverted));
    const auto excess = st.ResolveUpkeep(4, 20, 8, -12);
    CHECK((excess.upkeep_cost == 0 && !excess.clear_regen_acc &&
           st.phase == sc::DragonApTurnPhase::Handled));
    const auto deferred = st.ConsumeRegenHook(4, false, 10);
    CHECK((deferred.handled && !deferred.clear_regen_acc && deferred.value == 6));
    const auto second = st.ConsumeRegenHook(4, false, 10);
    CHECK((second.handled && second.value == 10));
    CHECK(!st.ConsumeRegenHook(5, false, 10).handled);
    st.OnReverted(6);
    const auto exp_rev = st.ConsumeRegenHook(6, false, 10);
    CHECK((exp_rev.handled && exp_rev.clear_regen_acc));
    const auto mid_rev = st.ConsumeRegenHook(7, true, 10);
    CHECK((mid_rev.handled && mid_rev.clear_regen_acc));
}

void CheckGameplayPresets()
{
    const SettingSpec* spec = FindSetting("gameplay.mode_preset");
    CHECK(spec != nullptr);
    CHECK(DetectGameplayPreset(Settings{}) == static_cast<int>(GameplayPreset::Custom));
    Settings vanilla{};
    ApplyVanillaSettings(vanilla);
    CHECK((vanilla.cheats.field_step_regen == runtime::kFieldStepRegenOff &&
           vanilla.cheats.field_step_regen_percent == 0));
    CHECK(DetectGameplayPreset(vanilla) == static_cast<int>(GameplayPreset::Off));
    for (int preset = static_cast<int>(GameplayPreset::Off);
         preset <= static_cast<int>(GameplayPreset::Overdrive); ++preset)
    {
        Settings ps{};
        ApplyGameplayPreset(ps, preset);
        CHECK(DetectGameplayPreset(ps) == preset);
    }
    CheckBalancedPresetCustomTransitions();
    CheckPresetSpellCritDefaults();
    CheckDirectorMomentumAndDrift();
    CheckDragonTrialDirectorFsm();
    CheckDragonApTurnStateFsm();
    CHECK(FindSetting("cheats.dragon_trial_director") != nullptr);
    Settings van{};
    ApplyVanillaSettings(van);
    CHECK(van.cheats.dragon_trial_director == runtime::kDirectorOff);
    runtime::detail::AbilityScaleRequest drain_req{};
    CheckDrainHpAndContextHelpers(drain_req);
    CheckNoEnemyDoubleScalingAndEconomy();
    CheckScalingPlanInvariants(drain_req);
    CheckRewardStatAndMagicPlans();
    CheckUndeadTriageAndS16Caps();
    CheckOrthogonalityAndBossRewards();
    CheckCurveDiffsAndItemSources();
    CheckExclusiveModesAndFormations();
    CheckDynamicDifficultyCoupling();
    CheckExtremeInputStability();
    CheckUnboundCheatsAndCustomPresets();
}

} // namespace runtime::test
