#include "runtime/gameplay.h"

#include "console/cdrom/disc.h"
#include "game/auto_sort.h"
#include "game/cheats/rewards.h"
#include "game/descriptor.h"
#include "game/emi.h"
#include "game/feedback/feedback_observer.h"
#include "game/hooks.h"
#include "game/party_editor.h"
#include "game/qol_hud.h"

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
    void Bof3CheatSetNoEncounters(int enabled);
    void Bof3CheatRestorePartyHpAp(void);
    void Bof3CheatGrantMaxZenny(void);
    // NOLINTNEXTLINE(readability-identifier-naming)
    void Char_ApplyLevelUps(std::int32_t char_id);
    void Bof3ApplyMessageSpeed(int multiplier);
    int Bof3ReadPartyPos(std::int32_t* x, std::int32_t* y);
    void Bof3SetFastRun(int enabled);
    void SetFastRunSpeed(int percent);
    void Bof3CheatsReset(void);
}

namespace game
{
namespace
{
constexpr std::int64_t kUncappedDamageLimit = 32767;
bool s_damage_cap_managed = false;

RewardOptions BuildRewardOptions(const machine::CheatFrame& frame) noexcept
{
    return RewardOptions{
        .exp_multiplier = frame.experience_multiplier,
        .leveling_speed = frame.leveling_speed,
        .zenny_multiplier = frame.currency_multiplier,
        .drop_rate_multiplier = frame.drop_rate_multiplier,
        .item_multiplier = frame.item_multiplier,
        .fish_multiplier = frame.fish_multiplier,
        .second_wind = static_cast<std::uint8_t>(frame.second_wind),
        .shared_training = static_cast<std::uint8_t>(frame.shared_training),
        .keep_fishing_lure = static_cast<std::uint8_t>(frame.keep_fishing_lure),
        .no_random_encounters = static_cast<std::uint8_t>(frame.no_random_encounters),
        .encounter_rate_percent = frame.encounter_rate_percent,
        .bench_exp_percent = frame.bench_exp_percent,
        .learn_rate_mode = frame.learn_rate_mode,
        .steal_rate_mode = frame.steal_rate_mode,
        .escape_rate_mode = frame.escape_rate_mode,
        .master_penalty_mode = frame.master_penalty_mode,
        .master_level_mode = frame.master_level_mode,
        .post_battle_recovery = frame.post_battle_recovery,
        .battle_regen_percent = frame.battle_regen_percent,
        .healing_int_scaling = frame.healing_int_scaling,
        .skill_pwr_scaling = frame.skill_pwr_scaling,
        .crit_agi_scaling = frame.crit_agi_scaling,
        .turn_speed_scaling = frame.turn_speed_scaling,
        .monster_level_scaling = frame.monster_level_scaling,
        .area_exp_scaling = frame.area_exp_scaling,
        .field_step_regen = frame.field_step_regen,
        .ap_cost_percent = frame.ap_cost_percent,
        .dragon_ap_percent = frame.dragon_ap_percent,
        .shop_buy_percent = frame.shop_buy_percent,
        .shop_sell_percent = frame.shop_sell_percent,
        .fairy_speed = frame.fairy_speed,
        .fishing_tension_mode = frame.fishing_tension_mode,
        .desert_water_mode = frame.desert_water_mode,
        .always_run = static_cast<std::uint8_t>(frame.always_run),
        .master_learn_all = static_cast<std::uint8_t>(frame.master_learn_all),
        .free_skill_notes = static_cast<std::uint8_t>(frame.free_skill_notes),
        .always_sort = static_cast<std::uint8_t>(frame.always_sort),
        .uncapped_damage = static_cast<std::uint8_t>(frame.uncapped_damage),
        .magic_int_boost = static_cast<std::uint8_t>(frame.magic_int_boost),
        .desert_compass = static_cast<std::uint8_t>(frame.desert_compass),
        .level_lock = frame.level_lock,
    };
}

void ApplyDamageCap(bool uncapped)
{
    if (uncapped)
    {
        SetHookCap("damage", kUncappedDamageLimit);
        s_damage_cap_managed = true;
    }
    else if (s_damage_cap_managed)
    {
        ClearHookCap("damage");
        s_damage_cap_managed = false;
    }
}

void ApplyCheats(const machine::CheatFrame& raw_frame)
{
    const machine::CheatFrame frame = IsVanillaMode() ? machine::CheatFrame{} : raw_frame;
    Bof3CheatSetNoEncounters((frame.no_random_encounters || frame.encounter_rate_percent <= 0) ? 1
                                                                                               : 0);
    SetFastRunSpeed(frame.fast_run_speed_percent);
    Bof3SetFastRun((frame.fast_run || frame.always_run) ? 1 : 0);
    if (frame.restore_party)
    {
        Bof3CheatRestorePartyHpAp();
    }
    if (frame.max_currency)
    {
        Bof3CheatGrantMaxZenny();
    }
    ApplyDamageCap(frame.uncapped_damage);
    Bof3QolSetDesertCompass(frame.desert_compass ? 1 : 0);
    const RewardOptions options = BuildRewardOptions(frame);
    Rewards_SetLevelUpFn(&Char_ApplyLevelUps);
    Rewards_SetLevelUpNoteFn(&Bof3PartyEditorNoteLevelUp);
    Rewards_SetAutoSortFn(&Bof3AutoSortApply);
    Rewards_SetNextLevelExpFn(&Bof3PartyEditorNextLevelExp);
    Rewards_SetAbilityMagicFn(&Bof3AbilityIsOffensiveMagic);
    Rewards_Configure(&options);
    SetHookHandlers(&Rewards_FilterValue, &Rewards_OnEvent);
    SetHookFuncHandler(Rewards_CharApplyLevelUpsFuncId(),
                       frame.level_lock != 0U ? &Rewards_HandleLevelUpFunc : nullptr);
    Bof3PartyEditorDropRegrantedAbilities();
}

void LoadSortOrders(std::span<const int> orders)
{
    std::array<std::int32_t, machine::kMaxSortLists> raw{};
    raw.fill(machine::kSortOrderNone);
    const std::size_t count = std::min(orders.size(), raw.size());
    for (std::size_t i = 0U; i < count; ++i)
    {
        raw[i] = static_cast<std::int32_t>(orders[i]);
    }
    Rewards_SetSortOrders(raw.data(), count);
}

bool PollSortOrders(std::span<int> out)
{
    std::array<std::int32_t, machine::kMaxSortLists> raw{};
    raw.fill(machine::kSortOrderNone);
    std::size_t count = 0U;
    if (Rewards_PollSortOrders(raw.data(), raw.size(), &count) == 0)
    {
        return false;
    }
    std::ranges::fill(out, machine::kSortOrderNone);
    const std::size_t limit = std::min(count, out.size());
    for (std::size_t i = 0U; i < limit; ++i)
    {
        out[i] = static_cast<int>(raw[i]);
    }
    return true;
}

static_assert(kBof3QolPanelLines == machine::kInfoPanelLines &&
              kBof3QolPanelLineBytes == machine::kInfoPanelLineBytes);

bool ReadInfoPanel(machine::InfoPanel& out)
{
    out.line_count = static_cast<std::size_t>(Bof3QolFormatPanel(out.lines));
    return out.line_count != 0U;
}

bool PollNotice(machine::Notice& out)
{
    Bof3QolMasterAlert alert{};
    if (Bof3QolPollMasterAlert(&alert) == 0)
    {
        return false;
    }
    std::snprintf(out.text, sizeof(out.text), "%s can learn a skill from their master",
                  alert.character);
    return true;
}

bool ReadCharacter(int index, machine::CharacterSnapshot& out)
{
    Bof3PartyEditorSnapshot snap{};
    if (Bof3PartyEditorRead(index, &snap) == 0)
    {
        out = {};
        return false;
    }
    out = {};
    out.valid = true;
    out.joined = snap.joined != 0;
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

bool WriteCharacter(int index, const machine::CharacterEdit& edit)
{
    const Bof3PartyEditorEdit raw{
        .base_hp = edit.base_hp,
        .base_ap = edit.base_ap,
        .base_power = edit.base_power,
        .base_defense = edit.base_defense,
        .base_agility = edit.base_agility,
        .base_intelligence = edit.base_intelligence,
        .master_id = edit.mentor_id,
        .master_level = edit.mentor_level,
    };
    return Bof3PartyEditorWrite(index, &raw) != 0;
}

bool SetCharacterLevel(int index, int target_level)
{
    return Bof3PartyEditorSetLevel(index, target_level) != 0;
}

std::string_view MentorName(int mentor_id)
{
    const char* name = Bof3PartyEditorMasterName(mentor_id);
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
    return Bof3ReadPartyPos(&x, &y) != 0;
}

void ResetGameplay()
{
    if (s_damage_cap_managed)
    {
        ClearHookCap("damage");
        s_damage_cap_managed = false;
    }
    SetHookFuncHandler(Rewards_CharApplyLevelUpsFuncId(), nullptr);
    Bof3SetFastRun(0);
    SetFastRunSpeed(machine::kFastRunSpeedDefaultPercent);
    Bof3CheatsReset();
    Bof3PartyEditorReset();
    Bof3QolResetTelemetry();
    ResetFeedback();
}

} // namespace

machine::Gameplay GameplayServices() noexcept
{
    return {
        .apply_cheats = &ApplyCheats,
        .apply_message_speed = &Bof3ApplyMessageSpeed,
        .read_party_pos = &ReadPartyPos,
        .reset = &ResetGameplay,
        .area_from_image = &AreaFromImage,
        .party_editor =
            {
                .character_count = &Bof3PartyEditorCharacterCount,
                .read_character = &ReadCharacter,
                .write_character = &WriteCharacter,
                .set_character_level = &SetCharacterLevel,
                .reset_all_to_level_1 = &Bof3PartyEditorResetAllToLevel1,
                .reset_character_to_defaults = &Bof3PartyEditorResetToDefaults,
                .reset_all_to_defaults = &Bof3PartyEditorResetAllToDefaults,
                .stash_character_skills = &Bof3PartyEditorStashSkills,
                .mentor_count = &Bof3PartyEditorMasterCount,
                .mentor_name = &MentorName,
                .read_currency = &Bof3PartyEditorReadZenny,
                .write_currency = &Bof3PartyEditorWriteZenny,
            },
        .read_info_panel = &ReadInfoPanel,
        .poll_notice = &PollNotice,
        .load_sort_orders = &LoadSortOrders,
        .poll_sort_orders = &PollSortOrders,
        .set_feedback_enabled = &SetFeedbackEnabled,
        .poll_feedback = &PollFeedback,
        .reset_feedback = &ResetFeedback,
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
        (void)Bof3QolSetMasterLessons(nullptr, 0U);
        return;
    }
    (void)Bof3QolSetMasterLessons(archive->data() + toc.front().data_offset + kLessonRowsOffset,
                                  kLessonRowsBytes);
}

} // namespace game
