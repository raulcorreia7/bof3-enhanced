#include "../formulas/data_encounter_tiers.h"
#include "../port.h"
#include "enemy_action_director.h"
#include "rewards.h"
#include "rewards_internal.h"
#include "scaling/formulas.h"
#include "sdk/runtime/encounter_tier_overrides.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
extern "C"
{
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/records.h"
#include "game/state.h"

#include "area/map.h"
#include "battle/records.h"
#include "common/fixed.h"
#include "common/geometry.h"
#include "common/util.h"
#include "engine/area/collision/collision.h"
#include "engine/game/00/data.h"
#include "engine/game/00/game_00.h"
#include "slus/exports.h"
#include "sys/actor.h"

#include <platform/native/types.h>
}
#include "hooks/mods.h"
#include "menu/save_data.h"

namespace bof3
{

static bool s_reinforcements_queued_for_battle = false;
static int s_queued_reinforcements_count = 0;
static uint64_t s_pack_roll_seq = 0U;
static int s_battle_turns = 0;
static bool s_battle_is_boss = false;
static bool s_battle_is_scripted = false;

int EffectiveWorldTier() noexcept
{
    if (s_options.dragon_trial_director > sc::kDirectorOff)
    {
        return std::clamp(s_director_state.active_tier, static_cast<int>(sc::kWorldTierMin),
                          static_cast<int>(sc::kWorldTierMax));
    }
    return s_options.world_tier;
}

int DirectorMomentumBonusPct() noexcept
{
    if (s_options.dragon_trial_director <= sc::kDirectorOff)
    {
        return 0;
    }
    return sc::EvalDirectorMomentumBonusPct(s_director_state.stomp_streak);
}

void SyncDirectorOptions() noexcept
{
    const int prev_baseline = s_director_state.baseline_tier;
    s_director_state.baseline_tier = s_options.world_tier;
    if (s_options.dragon_trial_director <= sc::kDirectorOff)
    {
        sc::ResetDirectorDisabled(s_director_state);
        return;
    }
    if (s_director_state.phase == sc::DirectorPhase::Disabled ||
        prev_baseline != s_director_state.baseline_tier)
    {
        s_director_state.active_tier =
            std::clamp(s_director_state.baseline_tier, static_cast<int>(sc::kWorldTierMin),
                       static_cast<int>(sc::kWorldTierMax));
        s_director_state.phase = sc::DirectorPhase::Calibrating;
        s_director_state.stomp_streak = 0;
        s_director_state.struggle_streak = 0;
        s_director_state.cooldown_battles = 0;
    }
}

void ResetEnemyLevelTracking()
{
    memset(s_enemy_native_level, 0, sizeof(s_enemy_native_level));
    memset(s_enemy_effective_level, 0, sizeof(s_enemy_effective_level));
    memset(s_enemy_slot_id, 0, sizeof(s_enemy_slot_id));
}

void ResetEncounterSpawnRuntime()
{
    ResetEnemyLevelTracking();
    RestoreRetailEncounterSpawnChances();
    s_reinforcements_queued_for_battle = false;
    s_queued_reinforcements_count = 0;
    s_battle_turns = 0;
    s_battle_is_boss = false;
    s_battle_is_scripted = false;
    ResetEnemyActionDirector();
}

int GetEncounterBattleTurns() noexcept
{
    return s_battle_turns;
}

void NoteEncounterTurnEnd() noexcept
{
    ++s_battle_turns;
}

void ResetEncounterBattleState() noexcept
{
    ResetEnemyLevelTracking();
    ApplyEncounterSpawnScaling();
    s_queued_reinforcements_count = 0;
    s_reinforcements_queued_for_battle = false;
    CaptureBattleDirectorMeta();
    ResetEnemyActionDirector();
}

sc::EnemyEncounterTier ClassifyEnemyTierForSlot(int enemy_slot) noexcept
{
    uint8_t enemy_type = 0U;
    if (enemy_slot >= 0 && enemy_slot < BATTLE_ENEMY_SLOT_COUNT)
    {
        enemy_type = g_BattleEnemyBattlers[enemy_slot].enemy_id.byte.type;
    }
    return bof3::ClassifyEnemyEncounterTier(static_cast<int>(g_Battle.encounter), enemy_type,
                                            g_Battle.boss_event_hook != nullptr);
}

sc::EnemyEncounterTier ClassifyCombatantTier(int battler_index) noexcept
{
    if (battler_index < BATTLE_PARTY_CHARACTERS_COUNT || battler_index >= COMBATANT_COUNT)
    {
        return sc::EnemyEncounterTier::Normal;
    }
    return ClassifyEnemyTierForSlot(battler_index - BATTLE_PARTY_CHARACTERS_COUNT);
}

static int EnemyNativeLevelBaseline(int slot, int native_level)
{
    if (native_level <= 0 || slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return native_level;
    }
    const uint8_t enemy_type = g_BattleEnemyBattlers[slot].enemy_id.byte.type;
    switch (enemy_type)
    {
    case ENEMY_ID_DODAI_1:
    case ENEMY_ID_DODAI_2:
    case ENEMY_ID_BEYD:
    case ENEMY_ID_BEYD_ALT:
        return -1;
    case (static_cast<int>(ENEMY_ID_DRAK) & kEnemyTypeByteMask):
        return std::max<int>(native_level, kDrakNativeLevelFloor);
    default:
        return native_level;
    }
}

int PartyAverageLevel()
{
    int count = g_Battle.party_count > 0 ? (int)g_Battle.party_count : (int)g_Game.party_size;
    if (count <= 0)
    {
        return 1;
    }
    count = std::min(count, BATTLE_PARTY_CHARACTERS_COUNT);
    std::array<int, BATTLE_PARTY_CHARACTERS_COUNT> levels{};
    std::size_t active_count = 0U;
    for (int i = 0; i < count; ++i)
    {
        if (g_Game.members[i].chr.character_id == 0xFFU)
        {
            continue;
        }
        const int level = static_cast<int>(g_Game.members[i].chr.level);
        levels[active_count++] = level > 0 ? level : 1;
    }
    if (active_count == 0U)
    {
        return 1;
    }
    return sc::EvalEffectivePartyLevel(std::span<const int>(levels.data(), active_count));
}

static void WriteEncounterSpawnChances(const std::array<uint8_t, ENCOUNTER_ENEMY_COUNT>& chances)
{
    for (size_t i = 0U; i < ENCOUNTER_ENEMY_COUNT; ++i)
    {
        s_EncounterSpawnChances[i] = chances[i];
    }
}

void RestoreRetailEncounterSpawnChances()
{
    WriteEncounterSpawnChances(sc::kRetailEncounterSpawnChances);
}

void ApplyEncounterSpawnScaling()
{
    WriteEncounterSpawnChances(sc::ComputeEncounterSpawnChances(
        s_options.monster_level_scaling, s_options.monster_level_offset,
        s_options.monster_level_target, PartyAverageLevel(), EffectiveWorldTier(),
        s_options.enemy_pack_scaling));
}

static constexpr int kSpawnHalfTileShift = 15;
static constexpr int kSpawnCoordShift = 16;
static constexpr int32_t kEnemyFormationBaseOffsetX = TO_COORD(5);
static constexpr uint8_t kScrollDirMask = 0x3U;
static constexpr uint8_t kLargePartyReach = 1U;
static constexpr uint8_t kLargeEnemyReachThreshold = 1U;
static constexpr uint8_t kLargeEnemyHeightThreshold = 44U;
static constexpr uint8_t kDefaultVisualHeightPx = 32U;
static constexpr uint8_t kPartyVisualHeightPx = 36U;
static constexpr int kMinVisualHeightPx = 24;
static constexpr int kMaxVisualHeightPx = 80;
static constexpr int kVisualBaseHalfWidthPx = 14;
static constexpr int kVisualHalfWidthPerReachPx = 10;
static constexpr int kVisualOverlapWidthPct = 85;
static constexpr int kVisualOverlapHeightPct = 38;
static constexpr int kVisualOverlapMinHeightPx = 16;
static constexpr int kVisualOverlapMaxHeightPx = 36;
static constexpr int64_t kIsoHalfTilePixels = 16;
static constexpr int64_t kSmallBreathingHalfTiles = 1;
static constexpr int64_t kLargeBreathingHalfTiles = 2;
static constexpr int32_t kOuterRingMinHalfTiles = 4;
static constexpr int32_t kOuterRingMaxHalfTiles = 5;
static constexpr int32_t kLargePackThreshold = 2;
static constexpr int kCompanionMinLevelBand = 6;
static constexpr size_t kMaxCandidateCount = 64U;
static constexpr size_t kMaxPlacementObstacles = ENCOUNTER_ENEMY_COUNT + BATTLE_ENEMY_SLOT_COUNT;
static constexpr int kByteMask = 0xFF;

static void RotateEncounterOffset(uint8_t scroll_dir, int32_t* x, int32_t* y) noexcept
{
    auto dir = static_cast<uint8_t>(scroll_dir & kScrollDirMask);
    while (dir != 0U)
    {
        const int32_t temp = *x;
        *x = *y;
        *y = -temp;
        dir = static_cast<uint8_t>((dir + 1U) & kScrollDirMask);
    }
}

static bool IsLargeEnemyVisual(uint8_t reach, uint8_t height) noexcept
{
    return reach >= kLargeEnemyReachThreshold || height >= kLargeEnemyHeightThreshold;
}

static int VisualHalfWidthPx(uint8_t reach) noexcept
{
    return kVisualBaseHalfWidthPx + (static_cast<int>(reach) * kVisualHalfWidthPerReachPx);
}

static int VisualHeightPx(uint8_t height) noexcept
{
    const int raw =
        height == 0U ? static_cast<int>(kDefaultVisualHeightPx) : static_cast<int>(height);
    return std::clamp(raw, kMinVisualHeightPx, kMaxVisualHeightPx);
}

static int64_t FootprintHalfExtent(uint8_t reach) noexcept
{
    const int64_t pad =
        reach >= kLargeEnemyReachThreshold ? kLargeBreathingHalfTiles : kSmallBreathingHalfTiles;
    return (static_cast<int64_t>(reach) + 1 + pad) << kSpawnHalfTileShift;
}

static bool FootprintsAreClear(int32_t ax, int32_t ay, uint8_t reach_a, int32_t bx, int32_t by,
                               uint8_t reach_b) noexcept
{
    const int64_t combined_limit = FootprintHalfExtent(reach_a) + FootprintHalfExtent(reach_b);
    const int64_t dx = static_cast<int64_t>(ax) - static_cast<int64_t>(bx);
    const int64_t dy = static_cast<int64_t>(ay) - static_cast<int64_t>(by);
    const int64_t abs_dx = dx < 0 ? -dx : dx;
    const int64_t abs_dy = dy < 0 ? -dy : dy;
    return abs_dx >= combined_limit || abs_dy >= combined_limit;
}

static bool VisualRectsClear(int64_t abs_sx_diff, int64_t abs_sy_diff, uint8_t reach_a,
                             uint8_t height_a, uint8_t reach_b, uint8_t height_b) noexcept
{
    const int64_t min_x =
        ((VisualHalfWidthPx(reach_a) + VisualHalfWidthPx(reach_b)) * kVisualOverlapWidthPct) /
        sc::kPercent;
    const int64_t raw_y =
        ((VisualHeightPx(height_a) + VisualHeightPx(height_b)) * kVisualOverlapHeightPct) /
        sc::kPercent;
    const int64_t min_y =
        std::clamp<int64_t>(raw_y, kVisualOverlapMinHeightPx, kVisualOverlapMaxHeightPx);
    return abs_sx_diff >= min_x || abs_sy_diff >= min_y;
}

static bool PairIsVisuallyClear(const ReinforcementPlacementInput& input, int32_t ax, int32_t ay,
                                uint8_t reach_a, uint8_t height_a, int32_t bx, int32_t by,
                                uint8_t reach_b, uint8_t height_b)
{
    if (input.callbacks.project_screen != nullptr)
    {
        int16_t sx_a = 0;
        int16_t sy_a = 0;
        int16_t sx_b = 0;
        int16_t sy_b = 0;
        if (input.callbacks.project_screen(input.callbacks.user, ax, ay, &sx_a, &sy_a) &&
            input.callbacks.project_screen(input.callbacks.user, bx, by, &sx_b, &sy_b))
        {
            const int64_t abs_sx =
                std::abs(static_cast<int64_t>(sx_a) - static_cast<int64_t>(sx_b));
            const int64_t abs_sy =
                std::abs(static_cast<int64_t>(sy_a) - static_cast<int64_t>(sy_b));
            return VisualRectsClear(abs_sx, abs_sy, reach_a, height_a, reach_b, height_b);
        }
    }
    int32_t dx = ax - bx;
    int32_t dy = ay - by;
    RotateEncounterOffset(input.scroll_dir, &dx, &dy);
    const int64_t iso_x = static_cast<int64_t>(dx) - static_cast<int64_t>(dy);
    const int64_t iso_y = (static_cast<int64_t>(dx) + static_cast<int64_t>(dy)) / 2;
    const int64_t iso_x_px = (std::abs(iso_x) * kIsoHalfTilePixels) >> kSpawnHalfTileShift;
    const int64_t iso_y_px = (std::abs(iso_y) * kIsoHalfTilePixels) >> kSpawnHalfTileShift;
    return VisualRectsClear(iso_x_px, iso_y_px, reach_a, height_a, reach_b, height_b);
}

static int16_t CoordTileInt(int32_t fixed) noexcept
{
    return static_cast<int16_t>(fixed >> kSpawnCoordShift);
}

static bool IsClearOfFootprintList(const ReinforcementPlacementInput& input,
                                   const ReinforcementFootprint* list, size_t count, int32_t cand_x,
                                   int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    for (size_t i = 0U; i < count; ++i)
    {
        const ReinforcementFootprint& item = list[i];
        if (!FootprintsAreClear(cand_x, cand_y, cand.reach, item.x, item.y, item.reach) ||
            !PairIsVisuallyClear(input, cand_x, cand_y, cand.reach, cand.height, item.x, item.y,
                                 item.reach, item.height))
        {
            return false;
        }
    }
    return true;
}

static bool IsClearOfPlaced(const ReinforcementPlacementInput& input,
                            const ReinforcementPlacementResult& placed, int32_t cand_x,
                            int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    for (int32_t i = 0; i < placed.placed_count; ++i)
    {
        const int32_t px = placed.positions[i].x;
        const int32_t py = placed.positions[i].y;
        if (!FootprintsAreClear(cand_x, cand_y, cand.reach, px, py, placed.reaches[i]) ||
            !PairIsVisuallyClear(input, cand_x, cand_y, cand.reach, cand.height, px, py,
                                 placed.reaches[i], placed.heights[i]))
        {
            return false;
        }
    }
    return true;
}

static bool IsReachableFromParty(const ReinforcementPlacementInput& input, int32_t cand_x,
                                 int32_t cand_y)
{
    if (input.callbacks.can_walk_between == nullptr || input.party_count == 0U)
    {
        return true;
    }
    const int16_t target_x = CoordTileInt(cand_x);
    const int16_t target_y = CoordTileInt(cand_y);
    for (size_t i = 0U; i < input.party_count; ++i)
    {
        const ReinforcementFootprint& member = input.party[i];
        if (input.callbacks.can_walk_between(input.callbacks.user, CoordTileInt(member.x),
                                             CoordTileInt(member.y), target_x, target_y))
        {
            return true;
        }
    }
    return false;
}

static bool CandidateFitsAt(const ReinforcementPlacementInput& input,
                            const ReinforcementPlacementResult& placed, int32_t cand_x,
                            int32_t cand_y, const ReinforcementEnemyCandidate& cand)
{
    if (input.callbacks.check_reach != nullptr &&
        !input.callbacks.check_reach(input.callbacks.user, cand_x, cand_y, cand.reach))
    {
        return false;
    }
    if (!IsClearOfFootprintList(input, input.obstacles, input.obstacle_count, cand_x, cand_y,
                                cand) ||
        !IsClearOfPlaced(input, placed, cand_x, cand_y, cand) ||
        !IsClearOfFootprintList(input, input.party, input.party_count, cand_x, cand_y, cand))
    {
        return false;
    }
    if (!IsReachableFromParty(input, cand_x, cand_y))
    {
        return false;
    }
    return input.callbacks.is_footprint_on_screen == nullptr ||
           input.callbacks.is_footprint_on_screen(input.callbacks.user, cand_x, cand_y, cand.reach,
                                                  cand.height);
}

static bool TryCandidateStep(const ReinforcementPlacementInput& input,
                             const ReinforcementPlacementResult& placed, int32_t anchor_x,
                             int32_t anchor_y, int32_t step_x, int32_t step_y,
                             const ReinforcementEnemyCandidate& cand, ReinforcementOffset* out_pos)
{
    const int32_t cand_x = anchor_x + (step_x << kSpawnHalfTileShift);
    const int32_t cand_y = anchor_y + (step_y << kSpawnHalfTileShift);
    if (!CandidateFitsAt(input, placed, cand_x, cand_y, cand))
    {
        return false;
    }
    out_pos->x = cand_x;
    out_pos->y = cand_y;
    return true;
}

static bool TryHorizontalRingEdge(const ReinforcementPlacementInput& input,
                                  const ReinforcementPlacementResult& placed, int32_t anchor_x,
                                  int32_t anchor_y, int32_t min_dx, int32_t max_dx, int32_t step_y,
                                  const ReinforcementEnemyCandidate& cand,
                                  ReinforcementOffset* out_pos)
{
    const int32_t dir = min_dx <= max_dx ? 1 : -1;
    for (int32_t dx = min_dx; dir > 0 ? dx <= max_dx : dx >= max_dx; dx += dir)
    {
        if (TryCandidateStep(input, placed, anchor_x, anchor_y, dx, step_y, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryVerticalRingEdge(const ReinforcementPlacementInput& input,
                                const ReinforcementPlacementResult& placed, int32_t anchor_x,
                                int32_t anchor_y, int32_t step_x, int32_t min_dy, int32_t max_dy,
                                const ReinforcementEnemyCandidate& cand,
                                ReinforcementOffset* out_pos)
{
    const int32_t dir = min_dy <= max_dy ? 1 : -1;
    for (int32_t dy = min_dy; dir > 0 ? dy <= max_dy : dy >= max_dy; dy += dir)
    {
        if (TryCandidateStep(input, placed, anchor_x, anchor_y, step_x, dy, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryOuterRing(const ReinforcementPlacementInput& input,
                         const ReinforcementPlacementResult& placed, int32_t anchor_x,
                         int32_t anchor_y, int32_t ring, const ReinforcementEnemyCandidate& cand,
                         ReinforcementOffset* out_pos)
{
    return TryHorizontalRingEdge(input, placed, anchor_x, anchor_y, -ring, ring, -ring, cand,
                                 out_pos) ||
           TryVerticalRingEdge(input, placed, anchor_x, anchor_y, ring, -ring + 1, ring, cand,
                               out_pos) ||
           TryHorizontalRingEdge(input, placed, anchor_x, anchor_y, ring - 1, -ring, ring, cand,
                                 out_pos) ||
           TryVerticalRingEdge(input, placed, anchor_x, anchor_y, -ring, ring - 1, -ring + 1, cand,
                               out_pos);
}

static ReinforcementOffset ComputeFormationAnchor(const ReinforcementPlacementInput& input,
                                                  int32_t slot) noexcept
{
    int32_t offset_x = input.enemy_offsets[slot].x + kEnemyFormationBaseOffsetX;
    int32_t offset_y = input.enemy_offsets[slot].y;
    RotateEncounterOffset(input.scroll_dir, &offset_x, &offset_y);
    return {input.origin_x + offset_x, input.origin_y + offset_y};
}

static bool TrySpiralAtAnchor(const ReinforcementPlacementInput& input,
                              const ReinforcementPlacementResult& placed,
                              const ReinforcementOffset& anchor,
                              const ReinforcementEnemyCandidate& cand, ReinforcementOffset* out_pos)
{
    for (size_t i = 0U; i < input.spawn_offset_count; ++i)
    {
        if (TryCandidateStep(input, placed, anchor.x, anchor.y, input.spawn_offsets[i].x,
                             input.spawn_offsets[i].y, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool TryPlaceCandidateInFormation(const ReinforcementPlacementInput& input,
                                         const ReinforcementPlacementResult& placed,
                                         int32_t base_slot, int32_t formation_total,
                                         int32_t assigned_slot,
                                         const ReinforcementEnemyCandidate& cand,
                                         ReinforcementOffset* out_pos)
{
    const ReinforcementOffset assigned = ComputeFormationAnchor(input, assigned_slot);
    if (TrySpiralAtAnchor(input, placed, assigned, cand, out_pos))
    {
        return true;
    }
    const int32_t row_end = base_slot + formation_total;
    for (int32_t alt = base_slot; alt < row_end; ++alt)
    {
        if (alt == assigned_slot || alt < 0 ||
            std::cmp_greater_equal(alt, input.enemy_offset_count))
        {
            continue;
        }
        if (TrySpiralAtAnchor(input, placed, ComputeFormationAnchor(input, alt), cand, out_pos))
        {
            return true;
        }
    }
    for (int32_t ring = kOuterRingMinHalfTiles; ring <= kOuterRingMaxHalfTiles; ++ring)
    {
        if (TryOuterRing(input, placed, assigned.x, assigned.y, ring, cand, out_pos))
        {
            return true;
        }
    }
    return false;
}

static bool IsStrictlySmallerCandidate(const ReinforcementEnemyCandidate& cand,
                                       const ReinforcementEnemyCandidate& tmpl) noexcept
{
    return cand.reach < tmpl.reach || (cand.reach == tmpl.reach && cand.height < tmpl.height);
}

static size_t CountPlacedLarge(const ReinforcementPlacementResult& placed) noexcept
{
    size_t count = 0U;
    for (int32_t i = 0; i < placed.placed_count; ++i)
    {
        if (IsLargeEnemyVisual(placed.reaches[i], placed.heights[i]))
        {
            ++count;
        }
    }
    return count;
}

static bool CandidateMatchesTemplate(const ReinforcementEnemyCandidate& cand,
                                     const ReinforcementEnemyCandidate& tmpl) noexcept
{
    return cand.enemy_type == tmpl.enemy_type && cand.reach == tmpl.reach &&
           cand.height == tmpl.height;
}

static bool CandidatePriorityLess(const ReinforcementEnemyCandidate& a,
                                  const ReinforcementEnemyCandidate& b,
                                  const ReinforcementEnemyCandidate& tmpl,
                                  bool prefer_smaller) noexcept
{
    const bool a_prio =
        prefer_smaller ? IsStrictlySmallerCandidate(a, tmpl) : CandidateMatchesTemplate(a, tmpl);
    const bool b_prio =
        prefer_smaller ? IsStrictlySmallerCandidate(b, tmpl) : CandidateMatchesTemplate(b, tmpl);
    if (a_prio != b_prio)
    {
        return a_prio;
    }
    if (a.reach != b.reach)
    {
        return a.reach < b.reach;
    }
    if (a.height != b.height)
    {
        return a.height < b.height;
    }
    return (a.enemy_type != tmpl.enemy_type) && (b.enemy_type == tmpl.enemy_type);
}

static size_t
BuildSlotCandidateOrder(const ReinforcementPlacementInput& input,
                        const ReinforcementPlacementResult& placed,
                        std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out) noexcept
{
    if (input.candidates == nullptr || input.candidate_count == 0U)
    {
        out[0] = {0U, input.spawn_reach, input.spawn_height};
        return 1U;
    }
    const size_t total = std::min(input.candidate_count, out.size());
    for (size_t i = 0U; i < total; ++i)
    {
        out[i] = input.candidates[i];
    }
    const ReinforcementEnemyCandidate tmpl = out[0];
    const size_t large_total =
        static_cast<size_t>(input.large_existing_count) + CountPlacedLarge(placed);
    const bool prefer_smaller =
        IsLargeEnemyVisual(tmpl.reach, tmpl.height) && large_total >= kLargePackThreshold;
    std::stable_sort(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(total),
                     [prefer_smaller, &tmpl](const ReinforcementEnemyCandidate& a,
                                             const ReinforcementEnemyCandidate& b) noexcept
                     { return CandidatePriorityLess(a, b, tmpl, prefer_smaller); });
    return total;
}

extern "C" ReinforcementPlacementResult
Rewards_PlanReinforcementSpawns(const ReinforcementPlacementInput* input)
{
    ReinforcementPlacementResult result{};
    if (input == nullptr || input->requested_count <= 0 || input->enemy_offsets == nullptr ||
        input->enemy_offset_count == 0U)
    {
        return result;
    }
    const int32_t existing =
        std::clamp<int32_t>(input->existing_enemy_count, 0, BATTLE_ENEMY_SLOT_COUNT);
    const int32_t to_place =
        std::min<int32_t>(input->requested_count, BATTLE_ENEMY_SLOT_COUNT - existing);
    if (to_place <= 0)
    {
        return result;
    }
    const int32_t formation_total =
        std::clamp<int32_t>(existing + to_place, 1, BATTLE_ENEMY_SLOT_COUNT);
    const int32_t base_slot = (formation_total * (formation_total - 1)) >> 1;
    std::array<ReinforcementEnemyCandidate, kMaxCandidateCount> ordered{};
    for (int32_t batch_idx = 0; batch_idx < to_place; ++batch_idx)
    {
        const int32_t slot = base_slot + existing + batch_idx;
        if (slot < 0 || std::cmp_greater_equal(slot, input->enemy_offset_count))
        {
            break;
        }
        const size_t cand_count = BuildSlotCandidateOrder(*input, result, ordered);
        for (size_t ci = 0U; ci < cand_count; ++ci)
        {
            ReinforcementOffset chosen{};
            if (TryPlaceCandidateInFormation(*input, result, base_slot, formation_total, slot,
                                             ordered[ci], &chosen))
            {
                const int32_t out_idx = result.placed_count;
                result.positions[out_idx] = chosen;
                result.enemy_types[out_idx] = ordered[ci].enemy_type;
                result.reaches[out_idx] = ordered[ci].reach;
                result.heights[out_idx] = ordered[ci].height;
                ++result.placed_count;
                break;
            }
        }
    }
    return result;
}

static bool HasValidAreaMap() noexcept
{
    return g_AreaMap.cell_codes != nullptr && g_AreaMapBundle.width > 0 &&
           g_AreaMapBundle.height > 0;
}

static bool RetailCheckReach(void* /*user*/, int32_t x, int32_t y, uint8_t reach)
{
    if (!HasValidAreaMap())
    {
        return false;
    }
    return (Area_CheckReach(x, y, static_cast<s32>(reach)) & kByteMask) != 0;
}

static bool RetailCanWalkBetween(void* /*user*/, int16_t from_x, int16_t from_y, int16_t to_x,
                                 int16_t to_y)
{
    if (!HasValidAreaMap())
    {
        return false;
    }
    return (Area_CanWalkBetween(from_x, from_y, to_x, to_y) & kByteMask) != 0;
}

static bool RetailIsFootprintOnScreen(void* /*user*/, int32_t x, int32_t y, uint8_t reach,
                                      uint8_t height)
{
    if (!HasValidAreaMap())
    {
        return false;
    }
    return Area_IsFootprintOnScreen(x, y, static_cast<s32>(reach), static_cast<s32>(height));
}

static bool RetailProjectScreen(void* /*user*/, int32_t x, int32_t y, int16_t* out_sx,
                                int16_t* out_sy)
{
    if (out_sx == nullptr || out_sy == nullptr || !HasValidAreaMap())
    {
        return false;
    }
    const s32 view_height = static_cast<s32>(Area_HeightSample(x, y)) << kSpawnCoordShift;
    std::array<u16, 2> projected{};
    Area_ProjectPosition(projected.data(), x, y, view_height);
    *out_sx = static_cast<int16_t>(projected[0]);
    *out_sy = static_cast<int16_t>(projected[1]);
    return true;
}

static int CountInitialEncounterEnemies() noexcept
{
    int count = 0;
    for (const EncounterEnemy& entry : g_EncounterEnemies)
    {
        if (entry.active != 0U)
        {
            ++count;
        }
    }
    return count;
}

static void AppendObstacleFootprint(int32_t x, int32_t y, uint8_t reach, uint8_t height,
                                    std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                                    size_t& count, uint8_t& large) noexcept
{
    if (count >= out.size())
    {
        return;
    }
    out[count++] = {x, y, reach, height};
    if (IsLargeEnemyVisual(reach, height))
    {
        ++large;
    }
}

static void
CollectEncounterEnemyObstacles(const Enemy* enemy_records,
                               std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                               size_t& count, uint8_t& large) noexcept
{
    for (const EncounterEnemy& entry : g_EncounterEnemies)
    {
        if (entry.active != 0U && entry.id != GAME_NONE && entry.id < ENCOUNTER_ENEMY_COUNT)
        {
            AppendObstacleFootprint(entry.pos.x, entry.pos.y, enemy_records[entry.id].reach,
                                    enemy_records[entry.id].height, out, count, large);
        }
    }
}

static void
CollectBattleBattlerObstacles(int slot, const Enemy* enemy_records,
                              std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                              size_t& count, uint8_t& large) noexcept
{
    for (int i = 0; i < BATTLE_ENEMY_SLOT_COUNT; ++i)
    {
        const EnemyBattler& battler = g_BattleEnemyBattlers[i];
        const bool initialized = (battler.header.flags & ACTOR_FLAG_IN_USE) != 0U || i == slot;
        if (initialized && battler.type != GAME_NONE && battler.type < ENCOUNTER_ENEMY_COUNT)
        {
            AppendObstacleFootprint(battler.pos.x.fixed, battler.pos.y.fixed,
                                    enemy_records[battler.type].reach,
                                    enemy_records[battler.type].height, out, count, large);
        }
    }
}

static size_t
CollectPlacementObstacles(int slot, const Enemy* enemy_records,
                          std::array<ReinforcementFootprint, kMaxPlacementObstacles>& out,
                          uint8_t* out_large_count) noexcept
{
    size_t count = 0U;
    uint8_t large = 0U;
    CollectEncounterEnemyObstacles(enemy_records, out, count, large);
    CollectBattleBattlerObstacles(slot, enemy_records, out, count, large);
    if (out_large_count != nullptr)
    {
        *out_large_count = large;
    }
    return count;
}

static size_t
CollectPlacementParty(std::array<ReinforcementFootprint, AREA_FORMATION_PARTY_COUNT>& out) noexcept
{
    size_t count = 0U;
    const int raw_party_count =
        std::clamp<int>(g_Battle.party_count, 0, AREA_FORMATION_PARTY_COUNT);
    for (int i = 0; i < raw_party_count; ++i)
    {
        const uint8_t char_id = g_SaveData.party.order[PARTY_ORDER_BATTLE][i];
        const uint8_t reach =
            (char_id == CHAR_ID_GARR || char_id == CHAR_ID_PECO) ? kLargePartyReach : 0U;
        out[count++] = {g_AreaEncounterPlacement.party[i].x.fixed,
                        g_AreaEncounterPlacement.party[i].y.fixed, reach, kPartyVisualHeightPx};
    }
    return count;
}

static void CopyEncounterPlacementOffsets(
    std::array<ReinforcementOffset, ENCOUNTER_ENEMY_OFFSET_COUNT>& enemy_offsets,
    std::array<ReinforcementStep, ENTITY_SPAWN_SEARCH_COUNT>& spawn_offsets) noexcept
{
    for (size_t i = 0U; i < enemy_offsets.size(); ++i)
    {
        enemy_offsets[i] = {s_EncounterEnemyOffsets[i].x, s_EncounterEnemyOffsets[i].y};
    }
    const Step2* const raw_spawn_offsets = s_EncounterSpawnOffsets;
    for (size_t i = 0U; i < spawn_offsets.size(); ++i)
    {
        spawn_offsets[i] = {raw_spawn_offsets[i].x, raw_spawn_offsets[i].y};
    }
}

static bool
CandidateListContains(const std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& list,
                      size_t count, uint16_t enemy_type) noexcept
{
    for (size_t k = 0U; k < count; ++k)
    {
        if (list[k].enemy_type == enemy_type)
        {
            return true;
        }
    }
    return false;
}

static void TryAppendAreaCandidate(uint8_t eid, uint16_t tmpl_type, int tmpl_lvl, int max_lvl_diff,
                                   const Enemy* enemy_records,
                                   std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out,
                                   size_t& count) noexcept
{
    if (eid == GAME_NONE || eid >= ENCOUNTER_ENEMY_COUNT || eid == tmpl_type ||
        count >= out.size() || CandidateListContains(out, count, eid))
    {
        return;
    }
    const Enemy& rec = enemy_records[eid];
    if (rec.hp <= 0 || rec.level <= 0)
    {
        return;
    }
    const bool is_normal = bof3::ClassifyEnemyEncounterTier(static_cast<int>(g_Battle.encounter),
                                                            rec.enemy_id.byte.type, false) ==
                           sc::EnemyEncounterTier::Normal;
    const bool level_ok = std::abs(static_cast<int>(rec.level) - tmpl_lvl) <= max_lvl_diff;
    if (is_normal && level_ok)
    {
        out[count++] = {eid, rec.reach, rec.height};
    }
}

static size_t
CollectAreaCandidates(uint16_t tmpl_type, const Enemy* enemy_records,
                      std::array<ReinforcementEnemyCandidate, kMaxCandidateCount>& out) noexcept
{
    if (enemy_records == nullptr || tmpl_type >= ENCOUNTER_ENEMY_COUNT)
    {
        return 0U;
    }
    const Enemy& tmpl_rec = enemy_records[tmpl_type];
    out[0] = {tmpl_type, tmpl_rec.reach, tmpl_rec.height};
    size_t count = 1U;
    const int tmpl_lvl = static_cast<int>(tmpl_rec.level);
    const int max_lvl_diff = std::max(kCompanionMinLevelBand, tmpl_lvl / 2);
    const EncounterFormation* const formations = ENCOUNTER_FORMATIONS;
    if (formations == nullptr)
    {
        return count;
    }
    const uint32_t formation_count = HOOK_TABLE_COUNT(formations, 8U);
    for (uint32_t fi = 0U; fi < formation_count; ++fi)
    {
        if (formations[fi].weight == 0U)
        {
            continue;
        }
        for (const uint8_t eid : formations[fi].enemies)
        {
            TryAppendAreaCandidate(eid, tmpl_type, tmpl_lvl, max_lvl_diff, enemy_records, out,
                                   count);
        }
    }
    return count;
}

static ReinforcementPlacementCallbacks RetailPlacementCallbacks() noexcept
{
    return {
        .user = nullptr,
        .check_reach = &RetailCheckReach,
        .can_walk_between = &RetailCanWalkBetween,
        .is_footprint_on_screen = &RetailIsFootprintOnScreen,
        .project_screen = &RetailProjectScreen,
    };
}

static void QueueReinforcementSpawnsForSlot(int slot, int occupied, int to_queue)
{
    if (!HasValidAreaMap())
    {
        return;
    }
    const EnemyBattler& tmpl = g_BattleEnemyBattlers[slot];
    if (tmpl.type == GAME_NONE || tmpl.type >= ENCOUNTER_ENEMY_COUNT)
    {
        return;
    }
    const Enemy* const enemy_records = ENCOUNTER_ENEMIES;
    if (enemy_records == nullptr)
    {
        return;
    }
    std::array<ReinforcementFootprint, kMaxPlacementObstacles> obstacles{};
    uint8_t large_existing = 0U;
    const size_t obstacle_count =
        CollectPlacementObstacles(slot, enemy_records, obstacles, &large_existing);
    std::array<ReinforcementFootprint, AREA_FORMATION_PARTY_COUNT> party{};
    const size_t party_count = CollectPlacementParty(party);
    std::array<ReinforcementOffset, ENCOUNTER_ENEMY_OFFSET_COUNT> enemy_offsets{};
    std::array<ReinforcementStep, ENTITY_SPAWN_SEARCH_COUNT> spawn_offsets{};
    CopyEncounterPlacementOffsets(enemy_offsets, spawn_offsets);
    std::array<ReinforcementEnemyCandidate, kMaxCandidateCount> candidates{};
    const size_t candidate_count = CollectAreaCandidates(tmpl.type, enemy_records, candidates);
    const ReinforcementPlacementInput input = {
        .origin_x = g_AreaEncounterPlacement.origin.x.fixed,
        .origin_y = g_AreaEncounterPlacement.origin.y.fixed,
        .scroll_dir = g_Battle.scroll_dir,
        .existing_enemy_count = occupied,
        .requested_count = to_queue,
        .spawn_reach = enemy_records[tmpl.type].reach,
        .spawn_height = enemy_records[tmpl.type].height,
        .obstacles = obstacles.data(),
        .obstacle_count = obstacle_count,
        .party = party.data(),
        .party_count = party_count,
        .enemy_offsets = enemy_offsets.data(),
        .enemy_offset_count = enemy_offsets.size(),
        .spawn_offsets = spawn_offsets.data(),
        .spawn_offset_count = spawn_offsets.size(),
        .callbacks = RetailPlacementCallbacks(),
        .candidates = candidates.data(),
        .candidate_count = candidate_count,
        .large_existing_count = large_existing,
    };
    const ReinforcementPlacementResult placed = Rewards_PlanReinforcementSpawns(&input);
    const int32_t count =
        std::clamp<int32_t>(placed.placed_count, 0, static_cast<int32_t>(BATTLE_ENEMY_SLOT_COUNT));
    s_queued_reinforcements_count = count;
    for (int32_t i = 0; i < count; ++i)
    {
        if (placed.enemy_types[i] >= ENCOUNTER_ENEMY_COUNT)
        {
            continue;
        }
        s_queue_enemy_spawn_fn(placed.enemy_types[i], placed.positions[i].x, placed.positions[i].y);
    }
}

static void MaybeQueueScalingReinforcements(int slot)
{
    if (s_reinforcements_queued_for_battle || s_queue_enemy_spawn_fn == nullptr ||
        s_options.enemy_pack_scaling <= sc::kEnemyPackOff)
    {
        return;
    }
    if (g_Battle.encounter != BATTLE_ENC_RANDOM ||
        ClassifyEnemyTierForSlot(slot) != sc::EnemyEncounterTier::Normal)
    {
        s_reinforcements_queued_for_battle = true;
        return;
    }
    if (slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT || EnemyNativeLevelBaseline(slot, 1) <= 0)
    {
        return;
    }
    s_reinforcements_queued_for_battle = true;
    constexpr unsigned kPackSeedAreaShift = 40U;
    constexpr unsigned kPackSeedStepShift = 24U;
    constexpr unsigned kPackSeedFrameShift = 8U;
    constexpr unsigned kPackSeedSlotShift = 56U;
    const uint64_t battle_seed =
        (static_cast<uint64_t>(g_GameAreaId) << kPackSeedAreaShift) ^
        (static_cast<uint64_t>(g_EncounterSteps) << kPackSeedStepShift) ^
        (static_cast<uint64_t>(g_FrameCount) << kPackSeedFrameShift) ^
        (static_cast<uint64_t>(static_cast<uint32_t>(slot)) << kPackSeedSlotShift) ^
        static_cast<uint64_t>(g_Battle.enemy_count) ^ (++s_pack_roll_seq);
    const int extra = sc::RollDynamicReinforcementCount(
        s_options.monster_level_scaling, s_options.monster_level_offset,
        s_options.monster_level_target, PartyAverageLevel(), EffectiveWorldTier(),
        s_options.enemy_pack_scaling, battle_seed);
    if (extra <= 0)
    {
        return;
    }
    const int occupied =
        std::max({CountInitialEncounterEnemies(), static_cast<int>(g_Battle.enemy_count), 1});
    const int to_queue = std::min(extra, BATTLE_ENEMY_SLOT_COUNT - occupied);
    if (to_queue > 0)
    {
        QueueReinforcementSpawnsForSlot(slot, occupied, to_queue);
    }
}

static void RefreshBattleDifficultyPct(int level_delta) noexcept
{
    const int next_pct = static_cast<int>(
        sc::EvalEncounterDifficultyPct(level_delta, s_queued_reinforcements_count));
    s_battle_difficulty_pct = std::max(s_battle_difficulty_pct, next_pct);
}

static int EffectiveEnemyLevel(int base_level)
{
    if (base_level <= 0)
    {
        return base_level;
    }
    if (s_options.difficulty_scaling_mode == sc::kDifficultyModeDragonTrial ||
        s_options.dragon_trial_director > sc::kDirectorOff)
    {
        return sc::EvalDragonTrialTargetLevel(base_level, PartyAverageLevel(),
                                              EffectiveWorldTier());
    }
    if (s_options.monster_level_scaling <= sc::kAreaScalingOff)
    {
        return base_level;
    }
    int target;
    if (s_options.monster_level_scaling == sc::kAreaScalingCustom)
    {
        target = s_options.monster_level_target > 0
                     ? s_options.monster_level_target
                     : PartyAverageLevel() + s_options.monster_level_offset;
    }
    else
    {
        target = PartyAverageLevel() + sc::AreaPresetOffset(s_options.monster_level_scaling);
    }
    return std::clamp<int>(target, 1, sc::kEnemyLevelCap);
}

static void SetEnemyLevelTracking(int slot, int native_level, int effective_level) noexcept
{
    if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
    {
        s_enemy_native_level[slot] = native_level;
        s_enemy_effective_level[slot] = effective_level;
        s_enemy_slot_id[slot] = native_level > 0 ? g_BattleEnemyBattlers[slot].enemy_id.value : 0U;
    }
}

static sc::EnemyFamily EnemyFamilyForSlot(int slot) noexcept
{
    if (slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return sc::EnemyFamily::None;
    }
    const uint8_t flags = g_BattleEnemyBattlers[slot].type;
    if ((flags & static_cast<uint8_t>(sc::EnemyFamily::Dragon)) != 0U)
    {
        return sc::EnemyFamily::Dragon;
    }
    if ((flags & static_cast<uint8_t>(sc::EnemyFamily::Demon)) != 0U)
    {
        return sc::EnemyFamily::Demon;
    }
    return sc::EnemyFamily::None;
}

static sc::EnemyScalingOverride EnemyOverrideForSlot(int slot) noexcept
{
    const int enemy_type = (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
                               ? static_cast<int>(g_BattleEnemyBattlers[slot].enemy_id.byte.type)
                               : -1;
    const int encounter_id = static_cast<int>(g_Battle.encounter);
    return runtime::ResolveHostEnemyScalingOverride(enemy_type, encounter_id,
                                                    EnemyFamilyForSlot(slot));
}

int64_t HandleEnemyLevelHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0)
    {
        return value;
    }
    const int native_level = (int)value;
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    if (base_level < 0)
    {
        SetEnemyLevelTracking(slot, 0, 0);
        return value;
    }
    const sc::EnemyEncounterTier level_tier = ClassifyEnemyTierForSlot(slot);
    if (level_tier == sc::EnemyEncounterTier::ScriptedEvent ||
        (sc::IsBossEncounterTier(level_tier) &&
         s_options.boss_scaling_mode == sc::kBossScalingNative))
    {
        SetEnemyLevelTracking(slot, 0, 0);
        return value;
    }
    int effective = EffectiveEnemyLevel(base_level);
    const sc::EnemyScalingOverride ovr = EnemyOverrideForSlot(slot);
    if (ovr.active && ovr.level_offset != 0)
    {
        effective = std::clamp<int>(effective + ovr.level_offset, 1, sc::kEnemyLevelCap);
    }
    SetEnemyLevelTracking(slot, base_level, effective);
    return effective == base_level ? native_level : effective;
}

static bool IsEnemyStatAtSentinel(int stat, int64_t value) noexcept
{
    return (stat == STAT_HP && value >= sc::kEnemyHpSentinel) ||
           (stat == STAT_AP && value >= sc::kEnemyApSentinel);
}

static std::optional<sc::EnemyStatKind> ToEnemyStatKind(int stat) noexcept
{
    switch (stat)
    {
    case STAT_HP:
        return sc::EnemyStatKind::Hp;
    case STAT_AP:
        return sc::EnemyStatKind::Ap;
    case STAT_POWER:
        return sc::EnemyStatKind::Power;
    case STAT_DEFENSE:
        return sc::EnemyStatKind::Defense;
    case STAT_AGILITY:
        return sc::EnemyStatKind::Agility;
    case STAT_INTELLIGENCE:
        return sc::EnemyStatKind::Intelligence;
    default:
        return std::nullopt;
    }
}

int64_t HandleEnemyStatHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    const int stat = va_arg(context, int);
    const int level = va_arg(context, int);
    const int native_level = va_arg(context, int);
    (void)va_arg(context, int);
    if (value <= 0 || native_level <= 0)
    {
        return value;
    }
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    const std::optional<sc::EnemyStatKind> kind = ToEnemyStatKind(stat);
    if (base_level <= 0 || !kind.has_value())
    {
        return value;
    }
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    if (tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        return value;
    }
    const sc::EnemyScalingOverride ovr = EnemyOverrideForSlot(slot);
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildEnemyStatPlan({
        .value = value,
        .kind = *kind,
        .base_level = base_level,
        .effective_level = level,
        .world_tier = EffectiveWorldTier(),
        .curve = ActiveScaleCurve(),
        .at_sentinel = IsEnemyStatAtSentinel(stat, value),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
        .enemy_type = (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
                          ? static_cast<int>(g_BattleEnemyBattlers[slot].enemy_id.byte.type)
                          : -1,
        .encounter_id = static_cast<int>(g_Battle.encounter),
        .family = EnemyFamilyForSlot(slot),
        .config = &runtime::HostScalingConfig(),
        .enemy_override = ovr,
    }));
}

int64_t HandleEnemyExpHook(int64_t value, va_list context)
{
    const int slot = va_arg(context, int);
    (void)va_arg(context, int);
    const int native_level = va_arg(context, int);
    (void)va_arg(context, int);
    const sc::EnemyScalingOverride ovr = EnemyOverrideForSlot(slot);
    if (value <= 0 || native_level <= 0 ||
        (!ovr.active && s_options.difficulty_scaling_mode == sc::kDifficultyModeOff &&
         s_options.monster_level_scaling <= sc::kAreaScalingOff &&
         EffectiveWorldTier() == sc::kWorldTierNeutral))
    {
        return value;
    }
    const int base_level = EnemyNativeLevelBaseline(slot, native_level);
    if (base_level <= 0)
    {
        return value;
    }
    const sc::EnemyEncounterTier level_tier = ClassifyEnemyTierForSlot(slot);
    if (level_tier == sc::EnemyEncounterTier::ScriptedEvent)
    {
        if (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
        {
            s_enemy_native_level[slot] = 0;
            s_enemy_effective_level[slot] = 0;
        }
        return value;
    }
    const int effective = EffectiveEnemyLevel(base_level);
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    return sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildRewardPlan({
        .kind = sc::RewardKind::EnemyExp,
        .value = value,
        .factor = sc::kPercent,
        .base_level = base_level,
        .effective_level = effective,
        .world_tier = EffectiveWorldTier(),
        .curve = ActiveScaleCurve(),
        .extra_edge_pct = ExtraPlayerEdgePct(),
        .is_boss = sc::IsBossEncounterTier(tier),
        .tier = tier,
        .boss_scaling_mode = s_options.boss_scaling_mode,
        .party_avg_level = PartyAverageLevel(),
        .max_level = s_options.max_level,
        .enemy_type = (slot >= 0 && slot < BATTLE_ENEMY_SLOT_COUNT)
                          ? static_cast<int>(g_BattleEnemyBattlers[slot].enemy_id.byte.type)
                          : -1,
        .encounter_id = static_cast<int>(g_Battle.encounter),
        .family = EnemyFamilyForSlot(slot),
        .config = &runtime::HostScalingConfig(),
        .enemy_override = ovr,
    }));
}

std::optional<ScaledEnemyLevel> QueryScaledEnemy(int battler_index) noexcept
{
    if ((s_options.difficulty_scaling_mode == sc::kDifficultyModeOff &&
         s_options.monster_level_scaling <= sc::kAreaScalingOff &&
         EffectiveWorldTier() <= sc::kWorldTierNeutral &&
         ActiveScaleCurve() == sc::ScaleCurve::Off) ||
        battler_index < BATTLE_PARTY_CHARACTERS_COUNT || battler_index >= COMBATANT_COUNT)
    {
        return std::nullopt;
    }
    const int slot = battler_index - BATTLE_PARTY_CHARACTERS_COUNT;
    const int base_level = s_enemy_native_level[slot];
    const int effective_level = s_enemy_effective_level[slot];
    if (base_level <= 0 || effective_level <= 0)
    {
        return std::nullopt;
    }
    return ScaledEnemyLevel{
        .slot = slot,
        .base_level = base_level,
        .effective_level = effective_level,
    };
}

extern "C" int Rewards_GetEffectiveWorldTier(void)
{
    return EffectiveWorldTier();
}

extern "C" int Rewards_GetBaselineWorldTier(void)
{
    return s_director_state.baseline_tier;
}

extern "C" int Rewards_GetDirectorPhase(void)
{
    return static_cast<int>(s_director_state.phase);
}

extern "C" int Rewards_GetDirectorStompStreak(void)
{
    return s_director_state.stomp_streak;
}

extern "C" int Rewards_GetDirectorStruggleStreak(void)
{
    return s_director_state.struggle_streak;
}

extern "C" int Rewards_GetDirectorCooldown(void)
{
    return s_director_state.cooldown_battles;
}

void CaptureBattleDirectorMeta() noexcept
{
    s_battle_turns = 0;
    s_battle_is_boss = false;
    s_battle_is_scripted = false;
    const bool has_boss_hook = g_Battle.boss_event_hook != nullptr;
    const int encounter = static_cast<int>(g_Battle.encounter);
    for (const auto& enemy : g_BattleEnemyBattlers)
    {
        if (enemy.type == GAME_NONE)
        {
            continue;
        }
        const auto tier =
            bof3::ClassifyEnemyEncounterTier(encounter, enemy.enemy_id.byte.type, has_boss_hook);
        if (tier == sc::EnemyEncounterTier::ScriptedEvent)
        {
            s_battle_is_scripted = true;
        }
        else if (sc::IsBossEncounterTier(tier))
        {
            s_battle_is_boss = true;
        }
    }
}

sc::DirectorBattleSample BuildDirectorSample(int result) noexcept
{
    constexpr int kBattleDefeat = 2;
    int alive_or_total = 0;
    int ko_count = 0;
    int hp_pct_sum = 0;
    int ap_pct_sum = 0;
    int ap_count = 0;
    for (unsigned i = 0; i < g_Battle.party_count && i < BATTLE_PARTY_CHARACTERS_COUNT; ++i)
    {
        const auto& chr = g_Game.members[i].chr;
        if (chr.stats.max_hp <= 0)
        {
            continue;
        }
        ++alive_or_total;
        const bool dragon_pending_revert =
            (g_Game.members[i].u.turn.action_flags.value & BATTLER_ACTION_DRAGON_FORM) != 0U;
        if (!dragon_pending_revert && (chr.hp <= 0 || (chr.status & STATUS_KO) != 0))
        {
            ++ko_count;
            continue;
        }
        hp_pct_sum += std::clamp(
            static_cast<int>((static_cast<int64_t>(chr.hp) * sc::kPercent) / chr.stats.max_hp), 0,
            sc::kPercent);
        if (chr.stats.max_ap > 0)
        {
            ++ap_count;
            ap_pct_sum += std::clamp(
                static_cast<int>((static_cast<int64_t>(chr.ap) * sc::kPercent) / chr.stats.max_ap),
                0, sc::kPercent);
        }
    }
    const int avg_hp_pct = alive_or_total > 0 ? (hp_pct_sum / alive_or_total) : sc::kPercent;
    const int avg_ap_pct = ap_count > 0 ? (ap_pct_sum / ap_count) : sc::kPercent;
    return sc::DirectorBattleSample{
        .turns = std::max(s_battle_turns, 1),
        .avg_party_hp_pct = avg_hp_pct,
        .avg_party_ap_pct = avg_ap_pct,
        .ko_count = ko_count,
        .party_wiped =
            result == kBattleDefeat || (alive_or_total > 0 && ko_count >= alive_or_total),
        .escaped_struggle = result == kBattleEndToArea,
        .is_boss = s_battle_is_boss,
        .is_scripted = s_battle_is_scripted,
    };
}

void HandleEnemySpawnEvent(va_list context)
{
    const int slot = va_arg(context, int);
    if (slot < 0 || slot >= BATTLE_ENEMY_SLOT_COUNT)
    {
        return;
    }
    const sc::EnemyScalingOverride ovr = EnemyOverrideForSlot(slot);
    if (!ovr.active && s_options.difficulty_scaling_mode == sc::kDifficultyModeOff &&
        s_options.monster_level_scaling <= sc::kAreaScalingOff &&
        EffectiveWorldTier() == sc::kWorldTierNeutral &&
        s_options.enemy_pack_scaling <= sc::kEnemyPackOff)
    {
        return;
    }
    MaybeQueueScalingReinforcements(slot);
    const int base_level = s_enemy_native_level[slot];
    const int effective = s_enemy_effective_level[slot];
    RefreshBattleDifficultyPct(effective - base_level);
    const uint16_t zenny = g_BattleEnemyBattlers[slot].zenny;
    if (zenny == 0U || (!ovr.active && (base_level <= 0 || effective == base_level) &&
                        EffectiveWorldTier() == sc::kWorldTierNeutral))
    {
        return;
    }
    const sc::EnemyEncounterTier tier = ClassifyEnemyTierForSlot(slot);
    g_BattleEnemyBattlers[slot].zenny =
        static_cast<uint16_t>(sc::ScalingSystem::ResolveOnce(sc::ScalingSystem::BuildRewardPlan({
            .kind = sc::RewardKind::EnemyZenny,
            .value = zenny,
            .base_level = base_level,
            .effective_level = effective,
            .world_tier = EffectiveWorldTier(),
            .curve = ActiveScaleCurve(),
            .extra_edge_pct = ExtraPlayerEdgePct(),
            .is_boss = sc::IsBossEncounterTier(tier),
            .tier = tier,
            .boss_scaling_mode = s_options.boss_scaling_mode,
            .party_avg_level = PartyAverageLevel(),
            .max_level = s_options.max_level,
            .enemy_type = static_cast<int>(g_BattleEnemyBattlers[slot].enemy_id.byte.type),
            .encounter_id = static_cast<int>(g_Battle.encounter),
            .family = EnemyFamilyForSlot(slot),
            .config = &runtime::HostScalingConfig(),
            .enemy_override = ovr,
        })));
}

void ResetEncounterBattleEndState() noexcept
{
    ResetEnemyLevelTracking();
    s_reinforcements_queued_for_battle = false;
    s_queued_reinforcements_count = 0;
    ResetEnemyActionDirector();
}

} // namespace bof3
