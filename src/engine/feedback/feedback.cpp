#include "engine/feedback/feedback.h"

#include "api/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{

using Cat = runtime::FeedbackCategory;
using Cue = runtime::FeedbackCueID;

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
    const auto flavor_idx = static_cast<std::size_t>(style & runtime::kFeedbackStyleFlavorMask);
    FlavorProfile profile =
        flavor_idx < kFlavorProfiles.size() ? kFlavorProfiles[flavor_idx] : kFlavorProfiles[0];
    if ((style & runtime::kFeedbackFlagBoss) != 0U)
    {
        profile.low_mul *= kBossLowMul;
        profile.trig_mul *= kBossTrigMul;
        profile.shake_mul *= kBossShakeMul;
    }
    if ((style & runtime::kFeedbackFlagSevere) != 0U)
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
constexpr std::array kUICursorMove{FeedbackStep{0.00F, 0.10F, 0.0F, 0.0F, 0.0F, 18U}};
constexpr std::array kUICursorTab{FeedbackStep{0.00F, 0.14F, 0.0F, 0.0F, 0.0F, 24U}};
constexpr std::array kUIPanelOpen{FeedbackStep{0.04F, 0.18F, 0.0F, 0.0F, 0.0F, 32U}};
constexpr std::array kUIConfirm{FeedbackStep{0.08F, 0.25F, 0.0F, 0.0F, 0.0F, 36U}};
constexpr std::array kUIPrimaryConfirm{FeedbackStep{0.12F, 0.30F, 0.0F, 0.0F, 0.0F, 42U}};
constexpr std::array kUITitleConfirm{
    FeedbackStep{0.22F, 0.40F, 0.0F, 0.0F, 0.0F, 45U},
    FeedbackStep{0.12F, 0.18F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kUICancel{FeedbackStep{0.16F, 0.06F, 0.0F, 0.0F, 0.0F, 30U}};
constexpr std::array kUIError{
    FeedbackStep{0.32F, 0.32F, 0.0F, 0.0F, 0.0F, 40U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 30U},
    FeedbackStep{0.36F, 0.36F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kUIEquip{FeedbackStep{0.18F, 0.36F, 0.0F, 0.0F, 0.0F, 48U}};
constexpr std::array kUIItemUse{FeedbackStep{0.10F, 0.28F, 0.0F, 0.0F, 0.0F, 50U}};
constexpr std::array kUISave{
    FeedbackStep{0.16F, 0.28F, 0.0F, 0.0F, 0.0F, 55U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 40U},
    FeedbackStep{0.28F, 0.45F, 0.0F, 0.0F, 0.0F, 85U},
};
constexpr std::array kUILoad{FeedbackStep{0.18F, 0.32F, 0.0F, 0.0F, 0.0F, 75U}};
constexpr std::array kUISkillLearn{
    FeedbackStep{0.12F, 0.38F, 0.0F, 0.0F, 0.0F, 65U},
    FeedbackStep{0.22F, 0.52F, 0.0F, 0.0F, 0.0F, 85U},
};
constexpr std::array kUIMasterEnroll{
    FeedbackStep{0.24F, 0.20F, 0.0F, 0.0F, 0.0F, 80U},
    FeedbackStep{0.38F, 0.44F, 0.0F, 0.0F, 0.0F, 105U},
};
constexpr std::array kUIMasterQuit{
    FeedbackStep{0.24F, 0.14F, 0.0F, 0.0F, 0.0F, 60U},
    FeedbackStep{0.12F, 0.06F, 0.0F, 0.0F, 0.0F, 65U},
};
constexpr std::array kUISort{FeedbackStep{0.05F, 0.20F, 0.0F, 0.0F, 0.0F, 28U}};

// Rich feedback cues: concise, distinct tactile signatures bounded within design limits.
constexpr std::array kParryBlock{
    FeedbackStep{0.24F, 0.72F, 0.20F, 0.40F, 0.45F, 24U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 18U},
    FeedbackStep{0.14F, 0.46F, 0.00F, 0.20F, 0.20F, 28U},
};
constexpr std::array kMiss{
    FeedbackStep{0.02F, 0.14F, 0.00F, 0.00F, 0.00F, 22U},
};
constexpr std::array kSpellImpact{
    FeedbackStep{0.46F, 0.56F, 0.20F, 0.20F, 0.85F, 55U},
    FeedbackStep{0.18F, 0.22F, 0.00F, 0.00F, 0.25F, 45U},
};
constexpr std::array kDragonRevert{
    FeedbackStep{0.58F, 0.42F, 0.30F, 0.30F, 1.05F, 70U},
    FeedbackStep{0.24F, 0.18F, 0.10F, 0.10F, 0.35F, 90U},
};
constexpr std::array kSuperComboStep{
    FeedbackStep{0.34F, 0.40F, 0.00F, 0.22F, 0.40F, 28U},
};
constexpr std::array kFieldFootstep{
    FeedbackStep{0.08F, 0.05F, 0.00F, 0.00F, 0.00F, 16U},
};
constexpr std::array kFieldDash{
    FeedbackStep{0.14F, 0.12F, 0.00F, 0.00F, 0.00F, 20U},
};
constexpr std::array kDoorWarp{
    FeedbackStep{0.20F, 0.18F, 0.00F, 0.00F, 0.00F, 40U},
    FeedbackStep{0.08F, 0.10F, 0.00F, 0.00F, 0.00F, 35U},
};
constexpr std::array kCampInn{
    FeedbackStep{0.12F, 0.24F, 0.00F, 0.00F, 0.00F, 80U},
    FeedbackStep{0.06F, 0.14F, 0.00F, 0.00F, 0.00F, 110U},
};
constexpr std::array kFishingNibble{
    FeedbackStep{0.04F, 0.26F, 0.00F, 0.16F, 0.12F, 24U},
};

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
    case Cue::ParryBlock:
    case Cue::SpellImpact:
    case Cue::DragonRevert:
    case Cue::SuperComboStep:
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
    case Cue::SuperComboStep:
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

constexpr std::uint8_t kPrio1 = 1U;
constexpr std::uint8_t kPrio2 = 2U;
constexpr std::uint8_t kPrio3 = 3U;
constexpr std::uint8_t kPrio4 = 4U;
constexpr std::uint8_t kPrio5 = 5U;
constexpr std::uint8_t kPrio6 = 6U;
constexpr std::uint8_t kPrio7 = 7U;
constexpr std::uint8_t kPrio8 = 8U;
constexpr std::uint32_t kCd35Ms = 35U;
constexpr std::uint32_t kCd40Ms = 40U;
constexpr std::uint32_t kCd45Ms = 45U;
constexpr std::uint32_t kCd50Ms = 50U;
constexpr std::uint32_t kCd60Ms = 60U;
constexpr std::uint32_t kCd65Ms = 65U;
constexpr std::uint32_t kCd70Ms = 70U;
constexpr std::uint32_t kCd75Ms = 75U;
constexpr std::uint32_t kCd80Ms = 80U;
constexpr std::uint32_t kCd90Ms = 90U;
constexpr std::uint32_t kCd110Ms = 110U;
constexpr std::uint32_t kCd120Ms = 120U;
constexpr std::uint32_t kCd140Ms = 140U;
constexpr std::uint32_t kCd150Ms = 150U;
constexpr std::uint32_t kCd180Ms = 180U;
constexpr std::uint32_t kCd200Ms = 200U;
constexpr std::uint32_t kCd250Ms = 250U;
constexpr std::uint32_t kCd300Ms = 300U;
constexpr std::uint32_t kCd400Ms = 400U;
constexpr std::uint32_t kCd1800Ms = 1800U;

constexpr std::array<FeedbackPattern, static_cast<std::size_t>(Cue::Count)> kFeedbackPatterns = {{
    {Cat::Combat, kPrio3, kCd80Ms, kSpellCast},
    {Cat::Combat, kPrio8, kCd250Ms, kDragonShift},
    {Cat::Combat, kPrio8, kCd300Ms, kBossRoar},
    {Cat::Minigame, kPrio6, kCd90Ms, kFishingBite},
    {Cat::Field, kPrio3, kCd120Ms, kChestOpen},
    {Cat::Combat, kPrio2, kCd1800Ms, kHeartbeat},
    {Cat::Combat, kPrio4, kCd45Ms, kOutgoingHit},
    {Cat::Combat, kPrio6, kCd75Ms, kOutgoingCrit},
    {Cat::Combat, kPrio5, kCd45Ms, kIncomingHit},
    {Cat::Combat, kPrio6, kCd75Ms, kIncomingCrit},
    {Cat::Combat, kPrio7, kCd120Ms, kPartyKO},
    {Cat::Combat, kPrio3, kCd80Ms, kHeal},
    {Cat::Combat, kPrio6, kCd200Ms, kRevive},
    {Cat::Combat, kPrio4, kCd90Ms, kStatusInflict},
    {Cat::Combat, kPrio3, kCd90Ms, kStatusRecover},
    {Cat::Combat, kPrio3, kCd120Ms, kPoisonTick},
    {Cat::Combat, kPrio7, kCd250Ms, kPreemptive},
    {Cat::Combat, kPrio5, kCd70Ms, kEnemyDefeat},
    {Cat::Combat, kPrio6, kCd300Ms, kVictory},
    {Cat::Combat, kPrio8, kCd400Ms, kDefeat},
    {Cat::Combat, kPrio4, kCd200Ms, kEscapeSuccess},
    {Cat::Combat, kPrio4, kCd200Ms, kEscapeFail},
    {Cat::Combat, kPrio5, kCd250Ms, kLevelUp},
    {Cat::Combat, kPrio6, kCd250Ms, kBattleStart},
    {Cat::Field, kPrio5, kCd250Ms, kEncounter},
    {Cat::Field, kPrio4, kCd150Ms, kFloorDamage},
    {Cat::Field, kPrio2, kCd400Ms, kDesertWaterLow},
    {Cat::Field, kPrio2, kCd70Ms, kInteract},
    {Cat::Field, kPrio3, kCd300Ms, kPartyRest},
    {Cat::Field, kPrio4, kCd200Ms, kKeyItem},
    {Cat::Field, kPrio2, kCd250Ms, kAreaTransition},
    {Cat::Minigame, kPrio3, kCd120Ms, kFishingCast},
    {Cat::Minigame, kPrio3, kCd120Ms, kFishingSplash},
    {Cat::Minigame, kPrio2, kCd90Ms, kFishingReelSlow},
    {Cat::Minigame, kPrio3, kCd65Ms, kFishingReelFast},
    {Cat::Minigame, kPrio4, kCd180Ms, kFishingTensionWarn},
    {Cat::Minigame, kPrio5, kCd140Ms, kFishingTensionTight},
    {Cat::Minigame, kPrio3, kCd200Ms, kFishingTensionSlack},
    {Cat::Minigame, kPrio7, kCd250Ms, kFishingLineSnap},
    {Cat::Minigame, kPrio5, kCd250Ms, kFishingCatch},
    {Cat::Minigame, kPrio6, kCd300Ms, kFishingRecordCatch},
    {Cat::Minigame, kPrio3, kCd150Ms, kFishingTrade},
    {Cat::Minigame, kPrio4, kCd200Ms, kDishScore},
    {Cat::Minigame, kPrio5, kCd150Ms, kWoodchopPass},
    {Cat::Minigame, kPrio4, kCd150Ms, kWoodchopFail},
    {Cat::Minigame, kPrio4, kCd150Ms, kCasinoPayout},
    {Cat::Minigame, kPrio3, kCd200Ms, kFairyNews},
    {Cat::MenuUI, kPrio1, kCd45Ms, kUICursorMove},
    {Cat::MenuUI, kPrio1, kCd45Ms, kUICursorTab},
    {Cat::MenuUI, kPrio2, kCd60Ms, kUIPanelOpen},
    {Cat::MenuUI, kPrio2, kCd40Ms, kUIConfirm},
    {Cat::MenuUI, kPrio2, kCd50Ms, kUIPrimaryConfirm},
    {Cat::MenuUI, kPrio3, kCd120Ms, kUITitleConfirm},
    {Cat::MenuUI, kPrio2, kCd40Ms, kUICancel},
    {Cat::MenuUI, kPrio3, kCd90Ms, kUIError},
    {Cat::MenuUI, kPrio2, kCd60Ms, kUIEquip},
    {Cat::MenuUI, kPrio3, kCd200Ms, kUISave},
    {Cat::MenuUI, kPrio3, kCd200Ms, kUILoad},
    {Cat::MenuUI, kPrio2, kCd60Ms, kUIItemUse},
    {Cat::MenuUI, kPrio3, kCd120Ms, kUISkillLearn},
    {Cat::MenuUI, kPrio3, kCd150Ms, kUIMasterEnroll},
    {Cat::MenuUI, kPrio3, kCd150Ms, kUIMasterQuit},
    {Cat::MenuUI, kPrio2, kCd80Ms, kUISort},
    {Cat::Combat, kPrio5, kCd65Ms, kParryBlock},
    {Cat::Combat, kPrio2, kCd60Ms, kMiss},
    {Cat::Combat, kPrio5, kCd65Ms, kSpellImpact},
    {Cat::Combat, kPrio7, kCd200Ms, kDragonRevert},
    {Cat::Combat, kPrio4, kCd35Ms, kSuperComboStep},
    {Cat::Field, kPrio1, kCd90Ms, kFieldFootstep},
    {Cat::Field, kPrio1, kCd75Ms, kFieldDash},
    {Cat::Field, kPrio3, kCd200Ms, kDoorWarp},
    {Cat::Field, kPrio3, kCd300Ms, kCampInn},
    {Cat::Minigame, kPrio4, kCd110Ms, kFishingNibble},
}};

FeedbackPattern GetFeedbackPattern(Cue cue) noexcept
{
    const auto idx = static_cast<std::size_t>(cue);
    return idx < kFeedbackPatterns.size() ? kFeedbackPatterns[idx] : FeedbackPattern{};
}

namespace
{

constexpr float kDuckBedFactor = 0.35F;
constexpr float kAudioDuckTargetGain = 0.80F;
constexpr float kAudioDuckAttackMs = 60.0F;
constexpr float kAudioDuckReleaseMs = 240.0F;
constexpr std::uint64_t kMaxDuckStepMs = 1000U;
constexpr std::uint32_t kMaxKeyframeMs = 2000U;
constexpr std::uint8_t kDefaultEnvelopePriority = 4U;
constexpr int kHapticTOMLSchemaVersion = 1;

constexpr HapticEnvelope MakeEnvelope(std::initializer_list<FeedbackStep> steps,
                                      std::uint8_t priority, std::uint32_t cooldown_ms, Cat cat,
                                      bool duck = false) noexcept
{
    HapticEnvelope env{};
    env.priority = priority;
    env.cooldown_ms = cooldown_ms;
    env.category = cat;
    env.duck_background = duck;
    std::size_t n = 0U;
    for (const auto& s : steps)
    {
        if (n >= HapticEnvelope::kMaxKeyframes)
        {
            break;
        }
        env.keyframes[n++] = s;
    }
    env.keyframe_count = static_cast<std::uint8_t>(n);
    return env;
}

constexpr std::array<std::string_view, HapticProfileRegistry::kProfileCount> kProfileNames{{
    "fire_crackle",
    "thunder_snap",
    "frost_crystalline",
    "earth_seismic",
    "holy_harmonic",
    "dragon_roar",
    "crit_thump",
    "parry_metallic",
    "miss_whisper",
    "fishing_nibble",
    "fishing_bite",
    "ui_tick",
    "wind_gust",
    "psionic_pulse",
    "breath_swell",
}};

constexpr std::array<HapticEnvelope, HapticProfileRegistry::kProfileCount> kDefaultProfiles{{
    // fire_crackle: staggered sharp bursts + warm sustain
    MakeEnvelope(
        {
            {0.42F, 0.78F, 0.12F, 0.28F, 0.55F, 26U},
            {0.18F, 0.24F, 0.00F, 0.00F, 0.18F, 20U},
            {0.58F, 0.86F, 0.22F, 0.34F, 0.72F, 34U},
            {0.34F, 0.44F, 0.12F, 0.12F, 0.32F, 65U},
            {0.16F, 0.18F, 0.00F, 0.00F, 0.12F, 45U},
        },
        5U, 75U, Cat::Combat, true),
    // thunder_snap: ultra-fast high-freq transient + short echo
    MakeEnvelope(
        {
            {0.35F, 0.96F, 0.18F, 0.48F, 0.95F, 18U},
            {0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 16U},
            {0.20F, 0.62F, 0.08F, 0.24F, 0.42F, 26U},
            {0.06F, 0.20F, 0.00F, 0.00F, 0.10F, 24U},
        },
        6U, 70U, Cat::Combat, true),
    // frost_crystalline: crisp high-freq shimmer
    MakeEnvelope(
        {
            {0.10F, 0.68F, 0.00F, 0.20F, 0.25F, 30U},
            {0.06F, 0.46F, 0.00F, 0.12F, 0.18F, 36U},
            {0.12F, 0.74F, 0.00F, 0.22F, 0.22F, 30U},
            {0.04F, 0.28F, 0.00F, 0.00F, 0.08F, 48U},
        },
        4U, 80U, Cat::Combat, false),
    // earth_seismic: deep low-freq swell + decay
    MakeEnvelope(
        {
            {0.52F, 0.16F, 0.26F, 0.26F, 0.90F, 45U},
            {0.94F, 0.28F, 0.48F, 0.48F, 1.80F, 95U},
            {0.62F, 0.18F, 0.24F, 0.24F, 0.95F, 80U},
            {0.24F, 0.08F, 0.08F, 0.08F, 0.30F, 65U},
        },
        6U, 100U, Cat::Combat, true),
    // holy_harmonic: smooth dual ramp
    MakeEnvelope(
        {
            {0.14F, 0.28F, 0.06F, 0.06F, 0.10F, 45U},
            {0.34F, 0.56F, 0.14F, 0.14F, 0.25F, 70U},
            {0.48F, 0.72F, 0.18F, 0.18F, 0.32F, 75U},
            {0.18F, 0.32F, 0.06F, 0.06F, 0.12F, 65U},
        },
        4U, 90U, Cat::Combat, false),
    // dragon_roar: multi-phase rising crescendo
    MakeEnvelope(
        {
            {0.36F, 0.22F, 0.20F, 0.20F, 0.85F, 55U},
            {0.64F, 0.40F, 0.38F, 0.38F, 1.45F, 75U},
            {0.96F, 0.68F, 0.62F, 0.62F, 2.20F, 120U},
            {0.52F, 0.30F, 0.28F, 0.28F, 0.95F, 85U},
            {0.20F, 0.10F, 0.00F, 0.00F, 0.28F, 55U},
        },
        8U, 250U, Cat::Combat, true),
    // crit_thump: punchy dual attack + tight tail
    MakeEnvelope(
        {
            {0.88F, 0.72F, 0.35F, 0.50F, 1.85F, 42U},
            {0.46F, 0.30F, 0.18F, 0.24F, 0.80F, 40U},
            {0.14F, 0.06F, 0.00F, 0.00F, 0.20F, 28U},
        },
        6U, 75U, Cat::Combat, true),
    // parry_metallic: crisp metallic double-tap
    MakeEnvelope(
        {
            {0.22F, 0.78F, 0.18F, 0.42F, 0.42F, 22U},
            {0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 16U},
            {0.14F, 0.52F, 0.08F, 0.22F, 0.22F, 24U},
        },
        5U, 60U, Cat::Combat, true),
    // miss_whisper: muted soft high whisper
    MakeEnvelope(
        {
            {0.02F, 0.14F, 0.00F, 0.00F, 0.00F, 22U},
        },
        2U, 60U, Cat::Combat, false),
    // fishing_nibble: light tick
    MakeEnvelope(
        {
            {0.04F, 0.28F, 0.00F, 0.14F, 0.12F, 22U},
        },
        4U, 100U, Cat::Minigame, false),
    // fishing_bite: sharp jerk
    MakeEnvelope(
        {
            {0.26F, 0.76F, 0.24F, 0.48F, 0.85F, 36U},
            {0.14F, 0.48F, 0.12F, 0.28F, 0.45F, 44U},
        },
        6U, 90U, Cat::Minigame, true),
    // ui_tick: micro high-freq tick
    MakeEnvelope(
        {
            {0.00F, 0.12F, 0.00F, 0.00F, 0.00F, 16U},
        },
        1U, 40U, Cat::MenuUI, false),
    // wind_gust: sweeping airy pulse
    MakeEnvelope(
        {
            {0.12F, 0.36F, 0.04F, 0.08F, 0.18F, 36U},
            {0.26F, 0.58F, 0.10F, 0.16F, 0.32F, 52U},
            {0.10F, 0.26F, 0.00F, 0.00F, 0.10F, 42U},
        },
        4U, 80U, Cat::Combat, false),
    // psionic_pulse: eerie uneven dual wave
    MakeEnvelope(
        {
            {0.34F, 0.24F, 0.08F, 0.08F, 0.28F, 42U},
            {0.16F, 0.52F, 0.08F, 0.08F, 0.20F, 38U},
            {0.28F, 0.18F, 0.00F, 0.00F, 0.14F, 42U},
        },
        4U, 85U, Cat::Combat, false),
    // breath_swell: heavy rising roar + heat tail
    MakeEnvelope(
        {
            {0.44F, 0.34F, 0.22F, 0.22F, 0.90F, 50U},
            {0.82F, 0.64F, 0.44F, 0.44F, 1.55F, 105U},
            {0.36F, 0.28F, 0.14F, 0.14F, 0.60F, 70U},
        },
        6U, 100U, Cat::Combat, true),
}};

constexpr std::array<std::pair<std::string_view, Cue>, 12> kCueNameAliases{{
    {"spell_cast", Cue::SpellCast},
    {"spell_impact", Cue::SpellImpact},
    {"dragon_shift", Cue::DragonShift},
    {"dragon_revert", Cue::DragonRevert},
    {"boss_roar", Cue::BossRoar},
    {"outgoing_hit", Cue::OutgoingHit},
    {"outgoing_crit", Cue::OutgoingCrit},
    {"incoming_hit", Cue::IncomingHit},
    {"incoming_crit", Cue::IncomingCrit},
    {"parry_block", Cue::ParryBlock},
    {"miss", Cue::Miss},
    {"fishing_bite", Cue::FishingBite},
}};

std::optional<float> NodeAsFloat(const toml::node& node) noexcept
{
    if (const auto* f = node.as_floating_point())
    {
        return static_cast<float>(f->get());
    }
    if (const auto* i = node.as_integer())
    {
        return static_cast<float>(i->get());
    }
    return std::nullopt;
}

bool ParseKeyframeArray(const toml::array& arr, FeedbackStep& out) noexcept
{
    constexpr std::size_t kMinKeyframeElems = 3U;
    constexpr std::size_t kShakeElemCount = 4U;
    if (arr.size() < kMinKeyframeElems)
    {
        return false;
    }
    const auto low = NodeAsFloat(arr[0]);
    const auto high = NodeAsFloat(arr[1]);
    const auto* ms = arr[2].as_integer();
    if (!low || !high || ms == nullptr || ms->get() <= 0)
    {
        return false;
    }
    out.low = std::clamp(*low, 0.0F, 1.0F);
    out.high = std::clamp(*high, 0.0F, 1.0F);
    out.ms = static_cast<std::uint32_t>(
        std::clamp<std::int64_t>(ms->get(), 1, static_cast<std::int64_t>(kMaxKeyframeMs)));
    if (arr.size() >= kShakeElemCount)
    {
        if (const auto shake = NodeAsFloat(arr[3]))
        {
            out.shake_amp = std::clamp(*shake, 0.0F, kMaxShakeAmp);
        }
    }
    return true;
}

void ReadClampedField(const toml::table& tbl, const char* key, float& dst, float max_val) noexcept
{
    if (const auto* n = tbl.get(key))
    {
        dst = std::clamp(NodeAsFloat(*n).value_or(0.0F), 0.0F, max_val);
    }
}

bool ParseKeyframeTable(const toml::table& tbl, FeedbackStep& out) noexcept
{
    ReadClampedField(tbl, "low", out.low, 1.0F);
    ReadClampedField(tbl, "high", out.high, 1.0F);
    ReadClampedField(tbl, "trigger_left", out.trigger_left, 1.0F);
    ReadClampedField(tbl, "trigger_right", out.trigger_right, 1.0F);
    ReadClampedField(tbl, "shake_amp", out.shake_amp, kMaxShakeAmp);
    const toml::node* ms_node = tbl.get("duration_ms");
    if (ms_node == nullptr)
    {
        ms_node = tbl.get("ms");
    }
    if (ms_node == nullptr || ms_node->as_integer() == nullptr || ms_node->as_integer()->get() <= 0)
    {
        return false;
    }
    out.ms = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
        ms_node->as_integer()->get(), 1, static_cast<std::int64_t>(kMaxKeyframeMs)));
    return true;
}

bool ParseKeyframeNode(const toml::node& node, FeedbackStep& out) noexcept
{
    out = FeedbackStep{};
    if (const auto* arr = node.as_array())
    {
        return ParseKeyframeArray(*arr, out);
    }
    if (const auto* tbl = node.as_table())
    {
        return ParseKeyframeTable(*tbl, out);
    }
    return false;
}

bool ParseEnvelopeTable(const toml::table& tbl, HapticEnvelope& env) noexcept
{
    constexpr std::int64_t kMaxPriority = 255;
    constexpr std::int64_t kMaxCooldownMs = 10000;
    constexpr float kMaxIntensityScale = 2.0F;
    if (const auto* p = tbl.get_as<std::int64_t>("priority"))
    {
        env.priority =
            static_cast<std::uint8_t>(std::clamp<std::int64_t>(p->get(), 1, kMaxPriority));
    }
    if (const auto* c = tbl.get_as<std::int64_t>("cooldown_ms"))
    {
        env.cooldown_ms =
            static_cast<std::uint32_t>(std::clamp<std::int64_t>(c->get(), 0, kMaxCooldownMs));
    }
    if (const auto* s = tbl.get("intensity_scale"))
    {
        env.intensity_scale = std::clamp(NodeAsFloat(*s).value_or(1.0F), 0.0F, kMaxIntensityScale);
    }
    if (const auto* d = tbl.get_as<bool>("duck_background"))
    {
        env.duck_background = d->get();
    }
    const auto* kf = tbl.get_as<toml::array>("keyframes");
    if (kf == nullptr || kf->empty())
    {
        return false;
    }
    std::size_t n = 0U;
    for (const auto& item : *kf)
    {
        if (n >= HapticEnvelope::kMaxKeyframes)
        {
            break;
        }
        FeedbackStep step{};
        if (!ParseKeyframeNode(item, step))
        {
            return false;
        }
        env.keyframes[n++] = step;
    }
    env.keyframe_count = static_cast<std::uint8_t>(n);
    return n > 0U;
}

} // namespace

std::uint32_t HapticEnvelope::TotalDurationMs() const noexcept
{
    std::uint32_t total = 0U;
    for (std::size_t i = 0U; i < keyframe_count && i < kMaxKeyframes; ++i)
    {
        total += keyframes[i].ms;
    }
    return total;
}

FeedbackStep HapticEnvelope::SampleAt(std::uint64_t elapsed_ms, float scale) const noexcept
{
    if (keyframe_count == 0U || scale <= 0.0F)
    {
        return FeedbackStep{};
    }
    const float effective = std::max(0.0F, scale * intensity_scale);
    std::uint64_t cursor = 0U;
    for (std::size_t i = 0U; i < keyframe_count && i < kMaxKeyframes; ++i)
    {
        const FeedbackStep& cur = keyframes[i];
        if (elapsed_ms < cursor + cur.ms)
        {
            return FeedbackStep{
                .low = std::clamp(cur.low * effective, 0.0F, 1.0F),
                .high = std::clamp(cur.high * effective, 0.0F, 1.0F),
                .trigger_left = std::clamp(cur.trigger_left * effective, 0.0F, 1.0F),
                .trigger_right = std::clamp(cur.trigger_right * effective, 0.0F, 1.0F),
                .shake_amp = std::clamp(cur.shake_amp * effective, 0.0F, kMaxShakeAmp),
                .ms = static_cast<std::uint32_t>((cursor + cur.ms) - elapsed_ms),
            };
        }
        cursor += cur.ms;
    }
    return FeedbackStep{};
}

const HapticEnvelope& GetDefaultHapticProfile(HapticProfileID id) noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    return idx < kDefaultProfiles.size() ? kDefaultProfiles[idx] : kDefaultProfiles[0];
}

const HapticEnvelope* FindDefaultHapticProfile(std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < kProfileNames.size(); ++i)
    {
        if (kProfileNames[i] == name)
        {
            return &kDefaultProfiles[i];
        }
    }
    return nullptr;
}

void HapticProfileRegistry::LoadDefaults() noexcept
{
    profiles = kDefaultProfiles;
    has_cue_override.fill(false);
    cue_overrides = {};
}

const HapticEnvelope& HapticProfileRegistry::GetProfile(HapticProfileID id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    return idx < profiles.size() ? profiles[idx] : profiles[0];
}

const HapticEnvelope* HapticProfileRegistry::FindProfile(std::string_view name) const noexcept
{
    for (std::size_t i = 0U; i < kProfileNames.size(); ++i)
    {
        if (kProfileNames[i] == name)
        {
            return &profiles[i];
        }
    }
    return nullptr;
}

namespace
{

void SetTOMLError(std::string* error, std::string_view message)
{
    if (error != nullptr)
    {
        *error = std::string(message);
    }
}

bool LoadHapticProfileSection(const toml::table& prof_tbl, HapticProfileRegistry& out,
                              std::string* error)
{
    for (const auto& [key, node] : prof_tbl)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        for (std::size_t i = 0U; i < kProfileNames.size(); ++i)
        {
            if (kProfileNames[i] != key.str())
            {
                continue;
            }
            HapticEnvelope env = out.profiles[i];
            if (!ParseEnvelopeTable(*tbl, env))
            {
                SetTOMLError(error, "invalid haptic profile entry");
                return false;
            }
            out.profiles[i] = env;
            break;
        }
    }
    return true;
}

bool LoadHapticCueSection(const toml::table& cue_tbl, HapticProfileRegistry& out,
                          std::string* error)
{
    for (const auto& [key, node] : cue_tbl)
    {
        const auto* tbl = node.as_table();
        if (tbl == nullptr)
        {
            continue;
        }
        for (const auto& [alias, cue] : kCueNameAliases)
        {
            if (alias != key.str())
            {
                continue;
            }
            HapticEnvelope env{};
            env.category = GetFeedbackPattern(cue).category;
            env.priority = GetFeedbackPattern(cue).priority;
            env.cooldown_ms = GetFeedbackPattern(cue).cooldown_ms;
            if (!ParseEnvelopeTable(*tbl, env))
            {
                SetTOMLError(error, "invalid haptic cue override entry");
                return false;
            }
            const auto idx = static_cast<std::size_t>(cue);
            out.cue_overrides[idx] = env;
            out.has_cue_override[idx] = true;
            break;
        }
    }
    return true;
}

} // namespace

bool LoadHapticProfilesTOML(std::string_view text, HapticProfileRegistry& out, std::string* error)
{
    out.LoadDefaults();
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        SetTOMLError(error, parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    const auto* schema = root.get_as<std::int64_t>("schema");
    if (schema == nullptr || schema->get() != kHapticTOMLSchemaVersion)
    {
        SetTOMLError(error, "haptic profile TOML requires schema = 1");
        return false;
    }
    if (const auto* prof_tbl = root["profiles"].as_table();
        prof_tbl != nullptr && !LoadHapticProfileSection(*prof_tbl, out, error))
    {
        return false;
    }
    if (const auto* cue_tbl = root["cues"].as_table();
        cue_tbl != nullptr && !LoadHapticCueSection(*cue_tbl, out, error))
    {
        return false;
    }
    return true;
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
    std::uint32_t mask = runtime::kFeedbackMaskMod;
    if (m_settings.combat)
    {
        mask |= runtime::kFeedbackMaskCombat;
    }
    if (m_settings.field)
    {
        mask |= runtime::kFeedbackMaskField | runtime::kFeedbackMaskMinigame;
    }
    if (m_settings.menu_ui)
    {
        mask |= runtime::kFeedbackMaskMenuUI;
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

bool CFeedbackMixer::IsTriggerEligible(const runtime::FeedbackEvent& event,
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
                                      runtime::FeedbackCueID cue, const FeedbackPattern& pattern,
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

namespace
{

bool IsCooldownElapsed(bool fired, std::uint64_t last_ms, std::uint64_t now_ms,
                       std::uint32_t cooldown_ms) noexcept
{
    return !fired || now_ms < last_ms || (now_ms - last_ms) >= cooldown_ms;
}

void SubmitEnvelopeWaveform(IFeedbackSink& sink, std::span<const FeedbackStep> steps, float clamped,
                            int master_strength) noexcept
{
    constexpr float kMaxAmplitude = 255.0F;
    constexpr long kMaxAmplitudeLong = 255L;
    std::array<std::uint32_t, HapticEnvelope::kMaxKeyframes> durations{};
    std::array<std::uint8_t, HapticEnvelope::kMaxKeyframes> amps{};
    const float master_scale = static_cast<float>(master_strength) / 100.0F;
    for (std::size_t i = 0U; i < steps.size(); ++i)
    {
        durations[i] = steps[i].ms;
        const float peak = std::max(steps[i].low, steps[i].high) * clamped * master_scale;
        amps[i] = static_cast<std::uint8_t>(
            std::clamp(std::lround(peak * kMaxAmplitude), 0L, kMaxAmplitudeLong));
    }
    (void)sink.SetWaveform(std::span<const std::uint32_t>(durations.data(), steps.size()),
                           std::span<const std::uint8_t>(amps.data(), steps.size()));
}

std::span<const FeedbackStep>
CopyEnvelopeSteps(const HapticEnvelope& env,
                  std::array<FeedbackStep, HapticEnvelope::kMaxKeyframes>& dst) noexcept
{
    const std::size_t n = std::min<std::size_t>(env.keyframe_count, HapticEnvelope::kMaxKeyframes);
    std::copy_n(env.keyframes.begin(), n, dst.begin());
    return {dst.data(), n};
}

bool IsEnvelopeActive(const HapticEnvelope& env, const FeedbackSettings& settings, bool category_ok,
                      float clamped) noexcept
{
    const bool any_output = settings.master_strength != 0 || settings.screen_shake != 0;
    return any_output && env.keyframe_count > 0U && category_ok && clamped > 0.0F;
}

struct CueRecord
{
    bool fired = false;
    std::uint64_t last_ms = 0U;
};

CueRecord NextCueRecord(bool prev_fired, std::uint64_t prev_ms, bool triggered,
                        std::uint64_t now_ms) noexcept
{
    return {prev_fired || triggered, triggered ? now_ms : prev_ms};
}

bool HasCueOverride(const HapticProfileRegistry* profiles, std::size_t cue_index) noexcept
{
    return profiles != nullptr && profiles->has_cue_override[cue_index];
}

bool CanTriggerCueOverride(bool category_ok, bool cooled, float scaled) noexcept
{
    return category_ok && cooled && scaled > 0.0F;
}

bool ShouldFlushAdvance(bool any_advanced, bool any_expired) noexcept
{
    return any_advanced || any_expired;
}

} // namespace

bool CFeedbackMixer::Trigger(const runtime::FeedbackEvent& event, std::uint64_t now_ms) noexcept
{
    if (!IsTriggerEligible(event, now_ms))
    {
        return false;
    }
    const auto cue_index = static_cast<std::size_t>(event.cue);
    if (HasCueOverride(m_profiles, cue_index))
    {
        const HapticEnvelope& env = m_profiles->cue_overrides[cue_index];
        const bool cooled = IsCooldownElapsed(m_cue_fired[cue_index], m_last_cue_ms[cue_index],
                                              now_ms, env.cooldown_ms);
        const float scaled = std::clamp(event.intensity, 0.0F, 1.0F);
        if (!CanTriggerCueOverride(CategoryEnabled(env.category), cooled, scaled))
        {
            return false;
        }
        const bool ok = TriggerEnvelope(env, scaled, now_ms);
        const CueRecord rec =
            NextCueRecord(m_cue_fired[cue_index], m_last_cue_ms[cue_index], ok, now_ms);
        m_cue_fired[cue_index] = rec.fired;
        m_last_cue_ms[cue_index] = rec.last_ms;
        return ok;
    }
    const FeedbackPattern pattern = GetFeedbackPattern(event.cue);
    const AdvanceResult adv = AdvanceChannels(now_ms);
    const bool is_impact = IsImpactCue(event.cue);
    ChannelState& channel = is_impact ? m_impact : m_bed;
    float intensity = std::clamp(event.intensity, 0.0F, 1.0F);
    const bool blocked = IsChannelBlocked(channel, is_impact, event.cue, pattern, now_ms);
    if (blocked || intensity <= 0.0F)
    {
        const CueRecord rec =
            NextCueRecord(m_cue_fired[cue_index], m_last_cue_ms[cue_index], !blocked, now_ms);
        m_cue_fired[cue_index] = rec.fired;
        m_last_cue_ms[cue_index] = rec.last_ms;
        if (ShouldFlushAdvance(adv.any_advanced, adv.any_expired))
        {
            FlushOutput(now_ms, false);
        }
        return false;
    }
    m_cue_fired[cue_index] = true;
    m_last_cue_ms[cue_index] = now_ms;
    intensity =
        event.cue == Cue::OutgoingHit ? ApplyOutgoingComboStreak(intensity, now_ms) : intensity;
    StartChannel(channel, pattern.steps, pattern.priority, intensity, event.style, now_ms);
    FlushOutput(now_ms, true);
    return true;
}

bool CFeedbackMixer::TriggerEnvelope(const HapticEnvelope& env, float intensity,
                                     std::uint64_t now_ms) noexcept
{
    constexpr std::uint8_t kImpactPriorityFloor = 4U;
    const float clamped = std::clamp(intensity * env.intensity_scale, 0.0F, 1.0F);
    if (!IsEnvelopeActive(env, m_settings, CategoryEnabled(env.category), clamped))
    {
        return false;
    }
    const AdvanceResult adv = AdvanceChannels(now_ms);
    const std::uint8_t priority = env.priority > 0U ? env.priority : kDefaultEnvelopePriority;
    const bool is_impact = env.duck_background || priority >= kImpactPriorityFloor;
    ChannelState& channel = is_impact ? m_impact : m_bed;
    const bool blocked = channel.active && priority < channel.priority;
    if (blocked && (adv.any_advanced || adv.any_expired))
    {
        FlushOutput(now_ms, false);
    }
    if (blocked)
    {
        return false;
    }
    const auto steps = CopyEnvelopeSteps(env, is_impact ? m_custom_envelope : m_bed_envelope);
    StartChannel(channel, steps, priority, clamped, 0U, now_ms);
    channel.duck_background = env.duck_background;
    if (m_sink != nullptr && steps.size() > 1U)
    {
        SubmitEnvelopeWaveform(*m_sink, steps, clamped, m_settings.master_strength);
    }
    FlushOutput(now_ms, true);
    return true;
}

bool CFeedbackMixer::TriggerProfile(std::string_view name, float intensity,
                                    std::uint8_t priority_override, std::uint64_t now_ms) noexcept
{
    const HapticEnvelope* env =
        m_profiles != nullptr ? m_profiles->FindProfile(name) : FindDefaultHapticProfile(name);
    if (env == nullptr)
    {
        return false;
    }
    HapticEnvelope copy = *env;
    if (priority_override > 0U)
    {
        copy.priority = priority_override;
    }
    return TriggerEnvelope(copy, intensity, now_ms);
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
    channel.duck_background = false;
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

void CFeedbackMixer::UpdateDuckGain(std::uint64_t now_ms) noexcept
{
    if (!m_settings.audio_ducking)
    {
        m_duck_gain = 1.0F;
        m_duck_clock_valid = false;
        return;
    }
    const float target =
        (m_impact.active && m_impact.duck_background) ? kAudioDuckTargetGain : 1.0F;
    if (!m_duck_clock_valid)
    {
        m_last_duck_ms = now_ms;
        m_duck_clock_valid = true;
    }
    const std::uint64_t raw_dt = now_ms >= m_last_duck_ms ? (now_ms - m_last_duck_ms) : 0U;
    m_last_duck_ms = now_ms;
    const auto dt_ms = static_cast<float>(std::min(raw_dt, kMaxDuckStepMs));
    if (dt_ms <= 0.0F)
    {
        return;
    }
    const float tau_ms = target < m_duck_gain ? kAudioDuckAttackMs : kAudioDuckReleaseMs;
    const float alpha = std::clamp(dt_ms / tau_ms, 0.0F, 1.0F);
    m_duck_gain += (target - m_duck_gain) * alpha;
    constexpr float kSnapEps = 0.0005F;
    if (std::fabs(target - m_duck_gain) <= kSnapEps)
    {
        m_duck_gain = target;
    }
}

void CFeedbackMixer::FlushOutput(std::uint64_t now_ms, bool force_motors) noexcept
{
    UpdateDuckGain(now_ms);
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
    const float bed_scale = (m_impact.active && m_impact.duck_background)
                                ? master_scale * kDuckBedFactor
                                : master_scale;
    MixChannelOutput(m_impact, master_scale, now_ms, low, high, trig_l, trig_r, ms);
    MixChannelOutput(m_bed, bed_scale, now_ms, low, high, trig_l, trig_r, ms);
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
        UpdateDuckGain(now_ms);
        return;
    }
    const AdvanceResult adv = AdvanceChannels(now_ms);
    if (!m_impact.active && !m_bed.active)
    {
        UpdateDuckGain(now_ms);
        ClearChannelsAndStopSink();
        return;
    }
    if (adv.any_advanced || adv.any_expired)
    {
        FlushOutput(now_ms, false);
    }
    else
    {
        UpdateDuckGain(now_ms);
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
    m_duck_gain = 1.0F;
    m_duck_clock_valid = false;
    ClearChannelsAndStopSink();
}

} // namespace runtime
