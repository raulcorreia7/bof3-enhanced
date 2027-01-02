#include "engine/feedback/feedback.h"

#include "sdk/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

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

constexpr std::array kUICursorMove{FeedbackStep{0.00F, 0.12F, 0.0F, 0.0F, 0.0F, 16U}};
constexpr std::array kUICursorTab{FeedbackStep{0.00F, 0.16F, 0.0F, 0.0F, 0.0F, 18U}};
constexpr std::array kUIPanelOpen{FeedbackStep{0.00F, 0.18F, 0.0F, 0.0F, 0.0F, 32U}};
constexpr std::array kUIConfirm{FeedbackStep{0.08F, 0.25F, 0.0F, 0.0F, 0.0F, 36U}};
constexpr std::array kUIPrimaryConfirm{FeedbackStep{0.12F, 0.30F, 0.0F, 0.0F, 0.0F, 42U}};
constexpr std::array kUITitleConfirm{
    FeedbackStep{0.22F, 0.40F, 0.0F, 0.0F, 0.0F, 45U},
    FeedbackStep{0.12F, 0.18F, 0.0F, 0.0F, 0.0F, 50U},
};
constexpr std::array kUICancel{FeedbackStep{0.16F, 0.06F, 0.0F, 0.0F, 0.0F, 34U}};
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
constexpr std::array kUISort{FeedbackStep{0.00F, 0.20F, 0.0F, 0.0F, 0.0F, 28U}};

constexpr std::array kParryBlock{
    FeedbackStep{0.00F, 0.78F, 0.18F, 0.46F, 0.40F, 22U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 24U},
    FeedbackStep{0.00F, 0.50F, 0.00F, 0.24F, 0.18F, 26U},
};
constexpr std::array kBlock{
    FeedbackStep{0.48F, 0.16F, 0.24F, 0.00F, 0.55F, 48U},
    FeedbackStep{0.20F, 0.06F, 0.00F, 0.00F, 0.18F, 34U},
};
constexpr std::array kCounter{
    FeedbackStep{0.34F, 0.20F, 0.36F, 0.00F, 0.40F, 34U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 34U},
    FeedbackStep{0.42F, 0.68F, 0.00F, 0.48F, 0.70F, 42U},
};
constexpr std::array kMiss{
    FeedbackStep{0.00F, 0.14F, 0.00F, 0.00F, 0.00F, 22U},
};
constexpr std::array kSpellImpact{
    FeedbackStep{0.46F, 0.56F, 0.20F, 0.20F, 0.85F, 55U},
    FeedbackStep{0.18F, 0.22F, 0.00F, 0.00F, 0.25F, 45U},
};
constexpr std::array kDragonRevert{
    FeedbackStep{0.52F, 0.44F, 0.28F, 0.28F, 0.65F, 85U},
    FeedbackStep{0.28F, 0.22F, 0.12F, 0.12F, 0.25F, 100U},
    FeedbackStep{0.12F, 0.06F, 0.00F, 0.00F, 0.00F, 68U},
};
constexpr std::array kSuperComboStep{
    FeedbackStep{0.34F, 0.40F, 0.00F, 0.22F, 0.40F, 34U},
};
constexpr std::array kFieldFootstep{
    FeedbackStep{0.00F, 0.08F, 0.00F, 0.00F, 0.00F, 16U},
};
constexpr std::array kFieldDash{
    FeedbackStep{0.00F, 0.16F, 0.00F, 0.00F, 0.00F, 20U},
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
    FeedbackStep{0.00F, 0.26F, 0.00F, 0.16F, 0.12F, 24U},
};

constexpr std::array kOutgoingHit{
    FeedbackStep{0.42F, 0.34F, 0.00F, 0.28F, 0.55F, 36U},
    FeedbackStep{0.14F, 0.08F, 0.00F, 0.00F, 0.15F, 34U},
};
constexpr std::array kOutgoingHeavyHit{
    FeedbackStep{0.64F, 0.48F, 0.00F, 0.38F, 1.15F, 50U},
    FeedbackStep{0.30F, 0.18F, 0.00F, 0.12F, 0.45F, 42U},
    FeedbackStep{0.12F, 0.04F, 0.00F, 0.00F, 0.15F, 34U},
};
constexpr std::array kIncomingHit{
    FeedbackStep{0.44F, 0.24F, 0.32F, 0.00F, 1.10F, 52U},
    FeedbackStep{0.18F, 0.08F, 0.00F, 0.00F, 0.24F, 36U},
};
constexpr std::array kIncomingHeavyHit{
    FeedbackStep{0.68F, 0.38F, 0.44F, 0.00F, 1.45F, 55U},
    FeedbackStep{0.32F, 0.16F, 0.18F, 0.00F, 0.55F, 48U},
    FeedbackStep{0.14F, 0.06F, 0.00F, 0.00F, 0.18F, 34U},
};
constexpr std::array kOutgoingCrit{
    FeedbackStep{0.80F, 0.68F, 0.00F, 0.45F, 1.75F, 45U},
    FeedbackStep{0.48F, 0.32F, 0.00F, 0.22F, 0.82F, 45U},
    FeedbackStep{0.16F, 0.06F, 0.00F, 0.00F, 0.24F, 34U},
};
constexpr std::array kIncomingCrit{
    FeedbackStep{0.88F, 0.52F, 0.55F, 0.00F, 2.05F, 50U},
    FeedbackStep{0.50F, 0.26F, 0.28F, 0.00F, 0.96F, 55U},
    FeedbackStep{0.20F, 0.08F, 0.00F, 0.00F, 0.28F, 36U},
};
constexpr std::array kSpellCast{FeedbackStep{0.26F, 0.48F, 0.15F, 0.15F, 0.45F, 130U}};
constexpr std::array kHpRegen{
    FeedbackStep{0.18F, 0.06F, 0.00F, 0.00F, 0.00F, 68U},
    FeedbackStep{0.26F, 0.10F, 0.00F, 0.00F, 0.00F, 85U},
    FeedbackStep{0.12F, 0.04F, 0.00F, 0.00F, 0.00F, 68U},
};
constexpr std::array kHeal{
    FeedbackStep{0.18F, 0.22F, 0.00F, 0.12F, 0.00F, 34U},
    FeedbackStep{0.00F, 0.00F, 0.00F, 0.00F, 0.00F, 34U},
    FeedbackStep{0.30F, 0.38F, 0.00F, 0.25F, 0.00F, 50U},
    FeedbackStep{0.14F, 0.18F, 0.00F, 0.08F, 0.00F, 34U},
};
constexpr std::array kApRestore{
    FeedbackStep{0.00F, 0.24F, 0.00F, 0.16F, 0.00F, 22U},
    FeedbackStep{0.00F, 0.12F, 0.00F, 0.08F, 0.00F, 20U},
};
constexpr std::array kApDrain{
    FeedbackStep{0.00F, 0.22F, 0.14F, 0.00F, 0.00F, 24U},
    FeedbackStep{0.00F, 0.10F, 0.06F, 0.00F, 0.00F, 24U},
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
constexpr std::array kPoisonTick{FeedbackStep{0.25F, 0.13F, 0.0F, 0.0F, 0.30F, 68U}};
constexpr std::array kHeartbeat{
    FeedbackStep{0.35F, 0.10F, 0.0F, 0.0F, 0.0F, 70U},
    FeedbackStep{0.00F, 0.00F, 0.0F, 0.0F, 0.0F, 90U},
    FeedbackStep{0.22F, 0.06F, 0.0F, 0.0F, 0.0F, 55U},
};
constexpr std::array kDragonShift{
    FeedbackStep{0.20F, 0.12F, 0.10F, 0.10F, 0.08F, 100U},
    FeedbackStep{0.42F, 0.28F, 0.25F, 0.25F, 0.20F, 100U},
    FeedbackStep{0.68F, 0.50F, 0.48F, 0.48F, 0.38F, 100U},
    FeedbackStep{1.00F, 0.92F, 0.90F, 0.90F, 1.00F, 85U},
    FeedbackStep{0.65F, 0.40F, 0.35F, 0.35F, 0.50F, 120U},
    FeedbackStep{0.25F, 0.12F, 0.00F, 0.00F, 0.12F, 100U},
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

constexpr std::array kChestOpen{FeedbackStep{0.18F, 0.42F, 0.0F, 0.0F, 0.0F, 105U}};
constexpr std::array kInteract{FeedbackStep{0.00F, 0.18F, 0.0F, 0.0F, 0.0F, 28U}};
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
constexpr std::uint32_t kCd50Ms = 50U;
constexpr std::uint32_t kCd55Ms = 55U;
constexpr std::uint32_t kCd60Ms = 60U;
constexpr std::uint32_t kCd65Ms = 65U;
constexpr std::uint32_t kCd70Ms = 70U;
constexpr std::uint32_t kCd75Ms = 75U;
constexpr std::uint32_t kCd80Ms = 80U;
constexpr std::uint32_t kCd90Ms = 90U;
constexpr std::uint32_t kCd100Ms = 100U;
constexpr std::uint32_t kCd110Ms = 110U;
constexpr std::uint32_t kCd120Ms = 120U;
constexpr std::uint32_t kCd140Ms = 140U;
constexpr std::uint32_t kCd150Ms = 150U;
constexpr std::uint32_t kCd180Ms = 180U;
constexpr std::uint32_t kCd200Ms = 200U;
constexpr std::uint32_t kCd250Ms = 250U;
constexpr std::uint32_t kCd300Ms = 300U;
constexpr std::uint32_t kCd400Ms = 400U;
constexpr std::uint32_t kCd500Ms = 500U;
constexpr std::uint32_t kCd600Ms = 600U;
constexpr std::uint32_t kCd1800Ms = 1800U;

constexpr std::uint16_t kApEventStatusMask = 2U;
constexpr std::uint16_t kBlockStatusMask = 1U;
constexpr std::uint16_t kCounterStatusMask = 2U;
constexpr float kPassiveRegenMaxIntensity = 0.65F;
constexpr float kHeavyDamageRatio = 0.40F;

constexpr std::array<FeedbackPattern, static_cast<std::size_t>(Cue::Count)> kFeedbackPatterns = {{
    {Cat::Combat, kPrio3, kCd80Ms, kSpellCast},
    {Cat::Combat, kPrio8, kCd500Ms, kDragonShift},
    {Cat::Combat, kPrio8, kCd300Ms, kBossRoar},
    {Cat::Minigame, kPrio6, kCd90Ms, kFishingBite},
    {Cat::Field, kPrio3, kCd120Ms, kChestOpen},
    {Cat::Combat, kPrio2, kCd1800Ms, kHeartbeat},
    {Cat::Combat, kPrio4, kCd100Ms, kOutgoingHit},
    {Cat::Combat, kPrio6, kCd120Ms, kOutgoingCrit},
    {Cat::Combat, kPrio5, kCd100Ms, kIncomingHit},
    {Cat::Combat, kPrio6, kCd120Ms, kIncomingCrit},
    {Cat::Combat, kPrio7, kCd120Ms, kPartyKO},
    {Cat::Combat, kPrio3, kCd180Ms, kHeal},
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
    {Cat::MenuUI, kPrio1, kCd50Ms, kUICursorMove},
    {Cat::MenuUI, kPrio1, kCd55Ms, kUICursorTab},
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
    {Cat::Combat, kPrio5, kCd80Ms, kParryBlock},
    {Cat::Combat, kPrio2, kCd60Ms, kMiss},
    {Cat::Combat, kPrio5, kCd65Ms, kSpellImpact},
    {Cat::Combat, kPrio7, kCd300Ms, kDragonRevert},
    {Cat::Combat, kPrio4, kCd35Ms, kSuperComboStep},
    {Cat::Field, kPrio1, kCd90Ms, kFieldFootstep},
    {Cat::Field, kPrio1, kCd75Ms, kFieldDash},
    {Cat::Field, kPrio3, kCd200Ms, kDoorWarp},
    {Cat::Field, kPrio3, kCd300Ms, kCampInn},
    {Cat::Minigame, kPrio4, kCd110Ms, kFishingNibble},
}};

namespace
{

FeedbackPattern ResolveEventPattern(const runtime::FeedbackEvent& event) noexcept
{
    FeedbackPattern pattern = GetFeedbackPattern(event.cue);
    const bool heavy_hit = (event.style & runtime::kFeedbackFlagSevere) != 0U ||
                           event.damage_ratio >= kHeavyDamageRatio;
    switch (event.cue)
    {
    case Cue::Heal:
        if (event.status_mask == kApEventStatusMask)
        {
            return {Cat::Combat, kPrio3, kCd90Ms, kApRestore};
        }
        if (event.spell_id == 0U && event.intensity <= kPassiveRegenMaxIntensity)
        {
            return {Cat::Combat, kPrio3, kCd600Ms, kHpRegen};
        }
        break;
    case Cue::PoisonTick:
        if (event.status_mask == kApEventStatusMask)
        {
            return {Cat::Combat, kPrio3, kCd100Ms, kApDrain};
        }
        break;
    case Cue::OutgoingHit:
        if (heavy_hit)
        {
            return {Cat::Combat, kPrio4, kCd110Ms, kOutgoingHeavyHit};
        }
        break;
    case Cue::IncomingHit:
        if (heavy_hit)
        {
            return {Cat::Combat, kPrio5, kCd110Ms, kIncomingHeavyHit};
        }
        break;
    case Cue::ParryBlock:
        if (event.status_mask == kBlockStatusMask)
        {
            return {Cat::Combat, kPrio5, kCd80Ms, kBlock};
        }
        if (event.status_mask == kCounterStatusMask)
        {
            return {Cat::Combat, kPrio5, kCd80Ms, kCounter};
        }
        break;
    default:
        break;
    }
    return pattern;
}

} // namespace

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
constexpr float kAudioDuckReleaseMs = 550.0F;
constexpr std::uint64_t kMaxDuckStepMs = 1000U;
constexpr std::uint32_t kMinErmLowPulseMs = 34U;

FeedbackStep RumbleStep(float low, float high, std::uint32_t ms) noexcept
{
    const auto unit = [](float value)
    { return std::isfinite(value) ? std::clamp(value, 0.0F, 1.0F) : 0.0F; };
    low = unit(low);
    high = unit(high);
    // Fold short pulses into the fast motor to avoid ERM stiction.
    if (ms < kMinErmLowPulseMs)
    {
        high = std::max(high, low);
        low = 0.0F;
    }
    return {.low = low, .high = high, .ms = std::min(ms, kMaxCustomRumbleMs)};
}

// Wall-clock envelopes preserve short impacts and their release across skipped frames.
float SpellDuckGain(float gain, std::uint64_t age, std::uint32_t duration_ms) noexcept
{
    constexpr auto kAttackMs = 50U;
    if (age >= duration_ms)
    {
        const float release = static_cast<float>(age - duration_ms) / kAudioDuckReleaseMs;
        return std::lerp(gain, 1.0F, release);
    }
    const float attack = static_cast<float>(std::min(kAttackMs, duration_ms));
    return std::lerp(1.0F, gain, std::min(1.0F, static_cast<float>(age) / attack));
}

constexpr bool ShouldDuckBackground(Cue cue, std::uint8_t style) noexcept
{
    switch (cue)
    {
    case Cue::OutgoingCrit:
    case Cue::IncomingCrit:
    case Cue::BossRoar:
    case Cue::DragonShift:
    case Cue::SpellImpact:
    case Cue::PartyKO:
    case Cue::Defeat:
    case Cue::EnemyDefeat:
        return true;
    case Cue::OutgoingHit:
    case Cue::IncomingHit:
        return (style & runtime::kFeedbackFlagSevere) != 0U;
    default:
        return false;
    }
}

// Smooth 1D gradient Perlin noise in [-1, 1] for organic camera trauma without harsh 16ms jitter.
float Perlin1D(std::uint32_t seed, float t) noexcept
{
    const float fl = std::floor(t);
    const auto i0 = static_cast<std::int32_t>(fl);
    const float f = t - fl;
    const float u = f * f * f * (f * ((f * 6.0F) - 15.0F) + 10.0F);
    const auto grad = [seed](std::int32_t idx, float dist) noexcept -> float
    {
        const std::uint32_t h = MixHash(seed ^ (static_cast<std::uint32_t>(idx) * 2654435761U));
        const float g = ((static_cast<float>(h & 0xFFFFU) / 32767.5F) - 1.0F);
        return g * dist;
    };
    const float n0 = grad(i0, f);
    const float n1 = grad(i0 + 1, f - 1.0F);
    return std::clamp((n0 + ((n1 - n0) * u)) * 1.85F, -1.0F, 1.0F);
}

} // namespace

void FeedbackMixer::Configure(const FeedbackSettings& settings) noexcept
{
    m_settings = settings;
    m_settings.master_strength = std::clamp(m_settings.master_strength, 0, kMaxPercent);
    m_settings.screen_shake = std::clamp(m_settings.screen_shake, 0, kMaxPercent);
    if (m_settings.master_strength == 0 && m_settings.screen_shake == 0 &&
        !m_settings.audio_ducking)
    {
        StopAll();
    }
    else if (m_spell_count > 0U)
    {
        FlushOutput(m_spell_sample_ms, false);
    }
    else if (m_settings.screen_shake == 0 && m_shake_nonzero && m_sink != nullptr)
    {
        m_sink->SetShake(0.0F, 0.0F);
        m_shake_nonzero = false;
    }
}

std::uint32_t FeedbackMixer::ActiveCategoryMask() const noexcept
{
    if (m_settings.master_strength == 0 && m_settings.screen_shake == 0 &&
        !m_settings.audio_ducking)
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

bool FeedbackMixer::CategoryEnabled(Cat category) const noexcept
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

std::uint8_t FeedbackMixer::ActivePriority() const noexcept
{
    const std::uint8_t impact_pri = m_impact.active ? m_impact.priority : 0U;
    const std::uint8_t bed_pri = m_bed.active ? m_bed.priority : 0U;
    const auto priority = std::max(impact_pri, bed_pri);
    return m_spell_count > 0U ? std::max(priority, GetFeedbackPattern(Cue::SpellImpact).priority)
                              : priority;
}

void FeedbackMixer::MixChannelOutput(const ChannelState& ch, float master_scale,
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

bool FeedbackMixer::IsTriggerEligible(const runtime::FeedbackEvent& event,
                                      std::uint64_t now_ms) const noexcept
{
    const auto cue_index = static_cast<std::size_t>(event.cue);
    if (cue_index >= kCueCount || (m_settings.master_strength == 0 &&
                                   m_settings.screen_shake == 0 && !m_settings.audio_ducking))
    {
        return false;
    }
    const FeedbackPattern pattern = ResolveEventPattern(event);
    if (pattern.steps.empty() || !CategoryEnabled(pattern.category))
    {
        return false;
    }
    return !m_cue_fired[cue_index] || now_ms < m_last_cue_ms[cue_index] ||
           (now_ms - m_last_cue_ms[cue_index]) >= pattern.cooldown_ms;
}

float FeedbackMixer::ApplyOutgoingComboStreak(float intensity, std::uint64_t now_ms) noexcept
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

bool FeedbackMixer::IsChannelBlocked(const ChannelState& channel, bool is_impact,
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

bool FeedbackMixer::Trigger(const runtime::FeedbackEvent& event, std::uint64_t now_ms) noexcept
{
    if (!IsTriggerEligible(event, now_ms))
    {
        return false;
    }
    const auto cue_index = static_cast<std::size_t>(event.cue);
    const FeedbackPattern pattern = ResolveEventPattern(event);
    const AdvanceResult adv = AdvanceChannels(now_ms);
    const bool is_impact = IsImpactCue(event.cue);
    ChannelState& channel = is_impact ? m_impact : m_bed;
    float intensity = std::clamp(event.intensity, 0.0F, 1.0F);
    const bool blocked = IsChannelBlocked(channel, is_impact, event.cue, pattern, now_ms);
    if (blocked || intensity <= 0.0F)
    {
        if (adv.any_advanced || adv.any_expired)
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
    if (is_impact && ShouldDuckBackground(event.cue, event.style))
    {
        channel.duck_background = true;
    }
    FlushOutput(now_ms, true);
    return true;
}

bool FeedbackMixer::TriggerSpell(const SpellFeedback& feedback, std::uint64_t now_ms) noexcept
{
    if (!m_settings.combat)
    {
        return false;
    }
    SpellVoice voice{.start_ms = now_ms, .duration_ms = feedback.duration_ms};
    if (m_settings.master_strength > 0 && feedback.rumble_ms > 0U)
    {
        voice.pulse = RumbleStep(feedback.rumble_low, feedback.rumble_high, feedback.rumble_ms);
    }
    if (m_settings.screen_shake > 0 && std::isfinite(feedback.camera_trauma))
    {
        voice.pulse.shake_amp = std::clamp(feedback.camera_trauma, 0.0F, 1.0F);
    }
    if (m_settings.audio_ducking && std::isfinite(feedback.audio_duck_db) &&
        feedback.audio_duck_db < 0.0F)
    {
        voice.gain = std::pow(10.0F, feedback.audio_duck_db / 20.0F);
    }
    const bool rumble = voice.pulse.low > 0.0F || voice.pulse.high > 0.0F;
    if (!rumble &&
        (voice.duration_ms == 0U || (voice.pulse.shake_amp == 0.0F && voice.gain == 1.0F)))
    {
        return false;
    }
    AdvanceChannels(now_ms);
    MixSpells(now_ms);
    if (m_spell_count == 0U)
    {
        m_spell_start_ms = now_ms;
    }
    // All authored phases share combat priority. Retire the oldest at saturation.
    if (m_spell_count == m_spells.size())
    {
        std::ranges::rotate(m_spells, m_spells.begin() + 1);
        --m_spell_count;
    }
    m_spells[m_spell_count++] = voice;
    FlushOutput(now_ms, rumble);
    return true;
}

void FeedbackMixer::MixSpells(std::uint64_t now_ms) noexcept
{
    m_spell_sample_ms = now_ms;
    m_spell_pulse = {};
    m_spell_gain = 1.0F;
    if (!m_settings.combat)
    {
        m_spell_count = 0U;
    }
    std::size_t active = 0;
    for (const auto& voice : std::span(m_spells).first(m_spell_count))
    {
        const auto age = now_ms - std::min(now_ms, voice.start_ms);
        const auto& pulse = voice.pulse;
        const bool rumbling = m_settings.master_strength > 0 && age < pulse.ms &&
                              (pulse.low > 0.0F || pulse.high > 0.0F);
        if (rumbling)
        {
            m_spell_pulse.low = std::max(m_spell_pulse.low, pulse.low);
            m_spell_pulse.high = std::max(m_spell_pulse.high, pulse.high);
            m_spell_pulse.ms =
                std::max(m_spell_pulse.ms, pulse.ms - static_cast<std::uint32_t>(age));
        }
        const bool shaking =
            m_settings.screen_shake > 0 && age < voice.duration_ms && pulse.shake_amp > 0.0F;
        if (shaking)
        {
            const float remaining =
                1.0F - static_cast<float>(age) / static_cast<float>(voice.duration_ms);
            m_spell_pulse.shake_amp += pulse.shake_amp * remaining;
        }
        const bool ducking =
            m_settings.audio_ducking && voice.gain < 1.0F && voice.duration_ms > 0U &&
            age < voice.duration_ms + static_cast<std::uint64_t>(kAudioDuckReleaseMs);
        if (ducking)
        {
            m_spell_gain =
                std::min(m_spell_gain, SpellDuckGain(voice.gain, age, voice.duration_ms));
        }
        if (rumbling || shaking || ducking)
        {
            m_spells[active++] = voice;
        }
    }
    m_spell_count = active;
}

float FeedbackMixer::ActiveDuckGain() const noexcept
{
    return std::min(m_duck_gain, m_spell_gain);
}

bool FeedbackMixer::TriggerCustom(float low, float high, std::uint32_t ms, std::uint8_t priority,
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
    m_custom_step = RumbleStep(low, high, ms);
    StartChannel(m_impact, std::span<const FeedbackStep>(&m_custom_step, 1U), priority, 1.0F, 0U,
                 now_ms);
    FlushOutput(now_ms, true);
    return true;
}

bool FeedbackMixer::Preview(std::uint64_t now_ms) noexcept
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

void FeedbackMixer::StartChannel(ChannelState& channel, std::span<const FeedbackStep> steps,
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

FeedbackMixer::AdvanceResult FeedbackMixer::AdvanceChannels(std::uint64_t now_ms) noexcept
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

void FeedbackMixer::ApplyCompositeShake(std::uint64_t now_ms) noexcept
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
    const float scale = static_cast<float>(m_settings.screen_shake) / kMaxPercent;
    const float trauma = std::min(m_spell_pulse.shake_amp, 1.0F);
    const float authored = kMaxShakeAmp * trauma * trauma * scale;
    if (chosen == nullptr && authored == 0.0F)
    {
        if (m_shake_nonzero)
        {
            m_sink->SetShake(0.0F, 0.0F);
            m_shake_nonzero = false;
        }
        return;
    }
    constexpr float kNoiseFreqPerMs = 0.035F;
    constexpr float kVerticalBias = 0.72F;
    constexpr float kGroundedBias = 0.35F;
    float amp = authored;
    float bias = kGroundedBias;
    auto seed = MixHash(static_cast<std::uint32_t>(Cue::SpellImpact));
    float sample_t =
        static_cast<float>(now_ms - std::min(now_ms, m_spell_start_ms)) * kNoiseFreqPerMs;
    if (chosen != nullptr)
    {
        const auto& step = chosen->steps[chosen->step_index];
        const float elapsed = static_cast<float>(now_ms - std::min(now_ms, chosen->step_start_ms));
        const float remaining = 1.0F - std::min(1.0F, elapsed / static_cast<float>(step.ms));
        const auto profile = ResolveStyleProfile(chosen->style);
        const float base = step.shake_amp * profile.shake_mul * scale * chosen->intensity *
                           (remaining * remaining);
        if (base >= authored)
        {
            amp = std::min(base, kMaxShakeAmp);
            bias = kVerticalBias;
            seed = chosen->shake_seed;
            sample_t = elapsed * kNoiseFreqPerMs + static_cast<float>(chosen->step_index) * 3.17F;
        }
    }
    const float dx = Perlin1D(seed, sample_t) * amp;
    const float dy = Perlin1D(seed ^ 0x9E3779B9U, sample_t + 17.3F) * (amp * bias);
    m_sink->SetShake(dx, dy);
    m_shake_nonzero = (dx != 0.0F || dy != 0.0F);
}

void FeedbackMixer::UpdateDuckGain(std::uint64_t now_ms) noexcept
{
    if (!m_settings.audio_ducking)
    {
        m_duck_gain = 1.0F;
        m_duck_clock_valid = false;
        if (m_sink != nullptr)
        {
            m_sink->SetAudioDuckGain(1.0F);
        }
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
    if (dt_ms > 0.0F)
    {
        const float tau_ms = target < m_duck_gain ? kAudioDuckAttackMs : kAudioDuckReleaseMs;
        const float alpha = std::clamp(dt_ms / tau_ms, 0.0F, 1.0F);
        m_duck_gain += (target - m_duck_gain) * alpha;
        constexpr float kSnapEps = 0.0005F;
        if (std::fabs(target - m_duck_gain) <= kSnapEps)
        {
            m_duck_gain = target;
        }
    }
    if (m_sink != nullptr)
    {
        m_sink->SetAudioDuckGain(ActiveDuckGain());
    }
}

void FeedbackMixer::FlushOutput(std::uint64_t now_ms, bool force_motors) noexcept
{
    MixSpells(now_ms);
    UpdateDuckGain(now_ms);
    if (!IsActive())
    {
        ClearChannelsAndStopSink(false);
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
    low = std::max(low, ToMotor(m_spell_pulse.low, master_scale));
    high = std::max(high, ToMotor(m_spell_pulse.high, master_scale));
    const auto pulse_ms = std::max(ms, m_spell_pulse.ms);
    const auto motor_ms = low > 0U ? std::max(pulse_ms, kMinErmLowPulseMs) : pulse_ms;
    const bool motors_changed = low != m_last_low || high != m_last_high;
    const bool triggers_changed = trig_l != m_last_trig_l || trig_r != m_last_trig_r;
    if (force_motors || motors_changed)
    {
        (void)m_sink->SetMotors(low, high, motor_ms);
    }
    if (force_motors || triggers_changed)
    {
        (void)m_sink->SetTriggers(trig_l, trig_r, ms);
    }
    m_last_low = low;
    m_last_high = high;
    m_last_trig_l = trig_l;
    m_last_trig_r = trig_r;
    ApplyCompositeShake(now_ms);
}

void FeedbackMixer::Step(std::uint64_t now_ms) noexcept
{
    if (!IsActive())
    {
        UpdateDuckGain(now_ms);
        return;
    }
    const AdvanceResult adv = AdvanceChannels(now_ms);
    if (m_spell_count > 0U || adv.any_advanced || adv.any_expired)
    {
        FlushOutput(now_ms, false);
    }
    else
    {
        UpdateDuckGain(now_ms);
        ApplyCompositeShake(now_ms);
    }
}

void FeedbackMixer::ClearChannelsAndStopSink(bool reset_audio_duck) noexcept
{
    m_impact = ChannelState{};
    m_bed = ChannelState{};
    m_spell_count = 0U;
    m_spell_pulse = {};
    m_spell_gain = 1.0F;
    m_last_low = 0U;
    m_last_high = 0U;
    m_last_trig_l = 0U;
    m_last_trig_r = 0U;
    m_shake_nonzero = false;
    if (m_sink != nullptr)
    {
        m_sink->StopAll();
        if (!reset_audio_duck)
        {
            m_sink->SetAudioDuckGain(ActiveDuckGain());
        }
    }
}

void FeedbackMixer::StopAll() noexcept
{
    m_outgoing_hit_seen = false;
    m_last_outgoing_hit_ms = 0U;
    m_combo_streak = 0U;
    m_duck_gain = 1.0F;
    m_duck_clock_valid = false;
    if (m_sink != nullptr)
    {
        m_sink->SetAudioDuckGain(1.0F);
    }
    ClearChannelsAndStopSink(true);
}

} // namespace runtime
