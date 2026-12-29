#pragma once

#include <array>
#include <cstdarg>
#include <cstdint>

namespace bof3
{

inline constexpr int kRetailEnemyCap = 3;
inline constexpr int kMaxEnemySlots = 8;
inline constexpr int kMaxPartySlots = 3;
inline constexpr int kMaxEnemySkills = 8;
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

enum class EnemyTicketMode : uint8_t
{
    Off = 0,
    Auto = 1,
    Tactical = 2,
    Aggressive = 3,
    Custom = 4,
};

enum class EnemySkillCategory : uint8_t
{
    Unknown = 0,
    OffensiveSingle,
    OffensiveAoE,
    Heal,
    Buff,
    Debuff,
};

enum class EnemyTicketRole : uint8_t
{
    Bypass = 0,
    Attack,
    Support,
    Defend,
    Examine,
};

enum class EnemyActionKind : uint8_t
{
    Bypass = 0,
    Attack,
    Defend,
    Ability,
    Examine,
};

struct EnemyTicketConfig
{
    EnemyTicketMode mode = EnemyTicketMode::Auto;
    int max_attackers = kEnemyTicketAttackersDefault;
    int max_aoe = kEnemyTicketAoeDefault;
    int max_support = kEnemyTicketSupportDefault;
    int max_defend = kEnemyTicketDefendDefault;
    bool anti_dogpile = true;
    bool allow_examine = true;
};

struct EnemyTicketBudget
{
    int max_attackers = 0;
    int max_aoe = 0;
    int max_support = 0;
    int max_defend = 0;
};

struct EnemySkillInfo
{
    uint8_t id = 0;
    uint8_t ap_cost = 0;
    EnemySkillCategory category = EnemySkillCategory::Unknown;
    bool usable = false;
};

struct EnemySnapshot
{
    bool active = false;
    bool alive = false;
    bool confused = false;
    bool charging = false;
    bool can_defend = true;
    bool can_ability = true;
    uint8_t choice_ai = 0;
    uint16_t hp = 0;
    uint16_t max_hp = 0;
    uint16_t ap = 0;
    std::array<EnemySkillInfo, kMaxEnemySkills> skills{};
};

struct PartySnapshot
{
    bool active = false;
    bool alive = false;
    uint16_t hp = 0;
    uint16_t max_hp = 0;
};

struct RoundPlanContext
{
    bool is_vanilla = false;
    bool is_scripted = false;
    bool is_boss = false;
    int round_number = 0;
    std::array<EnemySnapshot, kMaxEnemySlots> enemies{};
    std::array<PartySnapshot, kMaxPartySlots> party{};
};

struct EnemyActionIntent
{
    EnemyActionKind kind = EnemyActionKind::Bypass;
    EnemyTicketRole role = EnemyTicketRole::Bypass;
    uint8_t skill_id = 0;
    bool is_aoe = false;
    bool is_support = false;
    bool is_offensive_single = false;
    bool set_defending_flag = false;
};

// Pure helper for classifying an enemy ability from GAME.EMI fields + g_AbilityTraits mask.
[[nodiscard]] EnemySkillCategory ClassifyEnemySkill(uint8_t targeting_flags, uint8_t type,
                                                    uint8_t power, uint16_t trait_mask) noexcept;

// Pure deterministic action-ticket director for oversized enemy packs.
// Holds zero PS1 global references so it can be unit-tested headless.
class EnemyActionDirector
{
public:
    void Reset() noexcept;
    void Configure(const EnemyTicketConfig& config) noexcept;

    [[nodiscard]] const EnemyTicketConfig& Config() const noexcept { return config_; }

    [[nodiscard]] static EnemyTicketBudget ResolveBudget(const EnemyTicketConfig& config,
                                                         int living_enemies) noexcept;

    // Plans action tickets once per round_number. Returns true when ticket planning is active for
    // the current round, or false when bypassed (Off, vanilla, scripted, boss, or <= 3 living).
    [[nodiscard]] bool PlanRoundIfNeeded(const RoundPlanContext& ctx) noexcept;

    [[nodiscard]] EnemyActionIntent GetIntent(int enemy_slot) const noexcept;

    // Spreads duplicate single-target offensive hits across living party members when
    // anti_dogpile is enabled. Preserves AoE, self, ally, and invalid targets untouched.
    [[nodiscard]] uint8_t
    ResolveTarget(int enemy_slot, uint8_t retail_target, bool is_single_offensive,
                  const std::array<PartySnapshot, kMaxPartySlots>& party) noexcept;

    [[nodiscard]] int PlannedAttackers() const noexcept;
    [[nodiscard]] int PlannedAoe() const noexcept;
    [[nodiscard]] int PlannedSupport() const noexcept;
    [[nodiscard]] int PlannedDefend() const noexcept;
    [[nodiscard]] int PlannedExamine() const noexcept;

private:
    void AdvanceOffenseDebt(const RoundPlanContext& ctx) noexcept;
    void AssignSupportTickets(const RoundPlanContext& ctx, const EnemyTicketBudget& budget,
                              std::array<bool, kMaxEnemySlots>& assigned) noexcept;
    void AssignAttackTickets(const RoundPlanContext& ctx, const EnemyTicketBudget& budget,
                             std::array<bool, kMaxEnemySlots>& assigned) noexcept;
    void AssignDefendAndReserveTickets(const RoundPlanContext& ctx, const EnemyTicketBudget& budget,
                                       std::array<bool, kMaxEnemySlots>& assigned) noexcept;

    EnemyTicketConfig config_{};
    int last_planned_round_ = -1;
    bool round_active_ = false;
    std::array<EnemyActionIntent, kMaxEnemySlots> intents_{};
    std::array<EnemyTicketRole, kMaxEnemySlots> last_role_{};
    std::array<int, kMaxEnemySlots> rounds_since_offense_{};
    std::array<int, kMaxPartySlots> party_hits_this_round_{};
};

// Thin battle runtime adapters (no-op unless built with BOF3_PORT=1).
using EnemyAbilityQueryFn = bool (*)(int ability_id, uint8_t* targeting_flags, uint8_t* type,
                                     uint8_t* cost, uint8_t* power, uint16_t* trait_mask) noexcept;
void SetEnemyAbilityQueryFn(EnemyAbilityQueryFn fn) noexcept;
void ConfigureEnemyActionDirector(const EnemyTicketConfig& config) noexcept;
void ResetEnemyActionDirector() noexcept;
void ApplyEnemyActionTickets(int enemy_slot) noexcept;
[[nodiscard]] int EnemyActionTicketsPostFuncId() noexcept;
// NOLINTNEXTLINE(readability-non-const-parameter)
int EnemyActionTicketsHandlePostFunc(int id, int32_t* out_ret, va_list args) noexcept;

} // namespace bof3
