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
constexpr float kBossLowMul = 1.18F;
constexpr float kBossTrigMul = 1.15F;
constexpr float kBossShakeMul = 1.18F;
constexpr float kSevereLowMul = 1.12F;
constexpr float kSevereHighMul = 1.12F;
constexpr float kSevereShakeMul = 1.15F;

struct FlavorProfile
{
    float low_mul = 1.0F;
    float high_mul = 1.0F;
    float trig_mul = 1.0F;
    float shake_mul = 1.0F;
};

constexpr std::array<FlavorProfile, 10U> kFlavorProfiles{{
    {1.00F, 1.00F, 1.00F, 1.00F}, // Default
    {1.15F, 0.95F, 1.05F, 1.10F}, // Fire
    {0.65F, 1.25F, 0.90F, 0.85F}, // Frost
    {0.75F, 1.35F, 1.15F, 1.05F}, // Electric
    {1.35F, 0.55F, 1.15F, 1.30F}, // Earth
    {0.80F, 1.15F, 0.95F, 0.90F}, // Wind
    {0.70F, 1.20F, 1.00F, 0.85F}, // Holy
    {1.20F, 0.70F, 0.95F, 1.05F}, // Psionic
    {1.30F, 1.10F, 1.20F, 1.25F}, // Breath
    {1.25F, 0.90F, 1.15F, 1.25F}, // HeavyVisual
}};

constexpr FlavorProfile ResolveStyleProfile(std::uint8_t style) noexcept
{
    if (style == 0U)
    {
        return kFlavorProfiles[0];
    }
    const auto flavor_idx = static_cast<std::size_t>(style & machine::kFeedbackStyleFlavorMask);
    FlavorProfile profile =
        flavor_idx < kFlavorProfiles.size() ? kFlavorProfiles[flavor_idx] : kFlavorProfiles[0];
    if ((style & machine::kFeedbackFlagBoss) != 0U)
    {
        profile.low_mul *= kBossLowMul;
        profile.trig_mul *= kBossTrigMul;
        profile.shake_mul *= kBossShakeMul;
    }
    if ((style & machine::kFeedbackFlagSevere) != 0U)
    {
        profile.low_mul *= kSevereLowMul;
        profile.high_mul *= kSevereHighMul;
        profile.shake_mul *= kSevereShakeMul;
    }
    return profile;
}

constexpr int kMaxPercent = 100;
constexpr std::uint8_t kPreviewPriority = 255U;
constexpr std::uint32_t kMaxCustomRumbleMs = 2000U;
constexpr std::uint64_t kCustomCooldownMs = 16U;
constexpr std::uint64_t kComboWindowMs = 600U;
constexpr std::uint8_t kMaxComboStreak = 4U;
constexpr float kComboBoostPerHit = 0.08F;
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
constexpr std::array kOutgoingHit{
    FeedbackStep{0.42F, 0.34F, 0.00F, 0.28F, 0.55F, 35U},
    FeedbackStep{0.12F, 0.06F, 0.00F, 0.00F, 0.15F, 20U},
};
constexpr std::array kIncomingHit{
    FeedbackStep{0.42F, 0.22F, 0.32F, 0.00F, 1.15F, 55U},
    FeedbackStep{0.16F, 0.05F, 0.00F, 0.00F, 0.25F, 30U},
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

constexpr bool IsImpactCue(Cue cue) noexcept
{
    switch (cue)
    {
    case Cue::OutgoingHit:
    case Cue::OutgoingCrit:
    case Cue::IncomingHit:
    case Cue::IncomingCrit:
    case Cue::EnemyDefeat:
    case Cue::PartyKO:
    case Cue::BossRoar:
    case Cue::DragonShift:
    case Cue::BattleStart:
    case Cue::Preemptive:
    case Cue::Revive:
    case Cue::Victory:
    case Cue::Defeat:
    case Cue::Encounter:
    case Cue::FloorDamage:
    case Cue::FishingBite:
    case Cue::FishingLineSnap:
    case Cue::WoodchopPass:
    case Cue::WoodchopFail:
        return true;
    default:
        return false;
    }
}

constexpr bool AllowsSamePriorityPreempt(Cue cue) noexcept
{
    switch (cue)
    {
    case Cue::OutgoingHit:
    case Cue::IncomingHit:
    case Cue::OutgoingCrit:
    case Cue::IncomingCrit:
    case Cue::EnemyDefeat:
        return true;
    default:
        return false;
    }
}

constexpr bool CanSamePriorityPreempt(Cue cue, std::uint8_t priority, std::uint8_t active_priority,
                                      std::uint32_t cooldown_ms, std::uint64_t envelope_start_ms,
                                      std::uint64_t now_ms) noexcept
{
    return priority == active_priority && AllowsSamePriorityPreempt(cue) &&
           now_ms >= envelope_start_ms && (now_ms - envelope_start_ms) >= cooldown_ms;
}

std::uint32_t RemainingStepMs(const std::span<const FeedbackStep> steps, std::size_t step_index,
                              std::uint64_t step_start_ms, std::uint64_t now_ms) noexcept
{
    if (step_index >= steps.size())
    {
        return 0U;
    }
    const std::uint32_t dur = steps[step_index].ms;
    if (now_ms <= step_start_ms)
    {
        return dur;
    }
    const std::uint64_t elapsed = now_ms - step_start_ms;
    return elapsed >= dur ? 0U : static_cast<std::uint32_t>(dur - elapsed);
}

} // namespace

constexpr std::array<FeedbackPattern, static_cast<std::size_t>(Cue::Count)> kFeedbackPatterns = {{
    // NOLINTBEGIN(readability-magic-numbers)
    {Cat::Combat, 3U, 80U, kSpellCast},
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

std::uint8_t CFeedbackMixer::ActivePriority() const noexcept
{
    const std::uint8_t impact_pri = m_impact.active ? m_impact.priority : 0U;
    const std::uint8_t bed_pri = m_bed.active ? m_bed.priority : 0U;
    return std::max(impact_pri, bed_pri);
}

void CFeedbackMixer::MixChannelOutput(const ChannelState& ch, float master_scale,
                                      std::uint64_t now_ms, std::uint16_t& low, std::uint16_t& high,
                                      std::uint16_t& trig_l, std::uint16_t& trig_r,
                                      std::uint32_t& ms) noexcept
{
    if (!ch.active)
    {
        return;
    }
    const FeedbackStep& step = ch.steps[ch.step_index];
    const FlavorProfile profile = ResolveStyleProfile(ch.style);
    const float scale = master_scale * ch.intensity;
    low = std::max(low, ToMotor(step.low * profile.low_mul, scale));
    high = std::max(high, ToMotor(step.high * profile.high_mul, scale));
    trig_l = std::max(trig_l, ToMotor(step.trigger_left * profile.trig_mul, scale));
    trig_r = std::max(trig_r, ToMotor(step.trigger_right * profile.trig_mul, scale));
    ms = std::max(ms, RemainingStepMs(ch.steps, ch.step_index, ch.step_start_ms, now_ms));
}

bool CFeedbackMixer::IsTriggerEligible(const machine::FeedbackEvent& event,
                                       std::uint64_t now_ms) const noexcept
{
    const auto cue_index = static_cast<std::size_t>(event.cue);
    if (cue_index >= kCueCount || (m_settings.master_strength == 0 && m_settings.screen_shake == 0))
    {
        return false;
    }
    const FeedbackPattern pattern = GetFeedbackPattern(event.cue);
    if (pattern.steps.empty() || !CategoryEnabled(pattern.category))
    {
        return false;
    }
    return !m_cue_fired[cue_index] || now_ms < m_last_cue_ms[cue_index] ||
           (now_ms - m_last_cue_ms[cue_index]) >= pattern.cooldown_ms;
}

float CFeedbackMixer::ApplyOutgoingComboStreak(float intensity, std::uint64_t now_ms) noexcept
{
    if (!m_outgoing_hit_seen || now_ms < m_last_outgoing_hit_ms ||
        (now_ms - m_last_outgoing_hit_ms) > kComboWindowMs)
    {
        m_combo_streak = 0U;
    }
    else if (m_combo_streak < kMaxComboStreak)
    {
        ++m_combo_streak;
    }
    m_outgoing_hit_seen = true;
    m_last_outgoing_hit_ms = now_ms;
    return std::min(1.0F, intensity + (kComboBoostPerHit * static_cast<float>(m_combo_streak)));
}

bool CFeedbackMixer::IsChannelBlocked(const ChannelState& channel, bool is_impact,
                                      machine::FeedbackCueId cue, const FeedbackPattern& pattern,
                                      std::uint64_t now_ms) const noexcept
{
    const bool blocked_by_channel =
        channel.active && pattern.priority <= channel.priority &&
        !CanSamePriorityPreempt(cue, pattern.priority, channel.priority, pattern.cooldown_ms,
                                channel.envelope_start_ms, now_ms);
    const bool blocked_by_impact =
        !is_impact && m_impact.active && pattern.priority <= m_impact.priority;
    return blocked_by_channel || blocked_by_impact;
}

bool CFeedbackMixer::Trigger(const machine::FeedbackEvent& event, std::uint64_t now_ms) noexcept
{
    if (!IsTriggerEligible(event, now_ms))
    {
        return false;
    }
    const auto cue_index = static_cast<std::size_t>(event.cue);
    const FeedbackPattern pattern = GetFeedbackPattern(event.cue);
    const AdvanceResult adv = AdvanceChannels(now_ms);
    const bool is_impact = IsImpactCue(event.cue);
    ChannelState& channel = is_impact ? m_impact : m_bed;
    if (IsChannelBlocked(channel, is_impact, event.cue, pattern, now_ms))
    {
        if (adv.any_advanced || adv.any_expired)
        {
            FlushOutput(now_ms, false);
        }
        return false;
    }
    m_cue_fired[cue_index] = true;
    m_last_cue_ms[cue_index] = now_ms;
    float intensity = std::clamp(event.intensity, 0.0F, 1.0F);
    if (intensity <= 0.0F)
    {
        if (adv.any_advanced || adv.any_expired)
        {
            FlushOutput(now_ms, false);
        }
        return false;
    }
    if (event.cue == Cue::OutgoingHit)
    {
        intensity = ApplyOutgoingComboStreak(intensity, now_ms);
    }
    StartChannel(channel, pattern.steps, pattern.priority, intensity, event.style, now_ms);
    FlushOutput(now_ms, true);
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
    const AdvanceResult adv = AdvanceChannels(now_ms);
    if (m_impact.active && priority <= m_impact.priority)
    {
        if (adv.any_advanced || adv.any_expired)
        {
            FlushOutput(now_ms, false);
        }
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
    StartChannel(m_impact, std::span<const FeedbackStep>(&m_custom_step, 1U), priority, 1.0F, 0U,
                 now_ms);
    FlushOutput(now_ms, true);
    return true;
}

bool CFeedbackMixer::Preview(std::uint64_t now_ms) noexcept
{
    if (m_settings.master_strength <= 0)
    {
        return false;
    }
    m_bed = ChannelState{};
    StartChannel(m_impact, kPreviewSequence, kPreviewPriority, 1.0F, 0U, now_ms);
    FlushOutput(now_ms, true);
    return true;
}

void CFeedbackMixer::StartChannel(ChannelState& channel, std::span<const FeedbackStep> steps,
                                  std::uint8_t priority, float intensity, std::uint8_t style,
                                  std::uint64_t now_ms) noexcept
{
    channel.steps = steps;
    channel.step_index = 0U;
    channel.step_start_ms = now_ms;
    channel.envelope_start_ms = now_ms;
    channel.priority = priority;
    channel.style = style;
    channel.intensity = intensity;
    channel.shake_seed = MixHash(m_trigger_counter++);
    channel.active = true;
}

CFeedbackMixer::AdvanceResult CFeedbackMixer::AdvanceChannels(std::uint64_t now_ms) noexcept
{
    AdvanceResult result{};
    const auto advance_one = [&](ChannelState& ch) noexcept
    {
        if (!ch.active)
        {
            return;
        }
        ch.step_start_ms = std::min(now_ms, ch.step_start_ms);
        ch.envelope_start_ms = std::min(now_ms, ch.envelope_start_ms);
        while (ch.active && (now_ms - ch.step_start_ms) >= ch.steps[ch.step_index].ms)
        {
            ch.step_start_ms += ch.steps[ch.step_index].ms;
            ++ch.step_index;
            result.any_advanced = true;
            if (ch.step_index >= ch.steps.size())
            {
                ch = ChannelState{};
                result.any_expired = true;
                return;
            }
        }
    };
    advance_one(m_impact);
    advance_one(m_bed);
    return result;
}

void CFeedbackMixer::ApplyCompositeShake(std::uint64_t now_ms) noexcept
{
    if (m_sink == nullptr)
    {
        return;
    }
    const ChannelState* chosen = nullptr;
    if (m_settings.screen_shake > 0)
    {
        if (m_impact.active && m_impact.steps[m_impact.step_index].shake_amp > 0.0F)
        {
            chosen = &m_impact;
        }
        else if (m_bed.active && m_bed.steps[m_bed.step_index].shake_amp > 0.0F)
        {
            chosen = &m_bed;
        }
    }
    if (chosen == nullptr)
    {
        if (m_shake_nonzero)
        {
            m_sink->SetShake(0.0F, 0.0F);
            m_shake_nonzero = false;
        }
        return;
    }
    const FeedbackStep& step = chosen->steps[chosen->step_index];
    const std::uint64_t elapsed_ms =
        now_ms >= chosen->step_start_ms ? (now_ms - chosen->step_start_ms) : 0U;
    const float duration = static_cast<float>(std::max<std::uint32_t>(step.ms, 1U));
    const float progress = std::clamp(static_cast<float>(elapsed_ms) / duration, 0.0F, 1.0F);
    const float remaining = 1.0F - progress;
    const float decay = remaining * remaining;
    const FlavorProfile profile = ResolveStyleProfile(chosen->style);
    const float amp = std::clamp(step.shake_amp * profile.shake_mul *
                                     (static_cast<float>(m_settings.screen_shake) / 100.0F) *
                                     chosen->intensity * decay,
                                 -kMaxShakeAmp, kMaxShakeAmp);
    // Update phase roughly every 16 ms frame for crisp deterministic micro-shake.
    const auto bucket = static_cast<std::uint32_t>(elapsed_ms / 16U);
    const std::uint32_t hx =
        MixHash(chosen->shake_seed ^ (static_cast<std::uint32_t>(chosen->step_index) * 97U) ^
                (bucket * 2654435761U));
    const std::uint32_t hy = MixHash(hx ^ 0x9E3779B9U);
    const float dx = HashToSignedUnit(hx) * amp;
    const float dy = HashToSignedUnit(hy) * amp;
    m_sink->SetShake(dx, dy);
    m_shake_nonzero = (dx != 0.0F || dy != 0.0F);
}

void CFeedbackMixer::FlushOutput(std::uint64_t now_ms, bool force_motors) noexcept
{
    if (!m_impact.active && !m_bed.active)
    {
        ClearChannelsAndStopSink();
        return;
    }
    if (m_sink == nullptr)
    {
        return;
    }
    const float master_scale = static_cast<float>(m_settings.master_strength) / 100.0F;
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    std::uint16_t trig_l = 0U;
    std::uint16_t trig_r = 0U;
    std::uint32_t ms = 0U;
    MixChannelOutput(m_impact, master_scale, now_ms, low, high, trig_l, trig_r, ms);
    MixChannelOutput(m_bed, master_scale, now_ms, low, high, trig_l, trig_r, ms);
    const bool motors_changed = !m_last_output_valid || low != m_last_low || high != m_last_high;
    const bool triggers_changed =
        !m_last_output_valid || trig_l != m_last_trig_l || trig_r != m_last_trig_r;
    if (force_motors || motors_changed)
    {
        (void)m_sink->SetMotors(low, high, ms);
    }
    if (force_motors || triggers_changed)
    {
        (void)m_sink->SetTriggers(trig_l, trig_r, ms);
    }
    m_last_low = low;
    m_last_high = high;
    m_last_trig_l = trig_l;
    m_last_trig_r = trig_r;
    m_last_output_valid = true;
    ApplyCompositeShake(now_ms);
}

void CFeedbackMixer::Step(std::uint64_t now_ms) noexcept
{
    if (!m_impact.active && !m_bed.active)
    {
        return;
    }
    const AdvanceResult adv = AdvanceChannels(now_ms);
    if (!m_impact.active && !m_bed.active)
    {
        ClearChannelsAndStopSink();
        return;
    }
    if (adv.any_advanced || adv.any_expired)
    {
        FlushOutput(now_ms, false);
    }
    else
    {
        ApplyCompositeShake(now_ms);
    }
}

void CFeedbackMixer::ClearChannelsAndStopSink() noexcept
{
    m_impact = ChannelState{};
    m_bed = ChannelState{};
    m_last_low = 0U;
    m_last_high = 0U;
    m_last_trig_l = 0U;
    m_last_trig_r = 0U;
    m_last_output_valid = false;
    m_shake_nonzero = false;
    if (m_sink != nullptr)
    {
        m_sink->StopAll();
    }
}

void CFeedbackMixer::StopAll() noexcept
{
    m_outgoing_hit_seen = false;
    m_last_outgoing_hit_ms = 0U;
    m_combo_streak = 0U;
    ClearChannelsAndStopSink();
}

} // namespace engine
