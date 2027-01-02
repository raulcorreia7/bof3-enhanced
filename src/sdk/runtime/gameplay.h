#pragma once

#include "engine/scaling/constants.h"
#include "sdk/runtime/feedback.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace runtime
{
inline constexpr int kAreaScalingOff = scaling::kAreaScalingOff;
inline constexpr int kAreaScalingUnder = scaling::kAreaScalingUnder;
inline constexpr int kAreaScalingClose = scaling::kAreaScalingClose;
inline constexpr int kAreaScalingEqual = scaling::kAreaScalingEqual;
inline constexpr int kAreaScalingOver = scaling::kAreaScalingOver;
inline constexpr int kAreaScalingHard = scaling::kAreaScalingHard;
inline constexpr int kAreaScalingCustom = scaling::kAreaScalingCustom;
inline constexpr int kAreaScalingDefault = scaling::kAreaScalingDefault;
inline constexpr int kAreaScalingOffsetMin = scaling::kAreaScalingOffsetMin;
inline constexpr int kAreaScalingOffsetMax = scaling::kAreaScalingOffsetMax;
inline constexpr int kAreaScalingOffsetDefault = scaling::kAreaScalingOffsetDefault;
inline constexpr int kAreaScalingTargetMin = scaling::kAreaScalingTargetMin;
inline constexpr int kAreaScalingTargetMax = scaling::kAreaScalingTargetMax;

inline constexpr int kFieldStepRegenOff = scaling::kFieldStepRegenOff;
inline constexpr int kFieldStepRegenLight = scaling::kFieldStepRegenLight;
inline constexpr int kFieldStepRegenMedium = scaling::kFieldStepRegenMedium;
inline constexpr int kFieldStepRegenStrong = scaling::kFieldStepRegenStrong;
inline constexpr int kFieldStepRegenCustom = scaling::kFieldStepRegenCustom;
inline constexpr int kFieldStepRegenDefault = scaling::kFieldStepRegenDefault;
inline constexpr int kFieldStepRegenDefaultPercent = scaling::kFieldStepRegenDefaultPercent;
inline constexpr int kFieldStepRegenPercentMin = scaling::kFieldStepRegenPercentMin;
inline constexpr int kFieldStepRegenPercentMax = scaling::kFieldStepRegenPercentMax;

inline constexpr int kCombatScalingMinPercent = scaling::kCombatScalingMinPercent;
inline constexpr int kCombatScalingMaxPercent = scaling::kCombatScalingMaxPercent;

inline constexpr int kPostBattleRecoveryOff = 0;
inline constexpr int kPostBattleRecoveryCleanse = 1;
inline constexpr int kPostBattleRecoveryRevive = 2;
inline constexpr int kPostBattleRecoveryReviveCleanse = 3;
inline constexpr int kPostBattleRecoveryFull = 4;

// Random-roll mode selected in settings. The machine layer maps it to the
// platform RNG backend so engine code never needs the psx RNG headers.
enum class RngMode : std::uint8_t
{
    Original = 0,
    Modern = 1,
    Lucky = 2,
    RawModern = 3,
};

inline constexpr std::size_t kPartyEditorNameMax = 16U;

struct CharacterSnapshot
{
    bool valid = false;
    bool joined = false;
    int character_id = -1;
    char name[kPartyEditorNameMax]{};
    int level = 1;
    std::uint32_t exp = 0;
    int hp = 0;
    int max_hp = 0;
    int ap = 0;
    int max_ap = 0;
    int base_hp = 0;
    int base_ap = 0;
    int base_power = 0;
    int base_defense = 0;
    int base_agility = 0;
    int base_intelligence = 0;
    int live_power = 0;
    int live_defense = 0;
    int live_agility = 0;
    int live_intelligence = 0;
    int mentor_id = -1;
    int mentor_level = 0;
    int skill_count = 0;
};

struct CharacterEdit
{
    int base_hp = 1;
    int base_ap = 0;
    int base_power = 1;
    int base_defense = 1;
    int base_agility = 1;
    int base_intelligence = 1;
    int mentor_id = -1;
    int mentor_level = 0;
};

inline constexpr int kMaxMasterSkills = 5;

struct MasterInfo
{
    int hp = 0;
    int ap = 0;
    int power = 0;
    int defense = 0;
    int agility = 0;
    int intelligence = 0;
    std::array<int, kMaxMasterSkills> skill_levels{};
    int skill_count = 0;
};

struct PartyEditor
{
    int (*character_count)() = nullptr;
    bool (*read_character)(int index, CharacterSnapshot& out) = nullptr;
    bool (*write_character)(int index, const CharacterEdit& edit) = nullptr;
    bool (*set_character_level)(int index, int target_level) = nullptr;
    int (*reset_all_to_level_1)() = nullptr;
    int (*reset_character_to_defaults)(int index) = nullptr;
    int (*reset_all_to_defaults)() = nullptr;
    int (*stash_character_skills)(int index) = nullptr;
    int (*mentor_count)() = nullptr;
    std::string_view (*mentor_name)(int mentor_id) = nullptr;
    bool (*mentor_info)(int mentor_id, MasterInfo& out) = nullptr;
    std::uint32_t (*read_currency)() = nullptr;
    void (*write_currency)(std::uint32_t amount) = nullptr;
    int (*read_party_slot)(int slot) = nullptr;
    bool (*swap_party_slot)(int slot, int char_id) = nullptr;
};

inline constexpr std::size_t kInfoPanelLines = 8U;
inline constexpr std::size_t kInfoPanelLineBytes = 64U;
inline constexpr std::size_t kMaxSortLists = 16U;
inline constexpr int kSortOrderNone = -1;
inline constexpr int kMaxSortOrder = 6;
inline constexpr int kPartyChangeOff = 0;
inline constexpr int kPartyChangeJoined = 1;
inline constexpr int kPartyChangeAll = 2;
inline constexpr int kMaxPartyChangeMode = 2;

inline constexpr int kFastRunSpeedMinPercent = scaling::kFastRunSpeedMinPercent;
inline constexpr int kFastRunSpeedMaxPercent = scaling::kFastRunSpeedMaxPercent;
inline constexpr int kFastRunSpeedDefaultPercent = scaling::kFastRunSpeedDefaultPercent;

struct InfoPanel
{
    std::size_t line_count = 0U;
    char lines[kInfoPanelLines][kInfoPanelLineBytes]{};
};

struct Notice
{
    char text[kInfoPanelLineBytes]{};
};

inline constexpr int kDifficultyModeOff = scaling::kDifficultyModeOff;
inline constexpr int kDifficultyModeDragonTrial = scaling::kDifficultyModeDragonTrial;
inline constexpr int kDifficultyModeEnemyLevel = scaling::kDifficultyModeEnemyLevel;

inline constexpr int kDirectorOff = scaling::kDirectorOff;
inline constexpr int kDirectorGentle = scaling::kDirectorGentle;
inline constexpr int kDirectorStandard = scaling::kDirectorStandard;
inline constexpr int kDirectorAggressive = scaling::kDirectorAggressive;

inline constexpr int kEnemyTicketModeOff = 0;
inline constexpr int kEnemyTicketModeAuto = 1;
inline constexpr int kEnemyTicketModeTactical = 2;
inline constexpr int kEnemyTicketModeAggressive = 3;
inline constexpr int kEnemyTicketModeCustom = 4;
inline constexpr int kEnemyTicketModeMax = 4;

inline constexpr int kEnemyTicketAttackersMin = 1;
inline constexpr int kEnemyTicketAttackersMax = 8;
inline constexpr int kEnemyTicketAttackersDefault = 3;
inline constexpr int kEnemyTicketAoeMin = 0;
inline constexpr int kEnemyTicketAoeMax = 3;
inline constexpr int kEnemyTicketAoeDefault = 1;
inline constexpr int kEnemyTicketSupportMin = 0;
inline constexpr int kEnemyTicketSupportMax = 4;
inline constexpr int kEnemyTicketSupportDefault = 2;
inline constexpr int kEnemyTicketDefendMin = 0;
inline constexpr int kEnemyTicketDefendMax = 4;
inline constexpr int kEnemyTicketDefendDefault = 2;

struct CheatFrame
{
    bool no_random_encounters = false;
    bool fast_run = false;
    int fast_run_speed_percent = kFastRunSpeedDefaultPercent;
    bool restore_party = false;
    bool max_currency = false;
    int leveling_speed = 100;
    int currency_multiplier = 1;
    int drop_rate_multiplier = 1;
    int item_multiplier = 1;
    int fish_multiplier = 1;
    int encounter_rate_percent = 100;
    int bench_exp_percent = 0;
    int learn_rate_mode = 0;
    int steal_rate_mode = 0;
    int escape_rate_mode = 0;
    int learn_rate_percent = 100;
    int steal_rate_percent = 100;
    int escape_rate_percent = 100;
    int rng_mode = 0;
    int scaling_curve = 0;
    int enemy_pack_scaling = scaling::kEnemyPackDefault;
    int boss_scaling_mode = scaling::kBossScalingNative;
    int max_level = scaling::kMaxLevelRetail;
    int master_penalty_mode = 0;
    int master_level_mode = 0;
    int post_battle_recovery = kPostBattleRecoveryOff;
    int battle_regen_percent = 0;
    int magic_int_scaling = 0;
    int healing_int_scaling = 0;
    int skill_pwr_scaling = 0;
    int crit_agi_scaling = 0;
    int turn_speed_scaling = 0;
    int spell_crit_percent = 0;
    int difficulty_scaling_mode = scaling::kDifficultyModeOff;
    int monster_level_scaling = 0;
    int monster_level_offset = kAreaScalingOffsetDefault;
    int monster_level_target = 0;
    int world_tier = scaling::kWorldTierNeutral;
    int dragon_trial_director = scaling::kDirectorOff;
    int enemy_action_tickets = kEnemyTicketModeOff;
    int enemy_ticket_attackers = kEnemyTicketAttackersDefault;
    int enemy_ticket_aoe = kEnemyTicketAoeDefault;
    int enemy_ticket_support = kEnemyTicketSupportDefault;
    int enemy_ticket_defend = kEnemyTicketDefendDefault;
    bool enemy_ticket_anti_dogpile = false;
    bool enemy_ticket_allow_examine = false;
    int field_step_regen = kFieldStepRegenDefault;
    int field_step_regen_percent = kFieldStepRegenDefaultPercent;
    int ap_cost_percent = 100;
    int dragon_ap_percent = 100;
    int shop_buy_percent = 100;
    int shop_sell_percent = 100;
    int fairy_speed = 1;
    int fishing_tension_mode = 0;
    int desert_water_mode = 0;
    bool always_run = false;
    bool always_sort = false;
    bool second_wind = false;
    bool shared_training = false;
    bool keep_fishing_lure = false;
    bool master_learn_all = false;
    bool free_skill_notes = false;
    bool uncapped_damage = false;
    bool desert_compass = false;
    bool debug_noclip = false;
    int party_change_anywhere = kPartyChangeOff;
    std::uint32_t level_lock = 0U;
};

enum class GameInputAction : std::uint8_t
{
    Interact = 0, // Field talk / examine / world enter (INPUT_SLOT_SPEAK)
    Run = 1, // Field / world dash (INPUT_SLOT_MOVE)
    Menu = 2, // Open camp / field menu (INPUT_SLOT_MENU)
    View = 3, // Camera view / rotate (INPUT_SLOT_VIEW)
    Change = 4, // Switch party leader (INPUT_SLOT_CHANGE)
    Action = 5, // Personal action / world guide (INPUT_SLOT_ACTION)
    Confirm = 6, // Confirm in menus / battle / victory / dialogs (INPUT_SLOT_CONFIRM)
    Cancel = 7, // Cancel in menus / battle / card-save / dialogs (INPUT_SLOT_CANCEL)
};

struct Gameplay
{
    void (*apply_cheats)(const CheatFrame& frame) = nullptr;
    void (*apply_message_speed)(int multiplier) = nullptr;
    bool (*read_party_pos)(std::int32_t& x, std::int32_t& y) = nullptr;
    void (*reset)() = nullptr;
    bool (*area_from_image)(std::string_view image, std::uint32_t& area) = nullptr;
    PartyEditor party_editor{};
    bool (*read_info_panel)(InfoPanel& out) = nullptr;
    bool (*poll_notice)(Notice& out) = nullptr;
    void (*load_sort_orders)(std::span<const int> orders) = nullptr;
    bool (*poll_sort_orders)(std::span<int> out) = nullptr;
    void (*set_feedback_enabled)(std::uint32_t category_mask) = nullptr;
    bool (*poll_feedback)(FeedbackEvent& out) = nullptr;
    void (*reset_feedback)() = nullptr;
    int (*read_effective_dragon_tier)() = nullptr;
    bool (*read_victory_stage)(int& ui_step, int& ui_mode) = nullptr;
    std::uint16_t (*read_action_mask)(GameInputAction action) = nullptr;
};

} // namespace runtime
