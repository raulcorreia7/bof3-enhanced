#pragma once

#include <cstdint>

namespace runtime
{

enum class FeedbackCategory : std::uint8_t
{
    Combat = 0,
    Field = 1,
    Minigame = 2,
    MenuUI = 3,
    Mod = 4,
};

inline constexpr std::uint32_t kFeedbackMaskCombat =
    1U << static_cast<std::uint32_t>(FeedbackCategory::Combat);
inline constexpr std::uint32_t kFeedbackMaskField =
    1U << static_cast<std::uint32_t>(FeedbackCategory::Field);
inline constexpr std::uint32_t kFeedbackMaskMinigame =
    1U << static_cast<std::uint32_t>(FeedbackCategory::Minigame);
inline constexpr std::uint32_t kFeedbackMaskMenuUI =
    1U << static_cast<std::uint32_t>(FeedbackCategory::MenuUI);
inline constexpr std::uint32_t kFeedbackMaskMod =
    1U << static_cast<std::uint32_t>(FeedbackCategory::Mod);
inline constexpr std::uint32_t kFeedbackMaskAll = kFeedbackMaskCombat | kFeedbackMaskField |
                                                  kFeedbackMaskMinigame | kFeedbackMaskMenuUI |
                                                  kFeedbackMaskMod;

inline constexpr std::uint16_t kFeedbackEventABIVersion = 2U;
inline constexpr std::int16_t kFeedbackCoordUnset = -32768;

enum class FeedbackAbilityCategory : std::uint8_t
{
    Unknown = 0,
    Physical = 1,
    Offensive = 2,
    Support = 3,
    Status = 4,
    Heal = 5,
    Breath = 6,
    Dragon = 7,
};

enum class FeedbackSurfaceType : std::uint8_t
{
    Unknown = 0,
    Stone = 1,
    Grass = 2,
    Wood = 3,
    Water = 4,
    Sand = 5,
    Metal = 6,
    Snow = 7,
};

enum class FeedbackCueID : std::uint16_t // NOLINT(performance-enum-size)
{
    // Core field/battle cues
    SpellCast = 0,
    DragonShift,
    BossRoar,
    FishingBite,
    ChestOpen,
    Heartbeat,

    // Battle
    OutgoingHit,
    OutgoingCrit,
    IncomingHit,
    IncomingCrit,
    PartyKO,
    Heal,
    Revive,
    StatusInflict,
    StatusRecover,
    PoisonTick,
    Preemptive,
    EnemyDefeat,
    Victory,
    Defeat,
    EscapeSuccess,
    EscapeFail,
    LevelUp,
    BattleStart,

    // Field & World
    Encounter,
    FloorDamage,
    DesertWaterLow,
    Interact,
    PartyRest,
    KeyItem,
    AreaTransition,

    // Minigames
    FishingCast,
    FishingSplash,
    FishingReelSlow,
    FishingReelFast,
    FishingTensionWarn,
    FishingTensionTight,
    FishingTensionSlack,
    FishingLineSnap,
    FishingCatch,
    FishingRecordCatch,
    FishingTrade,
    DishScore,
    WoodchopPass,
    WoodchopFail,
    CasinoPayout,
    FairyNews,

    // Menu / UI / Common SE
    UICursorMove,
    UICursorTab,
    UIPanelOpen,
    UIConfirm,
    UIPrimaryConfirm,
    UITitleConfirm,
    UICancel,
    UIError,
    UIEquip,
    UISave,
    UILoad,
    UIItemUse,
    UISkillLearn,
    UIMasterEnroll,
    UIMasterQuit,
    UISort,

    // Rich combat, field, and minigame cues (ABI v2)
    ParryBlock,
    Miss,
    SpellImpact,
    DragonRevert,
    SuperComboStep,
    FieldFootstep,
    FieldDash,
    DoorWarp,
    CampInn,
    FishingNibble,

    Count,
};

enum class FeedbackFlavor : std::uint8_t
{
    Default = 0,
    Fire = 1,
    Frost = 2,
    Electric = 3,
    Earth = 4,
    Wind = 5,
    Holy = 6,
    Psionic = 7,
    Breath = 8,
    HeavyVisual = 9,
};

inline constexpr std::uint8_t kFeedbackStyleFlavorMask = 0x0FU;
inline constexpr std::uint8_t kFeedbackFlagBoss = 0x10U;
inline constexpr std::uint8_t kFeedbackFlagSevere = 0x20U;

constexpr std::uint8_t MakeFeedbackStyle(FeedbackFlavor flavor, std::uint8_t flags = 0U) noexcept
{
    return static_cast<std::uint8_t>(
        (static_cast<std::uint8_t>(flavor) & kFeedbackStyleFlavorMask) |
        (flags & ~kFeedbackStyleFlavorMask));
}

struct FeedbackEvent
{
    FeedbackCueID cue = FeedbackCueID::SpellCast;
    FeedbackCategory category = FeedbackCategory::Combat;
    std::uint8_t style = 0U;
    float intensity = 1.0F;
    std::uint16_t abi_version = kFeedbackEventABIVersion;
    std::uint16_t spell_id = 0U;
    std::uint16_t element_mask = 0U;
    FeedbackAbilityCategory ability_category = FeedbackAbilityCategory::Unknown;
    std::uint8_t power = 0U;
    std::uint8_t combo_step = 0U;
    std::uint8_t actor_slot = 0xFFU;
    FeedbackSurfaceType surface_type = FeedbackSurfaceType::Unknown;
    bool aoe = false;
    bool boss_flag = false;
    float damage_ratio = 0.0F;
    std::int16_t screen_x = kFeedbackCoordUnset;
    std::int16_t screen_y = kFeedbackCoordUnset;
    std::int16_t origin_x = kFeedbackCoordUnset;
    std::int16_t origin_y = kFeedbackCoordUnset;
    std::uint16_t status_mask = 0U;
    std::uint32_t form_genes = 0U;
};

} // namespace runtime
