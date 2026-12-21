#include "engine/feedback/feedback.h"

#include "api/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine
{
namespace
{

using Cat = machine::FeedbackCategory;
using Cue = machine::FeedbackCueId;

constexpr float kMaxMotor = 65535.0F;
constexpr float kMaxShakeAmp = 2.4F;
constexpr int kMaxPercent = 100;
constexpr std::uint8_t kPreviewPriority = 255U;
constexpr std::uint32_t kMaxCustomRumbleMs = 2000U;
constexpr std::uint64_t kCustomCooldownMs = 16U;
constexpr std::uint32_t kHashShiftHi = 16U;
constexpr std::uint32_t kHashShiftMid = 15U;
constexpr std::uint32_t kHashMul1 = 0x7FEB352DU;
constexpr std::uint32_t kHashMul2 = 0x846CA68BU;
constexpr std::uint32_t kHashMask16 = 0xFFFFU;
constexpr float kHashHalfRange = 32767.5F;
constexpr float kMinSignedUnit = 0.25F;

constexpr std::uint16_t ToMotor(float value, float scale) noexcept
{
    const float clamped = std::clamp(value * scale, 0.0F, 1.0F);
    return static_cast<std::uint16_t>(std::lround(clamped * kMaxMotor));
}

constexpr std::uint32_t MixHash(std::uint32_t x) noexcept
{
    x ^= x >> kHashShiftHi;
    x *= kHashMul1;
    x ^= x >> kHashShiftMid;
    x *= kHashMul2;
    x ^= x >> kHashShiftHi;
    return x;
}

constexpr float HashToSignedUnit(std::uint32_t h) noexcept
{
    // Map [0, 0xFFFF] -> [-1.0, 1.0], keeping small amplitudes visibly non-zero at t=0.
    const float unit = (static_cast<float>(h & kHashMask16) / kHashHalfRange) - 1.0F;
    if (unit >= 0.0F && unit < kMinSignedUnit)
    {
        return kMinSignedUnit;
    }
    if (unit < 0.0F && unit > -kMinSignedUnit)
    {
        return -kMinSignedUnit;
    }
    return unit;
}

// Menu / UI / Common SE: short, low-amplitude ticks (no trigger/screen-shake
// noise); each label is one of three perceptible strength tiers: tick, confirm,
// milestone.
constexpr std::array kUiCursorMove{FeedbackStep{0.00F, 0.10F, 0.0F, 0.0F, 0.0F, 18U}};
constexpr std::array kUiCursorTab{FeedbackStep{0.00F, 0.14F, 0.0F, 0.0F, 0.0F, 24U}};
constexpr std::array kUiPanelOpen{FeedbackStep{0.04F, 0.18F, 0.0F, 0.0F, 0.0F, 32U}};
constexpr std::array kUiConfirm{FeedbackStep{0.08F, 0.25F, 0.0F, 0.0F, 0.0F, 36U}};
constexpr std::array kUiPrimaryConfirm{FeedbackStep{0.12F, 0.30F, 0.0F, 0.0F, 0.0F, 42U}};
constexpr std::array kUiTitleConfirm{
    FeedbackStep{0.22F, 0.40F, 0.0F, 0.0F, 0.0F, 45U},
    FeedbackStep{0.12F, 0.18F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kUiCancel{FeedbackStep{0.16F, 0.06F, 0.0F, 0.0F, 0.0F, 30U}};
constexpr std::array kUiError{
    FeedbackStep{0.32F, 0.32F, 0.0F, 0.0F, 0.0F, 40U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 30U},
    FeedbackStep{0.36F, 0.36F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kUiEquip{FeedbackStep{0.18F, 0.36F, 0.0F, 0.0F, 0.0F, 48U}};
constexpr std::array kUiItemUse{FeedbackStep{0.10F, 0.28F, 0.0F, 0.0F, 0.0F, 50U}};
constexpr std::array kUiSave{
    FeedbackStep{0.16F, 0.28F, 0.0F, 0.0F, 0.0F, 55U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 40U},
    FeedbackStep{0.28F, 0.45F, 0.0F, 0.0F, 0.0F, 85U},
};
constexpr std::array kUiLoad{FeedbackStep{0.18F, 0.32F, 0.0F, 0.0F, 0.0F, 75U}};
constexpr std::array kUiSkillLearn{
    FeedbackStep{0.12F, 0.38F, 0.0F, 0.0F, 0.0F, 65U},
    FeedbackStep{0.22F, 0.52F, 0.0F, 0.0F, 0.0F, 85U},
};
constexpr std::array kUiMasterEnroll{
    FeedbackStep{0.24F, 0.20F, 0.0F, 0.0F, 0.0F, 80U},
    FeedbackStep{0.38F, 0.44F, 0.0F, 0.0F, 0.0F, 105U},
};
constexpr std::array kUiMasterQuit{
    FeedbackStep{0.24F, 0.14F, 0.0F, 0.0F, 0.0F, 60U},
    FeedbackStep{0.12F, 0.06F, 0.0F, 0.0F, 0.0F, 65U},
};
constexpr std::array kUiSort{FeedbackStep{0.05F, 0.20F, 0.0F, 0.0F, 0.0F, 28U}};

// Battle: impacts use attack + sustain + release steps (Juicy Haptic Design's
// slow-in/out and follow-through), while triggers stay accents rather than a
// second full-strength channel.
constexpr std::array kOutgoingHit{FeedbackStep{0.30F, 0.24F, 0.00F, 0.24F, 0.45F, 60U}};
constexpr std::array kLightHit{FeedbackStep{0.22F, 0.18F, 0.00F, 0.00F, 0.35F, 55U}};
constexpr std::array kHeavyHit{
    FeedbackStep{0.62F, 0.42F, 0.28F, 0.22F, 1.55F, 70U},
    FeedbackStep{0.24F, 0.10F, 0.00F, 0.00F, 0.35F, 45U},
};
constexpr std::array kIncomingHit{
    FeedbackStep{0.42F, 0.22F, 0.32F, 0.00F, 1.15F, 55U},
    FeedbackStep{0.16F, 0.05F, 0.00F, 0.00F, 0.25F, 30U},
};
constexpr std::array kCrit{
    FeedbackStep{0.85F, 0.68F, 0.50F, 0.50F, 2.10F, 45U},
    FeedbackStep{0.52F, 0.36F, 0.25F, 0.25F, 1.00F, 55U},
    FeedbackStep{0.20F, 0.06F, 0.00F, 0.00F, 0.30F, 35U},
};
constexpr std::array kOutgoingCrit{
    FeedbackStep{0.80F, 0.68F, 0.00F, 0.45F, 1.80F, 45U},
    FeedbackStep{0.48F, 0.32F, 0.00F, 0.22F, 0.85F, 45U},
    FeedbackStep{0.16F, 0.04F, 0.00F, 0.00F, 0.25F, 30U},
};
constexpr std::array kIncomingCrit{
    FeedbackStep{0.88F, 0.52F, 0.55F, 0.00F, 2.10F, 50U},
    FeedbackStep{0.50F, 0.26F, 0.28F, 0.00F, 1.00F, 55U},
    FeedbackStep{0.20F, 0.08F, 0.00F, 0.00F, 0.30F, 35U},
};
constexpr std::array kSpellCast{FeedbackStep{0.26F, 0.48F, 0.15F, 0.15F, 0.45F, 130U}};
constexpr std::array kHeal{
    FeedbackStep{0.06F, 0.24F, 0.0F, 0.0F, 0.0F, 80U},
    FeedbackStep{0.04F, 0.14F, 0.0F, 0.0F, 0.0F, 70U},
};
constexpr std::array kRevive{
    FeedbackStep{0.18F, 0.42F, 0.00F, 0.22F, 0.0F, 65U},
    FeedbackStep{0.08F, 0.00F, 0.00F, 0.00F, 0.0F, 45U},
    FeedbackStep{0.38F, 0.68F, 0.00F, 0.22F, 0.65F, 125U},
};
constexpr std::array kStatusInflict{
    FeedbackStep{0.32F, 0.46F, 0.0F, 0.0F, 0.50F, 70U},
    FeedbackStep{0.12F, 0.24F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kStatusRecover{FeedbackStep{0.06F, 0.32F, 0.0F, 0.0F, 0.0F, 60U}};
constexpr std::array kPoisonTick{FeedbackStep{0.25F, 0.13F, 0.0F, 0.0F, 0.30F, 65U}};
constexpr std::array kHeartbeat{
    FeedbackStep{0.35F, 0.10F, 0.0F, 0.0F, 0.0F, 70U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 90U},
    FeedbackStep{0.22F, 0.06F, 0.0F, 0.0F, 0.0F, 55U},
};
constexpr std::array kDragonShift{
    FeedbackStep{0.42F, 0.32F, 0.30F, 0.30F, 1.35F, 70U},
    FeedbackStep{0.82F, 0.68F, 0.65F, 0.65F, 2.35F, 140U},
    FeedbackStep{0.38F, 0.22F, 0.20F, 0.20F, 0.85F, 70U},
};
constexpr std::array kBossRoar{
    FeedbackStep{0.38F, 0.20F, 0.28F, 0.28F, 1.30F, 60U},
    FeedbackStep{0.92F, 0.44F, 0.65F, 0.65F, 2.30F, 140U},
    FeedbackStep{0.42F, 0.16F, 0.18F, 0.18F, 0.80F, 90U},
};
constexpr std::array kBattleStart{FeedbackStep{0.22F, 0.32F, 0.0F, 0.0F, 0.55F, 90U}};
constexpr std::array kPreemptive{
    FeedbackStep{0.20F, 0.52F, 0.0F, 0.0F, 0.35F, 60U},
    FeedbackStep{0.34F, 0.68F, 0.0F, 0.0F, 0.70F, 90U},
};
constexpr std::array kEnemyDefeat{FeedbackStep{0.52F, 0.28F, 0.0F, 0.35F, 1.55F, 115U}};
constexpr std::array kPartyKO{
    FeedbackStep{0.78F, 0.32F, 0.50F, 0.00F, 2.15F, 95U},
    FeedbackStep{0.38F, 0.14F, 0.18F, 0.00F, 0.90F, 110U},
    FeedbackStep{0.14F, 0.04F, 0.00F, 0.00F, 0.20F, 45U},
};
constexpr std::array kVictory{
    FeedbackStep{0.28F, 0.42F, 0.00F, 0.00F, 0.0F, 80U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 60U},
    FeedbackStep{0.46F, 0.66F, 0.22F, 0.22F, 0.75F, 140U},
};
constexpr std::array kDefeat{
    FeedbackStep{0.88F, 0.36F, 0.58F, 0.58F, 2.20F, 100U},
    FeedbackStep{0.42F, 0.16F, 0.20F, 0.20F, 0.90F, 140U},
    FeedbackStep{0.18F, 0.06F, 0.00F, 0.00F, 0.25F, 70U},
};
constexpr std::array kEscapeSuccess{FeedbackStep{0.18F, 0.42F, 0.0F, 0.0F, 0.0F, 70U}};
constexpr std::array kEscapeFail{FeedbackStep{0.42F, 0.24F, 0.0F, 0.0F, 0.80F, 85U}};
constexpr std::array kLevelUp{
    FeedbackStep{0.20F, 0.45F, 0.00F, 0.00F, 0.0F, 65U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 50U},
    FeedbackStep{0.32F, 0.60F, 0.15F, 0.15F, 0.45F, 110U},
};

// Field & World
constexpr std::array kChestOpen{FeedbackStep{0.18F, 0.42F, 0.0F, 0.0F, 0.0F, 105U}};
constexpr std::array kInteract{FeedbackStep{0.07F, 0.18F, 0.0F, 0.0F, 0.0F, 28U}};
constexpr std::array kEncounter{FeedbackStep{0.52F, 0.42F, 0.28F, 0.28F, 1.55F, 125U}};
constexpr std::array kFloorDamage{FeedbackStep{0.40F, 0.28F, 0.28F, 0.0F, 1.15F, 85U}};
constexpr std::array kDesertWaterLow{FeedbackStep{0.22F, 0.10F, 0.0F, 0.0F, 0.0F, 70U}};
constexpr std::array kPartyRest{
    FeedbackStep{0.15F, 0.30F, 0.0F, 0.0F, 0.0F, 100U},
    FeedbackStep{0.06F, 0.15F, 0.0F, 0.0F, 0.0F, 120U},
};
constexpr std::array kKeyItem{
    FeedbackStep{0.22F, 0.50F, 0.0F, 0.0F, 0.0F, 80U},
    FeedbackStep{0.35F, 0.65F, 0.0F, 0.0F, 0.0F, 110U},
};
constexpr std::array kAreaTransition{FeedbackStep{0.14F, 0.10F, 0.0F, 0.0F, 0.0F, 50U}};

// Minigames
constexpr std::array kFishingCast{FeedbackStep{0.10F, 0.28F, 0.00F, 0.20F, 0.0F, 70U}};
constexpr std::array kFishingSplash{FeedbackStep{0.24F, 0.20F, 0.00F, 0.00F, 0.35F, 60U}};
constexpr std::array kFishingBite{FeedbackStep{0.14F, 0.58F, 0.22F, 0.42F, 0.75F, 85U}};
constexpr std::array kFishingReelSlow{FeedbackStep{0.05F, 0.18F, 0.00F, 0.10F, 0.0F, 35U}};
constexpr std::array kFishingReelFast{FeedbackStep{0.14F, 0.30F, 0.00F, 0.24F, 0.0F, 42U}};
constexpr std::array kFishingTensionWarn{FeedbackStep{0.32F, 0.50F, 0.30F, 0.30F, 0.55F, 60U}};
constexpr std::array kFishingTensionTight{FeedbackStep{0.48F, 0.68F, 0.35F, 0.45F, 0.70F, 75U}};
constexpr std::array kFishingTensionSlack{FeedbackStep{0.12F, 0.22F, 0.15F, 0.00F, 0.15F, 45U}};
constexpr std::array kFishingLineSnap{
    FeedbackStep{0.90F, 0.80F, 0.58F, 0.58F, 2.05F, 65U},
    FeedbackStep{0.34F, 0.40F, 0.18F, 0.18F, 0.75F, 55U},
    FeedbackStep{0.10F, 0.04F, 0.00F, 0.00F, 0.20F, 35U},
};
constexpr std::array kFishingCatch{
    FeedbackStep{0.28F, 0.52F, 0.15F, 0.15F, 0.55F, 90U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 55U},
    FeedbackStep{0.42F, 0.62F, 0.22F, 0.22F, 0.60F, 120U},
};
constexpr std::array kFishingRecordCatch{
    FeedbackStep{0.33F, 0.62F, 0.22F, 0.22F, 0.75F, 90U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 50U},
    FeedbackStep{0.60F, 0.80F, 0.38F, 0.38F, 1.65F, 180U},
};
constexpr std::array kFishingTrade{FeedbackStep{0.16F, 0.36F, 0.0F, 0.0F, 0.0F, 65U}};
constexpr std::array kDishScore{FeedbackStep{0.22F, 0.40F, 0.0F, 0.0F, 0.35F, 90U}};
constexpr std::array kWoodchopPass{FeedbackStep{0.56F, 0.42F, 0.24F, 0.24F, 1.55F, 110U}};
constexpr std::array kWoodchopFail{FeedbackStep{0.36F, 0.18F, 0.00F, 0.00F, 0.70F, 100U}};
constexpr std::array kCasinoPayout{
    FeedbackStep{0.18F, 0.45F, 0.0F, 0.0F, 0.0F, 55U},
    FeedbackStep{0.28F, 0.60F, 0.0F, 0.0F, 0.0F, 85U},
};
constexpr std::array kFairyNews{FeedbackStep{0.12F, 0.38F, 0.0F, 0.0F, 0.0F, 65U}};

// Test Vibration preview (high tick -> low thump -> combined peak)
constexpr std::array kPreviewSequence{
    FeedbackStep{0.00F, 0.45F, 0.00F, 0.25F, 0.0F, 70U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 55U},
    FeedbackStep{0.55F, 0.00F, 0.35F, 0.00F, 0.0F, 90U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.0F, 55U},
    FeedbackStep{0.80F, 0.75F, 0.50F, 0.50F, 1.5F, 140U},
};

constexpr bool AllowsSamePriorityPreempt(Cue cue) noexcept
{
    switch (cue)
    {
    case Cue::OutgoingHit:
    case Cue::IncomingHit:
    case Cue::LightHit:
    case Cue::HeavyHit:
    case Cue::Crit:
    case Cue::OutgoingCrit:
    case Cue::IncomingCrit:
    case Cue::EnemyDefeat:
        return true;
    default:
        return false;
    }
}

constexpr bool CanSamePriorityPreempt(Cue cue, std::uint8_t priority, std::uint8_t active_priority,
                                      std::uint32_t cooldown_ms, std::uint64_t step_start_ms,
                                      std::uint64_t now_ms) noexcept
{
    return priority == active_priority && AllowsSamePriorityPreempt(cue) &&
           now_ms >= step_start_ms && (now_ms - step_start_ms) >= cooldown_ms;
}

} // namespace

constexpr std::array<FeedbackPattern, static_cast<std::size_t>(Cue::Count)> kFeedbackPatterns = {{
    // NOLINTBEGIN(readability-magic-numbers)
    {Cat::Combat, 4U, 45U, kLightHit},
    {Cat::Combat, 5U, 55U, kHeavyHit},
    {Cat::Combat, 7U, 90U, kCrit},
    {Cat::Combat, 4U, 80U, kSpellCast},
    {Cat::Combat, 8U, 250U, kDragonShift},
    {Cat::Combat, 8U, 300U, kBossRoar},
    {Cat::Minigame, 6U, 90U, kFishingBite},
    {Cat::Field, 3U, 120U, kChestOpen},
    {Cat::Combat, 2U, 1800U, kHeartbeat},
    {Cat::Combat, 4U, 45U, kOutgoingHit},
    {Cat::Combat, 6U, 75U, kOutgoingCrit},
    {Cat::Combat, 5U, 45U, kIncomingHit},
    {Cat::Combat, 6U, 75U, kIncomingCrit},
    {Cat::Combat, 7U, 120U, kPartyKO},
    {Cat::Combat, 3U, 80U, kHeal},
    {Cat::Combat, 6U, 200U, kRevive},
    {Cat::Combat, 4U, 90U, kStatusInflict},
    {Cat::Combat, 3U, 90U, kStatusRecover},
    {Cat::Combat, 3U, 120U, kPoisonTick},
    {Cat::Combat, 7U, 250U, kPreemptive},
    {Cat::Combat, 5U, 70U, kEnemyDefeat},
    {Cat::Combat, 6U, 300U, kVictory},
    {Cat::Combat, 8U, 400U, kDefeat},
    {Cat::Combat, 4U, 200U, kEscapeSuccess},
    {Cat::Combat, 4U, 200U, kEscapeFail},
    {Cat::Combat, 5U, 250U, kLevelUp},
    {Cat::Combat, 6U, 250U, kBattleStart},
    {Cat::Field, 5U, 250U, kEncounter},
    {Cat::Field, 4U, 150U, kFloorDamage},
    {Cat::Field, 2U, 400U, kDesertWaterLow},
    {Cat::Field, 2U, 70U, kInteract},
    {Cat::Field, 3U, 300U, kPartyRest},
    {Cat::Field, 4U, 200U, kKeyItem},
    {Cat::Field, 2U, 250U, kAreaTransition},
    {Cat::Minigame, 3U, 120U, kFishingCast},
    {Cat::Minigame, 3U, 120U, kFishingSplash},
    {Cat::Minigame, 2U, 90U, kFishingReelSlow},
    {Cat::Minigame, 3U, 65U, kFishingReelFast},
    {Cat::Minigame, 4U, 180U, kFishingTensionWarn},
    {Cat::Minigame, 5U, 140U, kFishingTensionTight},
    {Cat::Minigame, 3U, 200U, kFishingTensionSlack},
    {Cat::Minigame, 7U, 250U, kFishingLineSnap},
    {Cat::Minigame, 5U, 250U, kFishingCatch},
    {Cat::Minigame, 6U, 300U, kFishingRecordCatch},
    {Cat::Minigame, 3U, 150U, kFishingTrade},
    {Cat::Minigame, 4U, 200U, kDishScore},
    {Cat::Minigame, 5U, 150U, kWoodchopPass},
    {Cat::Minigame, 4U, 150U, kWoodchopFail},
    {Cat::Minigame, 4U, 150U, kCasinoPayout},
    {Cat::Minigame, 3U, 200U, kFairyNews},
    {Cat::MenuUI, 1U, 45U, kUiCursorMove},
    {Cat::MenuUI, 1U, 45U, kUiCursorTab},
    {Cat::MenuUI, 2U, 60U, kUiPanelOpen},
    {Cat::MenuUI, 2U, 40U, kUiConfirm},
    {Cat::MenuUI, 2U, 50U, kUiPrimaryConfirm},
    {Cat::MenuUI, 3U, 120U, kUiTitleConfirm},
    {Cat::MenuUI, 2U, 40U, kUiCancel},
    {Cat::MenuUI, 3U, 90U, kUiError},
    {Cat::MenuUI, 2U, 60U, kUiEquip},
    {Cat::MenuUI, 3U, 200U, kUiSave},
    {Cat::MenuUI, 3U, 200U, kUiLoad},
    {Cat::MenuUI, 2U, 60U, kUiItemUse},
    {Cat::MenuUI, 3U, 120U, kUiSkillLearn},
    {Cat::MenuUI, 3U, 150U, kUiMasterEnroll},
    {Cat::MenuUI, 3U, 150U, kUiMasterQuit},
    {Cat::MenuUI, 2U, 80U, kUiSort},
    // NOLINTEND(readability-magic-numbers)
}};

FeedbackPattern GetFeedbackPattern(Cue cue) noexcept
{
    const auto idx = static_cast<std::size_t>(cue);
    return idx < kFeedbackPatterns.size() ? kFeedbackPatterns[idx] : FeedbackPattern{};
}

void CFeedbackMixer::Configure(const FeedbackSettings& settings) noexcept
{
    m_settings = settings;
    m_settings.master_strength = std::clamp(m_settings.master_strength, 0, kMaxPercent);
    m_settings.screen_shake = std::clamp(m_settings.screen_shake, 0, kMaxPercent);
    if (m_settings.master_strength == 0 && m_settings.screen_shake == 0)
    {
        StopAll();
    }
    else if (m_settings.screen_shake == 0 && m_shake_nonzero && m_sink != nullptr)
    {
        m_sink->SetShake(0.0F, 0.0F);
        m_shake_nonzero = false;
    }
}

std::uint32_t CFeedbackMixer::ActiveCategoryMask() const noexcept
{
    if (m_settings.master_strength == 0 && m_settings.screen_shake == 0)
    {
        return 0U;
    }
    std::uint32_t mask = machine::kFeedbackMaskMod;
    if (m_settings.combat)
    {
        mask |= machine::kFeedbackMaskCombat;
    }
    if (m_settings.field)
    {
        mask |= machine::kFeedbackMaskField | machine::kFeedbackMaskMinigame;
    }
    if (m_settings.menu_ui)
    {
        mask |= machine::kFeedbackMaskMenuUI;
    }
    return mask;
}

bool CFeedbackMixer::CategoryEnabled(Cat category) const noexcept
{
    switch (category)
    {
    case Cat::Combat:
        return m_settings.combat;
    case Cat::Field:
    case Cat::Minigame:
        return m_settings.field;
    case Cat::MenuUI:
        return m_settings.menu_ui;
    case Cat::Mod:
        return true;
    }
    return false;
}

bool CFeedbackMixer::Trigger(const machine::FeedbackEvent& event, std::uint64_t now_ms) noexcept
{
    const auto cue_index = static_cast<std::size_t>(event.cue);
    if (cue_index >= kCueCount)
    {
        return false;
    }
    if (m_settings.master_strength == 0 && m_settings.screen_shake == 0)
    {
        return false;
    }
    const FeedbackPattern pattern = GetFeedbackPattern(event.cue);
    if (pattern.steps.empty() || !CategoryEnabled(pattern.category))
    {
        return false;
    }
    if (m_cue_fired[cue_index] && now_ms >= m_last_cue_ms[cue_index] &&
        (now_ms - m_last_cue_ms[cue_index]) < pattern.cooldown_ms)
    {
        return false;
    }
    Step(now_ms);
    if (m_active && pattern.priority <= m_active_priority &&
        !CanSamePriorityPreempt(event.cue, pattern.priority, m_active_priority, pattern.cooldown_ms,
                                m_step_start_ms, now_ms))
    {
        return false;
    }
    m_cue_fired[cue_index] = true;
    m_last_cue_ms[cue_index] = now_ms;
    const float intensity = std::clamp(event.intensity, 0.0F, 1.0F);
    if (intensity <= 0.0F)
    {
        return false;
    }
    StartEnvelope(pattern.steps, pattern.priority, intensity, now_ms);
    return true;
}

bool CFeedbackMixer::TriggerCustom(float low, float high, std::uint32_t ms, std::uint8_t priority,
                                   std::uint64_t now_ms) noexcept
{
    if (m_settings.master_strength == 0 || ms == 0U || (low <= 0.0F && high <= 0.0F))
    {
        return false;
    }
    if (m_custom_fired && now_ms >= m_last_custom_ms &&
        (now_ms - m_last_custom_ms) < kCustomCooldownMs)
    {
        return false;
    }
    Step(now_ms);
    if (m_active && priority <= m_active_priority)
    {
        return false;
    }
    m_custom_fired = true;
    m_last_custom_ms = now_ms;
    m_custom_step = FeedbackStep{
        .low = std::clamp(low, 0.0F, 1.0F),
        .high = std::clamp(high, 0.0F, 1.0F),
        .trigger_left = 0.0F,
        .trigger_right = 0.0F,
        .shake_amp = 0.0F,
        .ms = std::min(ms, kMaxCustomRumbleMs),
    };
    StartEnvelope(std::span<const FeedbackStep>(&m_custom_step, 1U), priority, 1.0F, now_ms);
    return true;
}

bool CFeedbackMixer::Preview(std::uint64_t now_ms) noexcept
{
    if (m_settings.master_strength <= 0)
    {
        return false;
    }
    StartEnvelope(kPreviewSequence, kPreviewPriority, 1.0F, now_ms);
    return true;
}

void CFeedbackMixer::StartEnvelope(std::span<const FeedbackStep> steps, std::uint8_t priority,
                                   float intensity, std::uint64_t now_ms) noexcept
{
    m_active_steps = steps;
    m_step_index = 0U;
    m_step_start_ms = now_ms;
    m_active_priority = priority;
    m_active_intensity = intensity;
    m_shake_seed = MixHash(m_trigger_counter++);
    m_active = true;
    ApplyCurrentStep(0U);
}

void CFeedbackMixer::ApplyStepMotors(const FeedbackStep& step) noexcept
{
    if (m_sink == nullptr)
    {
        return;
    }
    const float scale =
        (static_cast<float>(m_settings.master_strength) / 100.0F) * m_active_intensity;
    const std::uint16_t low = ToMotor(step.low, scale);
    const std::uint16_t high = ToMotor(step.high, scale);
    const std::uint16_t trig_l = ToMotor(step.trigger_left, scale);
    const std::uint16_t trig_r = ToMotor(step.trigger_right, scale);
    (void)m_sink->SetMotors(low, high, step.ms);
    (void)m_sink->SetTriggers(trig_l, trig_r, step.ms);
}

void CFeedbackMixer::ApplyStepShake(const FeedbackStep& step, std::uint64_t elapsed_ms) noexcept
{
    if (m_sink == nullptr)
    {
        return;
    }
    if (step.shake_amp <= 0.0F || m_settings.screen_shake <= 0)
    {
        if (m_shake_nonzero)
        {
            m_sink->SetShake(0.0F, 0.0F);
            m_shake_nonzero = false;
        }
        return;
    }
    const float duration = static_cast<float>(std::max<std::uint32_t>(step.ms, 1U));
    const float progress = std::clamp(static_cast<float>(elapsed_ms) / duration, 0.0F, 1.0F);
    const float remaining = 1.0F - progress;
    const float decay = remaining * remaining;
    const float amp =
        std::clamp(step.shake_amp * (static_cast<float>(m_settings.screen_shake) / 100.0F) *
                       m_active_intensity * decay,
                   -kMaxShakeAmp, kMaxShakeAmp);
    // Update phase roughly every 16 ms frame for crisp deterministic micro-shake.
    const auto bucket = static_cast<std::uint32_t>(elapsed_ms / 16U);
    const std::uint32_t hx = MixHash(
        m_shake_seed ^ (static_cast<std::uint32_t>(m_step_index) * 97U) ^ (bucket * 2654435761U));
    const std::uint32_t hy = MixHash(hx ^ 0x9E3779B9U);
    const float dx = HashToSignedUnit(hx) * amp;
    const float dy = HashToSignedUnit(hy) * amp;
    m_sink->SetShake(dx, dy);
    m_shake_nonzero = (dx != 0.0F || dy != 0.0F);
}

void CFeedbackMixer::ApplyCurrentStep(std::uint64_t elapsed_ms) noexcept
{
    const FeedbackStep& step = m_active_steps[m_step_index];
    ApplyStepMotors(step);
    ApplyStepShake(step, elapsed_ms);
}

void CFeedbackMixer::Step(std::uint64_t now_ms) noexcept
{
    if (!m_active)
    {
        return;
    }
    m_step_start_ms = std::min(now_ms, m_step_start_ms);
    bool advanced = false;
    while (m_active && (now_ms - m_step_start_ms) >= m_active_steps[m_step_index].ms)
    {
        m_step_start_ms += m_active_steps[m_step_index].ms;
        ++m_step_index;
        advanced = true;
        if (m_step_index >= m_active_steps.size())
        {
            StopAll();
            return;
        }
    }
    const std::uint64_t elapsed = now_ms - m_step_start_ms;
    if (advanced)
    {
        ApplyCurrentStep(elapsed);
    }
    else
    {
        ApplyStepShake(m_active_steps[m_step_index], elapsed);
    }
}

void CFeedbackMixer::StopAll() noexcept
{
    m_active = false;
    m_active_steps = {};
    m_step_index = 0U;
    m_step_start_ms = 0U;
    m_active_priority = 0U;
    m_active_intensity = 1.0F;
    m_shake_nonzero = false;
    if (m_sink != nullptr)
    {
        m_sink->StopAll();
    }
}

} // namespace engine
