#pragma once

#include <cstdint>

namespace machine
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

enum class FeedbackCueId : std::uint16_t // NOLINT(performance-enum-size)
{
    // Existing Luau-aligned core (9)
    LightHit = 0,
    HeavyHit,
    Crit,
    SpellCast,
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
    UiCursorMove,
    UiCursorTab,
    UiPanelOpen,
    UiConfirm,
    UiPrimaryConfirm,
    UiTitleConfirm,
    UiCancel,
    UiError,
    UiEquip,
    UiSave,
    UiLoad,
    UiItemUse,
    UiSkillLearn,
    UiMasterEnroll,
    UiMasterQuit,
    UiSort,

    Count,
};

struct FeedbackEvent
{
    FeedbackCueId cue = FeedbackCueId::LightHit;
    FeedbackCategory category = FeedbackCategory::Combat;
    std::uint8_t reserved = 0U;
    float intensity = 1.0F;
};

} // namespace machine
