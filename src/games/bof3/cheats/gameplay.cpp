#include "sdk/runtime/gameplay.h"

#include "compat/psx/cdrom/disc.h"
#include "compat/psx/pad/pad_bits.h"
#include "games/bof3/cheats/enemy_action_director.h"
#include "games/bof3/cheats/rewards.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/emi.h"
#include "games/bof3/extended_state.h"
#include "games/bof3/feedback/feedback_observer.h"
#include "games/bof3/formulas/calc_abilities.h"
#include "games/bof3/formulas/game_canonical.h"
#include "games/bof3/hooks.h"
#include "games/bof3/party/auto_sort.h"
#include "games/bof3/party/party_editor.h"
#include "games/bof3/qol/hud.h"
#include "games/bof3/qol/party_swap.h"
#include "games/bof3/runtime_lifecycle.h"
#include "scaling/constants.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

extern "C"
{
    void CheatSetNoEncounters(int enabled);
    void CheatRestorePartyHpAp(void);
    void CheatGrantMaxZenny(void);
    int CheatReadVictoryStage(int* ui_step, int* ui_mode);
    std::uint16_t CheatReadInputActionMask(int action);
    void CheatPlaySpellCritVoice(int actor);
    void CheatTriggerSpellCritFlash(int actor);
    // NOLINTBEGIN(readability-identifier-naming)
    void Char_ApplyLevelUps(std::int32_t char_id);
    void Char_RebuildStats(Character* record);
    // NOLINTEND(readability-identifier-naming)
    void ApplyMessageSpeed(int multiplier);
    int ReadPartyPosition(std::int32_t* x, std::int32_t* y);
    void SetFastRun(int enabled);
    void SetFastRunSpeed(int percent);
    void CheatsReset(void);
    int NativeReadScenePhase(void);
}

namespace bof3
{
namespace
{
struct ManagedHookCap
{
    const char* name;
    bool active = false;

    void Apply(bool enable, std::int64_t limit)
    {
        if (enable)
        {
            HookSystem::Caps::Set(name, limit);
            active = true;
        }
        else if (active)
        {
            HookSystem::Caps::Clear(name);
            active = false;
        }
    }
};

constexpr std::size_t kCapDamage = 0;
constexpr std::size_t kCapStat = 1;
constexpr std::size_t kCapEnemyLevel = 2;
constexpr std::size_t kCapHp = 3;
constexpr std::size_t kCapAp = 4;
constexpr std::size_t kManagedCapCount = 5;

std::array<ManagedHookCap, kManagedCapCount> s_managed_caps = {{
    {"damage"},
    {"stat"},
    {"enemy_level"},
    {"hp"},
    {"ap"},
}};

void FillRewardEconomyOptions(RewardOptions& out, const runtime::CheatFrame& frame) noexcept
{
    out.leveling_speed = frame.leveling_speed;
    out.zenny_multiplier = frame.currency_multiplier;
    out.drop_rate_multiplier = frame.drop_rate_multiplier;
    out.item_multiplier = frame.item_multiplier;
    out.fish_multiplier = frame.fish_multiplier;
    out.second_wind = static_cast<std::uint8_t>(frame.second_wind);
    out.shared_training = static_cast<std::uint8_t>(frame.shared_training);
    out.keep_fishing_lure = static_cast<std::uint8_t>(frame.keep_fishing_lure);
    out.no_random_encounters = static_cast<std::uint8_t>(frame.no_random_encounters);
    out.encounter_rate_percent = frame.encounter_rate_percent;
    out.bench_exp_percent = frame.bench_exp_percent;
    out.learn_rate_mode = frame.learn_rate_mode;
    out.steal_rate_mode = frame.steal_rate_mode;
    out.escape_rate_mode = frame.escape_rate_mode;
    out.learn_rate_percent = frame.learn_rate_percent;
    out.steal_rate_percent = frame.steal_rate_percent;
    out.escape_rate_percent = frame.escape_rate_percent;
    out.rng_mode = frame.rng_mode;
}

void FillRewardScalingAndFlags(RewardOptions& out, const runtime::CheatFrame& frame) noexcept
{
    out.scaling_curve = frame.scaling_curve;
    out.enemy_pack_scaling = frame.enemy_pack_scaling;
    out.boss_scaling_mode = frame.boss_scaling_mode;
    out.max_level = frame.max_level;
    out.master_penalty_mode = frame.master_penalty_mode;
    out.master_level_mode = frame.master_level_mode;
    out.post_battle_recovery = frame.post_battle_recovery;
    out.battle_regen_percent = frame.battle_regen_percent;
    out.magic_int_scaling = frame.magic_int_scaling;
    out.healing_int_scaling = frame.healing_int_scaling;
    out.skill_pwr_scaling = frame.skill_pwr_scaling;
    out.crit_agi_scaling = frame.crit_agi_scaling;
    out.turn_speed_scaling = frame.turn_speed_scaling;
    out.spell_crit_percent = frame.spell_crit_percent;
    out.difficulty_scaling_mode = frame.difficulty_scaling_mode;
    out.monster_level_scaling = frame.monster_level_scaling;
    out.monster_level_offset = frame.monster_level_offset;
    out.monster_level_target = frame.monster_level_target;
    out.world_tier = frame.world_tier;
    out.dragon_trial_director = frame.dragon_trial_director;
    out.enemy_action_tickets = frame.enemy_action_tickets;
    out.enemy_ticket_attackers = frame.enemy_ticket_attackers;
    out.enemy_ticket_aoe = frame.enemy_ticket_aoe;
    out.enemy_ticket_support = frame.enemy_ticket_support;
    out.enemy_ticket_defend = frame.enemy_ticket_defend;
    out.enemy_ticket_anti_dogpile = static_cast<std::uint8_t>(frame.enemy_ticket_anti_dogpile);
    out.enemy_ticket_allow_examine = static_cast<std::uint8_t>(frame.enemy_ticket_allow_examine);
    out.field_step_regen = frame.field_step_regen;
    out.field_step_regen_percent = frame.field_step_regen_percent;
    out.ap_cost_percent = frame.ap_cost_percent;
    out.dragon_ap_percent = frame.dragon_ap_percent;
    out.shop_buy_percent = frame.shop_buy_percent;
    out.shop_sell_percent = frame.shop_sell_percent;
    out.fairy_speed = frame.fairy_speed;
    out.fishing_tension_mode = frame.fishing_tension_mode;
    out.desert_water_mode = frame.desert_water_mode;
    out.always_run = static_cast<std::uint8_t>(frame.always_run);
    out.master_learn_all = static_cast<std::uint8_t>(frame.master_learn_all);
    out.free_skill_notes = static_cast<std::uint8_t>(frame.free_skill_notes);
    out.always_sort = static_cast<std::uint8_t>(frame.always_sort);
    out.uncapped_damage = static_cast<std::uint8_t>(frame.uncapped_damage);
    out.desert_compass = static_cast<std::uint8_t>(frame.desert_compass);
    out.debug_noclip = static_cast<std::uint8_t>(frame.debug_noclip);
    out.party_change_anywhere = frame.party_change_anywhere;
    out.explicit_zeros = 1U;
    out.level_lock = frame.level_lock;
}

RewardOptions BuildRewardOptions(const runtime::CheatFrame& frame) noexcept
{
    RewardOptions opts{};
    FillRewardEconomyOptions(opts, frame);
    FillRewardScalingAndFlags(opts, frame);
    return opts;
}

void ApplyManagedCaps(const runtime::CheatFrame& frame)
{
    const bool unlocked_levels = frame.max_level > scaling::kMaxLevelRetail;
    const bool lift_battle_caps = frame.uncapped_damage || unlocked_levels ||
                                  frame.monster_level_scaling > runtime::kAreaScalingOff;
    s_managed_caps[kCapDamage].Apply(frame.uncapped_damage, scaling::kDamageCapUncapped);
    s_managed_caps[kCapStat].Apply(lift_battle_caps, scaling::kBattleStatCap);
    s_managed_caps[kCapEnemyLevel].Apply(lift_battle_caps, scaling::kEnemyLevelCap);
    s_managed_caps[kCapHp].Apply(unlocked_levels, scaling::kEnemyHpCap);
    s_managed_caps[kCapAp].Apply(unlocked_levels, scaling::kEnemyApCap);
}

void ResetGameplaySubsystems() noexcept
{
    CheatsReset();
    PartyEditorReset();
    ResetPartySwapState();
    QolResetTelemetry();
    ResetFeedback();
}

void ResetGameLoadedSubsystems() noexcept
{
    CheatsReset();
    PartyEditorReset();
    ResetPartySwapState();
    QolResetTelemetry();
    ResetFeedback();
}

void EnsureLifecycleRegistered() noexcept
{
    bof3::ActiveLifecycleRegistry().Register("gameplay",
                                             {
                                                 .on_game_loaded = &ResetGameLoadedSubsystems,
                                                 .on_session_reset = &ResetGameplaySubsystems,
                                                 .on_state_restored = &ResetGameplaySubsystems,
                                             });
    bof3::ActiveLifecycleRegistry().Register("rewards",
                                             {
                                                 .on_session_reset = &Rewards_ResetRuntime,
                                             });
}

void OnGameplayGameLoaded()
{
    EnsureLifecycleRegistered();
    bof3::ActiveLifecycleRegistry().Dispatch(bof3::LifecycleEvent::GameLoaded);
}

void ApplyCheats(const runtime::CheatFrame& raw_frame)
{
    const runtime::CheatFrame frame =
        HookSystem::IsVanillaMode() ? runtime::CheatFrame{} : raw_frame;
    CheatSetNoEncounters((frame.no_random_encounters || frame.encounter_rate_percent <= 0) ? 1 : 0);
    SetFastRunSpeed(frame.fast_run_speed_percent);
    SetFastRun(frame.fast_run ? 1 : 0);
    if (frame.restore_party)
    {
        CheatRestorePartyHpAp();
    }
    if (frame.max_currency)
    {
        CheatGrantMaxZenny();
    }
    ApplyManagedCaps(frame);
    QolSetDesertCompass(frame.desert_compass ? 1 : 0);
    const RewardOptions options = BuildRewardOptions(frame);
    Rewards_SetLevelUpFn(&Char_ApplyLevelUps);
    Rewards_SetLevelUpNoteFn(&PartyEditorNoteLevelUp);
    Rewards_SetExtendedLevelUpFn(&PartyEditorApplyExtendedLevelUps);
    Rewards_SetAutoSortFn(&AutoSortApply);
    Rewards_SetNextLevelExpFn(&PartyEditorNextLevelExp);
    Rewards_SetAbilityMagicFn(&AbilityIsOffensiveMagic);
    Rewards_SetAbilityCategoryFn(&AbilityScalingCategory);
    Rewards_SetAbilityInfoFn(&CalcAbilityLookup);
    SetEnemyAbilityQueryFn(
        [](int ability_id, std::uint8_t* targeting_flags, std::uint8_t* type, std::uint8_t* cost,
           std::uint8_t* power, std::uint16_t* trait_mask) noexcept -> bool
        {
            return GameCanonicalEnemyAbilityInfo(ability_id, targeting_flags, type, cost, power,
                                                 trait_mask) != 0;
        });
    Rewards_SetRebuildStatsFn(&Char_RebuildStats);
    Rewards_SetSpellCritVoiceFn(&CheatPlaySpellCritVoice);
    Rewards_SetSpellCritFlashFn(&CheatTriggerSpellCritFlash);
    Rewards_SetQueueEnemySpawnFn(
        [](std::uint16_t enemy_index, std::int32_t x, std::int32_t y)
        {
            bof3::ActiveExtendedState().QueueEnemySpawn({
                .enemy_id = enemy_index,
                .slot = bof3::kUnsetID,
                .x = x,
                .y = y,
            });
        });
    EnsureLifecycleRegistered();
    Rewards_SetGameLoadedFn(&OnGameplayGameLoaded);
    Rewards_Configure(&options);
    HookSystem::BindSlot(HookSlot::Gameplay, &Rewards_FilterValue, &Rewards_OnEvent);
    const bool hook_level_up = frame.level_lock != 0U || frame.max_level > scaling::kMaxLevelRetail;
    HookSystem::BindFunc(Rewards_CharApplyLevelUpsFuncId(),
                         hook_level_up ? &Rewards_HandleLevelUpFunc : nullptr);
    const bool hook_enemy_tickets =
        frame.enemy_action_tickets != static_cast<std::uint8_t>(EnemyTicketMode::Off);
    const int enemy_ticket_func_id = EnemyActionTicketsPostFuncId();
    if (enemy_ticket_func_id >= 0)
    {
        HookSystem::BindFunc(enemy_ticket_func_id,
                             hook_enemy_tickets ? &EnemyActionTicketsHandlePostFunc : nullptr);
    }
    PartyEditorDropRegrantedAbilities();
}

void LoadSortOrders(std::span<const int> orders)
{
    std::array<std::int32_t, runtime::kMaxSortLists> raw{};
    raw.fill(runtime::kSortOrderNone);
    const std::size_t count = std::min(orders.size(), raw.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        raw[i] = static_cast<std::int32_t>(orders[i]);
    }
    Rewards_SetSortOrders(raw.data(), count);
}

bool PollSortOrders(std::span<int> out)
{
    std::array<std::int32_t, runtime::kMaxSortLists> raw{};
    raw.fill(runtime::kSortOrderNone);
    std::size_t count = 0U;
    if (Rewards_PollSortOrders(raw.data(), raw.size(), &count) == 0)
    {
        return false;
    }
    std::ranges::fill(out, runtime::kSortOrderNone);
    const std::size_t limit = std::min(count, out.size());
    for (std::size_t i = 0U; i < limit; ++i)
    {
        out[i] = static_cast<int>(raw[i]);
    }
    return true;
}

static_assert(kQolPanelLines == runtime::kInfoPanelLines &&
              kQolPanelLineBytes == runtime::kInfoPanelLineBytes);

bool ReadInfoPanel(runtime::InfoPanel& out)
{
    out.line_count = static_cast<std::size_t>(QolFormatPanel(out.lines));
    return out.line_count != 0U;
}

bool PollNotice(runtime::Notice& out)
{
    QolMasterAlert alert{};
    if (QolPollMasterAlert(&alert) == 0)
    {
        return false;
    }
    std::snprintf(out.text, sizeof(out.text), "%s can learn a skill from their master",
                  alert.character);
    return true;
}

bool ReadCharacter(int index, runtime::CharacterSnapshot& out)
{
    PartyEditorSnapshot snap{};
    if (PartyEditorRead(index, &snap) == 0)
    {
        out = {};
        return false;
    }
    out = {};
    out.valid = true;
    out.joined = snap.joined != 0;
    out.character_id = snap.character_id;
    std::memcpy(out.name, snap.name, sizeof(out.name));
    out.name[sizeof(out.name) - 1U] = '\0';
    out.level = snap.level;
    out.exp = snap.exp;
    out.hp = snap.hp;
    out.max_hp = snap.max_hp;
    out.ap = snap.ap;
    out.max_ap = snap.max_ap;
    out.base_hp = snap.base_hp;
    out.base_ap = snap.base_ap;
    out.base_power = snap.base_power;
    out.base_defense = snap.base_defense;
    out.base_agility = snap.base_agility;
    out.base_intelligence = snap.base_intelligence;
    out.live_power = snap.live_power;
    out.live_defense = snap.live_defense;
    out.live_agility = snap.live_agility;
    out.live_intelligence = snap.live_intelligence;
    out.mentor_id = snap.master_id;
    out.mentor_level = snap.master_level;
    out.skill_count = snap.skill_count;
    return true;
}

bool WriteCharacter(int index, const runtime::CharacterEdit& edit)
{
    const PartyEditorEdit raw{
        .base_hp = edit.base_hp,
        .base_ap = edit.base_ap,
        .base_power = edit.base_power,
        .base_defense = edit.base_defense,
        .base_agility = edit.base_agility,
        .base_intelligence = edit.base_intelligence,
        .master_id = edit.mentor_id,
        .master_level = edit.mentor_level,
    };
    return PartyEditorWrite(index, &raw) != 0;
}

bool SetCharacterLevel(int index, int target_level)
{
    return PartyEditorSetLevel(index, target_level) != 0;
}

std::string_view MentorName(int mentor_id)
{
    const char* name = PartyEditorMasterName(mentor_id);
    return name != nullptr ? std::string_view(name) : std::string_view{};
}

bool AreaFromImage(std::string_view image, std::uint32_t& area)
{
    constexpr std::string_view kMarker = "/area";
    const auto pos = image.find(kMarker);
    if (!image.starts_with("emi/world") || pos == std::string_view::npos)
    {
        return false;
    }
    image.remove_prefix(pos + kMarker.size());
    const auto [end, error] = std::from_chars(image.data(), image.data() + image.size(), area);
    return error == std::errc{} && end != image.data() + image.size() && *end == '/';
}

bool ReadPartyPos(std::int32_t& x, std::int32_t& y)
{
    return ReadPartyPosition(&x, &y) != 0;
}

void ResetGameplay()
{
    for (auto& cap : s_managed_caps)
    {
        cap.Apply(false, 0);
    }
    HookSystem::BindFunc(Rewards_CharApplyLevelUpsFuncId(), nullptr);
    if (const int enemy_ticket_func_id = EnemyActionTicketsPostFuncId(); enemy_ticket_func_id >= 0)
    {
        HookSystem::BindFunc(enemy_ticket_func_id, nullptr);
    }
    SetFastRun(0);
    SetFastRunSpeed(runtime::kFastRunSpeedDefaultPercent);
    EnsureLifecycleRegistered();
    bof3::ActiveLifecycleRegistry().Dispatch(bof3::LifecycleEvent::SessionReset);
}

bool SwapPartySlot(int slot, int char_id)
{
    return PartyEditorSwapSlot(slot, char_id) != 0;
}

bool MentorInfo(int mentor_id, runtime::MasterInfo& out)
{
    PartyEditorMasterInfo raw{};
    if (PartyEditorMasterInfoGet(mentor_id, &raw) == 0)
    {
        return false;
    }
    out = runtime::MasterInfo{
        .hp = raw.hp,
        .ap = raw.ap,
        .power = raw.power,
        .defense = raw.defense,
        .agility = raw.agility,
        .intelligence = raw.intelligence,
        .skill_levels = {},
        .skill_count = std::clamp(raw.skill_count, 0, runtime::kMaxMasterSkills),
    };
    for (int i = 0; i < out.skill_count; ++i)
    {
        out.skill_levels[static_cast<std::size_t>(i)] = raw.skill_levels[i];
    }
    return true;
}

int ReadEffectiveDragonTier()
{
    const auto phase = static_cast<runtime::ScenePhase>(NativeReadScenePhase());
    if (phase != runtime::ScenePhase::Gameplay && phase != runtime::ScenePhase::InGameMenu &&
        phase != runtime::ScenePhase::DevRoom)
    {
        return 0;
    }
    return Rewards_GetEffectiveWorldTier();
}

bool ReadVictoryStage(int& ui_step, int& ui_mode)
{
    return CheatReadVictoryStage(&ui_step, &ui_mode) != 0;
}

std::uint16_t DefaultActionMask(runtime::GameInputAction action) noexcept
{
    switch (action)
    {
    case runtime::GameInputAction::Interact:
    case runtime::GameInputAction::Confirm:
        return psx::detail::kCross;
    case runtime::GameInputAction::Run:
        return psx::detail::kCircle;
    case runtime::GameInputAction::Menu:
        return psx::detail::kSquare;
    case runtime::GameInputAction::View:
        return psx::detail::kR1;
    case runtime::GameInputAction::Change:
        return psx::detail::kL1;
    case runtime::GameInputAction::Action:
    case runtime::GameInputAction::Cancel:
        return psx::detail::kTriangle;
    }
    return 0U;
}

std::uint16_t ReadActionMask(runtime::GameInputAction action)
{
    const std::uint16_t mask =
        psx::detail::FromPsyqMask(CheatReadInputActionMask(static_cast<int>(action)));
    return mask != 0U ? mask : DefaultActionMask(action);
}

} // namespace

runtime::Gameplay GameplayServices() noexcept
{
    return {
        .apply_cheats = &ApplyCheats,
        .apply_message_speed = &ApplyMessageSpeed,
        .read_party_pos = &ReadPartyPos,
        .reset = &ResetGameplay,
        .area_from_image = &AreaFromImage,
        .party_editor =
            {
                .character_count = &PartyEditorCharacterCount,
                .read_character = &ReadCharacter,
                .write_character = &WriteCharacter,
                .set_character_level = &SetCharacterLevel,
                .reset_all_to_level_1 = &PartyEditorResetAllToLevel1,
                .reset_character_to_defaults = &PartyEditorResetToDefaults,
                .reset_all_to_defaults = &PartyEditorResetAllToDefaults,
                .stash_character_skills = &PartyEditorStashSkills,
                .mentor_count = &PartyEditorMasterCount,
                .mentor_name = &MentorName,
                .mentor_info = &MentorInfo,
                .read_currency = &PartyEditorReadZenny,
                .write_currency = &PartyEditorWriteZenny,
                .read_party_slot = &PartyEditorReadSlot,
                .swap_party_slot = &SwapPartySlot,
            },
        .read_info_panel = &ReadInfoPanel,
        .poll_notice = &PollNotice,
        .load_sort_orders = &LoadSortOrders,
        .poll_sort_orders = &PollSortOrders,
        .set_feedback_enabled = &SetFeedbackEnabled,
        .poll_feedback = &PollFeedback,
        .reset_feedback = &ResetFeedback,
        .read_effective_dragon_tier = &ReadEffectiveDragonTier,
        .read_victory_stage = &ReadVictoryStage,
        .read_action_mask = &ReadActionMask,
    };
}

void LoadMasterLessons(psx::IDiscSource& disc)
{
    constexpr std::uint32_t kLessonImageBase = 0x801D0C00U;
    constexpr std::uint32_t kLessonRows = 0x801D4088U;
    constexpr std::size_t kLessonRowsOffset = kLessonRows - kLessonImageBase;
    constexpr std::size_t kLessonRowsBytes = 0xCCU;
    const auto archive = disc.ReadFile("BIN/ETC/SISYOU.EMI");
    std::vector<EmiTocEntry> toc;
    if (!archive || !ParseEmiToc(*archive, toc) || toc.empty() ||
        toc.front().load_arg != kLessonImageBase ||
        toc.front().size < kLessonRowsOffset + kLessonRowsBytes ||
        toc.front().data_offset + kLessonRowsOffset + kLessonRowsBytes > archive->size())
    {
        (void)QolSetMasterLessons(nullptr, 0U);
        return;
    }
    (void)QolSetMasterLessons(archive->data() + toc.front().data_offset + kLessonRowsOffset,
                              kLessonRowsBytes);
}

} // namespace game
