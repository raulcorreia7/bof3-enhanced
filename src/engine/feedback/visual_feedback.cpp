#include "engine/feedback/visual_feedback.h"

#include "console/gpu/scene.h"

#include "engine/feedback/mechanic_catalog.h"
#include "platform/video/render_overrides.h"
#include "platform/video/video.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"
#include "runtime/feedback.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>

namespace runtime
{
namespace
{

constexpr float kDefaultCenterX = 160.0F;
constexpr float kDefaultCenterY = 120.0F;
constexpr float kUpAngle = -std::numbers::pi_v<float> * 0.5F;
constexpr float kPi = std::numbers::pi_v<float>;

// StatusFlags bits matching decomp character.h.
constexpr std::uint16_t kStatusParalyzed = 1U << 2U;
constexpr std::uint16_t kStatusBlind = 1U << 3U;
constexpr std::uint16_t kStatusSilenced = 1U << 4U;
constexpr std::uint16_t kStatusConfused = 1U << 5U;
constexpr std::uint16_t kStatusSleeping = 1U << 6U;
constexpr std::uint16_t kStatusPoisoned = 1U << 7U;
constexpr std::uint16_t kStatusPetrified = 1U << 8U;
constexpr std::uint16_t kStatusEgg = 1U << 11U;

// Shared limits and decoding helpers.
constexpr std::size_t kMaxBurstCount = 10U;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr std::uint32_t kGeneIdShift = 16U;
constexpr std::uint32_t kGeneCountShift = 8U;
constexpr std::uint8_t kWeretigerFormId = 25U;
constexpr std::uint8_t kStanceHintMin = 10U;
constexpr std::uint8_t kStanceHintPillar = 11U;
constexpr std::uint32_t kHintBuffDefense = 1U;
constexpr std::uint32_t kHintBuffSpeed = 2U;
constexpr std::uint32_t kHintBuffMind = 3U;
constexpr std::uint16_t kHealPresetId = 70U;
constexpr std::uint16_t kRevivePresetId = 76U;
constexpr std::uint16_t kStatusRecoverPresetId = 75U;
constexpr std::uint32_t kPresetImpulseRgb = 0xFFE4A8U;

// One emitter shape; per-event fields (origin, count) are bound by MakeEmit.
struct BurstTuning
{
    platform::gfx::ParticleKind kind;
    platform::gfx::ParticleLayer layer;
    float spread_x;
    float spread_y;
    float speed;
    float size;
    float life_sec;
    float emissive;
    std::uint32_t color_rgb;
    std::uint32_t end_color_rgb;
    float alpha_scale;
    float dir_angle_rad;
    float cone_half_angle_rad;
    float gravity;
    float drag;
    bool velocity_aligned = false;
    bool world_anchored = false;
};

struct ImpulseTuning
{
    std::uint32_t rgb;
    float radius;
    float peak;
    float duration_sec;
};

struct PillarTuning
{
    platform::gfx::PigmentPair pigment;
    std::size_t beam_count;
    float beam_alpha;
    float emissive;
    bool world_anchored;
};

struct CascadeTuning
{
    platform::gfx::PigmentPair pigment;
    std::size_t beam_count;
    float beam_alpha;
    float emissive;
};

struct MoteTuning
{
    platform::gfx::ParticleKind kind;
    platform::gfx::PigmentPair pigment;
    float gravity;
    float speed;
    float life_sec;
    float alpha_scale;
    float emissive;
};

// Basic hit and combo-step bursts.
constexpr BurstTuning kBasicHitBurst{platform::gfx::ParticleKind::ShimmerGlint,
                                     platform::gfx::ParticleLayer::Effect,
                                     0.020F,
                                     0.018F,
                                     0.32F,
                                     0.34F,
                                     0.22F,
                                     0.60F,
                                     0xFFD888U,
                                     0xD8762CU,
                                     0.82F,
                                     kUpAngle,
                                     1.15F,
                                     0.95F,
                                     3.8F,
                                     true};
constexpr BurstTuning kBasicCritBurst{platform::gfx::ParticleKind::ShimmerGlint,
                                      platform::gfx::ParticleLayer::Effect,
                                      0.024F,
                                      0.020F,
                                      0.42F,
                                      0.46F,
                                      0.28F,
                                      0.88F,
                                      0xFFF4C8U,
                                      0xFF6A28U,
                                      0.92F,
                                      kUpAngle,
                                      1.15F,
                                      0.95F,
                                      3.8F,
                                      true};
constexpr float kBasicHitCount = 4.0F;
constexpr float kBasicCritCount = 6.0F;
constexpr float kComboStepGain = 0.12F;
constexpr int kComboStepCap = 6;

struct BasicHitExtras
{
    ImpulseTuning impulse;
    float glimmer_size;
    float wave_intensity;
    float wave_radius;
};

constexpr ImpulseTuning kBasicPlainImpulse{0xFFD888U, 34.0F, 0.11F, 0.14F};
constexpr BasicHitExtras kBasicCritExtras{{0xFFF4C8U, 52.0F, 0.26F, 0.24F}, 0.44F, 0.88F, 56.0F};
constexpr BasicHitExtras kBasicComboExtras{{0xFFD888U, 40.0F, 0.16F, 0.16F}, 0.36F, 0.55F, 42.0F};
constexpr float kBasicExtrasCascadeEmissive = 0.72F;
constexpr int kBasicGlimmerCap = 4;

// Parry flash.
constexpr BurstTuning kParryBurst{platform::gfx::ParticleKind::FrostShard,
                                  platform::gfx::ParticleLayer::EffectFront,
                                  0.018F,
                                  0.018F,
                                  0.42F,
                                  0.36F,
                                  0.26F,
                                  0.55F,
                                  0xE8F6FFU,
                                  0x6CA8E8U,
                                  0.86F,
                                  0.0F,
                                  0.52F,
                                  0.80F,
                                  4.2F,
                                  true};
constexpr ImpulseTuning kParryImpulse{0xB8E4FFU, 36.0F, 0.13F, 0.14F};
constexpr float kParryDirLeft = -0.45F;
constexpr float kParryDirRight = -2.69F;
constexpr std::uint8_t kParryLeftSlotLimit = 3U;
constexpr std::size_t kParryMinCount = 3U;
constexpr int kParryCountPerLevel = 3;

// Dragon shift and revert bursts.
constexpr BurstTuning kDragonShiftBurst{platform::gfx::ParticleKind::AuraMote,
                                        platform::gfx::ParticleLayer::EffectFront,
                                        0.055F,
                                        0.050F,
                                        0.40F,
                                        0.86F,
                                        0.38F,
                                        0.62F,
                                        0U,
                                        0U,
                                        0.72F,
                                        kUpAngle,
                                        kPi,
                                        0.0F,
                                        3.2F};
constexpr BurstTuning kDragonRevertBurst{platform::gfx::ParticleKind::ShimmerGlint,
                                         platform::gfx::ParticleLayer::EffectFront,
                                         0.055F,
                                         0.050F,
                                         0.22F,
                                         0.66F,
                                         0.30F,
                                         0.28F,
                                         0U,
                                         0U,
                                         0.52F,
                                         kUpAngle,
                                         kPi,
                                         0.0F,
                                         3.2F};
constexpr int kDragonBaseCount = 4;
constexpr int kDragonCountPerLevel = 3;
constexpr int kDragonBeamCap = 5;
constexpr float kDragonBeamAlpha = 0.44F;
constexpr float kDragonBeamSize = 1.05F;
constexpr float kDragonCascadeEmissive = 0.88F;
constexpr float kDragonWaveIntensity = 0.90F;
constexpr float kDragonWaveRadius = 64.0F;
constexpr float kDragonWaveSec = 0.34F;

// Sustained status flash.
constexpr float kStatusBurstSpreadX = 0.038F;
constexpr float kStatusBurstSpreadY = 0.032F;
constexpr float kStatusBurstSpeed = 0.14F;
constexpr float kStatusBurstSize = 0.72F;
constexpr float kStatusBurstLifeScale = 0.75F;
constexpr float kStatusBurstDrag = 2.0F;

// Field cues: chest, camp, door, floor damage, fishing.
constexpr BurstTuning kChestBurst{platform::gfx::ParticleKind::ChrysmSparkle,
                                  platform::gfx::ParticleLayer::EffectFront,
                                  0.035F,
                                  0.025F,
                                  0.22F,
                                  0.78F,
                                  0.40F,
                                  0.65F,
                                  0xFFF2A4U,
                                  0xF09C2CU,
                                  0.85F,
                                  kUpAngle,
                                  0.65F,
                                  -0.22F,
                                  2.8F,
                                  false,
                                  true};
constexpr CascadeTuning kChestCascade{{0xFFF6C8U, 0xF2A83CU}, 1U, 0.34F, 0.58F};
constexpr ImpulseTuning kChestImpulse{0xFFE68CU, 40.0F, 0.16F, 0.26F};
constexpr float kChestCountMul = 4.0F;
constexpr int kChestGlimmerMin = 2;

constexpr BurstTuning kCampBurst{platform::gfx::ParticleKind::HolyMote,
                                 platform::gfx::ParticleLayer::Effect,
                                 0.048F,
                                 0.032F,
                                 0.12F,
                                 0.74F,
                                 0.44F,
                                 0.45F,
                                 0x9AFFC2U,
                                 0xFFF098U,
                                 0.62F,
                                 kUpAngle,
                                 0.85F,
                                 -0.20F,
                                 2.4F,
                                 false,
                                 true};
constexpr CascadeTuning kCampCascade{{0xA4FFD0U, 0xFFF2A8U}, 2U, 0.36F, 0.52F};
constexpr float kCampImpulseScale = 0.65F;

constexpr BurstTuning kDoorBurst{platform::gfx::ParticleKind::AuraMote,
                                 platform::gfx::ParticleLayer::Effect,
                                 0.045F,
                                 0.045F,
                                 0.16F,
                                 0.76F,
                                 0.38F,
                                 0.38F,
                                 0xB8F2FFU,
                                 0x8A64F8U,
                                 0.56F,
                                 kUpAngle,
                                 kPi,
                                 -0.14F,
                                 2.6F,
                                 false,
                                 true};
constexpr CascadeTuning kDoorCascade{{0xB8F2FFU, 0x8A64F8U}, 1U, 0.32F, 0.55F};

constexpr BurstTuning kFloorDamageBurst{platform::gfx::ParticleKind::FlameCinder,
                                        platform::gfx::ParticleLayer::Effect,
                                        0.03F,
                                        0.02F,
                                        0.20F,
                                        0.68F,
                                        0.32F,
                                        0.45F,
                                        0xFF883CU,
                                        0xB82820U,
                                        0.72F,
                                        kUpAngle,
                                        0.90F,
                                        -0.26F,
                                        3.2F,
                                        false,
                                        true};
constexpr float kFloorCountMul = 3.0F;

constexpr BurstTuning kFishSplashBurst{platform::gfx::ParticleKind::RainSplash,
                                       platform::gfx::ParticleLayer::EffectFront,
                                       0.04F,
                                       0.02F,
                                       0.16F,
                                       0.85F,
                                       0.32F,
                                       0.0F,
                                       0xDCEFFFU,
                                       0x62A8E8U,
                                       0.70F,
                                       0.0F,
                                       kPi,
                                       0.0F,
                                       0.0F,
                                       false,
                                       true};
constexpr float kFishCountMul = 3.0F;
constexpr std::size_t kFishStarBonus = 3U;
constexpr PillarTuning kFishRecordPillar{{0xFFF2B8U, 0x78E0FFU}, 1U, 0.36F, 0.62F, true};

// Pillar and glimmer celebrations.
constexpr PillarTuning kUISavePillar{{0xFFF4C4U, 0x74DCFFU}, 2U, 0.35F, 0.55F, false};
constexpr PillarTuning kUILearnPillar{{0xFFF4C4U, 0x74DCFFU}, 1U, 0.35F, 0.55F, false};
constexpr PillarTuning kFieldRewardPillar{{0xFFF6C0U, 0xFFD060U}, 0U, 0.0F, 0.56F, true};
constexpr PillarTuning kDishScorePillar{{0xFFF6C0U, 0xFFB854U}, 0U, 0.0F, 0.52F, true};
constexpr float kDishScoreThreshold = 0.70F;
constexpr PillarTuning kPreemptivePillar{{0xFFF6C8U, 0x7CE8FFU}, 1U, 0.34F, 0.62F, false};
constexpr PillarTuning kVictoryPillar{{0xFFF4B8U, 0xFFD060U}, 0U, 0.0F, 0.56F, false};
constexpr std::size_t kOutcomeStarBonus = 3U;
constexpr PillarTuning kLevelUpPillar{{0xFFF4C4U, 0xF0A830U}, 0U, 0.46F, 0.76F, false};
constexpr ImpulseTuning kLevelUpImpulse{0xFFE89CU, 54.0F, 0.24F, 0.34F};
constexpr int kLevelUpBeamBase = 2;
constexpr int kLevelUpBeamCap = 5;
constexpr int kLevelUpStarBase = 4;
constexpr int kLevelUpStarCap = 12;
constexpr PillarTuning kHeartbeatPillar{{0xFFF0A8U, 0xF07828U}, 2U, 0.42F, 0.72F, false};
constexpr ImpulseTuning kHeartbeatImpulse{0xFFD070U, 46.0F, 0.22F, 0.28F};
constexpr PillarTuning kStancePillar{{0xFFF8C8U, 0x6CE4FFU}, 1U, 0.32F, 0.56F, false};

// Heal, heartbeat, party KO and defeat bursts.
constexpr BurstTuning kHealStatusBurst{platform::gfx::ParticleKind::ArcaneSpark,
                                       platform::gfx::ParticleLayer::Effect,
                                       0.036F,
                                       0.030F,
                                       0.14F,
                                       0.70F,
                                       0.52F,
                                       0.45F,
                                       0x9CE8FFU,
                                       0x6488F8U,
                                       0.66F,
                                       kUpAngle,
                                       0.90F,
                                       -0.18F,
                                       2.0F};
constexpr CascadeTuning kHealStatusCascade{{0xA8F0FFU, 0x6C88F8U}, 0U, 0.0F, 0.48F};
constexpr std::uint32_t kHealStatusMask = 2U;
constexpr std::size_t kHealStatusGlimmers = 2U;

constexpr BurstTuning kHeartbeatBurst{platform::gfx::ParticleKind::AuraMote,
                                      platform::gfx::ParticleLayer::Effect,
                                      0.032F,
                                      0.028F,
                                      0.09F,
                                      0.66F,
                                      0.54F,
                                      0.25F,
                                      0xE84848U,
                                      0x781C24U,
                                      0.42F,
                                      kUpAngle,
                                      kPi,
                                      -0.10F,
                                      1.6F};
constexpr std::size_t kHeartbeatBurstCount = 2U;

constexpr BurstTuning kPartyKoBurst{platform::gfx::ParticleKind::AuraMote,
                                    platform::gfx::ParticleLayer::Effect,
                                    0.038F,
                                    0.030F,
                                    0.12F,
                                    0.74F,
                                    0.68F,
                                    0.0F,
                                    0xD8E0F0U,
                                    0x50586CU,
                                    0.48F,
                                    kUpAngle,
                                    0.85F,
                                    -0.12F,
                                    1.5F};
constexpr std::size_t kPartyKoBurstCount = 3U;

constexpr BurstTuning kDefeatBurst{platform::gfx::ParticleKind::Ember,
                                   platform::gfx::ParticleLayer::EffectFront,
                                   0.042F,
                                   0.036F,
                                   0.22F,
                                   0.74F,
                                   0.38F,
                                   0.42F,
                                   0xFFA852U,
                                   0xC83A28U,
                                   0.80F,
                                   kUpAngle,
                                   1.05F,
                                   -0.26F,
                                   2.4F};
constexpr BurstTuning kBossDefeatBurst{platform::gfx::ParticleKind::ChrysmSparkle,
                                       platform::gfx::ParticleLayer::EffectFront,
                                       0.065F,
                                       0.055F,
                                       0.22F,
                                       0.96F,
                                       0.48F,
                                       0.78F,
                                       0xFFF2B8U,
                                       0x74C8FFU,
                                       0.80F,
                                       kUpAngle,
                                       1.05F,
                                       -0.26F,
                                       2.4F};
constexpr float kDefeatCountMul = 5.0F;
constexpr float kBossScaleMul = 1.65F;
constexpr float kBossDefeatWaveIntensity = 0.92F;
constexpr float kBossDefeatWaveRadius = 68.0F;
constexpr float kBossDefeatWaveSec = 0.38F;
constexpr std::uint32_t kBossDefeatWaveRgb = 0xFFF0B4U;
constexpr float kBossRoarWaveIntensity = 0.80F;
constexpr float kBossRoarWaveRadius = 72.0F;
constexpr float kBossRoarWaveSec = 0.36F;
constexpr std::uint32_t kBossRoarWaveRgb = 0xFFB870U;

// Wave limits and ability profile burst tuning.
constexpr float kDefaultWaveSec = 0.28F;
constexpr float kWaveMaxIntensity = 0.50F;
constexpr float kDrainCone = 0.52F;
constexpr float kDirectionalCone = 0.85F;
constexpr float kHitCone = 1.15F;
constexpr float kRetailPowerRef = 120.0F;
constexpr float kRetailPowerBase = 0.88F;
constexpr float kRetailPowerGain = 0.36F;
constexpr float kAoeCountMul = 1.18F;
constexpr float kCritCountMul = 1.45F;
constexpr float kCritSpeedMul = 1.25F;
constexpr float kCritSizeMul = 1.15F;
constexpr float kCritLifeMul = 1.12F;
constexpr float kCritImpulseScale = 1.25F;
constexpr float kHitImpulseScale = 0.85F;
constexpr std::uint8_t kHighTier = 3U;
constexpr float kHighTierSpreadX = 0.08F;
constexpr float kHighTierSpreadY = 0.06F;
constexpr float kLowTierSpreadX = 0.045F;
constexpr float kLowTierSpreadY = 0.035F;
constexpr float kProfileSizeBase = 0.72F;
constexpr float kProfileSizePerTier = 0.14F;
constexpr std::size_t kTierBaseCount = 3U;
constexpr std::size_t kSummonBaseCount = 8U;
constexpr float kEmissiveSubtle = 0.35F;
constexpr float kEmissiveElemental = 0.68F;
constexpr float kEmissiveRadiant = 0.90F;

// Secondary particle layer of an ability burst.
constexpr std::size_t kSecondaryMinCount = 4U;
constexpr std::size_t kSecondaryCountDiv = 3U;
constexpr float kSecondarySpreadX = 0.04F;
constexpr float kSecondarySpreadY = 0.03F;
constexpr float kSecondarySpeedMul = 0.72F;
constexpr float kSecondarySize = 0.70F;
constexpr float kSecondaryLifeMul = 1.12F;
constexpr float kSecondaryEmissiveMul = 0.75F;
constexpr float kSecondaryAlphaMul = 0.78F;
constexpr float kSecondaryGravityMul = 0.8F;
constexpr float kSecondaryDragMul = 0.9F;

// Experimental spell cascade and impact wave of an ability burst.
constexpr int kCascadeBeamCap = 4;
constexpr int kCascadeGlimmerBase = 2;
constexpr int kCascadeGlimmerCap = 5;
constexpr float kCascadeBeamAlpha = 0.38F;
constexpr float kCascadeBeamSizeAoe = 1.08F;
constexpr float kCascadeBeamSize = 0.92F;
constexpr float kCascadeGlimmerSize = 0.82F;
constexpr float kCascadeEmissive = 0.82F;
constexpr float kProfileWaveCrit = 0.52F;
constexpr float kProfileWave = 0.42F;
constexpr float kProfileWaveRadiusHigh = 62.0F;
constexpr float kProfileWaveRadiusLow = 46.0F;

// Sustained aura cadence and motes.
constexpr int kAuraAnchorLiftPx = 14;
constexpr std::uint32_t kDragonCadenceFloor = 32U;
constexpr std::uint64_t kDragonAuraStagger = 19U;
constexpr float kDragonMoteSpeed = 0.055F;
constexpr float kDragonMoteLife = 0.58F;
constexpr float kDragonMoteAlpha = 0.46F;
constexpr float kDragonRibbonAlpha = 0.26F;
constexpr float kDragonRibbonEmissiveFloor = 0.32F;
constexpr std::uint32_t kStanceCadenceFloor = 36U;
constexpr std::uint32_t kStanceCadenceBase = 80U;
constexpr std::uint64_t kStanceAuraStagger = 17U;
constexpr MoteTuning kStanceMote{platform::gfx::ParticleKind::StarGlimmer,
                                 {0xC4F4FFU, 0xFFE28AU},
                                 -0.14F,
                                 0.055F,
                                 0.68F,
                                 0.44F,
                                 0.32F};
constexpr std::uint32_t kStatusCadenceFloor = 40U;
constexpr std::uint64_t kStatusAuraStagger = 23U;
constexpr float kAuraAlphaLow = 0.78F;
constexpr float kAuraAlphaHigh = 1.18F;

float PickF(bool cond, float when_true, float when_false) noexcept
{
    return cond ? when_true : when_false;
}

float CritMul(bool crit, float boosted) noexcept
{
    return crit ? boosted : 1.0F;
}

using NormPos = platform::gfx::VisualViewportCoord;
using Gates = platform::gfx::VisualDispatchGates;

float LevelScale(int level) noexcept
{
    return platform::gfx::VisualIntensityScale(std::max(1, level));
}

NormPos ToNormPos(std::int16_t raw_x, std::int16_t raw_y, float fallback_x = kDefaultCenterX,
                  float fallback_y = kDefaultCenterY) noexcept
{
    return platform::gfx::MapOptionalScreenToVisualCoord(raw_x, raw_y, kFeedbackCoordUnset,
                                                         fallback_x, fallback_y);
}

platform::gfx::VisualLuminanceTier ToPlatformLum(LuminanceClass lum) noexcept
{
    switch (lum)
    {
    case LuminanceClass::NonLuminous:
        return platform::gfx::VisualLuminanceTier::NonLuminous;
    case LuminanceClass::SubtleGlint:
        return platform::gfx::VisualLuminanceTier::SubtleGlint;
    case LuminanceClass::ElementalGlow:
        return platform::gfx::VisualLuminanceTier::ElementalGlow;
    case LuminanceClass::RadiantUltimate:
        return platform::gfx::VisualLuminanceTier::RadiantUltimate;
    }
    return platform::gfx::VisualLuminanceTier::NonLuminous;
}

void AttachCustomImpulse(platform::gfx::VisualMotifDesc& motif, LuminanceClass lum,
                         const ImpulseTuning& impulse) noexcept
{
    motif.luminance = ToPlatformLum(lum);
    motif.custom_impulse_rgb = impulse.rgb;
    motif.custom_impulse_radius = impulse.radius;
    motif.custom_impulse_peak = impulse.peak;
    motif.custom_impulse_duration_sec = impulse.duration_sec;
}

void AttachPresetImpulse(platform::gfx::VisualMotifDesc& motif, LuminanceClass lum,
                         platform::gfx::LightImpulsePreset preset, float scale,
                         std::uint32_t fallback_rgb = kPresetImpulseRgb) noexcept
{
    motif.luminance = ToPlatformLum(lum);
    motif.use_preset_impulse = true;
    motif.impulse_preset = preset;
    motif.preset_impulse_scale = scale;
    motif.custom_impulse_rgb = fallback_rgb != 0U ? fallback_rgb : kPresetImpulseRgb;
}

void AttachWave(platform::gfx::VisualMotifDesc& motif, const NormPos& pos, float intensity,
                float radius, std::uint32_t color_rgb, bool shockwave,
                float duration_sec = kDefaultWaveSec) noexcept
{
    motif.trigger_wave = true;
    motif.wave = {
        .screen_x = pos.screen_x,
        .screen_y = pos.screen_y,
        .intensity = std::clamp(intensity, 0.0F, kWaveMaxIntensity),
        .radius = radius,
        .duration_sec = duration_sec,
        .color_rgb = color_rgb,
        .shockwave = shockwave,
    };
}

platform::gfx::ParticleEmitParams MakeEmit(const NormPos& target, const BurstTuning& b,
                                           std::size_t count) noexcept
{
    return {
        .kind = b.kind,
        .layer = b.layer,
        .count = count,
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = b.spread_x,
        .spread_y = b.spread_y,
        .speed = b.speed,
        .size = b.size,
        .life_sec = b.life_sec,
        .emissive = b.emissive,
        .color_rgb = b.color_rgb,
        .end_color_rgb = b.end_color_rgb,
        .alpha_scale = b.alpha_scale,
        .dir_angle_rad = b.dir_angle_rad,
        .cone_half_angle_rad = b.cone_half_angle_rad,
        .gravity = b.gravity,
        .drag = b.drag,
        .velocity_aligned = b.velocity_aligned,
        .world_anchored = b.world_anchored,
    };
}

platform::gfx::VisualMotifDesc MakeBurst(const NormPos& target, const BurstTuning& b,
                                         std::size_t count) noexcept
{
    return platform::gfx::MakeBurstMotif(target, MakeEmit(target, b, count));
}

void DispatchBurst(const NormPos& target, const BurstTuning& b, std::size_t count,
                   const Gates& gates) noexcept
{
    (void)platform::gfx::DispatchVisualMotif(MakeBurst(target, b, count), gates);
}

std::size_t ScaledCount(float base, float scale, float mul = 1.0F) noexcept
{
    return static_cast<std::size_t>(std::lround(base * scale * mul));
}

platform::gfx::VisualMotifDesc MakePillar(const NormPos& target, const PillarTuning& p,
                                          std::size_t stars) noexcept
{
    return platform::gfx::MakePillarAndGlimmerMotif(target, p.pigment, p.beam_count, stars,
                                                    p.beam_alpha, p.emissive, p.world_anchored);
}

void DispatchPillar(const NormPos& target, const PillarTuning& p, std::size_t stars,
                    const Gates& gates, bool animated = false) noexcept
{
    auto motif = MakePillar(target, p, stars);
    motif.cascade_animated_lifetime = animated;
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void ApplyWorldCascade(platform::gfx::VisualMotifDesc& motif, const CascadeTuning& c,
                       std::size_t glimmers) noexcept
{
    motif.cascade_pigment = c.pigment;
    motif.beam_count = c.beam_count;
    motif.glimmer_count = glimmers;
    motif.beam_alpha = c.beam_alpha;
    motif.cascade_emissive = c.emissive;
    motif.cascade_world_anchored = true;
}

std::size_t LevelPlus(int level, std::size_t bonus) noexcept
{
    return static_cast<std::size_t>(std::max(0, level)) + bonus;
}

std::size_t ResolveProfileBaseCount(const AbilityVisualProfile& prof) noexcept
{
    if (prof.family == MechanicFamily::TacticalTrick)
    {
        return 2U;
    }
    if (prof.family == MechanicFamily::SummonUltimate)
    {
        return kSummonBaseCount;
    }
    return static_cast<std::size_t>(kTierBaseCount) +
           (static_cast<std::size_t>(prof.tier) * std::size_t{2U});
}

float ResolveProfileEmissive(LuminanceClass lum) noexcept
{
    switch (lum)
    {
    case LuminanceClass::NonLuminous:
        return 0.0F;
    case LuminanceClass::SubtleGlint:
        return kEmissiveSubtle;
    case LuminanceClass::ElementalGlow:
        return kEmissiveElemental;
    case LuminanceClass::RadiantUltimate:
        return kEmissiveRadiant;
    }
    return 0.0F;
}

bool IsVelocityAlignedFamily(MechanicFamily family) noexcept
{
    return family == MechanicFamily::PhysicalStrike || family == MechanicFamily::PrecisionBlade ||
           family == MechanicFamily::HeavySlam || family == MechanicFamily::ElementalStrike;
}

bool IsDrainFamily(MechanicFamily family) noexcept
{
    return family == MechanicFamily::DrainLife || family == MechanicFamily::DrainMana;
}

float ResolveRetailPowerMul(std::uint8_t retail_power) noexcept
{
    const float power_ratio =
        std::clamp(static_cast<float>(retail_power) / kRetailPowerRef, 0.0F, 1.0F);
    return retail_power > 0U ? (kRetailPowerBase + (kRetailPowerGain * power_ratio)) : 1.0F;
}

void ResolveBurstAnchorAndDirection(const AbilityVisualProfile& prof, const NormPos& target,
                                    const NormPos& origin, bool has_origin, bool is_hit, bool drain,
                                    NormPos& out_anchor, float& dir, float& cone) noexcept
{
    constexpr float kDownAngle = std::numbers::pi_v<float> * 0.5F;
    constexpr float kColumnCone = 0.42F;
    constexpr float kBarrageCone = 0.46F;
    constexpr float kSweepCone = 0.68F;
    constexpr float kBarrageLiftNorm = 0.06F;
    out_anchor = target;
    dir = kUpAngle;
    cone = kPi;
    if (drain || prof.anchor_role == SpellAnchorRole::TargetToOriginDrain)
    {
        dir = has_origin ? platform::gfx::ComputeVisualTrajectoryAngle(target, origin, kUpAngle)
                         : kUpAngle;
        cone = kDrainCone;
        return;
    }
    switch (prof.anchor_role)
    {
    case SpellAnchorRole::SelfOrigin:
        out_anchor = has_origin ? origin : target;
        cone = kPi;
        return;
    case SpellAnchorRole::OriginToTarget:
        if (has_origin)
        {
            dir = platform::gfx::ComputeVisualTrajectoryAngle(origin, target, kUpAngle);
            cone = kDirectionalCone;
        }
        return;
    case SpellAnchorRole::RisingColumn:
        dir = kUpAngle;
        cone = kColumnCone;
        return;
    case SpellAnchorRole::FallingBarrage:
        out_anchor.norm_y = std::max(0.02F, target.norm_y - kBarrageLiftNorm);
        dir = kDownAngle;
        cone = kBarrageCone;
        return;
    case SpellAnchorRole::AreaSweep:
        dir = has_origin ? platform::gfx::ComputeVisualTrajectoryAngle(origin, target, 0.0F) : 0.0F;
        cone = kSweepCone;
        return;
    case SpellAnchorRole::TargetToOriginDrain:
    case SpellAnchorRole::TargetBurst:
        break;
    }
    if (prof.directional && has_origin)
    {
        dir = platform::gfx::ComputeVisualTrajectoryAngle(origin, target, kUpAngle);
        cone = kDirectionalCone;
        return;
    }
    if (is_hit)
    {
        cone = kHitCone;
    }
}

struct AoeDedupeState
{
    bool has_last = false;
    std::uint16_t spell_id = 0U;
    std::uint8_t action_serial = 0U;
};

AoeDedupeState s_aoe_dedupe{};

void ResetAoeDedupe() noexcept
{
    s_aoe_dedupe = {};
}

[[nodiscard]] bool ShouldAttachAoeUnifiedFx(std::uint16_t spell_id, bool retail_aoe,
                                            std::uint8_t action_serial) noexcept
{
    if (!retail_aoe || spell_id == 0U || action_serial == 0U)
    {
        return true;
    }
    if (s_aoe_dedupe.has_last && s_aoe_dedupe.spell_id == spell_id &&
        s_aoe_dedupe.action_serial == action_serial)
    {
        return false;
    }
    s_aoe_dedupe = {.has_last = true, .spell_id = spell_id, .action_serial = action_serial};
    return true;
}

void AttachProfileSecondary(platform::gfx::VisualMotifDesc& motif, const AbilityVisualProfile& prof,
                            const NormPos& target, std::size_t count, float emissive, float dir,
                            float cone) noexcept
{
    if (prof.secondary_kind == prof.primary_kind || count < kSecondaryMinCount)
    {
        return;
    }
    motif.emit_secondary = true;
    constexpr float kWeaponParticleSizeScale = 0.52F;
    const bool is_weapon = IsVelocityAlignedFamily(prof.family);
    motif.secondary = {
        .kind = prof.secondary_kind,
        .layer = platform::gfx::ParticleLayer::EffectFront,
        .count = std::max<std::size_t>(1U, count / kSecondaryCountDiv),
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = kSecondarySpreadX,
        .spread_y = kSecondarySpreadY,
        .speed = prof.speed * kSecondarySpeedMul,
        .size = kSecondarySize * PickF(is_weapon, kWeaponParticleSizeScale, 1.0F),
        .life_sec = prof.life_sec * kSecondaryLifeMul,
        .emissive = emissive * kSecondaryEmissiveMul,
        .color_rgb = prof.start_rgb,
        .end_color_rgb = prof.end_rgb,
        .alpha_scale = prof.alpha_scale * kSecondaryAlphaMul,
        .dir_angle_rad = dir,
        .cone_half_angle_rad = cone,
        .gravity = prof.gravity * kSecondaryGravityMul,
        .drag = prof.drag * kSecondaryDragMul,
        .animated_lifetime = true,
    };
}

void AttachProfileCascadeAndWave(platform::gfx::VisualMotifDesc& motif,
                                 const AbilityVisualProfile& prof, const NormPos& target, int level,
                                 bool crit_boost, int battle_modern_fx_level, bool retail_aoe,
                                 int exp_spell_aura_mode) noexcept
{
    if (exp_spell_aura_mode >= 2 && prof.luminance != LuminanceClass::NonLuminous)
    {
        motif.cascade_pigment = {prof.start_rgb, prof.end_rgb};
        motif.beam_count = static_cast<std::size_t>(std::min(kCascadeBeamCap, 1 + level));
        motif.glimmer_count =
            static_cast<std::size_t>(std::min(kCascadeGlimmerCap, kCascadeGlimmerBase + level));
        motif.beam_alpha = kCascadeBeamAlpha;
        motif.beam_size = PickF(retail_aoe, kCascadeBeamSizeAoe, kCascadeBeamSize);
        motif.glimmer_size = kCascadeGlimmerSize;
        motif.cascade_emissive = kCascadeEmissive;
        motif.cascade_animated_lifetime = true;
    }
    if (battle_modern_fx_level > 0 && prof.impact_wave)
    {
        AttachWave(motif, target,
                   PickF(crit_boost, kProfileWaveCrit, kProfileWave) *
                       LevelScale(battle_modern_fx_level),
                   PickF(prof.tier >= kHighTier, kProfileWaveRadiusHigh, kProfileWaveRadiusLow),
                   prof.start_rgb, true);
    }
}

struct ProfileEmitCtx
{
    std::size_t count;
    float emissive;
    float dir;
    float cone;
    bool crit;
    bool aligned;
};

platform::gfx::ParticleEmitParams MakeProfileEmit(const AbilityVisualProfile& prof,
                                                  const NormPos& target,
                                                  const ProfileEmitCtx& ctx) noexcept
{
    constexpr float kWeaponParticleSizeScale = 0.52F;
    const bool high_tier = prof.tier >= kHighTier;
    const float family_size_scale =
        PickF(IsVelocityAlignedFamily(prof.family), kWeaponParticleSizeScale, 1.0F);
    return {
        .kind = prof.primary_kind,
        .layer = platform::gfx::ParticleLayer::Effect,
        .count = std::max<std::size_t>(1U, ctx.count),
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = PickF(high_tier, kHighTierSpreadX, kLowTierSpreadX),
        .spread_y = PickF(high_tier, kHighTierSpreadY, kLowTierSpreadY),
        .speed = prof.speed * CritMul(ctx.crit, kCritSpeedMul),
        .size = (kProfileSizeBase + (kProfileSizePerTier * static_cast<float>(prof.tier))) *
                CritMul(ctx.crit, kCritSizeMul) * family_size_scale,
        .life_sec = prof.life_sec * CritMul(ctx.crit, kCritLifeMul),
        .emissive = ctx.emissive,
        .color_rgb = prof.start_rgb,
        .end_color_rgb = prof.end_rgb,
        .alpha_scale = prof.alpha_scale,
        .dir_angle_rad = ctx.dir,
        .cone_half_angle_rad = ctx.cone,
        .gravity = prof.gravity,
        .drag = prof.drag,
        .velocity_aligned = ctx.aligned,
        .world_anchored = false,
        .animated_lifetime = true,
    };
}

void DispatchProfileBurst(const AbilityVisualProfile& prof, const NormPos& target,
                          const NormPos& origin, bool has_origin, int level, bool crit_boost,
                          bool is_hit, int battle_modern_fx_level, const Gates& gates,
                          std::uint8_t retail_power = 0U, bool retail_aoe = false,
                          int exp_spell_aura_mode = 0, std::uint8_t action_serial = 0U) noexcept
{
    if (prof.family == MechanicFamily::Placeholder)
    {
        return;
    }
    const float scale = LevelScale(level);
    const float retail_power_mul = ResolveRetailPowerMul(retail_power);
    const bool drain =
        IsDrainFamily(prof.family) || prof.anchor_role == SpellAnchorRole::TargetToOriginDrain;
    NormPos anchor = target;
    float dir = kUpAngle;
    float cone = kPi;
    ResolveBurstAnchorAndDirection(prof, target, origin, has_origin, is_hit, drain, anchor, dir,
                                   cone);
    // Only a visible receiver can claim the shared impulse and crest for an area spell.
    if (!anchor.in_view)
    {
        return;
    }
    const float count_f = static_cast<float>(ResolveProfileBaseCount(prof)) * scale *
                          retail_power_mul * PickF(retail_aoe, kAoeCountMul, 1.0F) *
                          CritMul(crit_boost, kCritCountMul);
    const auto count =
        std::min<std::size_t>(kMaxBurstCount, static_cast<std::size_t>(std::lround(count_f)));
    const float emissive = ResolveProfileEmissive(prof.luminance);
    platform::gfx::ParticleEmitParams primary_emit =
        MakeProfileEmit(prof, anchor,
                        {count, emissive, dir, cone, crit_boost,
                         IsVelocityAlignedFamily(prof.family) || drain || crit_boost});
    if (prof.anchor_role == SpellAnchorRole::AreaSweep)
    {
        constexpr float kAreaSweepSpreadX = 0.09F;
        primary_emit.spread_x = kAreaSweepSpreadX;
    }
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(anchor, primary_emit);
    AttachProfileSecondary(motif, prof, anchor, count, emissive, dir, cone);
    if (ShouldAttachAoeUnifiedFx(prof.ability_id, retail_aoe, action_serial))
    {
        AttachPresetImpulse(motif, prof.luminance, prof.impulse_preset,
                            scale * retail_power_mul *
                                PickF(crit_boost, kCritImpulseScale, kHitImpulseScale),
                            prof.start_rgb);
        AttachProfileCascadeAndWave(motif, prof, anchor, level, crit_boost, battle_modern_fx_level,
                                    retail_aoe, exp_spell_aura_mode);
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void AttachBasicHitExtras(platform::gfx::VisualMotifDesc& motif, const NormPos& target,
                          std::uint32_t c0, std::uint32_t c1, int level, bool crit, bool combo,
                          int battle_modern_fx_level) noexcept
{
    if (!crit && !combo)
    {
        ImpulseTuning plain = kBasicPlainImpulse;
        plain.rgb = c0;
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, plain);
        return;
    }
    const BasicHitExtras& extras = crit ? kBasicCritExtras : kBasicComboExtras;
    motif.cascade_pigment = {c0, c1};
    motif.glimmer_count = static_cast<std::size_t>(std::min(kBasicGlimmerCap, 1 + level));
    motif.glimmer_size = extras.glimmer_size;
    motif.cascade_emissive = kBasicExtrasCascadeEmissive;
    motif.cascade_animated_lifetime = true;
    ImpulseTuning impulse = extras.impulse;
    impulse.rgb = c0;
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, impulse);
    if (battle_modern_fx_level > 0)
    {
        AttachWave(motif, target, extras.wave_intensity * LevelScale(battle_modern_fx_level),
                   extras.wave_radius, c0, false);
    }
}

void HandleBasicHitBurst(const FeedbackEvent& ev, const NormPos& target, int level, bool crit,
                         int battle_modern_fx_level, const Gates& gates) noexcept
{
    const float scale = LevelScale(level);
    const bool combo = ev.cue == FeedbackCueID::SuperComboStep;
    const float combo_mul =
        combo ? (1.0F +
                 (kComboStepGain * static_cast<float>(std::min<int>(ev.combo_step, kComboStepCap))))
              : 1.0F;
    const BurstTuning& tune = crit ? kBasicCritBurst : kBasicHitBurst;
    const auto count = std::min<std::size_t>(
        kMaxBurstCount,
        ScaledCount(PickF(crit, kBasicCritCount, kBasicHitCount), scale, combo_mul));
    platform::gfx::ParticleEmitParams emit = MakeEmit(target, tune, count);
    emit.speed = tune.speed * combo_mul;
    emit.animated_lifetime = true;
    std::uint32_t c0 = tune.color_rgb;
    std::uint32_t c1 = tune.end_color_rgb;
    const bool use_elem = ev.spell_id == 0U && ev.element_mask != 0U && level > 0 &&
                          platform::gfx::ResolveActiveVisualFxPolicy().diorama_details;
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    if (use_elem)
    {
        const auto sig = platform::gfx::ResolveElementalSignature(ev.element_mask);
        c0 = sig.pigment.start_rgb;
        c1 = sig.pigment.end_rgb;
        motif.primary.end_color_rgb = c1;
        if (count >= 2U)
        {
            const std::size_t accent_count = std::max<std::size_t>(1U, count / 3U);
            motif.primary.count = count - accent_count;
            motif.emit_secondary = true;
            motif.secondary = emit;
            motif.secondary.kind = sig.primary_kind;
            motif.secondary.layer = platform::gfx::ParticleLayer::EffectFront;
            motif.secondary.count = accent_count;
            motif.secondary.color_rgb = c0;
            motif.secondary.end_color_rgb = c1;
            motif.secondary.emissive = std::max(emit.emissive, sig.emissive * 0.75F);
            motif.secondary.velocity_aligned = false;
        }
    }
    AttachBasicHitExtras(motif, target, c0, c1, level, crit, combo, battle_modern_fx_level);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void HandleParryBurst(const FeedbackEvent& ev, const NormPos& target, int level,
                      const Gates& gates) noexcept
{
    const std::size_t count = std::max<std::size_t>(
        kParryMinCount, static_cast<std::size_t>(kParryCountPerLevel * std::max(1, level)));
    platform::gfx::ParticleEmitParams emit = MakeEmit(target, kParryBurst, count);
    emit.dir_angle_rad = ev.actor_slot < kParryLeftSlotLimit ? kParryDirLeft : kParryDirRight;
    emit.animated_lifetime = true;
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kParryImpulse);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void AttachDragonShiftCascade(platform::gfx::VisualMotifDesc& motif, const NormPos& target,
                              int level, int battle_modern_fx_level, std::uint32_t c0,
                              std::uint32_t end_rgb, float form_emissive) noexcept
{
    const bool luminous = form_emissive > 0.0F;
    motif.cascade_pigment = {c0, end_rgb};
    motif.beam_count = static_cast<std::size_t>(std::min(kDragonBeamCap, 2 + level));
    motif.beam_alpha = kDragonBeamAlpha;
    motif.beam_size = kDragonBeamSize;
    motif.cascade_emissive = luminous ? kDragonCascadeEmissive : 0.0F;
    motif.cascade_animated_lifetime = true;
    const ImpulseTuning shift_impulse =
        luminous ? ImpulseTuning{c0, 64.0F, std::min(0.24F, 0.22F * LevelScale(level)), 0.34F}
                 : ImpulseTuning{c0, 44.0F, 0.10F, 0.24F};
    AttachCustomImpulse(motif,
                        luminous ? LuminanceClass::RadiantUltimate : LuminanceClass::SubtleGlint,
                        shift_impulse);
    if (battle_modern_fx_level > 0)
    {
        AttachWave(motif, target, kDragonWaveIntensity * LevelScale(battle_modern_fx_level),
                   kDragonWaveRadius, c0, true, kDragonWaveSec);
    }
}

void HandleDragonShiftBurst(const FeedbackEvent& ev, const NormPos& target, int level,
                            int battle_modern_fx_level, const Gates& gates) noexcept
{
    const auto form_id = static_cast<std::uint8_t>(ev.form_genes & kByteMask);
    const auto& form = LookupDragonFormVisualProfile(form_id);
    const auto gene0 = static_cast<std::uint8_t>((ev.form_genes >> kGeneIdShift) & kByteMask);
    const auto gene_count =
        static_cast<std::uint8_t>((ev.form_genes >> kGeneCountShift) & kByteMask);
    const std::uint32_t c0 = gene_count > 0U && gene0 < kMechanicGeneCount
                                 ? LookupGeneVisualProfile(gene0).start_rgb
                                 : form.start_rgb;
    const bool shifting = ev.cue == FeedbackCueID::DragonShift;
    const auto count = std::min<std::size_t>(
        kMaxBurstCount,
        static_cast<std::size_t>(kDragonBaseCount + (level * kDragonCountPerLevel)));
    platform::gfx::ParticleEmitParams emit =
        MakeEmit(target, shifting ? kDragonShiftBurst : kDragonRevertBurst, count);
    emit.kind = form.primary_kind;
    emit.color_rgb = c0;
    emit.end_color_rgb = form.end_rgb;
    emit.gravity = form.gravity;
    emit.animated_lifetime = true;
    if (form.emissive <= 0.0F)
    {
        emit.emissive = 0.0F;
    }
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    if (shifting)
    {
        AttachDragonShiftCascade(motif, target, level, battle_modern_fx_level, c0, form.end_rgb,
                                 form.emissive);
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

std::optional<SustainedStatusKind> ResolveStatusKind(std::uint16_t status_mask) noexcept
{
    if ((status_mask & kStatusPoisoned) != 0U)
    {
        return SustainedStatusKind::Poison;
    }
    if ((status_mask & kStatusSleeping) != 0U)
    {
        return SustainedStatusKind::Sleep;
    }
    if ((status_mask & kStatusParalyzed) != 0U)
    {
        return SustainedStatusKind::Paralysis;
    }
    if ((status_mask & kStatusConfused) != 0U)
    {
        return SustainedStatusKind::Confuse;
    }
    if ((status_mask & kStatusBlind) != 0U)
    {
        return SustainedStatusKind::Blind;
    }
    if ((status_mask & kStatusSilenced) != 0U)
    {
        return SustainedStatusKind::Silence;
    }
    if ((status_mask & kStatusPetrified) != 0U)
    {
        return SustainedStatusKind::Petrified;
    }
    if ((status_mask & kStatusEgg) != 0U)
    {
        return SustainedStatusKind::Egg;
    }
    return std::nullopt;
}

void HandleStatusEvent(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                       bool has_origin, int level, const Gates& gates) noexcept
{
    if (ev.spell_id != 0U)
    {
        DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, has_origin,
                             level, false, false, 0, gates, ev.power, ev.aoe != 0U, 0,
                             ev.combo_step);
        return;
    }
    const auto& prof = LookupSustainedStatusProfile(
        ResolveStatusKind(ev.status_mask).value_or(SustainedStatusKind::Poison));
    (void)platform::gfx::DispatchVisualMotif(
        platform::gfx::MakeBurstMotif(target,
                                      {
                                          .kind = prof.kind,
                                          .layer = platform::gfx::ParticleLayer::Effect,
                                          .count = LevelPlus(level, 2U),
                                          .origin_x = target.norm_x,
                                          .origin_y = target.norm_y,
                                          .spread_x = kStatusBurstSpreadX,
                                          .spread_y = kStatusBurstSpreadY,
                                          .speed = kStatusBurstSpeed,
                                          .size = kStatusBurstSize,
                                          .life_sec = prof.life_sec * kStatusBurstLifeScale,
                                          .emissive = 0.0F,
                                          .color_rgb = prof.start_rgb,
                                          .end_color_rgb = prof.end_rgb,
                                          .alpha_scale = prof.alpha_scale,
                                          .gravity = prof.gravity,
                                          .drag = kStatusBurstDrag,
                                          .animated_lifetime = true,
                                      }),
        gates);
}

void HandleChestOrKeyItem(const NormPos& target, int level, float scale,
                          const Gates& gates) noexcept
{
    platform::gfx::VisualMotifDesc motif =
        MakeBurst(target, kChestBurst, ScaledCount(kChestCountMul, scale));
    ApplyWorldCascade(motif, kChestCascade,
                      static_cast<std::size_t>(std::max(kChestGlimmerMin, level + 1)));
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kChestImpulse);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void HandleCampOrInn(const NormPos& target, int level, float scale, const Gates& gates) noexcept
{
    const std::size_t count = LevelPlus(level, 2U);
    platform::gfx::VisualMotifDesc motif = MakeBurst(target, kCampBurst, count);
    ApplyWorldCascade(motif, kCampCascade, count);
    AttachPresetImpulse(motif, LuminanceClass::SubtleGlint, platform::gfx::LightImpulsePreset::Heal,
                        kCampImpulseScale * scale);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void HandleDoorWarp(const NormPos& target, int level, const Gates& gates) noexcept
{
    const std::size_t count = LevelPlus(level, 2U);
    platform::gfx::VisualMotifDesc motif = MakeBurst(target, kDoorBurst, count);
    ApplyWorldCascade(motif, kDoorCascade, count);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void HandleFloorDamageCue(const NormPos& target, float scale, const Gates& gates) noexcept
{
    DispatchBurst(target, kFloorDamageBurst, ScaledCount(kFloorCountMul, scale), gates);
}

void HandleFishingCue(const NormPos& target, int level, float scale, bool record,
                      const Gates& gates) noexcept
{
    if (record)
    {
        DispatchPillar(target, kFishRecordPillar, LevelPlus(level, kFishStarBonus), gates);
    }
    DispatchBurst(target, kFishSplashBurst, ScaledCount(kFishCountMul, scale), gates);
}

bool HandleFieldWorldCue(const FeedbackEvent& ev, const NormPos& target, int level,
                         const Gates& gates) noexcept
{
    const float scale = LevelScale(level);
    switch (ev.cue)
    {
    case FeedbackCueID::ChestOpen:
    case FeedbackCueID::KeyItem:
        HandleChestOrKeyItem(target, level, scale, gates);
        return true;
    case FeedbackCueID::CampInn:
    case FeedbackCueID::PartyRest:
        HandleCampOrInn(target, level, scale, gates);
        return true;
    case FeedbackCueID::DoorWarp:
        HandleDoorWarp(target, level, gates);
        return true;
    case FeedbackCueID::FloorDamage:
        HandleFloorDamageCue(target, scale, gates);
        return true;
    default:
        return false;
    }
}

bool HandleFishingCueEvent(const FeedbackEvent& ev, const NormPos& target, int level,
                           const Gates& gates) noexcept
{
    const float scale = LevelScale(level);
    switch (ev.cue)
    {
    case FeedbackCueID::FishingRecordCatch:
        HandleFishingCue(target, level, scale, true, gates);
        return true;
    case FeedbackCueID::FishingBite:
    case FeedbackCueID::FishingSplash:
    case FeedbackCueID::FishingCatch:
        HandleFishingCue(target, level, scale, false, gates);
        return true;
    default:
        return false;
    }
}

void HandleFieldCelebrationCue(const FeedbackEvent& ev, const NormPos& target, int level,
                               const Gates& gates) noexcept
{
    const std::size_t stars = LevelPlus(level, 2U);
    switch (ev.cue)
    {
    case FeedbackCueID::UISave:
        DispatchPillar(target, kUISavePillar, stars, gates);
        break;
    case FeedbackCueID::UISkillLearn:
    case FeedbackCueID::UIMasterEnroll:
        DispatchPillar(target, kUILearnPillar, stars, gates);
        break;
    case FeedbackCueID::FairyNews:
    case FeedbackCueID::WoodchopPass:
    case FeedbackCueID::CasinoPayout:
        DispatchPillar(target, kFieldRewardPillar, stars, gates);
        break;
    case FeedbackCueID::DishScore:
        if (ev.intensity >= kDishScoreThreshold)
        {
            DispatchPillar(target, kDishScorePillar, stars, gates);
        }
        break;
    default:
        break;
    }
}

void HandleFieldOrMinigame(const FeedbackEvent& ev, const NormPos& target, int level,
                           const Gates& gates) noexcept
{
    if (HandleFieldWorldCue(ev, target, level, gates) ||
        HandleFishingCueEvent(ev, target, level, gates))
    {
        return;
    }
    HandleFieldCelebrationCue(ev, target, level, gates);
}

void EmitOneSustainedMote(const NormPos& pos, platform::gfx::ParticleKind kind, std::uint32_t c0,
                          std::uint32_t c1, float grav, float speed, float life_sec,
                          float alpha_scale, float emissive, bool battle = true) noexcept
{
    auto motif = platform::gfx::MakeSustainedMoteMotif(pos, kind, {c0, c1}, grav, speed, life_sec,
                                                       alpha_scale, emissive);
    motif.primary.world_anchored = !battle;
    motif.primary.animated_lifetime = battle;
    (void)platform::gfx::DispatchVisualMotif(motif, false);
}

SustainedStatusKind ResolveStatBuffKind(std::uint32_t hint) noexcept
{
    switch (hint)
    {
    case kHintBuffDefense:
        return SustainedStatusKind::BuffDefense;
    case kHintBuffSpeed:
        return SustainedStatusKind::BuffSpeed;
    case kHintBuffMind:
        return SustainedStatusKind::BuffMind;
    default:
        return SustainedStatusKind::BuffOffense;
    }
}

SustainedStatusKind PickAuraKind(const BattleCombatantVisual& c, bool& out_found) noexcept
{
    out_found = true;
    if ((c.aura_flags & SceneAuraWardBarrier) != 0U)
    {
        return SustainedStatusKind::WardBarrier;
    }
    if ((c.aura_flags & SceneAuraStanceFocus) != 0U)
    {
        return SustainedStatusKind::StanceFocus;
    }
    if ((c.aura_flags & SceneAuraVulnFire) != 0U)
    {
        return SustainedStatusKind::VulnFireDouse;
    }
    if ((c.aura_flags & SceneAuraVulnCurse) != 0U)
    {
        return SustainedStatusKind::VulnHolyGloom;
    }
    if ((c.aura_flags & SceneAuraStatBuff) != 0U)
    {
        return ResolveStatBuffKind(c.form_or_stat_hint & SceneCombatantHintMask);
    }
    if ((c.aura_flags & SceneAuraStatDebuff) != 0U)
    {
        return SustainedStatusKind::DebuffStat;
    }
    out_found = false;
    return SustainedStatusKind::Poison;
}

SustainedStatusKind PickPrimaryAilmentOrAura(const BattleCombatantVisual& c,
                                             bool& out_found) noexcept
{
    if (const auto ailment = ResolveStatusKind(c.status_flags))
    {
        out_found = true;
        return *ailment;
    }
    return PickAuraKind(c, out_found);
}

void EmitGentleRegenPulse(const NormPos& target, const Gates& gates) noexcept
{
    constexpr std::uint32_t kRegenMoteStartRgb = 0xB8FFD8U;
    constexpr std::uint32_t kRegenMoteEndRgb = 0xFFEFA8U;
    constexpr std::size_t kRegenMoteCount = 3U;
    constexpr float kRegenSpreadX = 0.022F;
    constexpr float kRegenSpreadY = 0.016F;
    constexpr float kRegenSpeed = 0.045F;
    constexpr float kRegenSize = 0.58F;
    constexpr float kRegenLifeSec = 0.44F;
    constexpr float kRegenEmissive = 0.36F;
    constexpr float kRegenAlpha = 0.48F;
    constexpr float kRegenConeRad = 0.45F;
    constexpr float kRegenGravity = -0.05F;
    constexpr float kRegenDrag = 2.0F;
    constexpr float kRegenImpulsePeak = 0.05F;
    constexpr float kRegenImpulseRadius = 28.0F;
    constexpr float kRegenImpulseDurationSec = 0.28F;
    platform::gfx::VisualMotifDesc motif{};
    motif.anchor = target;
    motif.luminance = platform::gfx::VisualLuminanceTier::SubtleGlint;
    motif.emit_primary = true;
    motif.primary = platform::gfx::ParticleEmitParams{
        .kind = platform::gfx::ParticleKind::HolyMote,
        .layer = platform::gfx::ParticleLayer::EffectFront,
        .count = kRegenMoteCount,
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = kRegenSpreadX,
        .spread_y = kRegenSpreadY,
        .speed = kRegenSpeed,
        .size = kRegenSize,
        .life_sec = kRegenLifeSec,
        .emissive = kRegenEmissive,
        .color_rgb = kRegenMoteStartRgb,
        .end_color_rgb = kRegenMoteEndRgb,
        .alpha_scale = kRegenAlpha,
        .dir_angle_rad = kUpAngle,
        .cone_half_angle_rad = kRegenConeRad,
        .gravity = kRegenGravity,
        .drag = kRegenDrag,
        .velocity_aligned = false,
        .world_anchored = true,
    };
    motif.custom_impulse_peak = kRegenImpulsePeak;
    motif.custom_impulse_radius = kRegenImpulseRadius;
    motif.custom_impulse_rgb = kRegenMoteStartRgb;
    motif.custom_impulse_duration_sec = kRegenImpulseDurationSec;
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

platform::gfx::ParticleEmitParams BuildSpellAnticipationParticles(const AbilityVisualProfile& prof,
                                                                  const NormPos& origin, int plevel,
                                                                  std::uint8_t power, bool aoe,
                                                                  int exp_spell_aura_mode) noexcept
{
    constexpr std::uint8_t kAnticipationPowerDiv = 60U;
    constexpr std::size_t kAnticipationMinCount = 2U;
    constexpr std::size_t kAnticipationAuraBonus = 2U;
    constexpr float kAnticipationSpreadX = 0.028F;
    constexpr float kAnticipationSpreadY = 0.022F;
    constexpr float kAnticipationSpeed = 0.06F;
    constexpr float kAnticipationSize = 0.54F;
    constexpr float kAnticipationLifeSec = 0.18F;
    constexpr float kAnticipationEmissiveScale = 0.65F;
    constexpr float kAnticipationAlpha = 0.52F;
    constexpr float kAnticipationConeRad = 1.2F;
    constexpr float kAnticipationGravity = -0.04F;
    constexpr float kAnticipationDrag = 3.4F;
    const std::size_t power_bonus =
        static_cast<std::size_t>(power / kAnticipationPowerDiv) + (aoe ? 1U : 0U);
    const std::size_t aura_bonus = exp_spell_aura_mode >= 2 ? kAnticipationAuraBonus : 0U;
    const std::size_t base_count = static_cast<std::size_t>(
        std::max<int>(static_cast<int>(kAnticipationMinCount), plevel + 1));
    return platform::gfx::ParticleEmitParams{
        .kind = prof.primary_kind,
        .layer = platform::gfx::ParticleLayer::EffectFront,
        .count = base_count + power_bonus + aura_bonus,
        .origin_x = origin.norm_x,
        .origin_y = origin.norm_y,
        .spread_x = kAnticipationSpreadX,
        .spread_y = kAnticipationSpreadY,
        .speed = kAnticipationSpeed,
        .size = kAnticipationSize,
        .life_sec = kAnticipationLifeSec,
        .emissive = ResolveProfileEmissive(prof.luminance) * kAnticipationEmissiveScale,
        .color_rgb = prof.start_rgb,
        .end_color_rgb = prof.end_rgb,
        .alpha_scale = kAnticipationAlpha,
        .dir_angle_rad = kUpAngle,
        .cone_half_angle_rad = kAnticipationConeRad,
        .gravity = kAnticipationGravity,
        .drag = kAnticipationDrag,
        .velocity_aligned = false,
        .world_anchored = true,
        .animated_lifetime = true,
    };
}

void EmitSpellAnticipation(const AbilityVisualProfile& prof, const NormPos& origin, int plevel,
                           std::uint8_t power, bool aoe, int exp_spell_aura_mode,
                           const Gates& gates) noexcept
{
    if (prof.family == MechanicFamily::Placeholder || prof.family == MechanicFamily::TacticalTrick)
    {
        return;
    }
    constexpr float kAnticipationImpulsePeak = 0.08F;
    constexpr float kAnticipationImpulseRadius = 34.0F;
    constexpr float kAnticipationImpulseDurationSec = 0.22F;
    platform::gfx::VisualMotifDesc motif{};
    motif.anchor = origin;
    motif.luminance = ToPlatformLum(prof.luminance);
    motif.emit_primary = true;
    motif.primary =
        BuildSpellAnticipationParticles(prof, origin, plevel, power, aoe, exp_spell_aura_mode);
    if (prof.luminance != LuminanceClass::NonLuminous)
    {
        motif.custom_impulse_peak = kAnticipationImpulsePeak;
        motif.custom_impulse_radius = kAnticipationImpulseRadius;
        motif.custom_impulse_rgb = prof.start_rgb;
        motif.custom_impulse_duration_sec = kAnticipationImpulseDurationSec;
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void EmitSpellAfterglow(const AbilityVisualProfile& prof, const NormPos& target,
                        const Gates& gates) noexcept
{
    if (prof.luminance == LuminanceClass::NonLuminous ||
        prof.family == MechanicFamily::Placeholder || prof.family == MechanicFamily::TacticalTrick)
    {
        return;
    }
    constexpr std::size_t kAfterglowCount = 2U;
    constexpr float kAfterglowSpreadX = 0.032F;
    constexpr float kAfterglowSpreadY = 0.024F;
    constexpr float kAfterglowSpeed = 0.055F;
    constexpr float kAfterglowSize = 0.52F;
    constexpr float kAfterglowLifeSec = 0.16F;
    constexpr float kAfterglowEmissiveScale = 0.45F;
    constexpr float kAfterglowAlpha = 0.28F;
    constexpr float kAfterglowConeRad = 1.4F;
    constexpr float kAfterglowGravityMul = 0.25F;
    constexpr float kAfterglowDrag = 3.6F;
    platform::gfx::VisualMotifDesc motif{};
    motif.anchor = target;
    motif.luminance = platform::gfx::VisualLuminanceTier::SubtleGlint;
    motif.emit_primary = true;
    motif.primary = platform::gfx::ParticleEmitParams{
        .kind = prof.secondary_kind,
        .layer = platform::gfx::ParticleLayer::EffectFront,
        .count = kAfterglowCount,
        .origin_x = target.norm_x,
        .origin_y = target.norm_y,
        .spread_x = kAfterglowSpreadX,
        .spread_y = kAfterglowSpreadY,
        .speed = kAfterglowSpeed,
        .size = kAfterglowSize,
        .life_sec = kAfterglowLifeSec,
        .emissive = ResolveProfileEmissive(prof.luminance) * kAfterglowEmissiveScale,
        .color_rgb = prof.end_rgb,
        .end_color_rgb = prof.start_rgb,
        .alpha_scale = kAfterglowAlpha,
        .dir_angle_rad = kUpAngle,
        .cone_half_angle_rad = kAfterglowConeRad,
        .gravity = prof.gravity * kAfterglowGravityMul,
        .drag = kAfterglowDrag,
        .velocity_aligned = false,
        .world_anchored = true,
        .animated_lifetime = true,
    };
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void DispatchHealOrReviveCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                             bool has_origin, int plevel, int battle_modern_fx_level,
                             int exp_spell_aura_mode, const Gates& gates) noexcept
{
    if (ev.spell_id != 0U)
    {
        DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, has_origin,
                             plevel, false, false, battle_modern_fx_level, gates, ev.power,
                             ev.aoe != 0U, exp_spell_aura_mode, ev.combo_step);
        return;
    }
    constexpr float kPassiveRegenMaxIntensity = 0.65F;
    if (ev.cue == FeedbackCueID::Heal && ev.intensity <= kPassiveRegenMaxIntensity)
    {
        // Passive turn regen uses a soft, shimmer-free rising glow instead of a full burst.
        EmitGentleRegenPulse(target, gates);
        return;
    }
    if (ev.cue == FeedbackCueID::Heal && ev.status_mask == kHealStatusMask)
    {
        platform::gfx::VisualMotifDesc motif =
            MakeBurst(target, kHealStatusBurst, static_cast<std::size_t>(plevel) + 2U);
        motif.cascade_pigment = kHealStatusCascade.pigment;
        motif.glimmer_count = kHealStatusGlimmers;
        motif.cascade_emissive = kHealStatusCascade.emissive;
        motif.primary.animated_lifetime = true;
        motif.cascade_animated_lifetime = true;
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return;
    }
    const std::uint16_t fallback_id =
        ev.cue == FeedbackCueID::Revive ? kRevivePresetId : kHealPresetId;
    DispatchProfileBurst(LookupAbilityVisualProfile(fallback_id), target, origin, has_origin,
                         plevel, false, false, battle_modern_fx_level, gates);
}

void DispatchHeartbeatCue(const FeedbackEvent& ev, const NormPos& target, int plevel,
                          const Gates& gates) noexcept
{
    if (ev.status_mask != 0U)
    {
        platform::gfx::VisualMotifDesc motif =
            MakePillar(target, kHeartbeatPillar, static_cast<std::size_t>(plevel) + 2U);
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kHeartbeatImpulse);
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return;
    }
    DispatchBurst(target, kHeartbeatBurst, kHeartbeatBurstCount, gates);
}

void DispatchEnemyDefeatCue(const FeedbackEvent& ev, const NormPos& target, int plevel,
                            int battle_modern_fx_level, const Gates& gates) noexcept
{
    const float scale = LevelScale(plevel) * CritMul(ev.boss_flag, kBossScaleMul);
    const auto count = std::min<std::size_t>(kMaxBurstCount, ScaledCount(kDefeatCountMul, scale));
    platform::gfx::VisualMotifDesc motif =
        MakeBurst(target, ev.boss_flag ? kBossDefeatBurst : kDefeatBurst, count);
    motif.primary.animated_lifetime = true;
    if (ev.boss_flag && battle_modern_fx_level > 0)
    {
        AttachWave(motif, target, kBossDefeatWaveIntensity * LevelScale(battle_modern_fx_level),
                   kBossDefeatWaveRadius, kBossDefeatWaveRgb, true, kBossDefeatWaveSec);
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void DispatchHitCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                    int plevel, int battle_modern_fx_level, int exp_spell_aura_mode,
                    const Gates& gates) noexcept
{
    (void)origin;
    (void)exp_spell_aura_mode;
    if (ev.spell_id != 0U)
    {
        // Spell impacts emit their own single profile burst via SpellImpact.
        return;
    }
    HandleBasicHitBurst(ev, target, plevel, false, battle_modern_fx_level, gates);
}

void DispatchCritCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                     int plevel, int battle_modern_fx_level, int exp_spell_aura_mode,
                     const Gates& gates) noexcept
{
    (void)origin;
    (void)exp_spell_aura_mode;
    if (ev.spell_id != 0U && ev.cue != FeedbackCueID::SuperComboStep)
    {
        // Spell crit bursts are emitted once via SpellImpact carrying the severe/crit flag.
        return;
    }
    HandleBasicHitBurst(ev, target, plevel, true, battle_modern_fx_level, gates);
}

bool DispatchCombatCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                       bool has_target, bool has_origin, int plevel, int battle_modern_fx_level,
                       int exp_spell_aura_mode, const Gates& gates) noexcept
{
    switch (ev.cue)
    {
    case FeedbackCueID::OutgoingHit:
    case FeedbackCueID::IncomingHit:
        DispatchHitCue(ev, target, origin, plevel, battle_modern_fx_level, exp_spell_aura_mode,
                       gates);
        return true;
    case FeedbackCueID::OutgoingCrit:
    case FeedbackCueID::IncomingCrit:
    case FeedbackCueID::SuperComboStep:
        DispatchCritCue(ev, target, origin, plevel, battle_modern_fx_level, exp_spell_aura_mode,
                        gates);
        return true;
    case FeedbackCueID::ParryBlock:
        HandleParryBurst(ev, target, plevel, gates);
        return true;
    case FeedbackCueID::SpellCast:
        ResetAoeDedupe();
        if (ev.spell_id != 0U && has_origin)
        {
            EmitSpellAnticipation(LookupAbilityVisualProfile(ev.spell_id), origin, plevel, ev.power,
                                  ev.aoe != 0U, exp_spell_aura_mode, gates);
        }
        return true;
    case FeedbackCueID::SpellImpact:
        if (ev.spell_id != 0U && has_target)
        {
            const auto& prof = LookupAbilityVisualProfile(ev.spell_id);
            const bool crit_or_heavy = ev.aoe || ((ev.style & runtime::kFeedbackFlagSevere) != 0U);
            DispatchProfileBurst(prof, target, origin, has_origin, plevel, crit_or_heavy, false,
                                 battle_modern_fx_level, gates, ev.power, ev.aoe != 0U,
                                 exp_spell_aura_mode, ev.combo_step);
            const NormPos afterglow_anchor =
                (has_origin && prof.anchor_role == SpellAnchorRole::SelfOrigin) ? origin : target;
            EmitSpellAfterglow(prof, afterglow_anchor, gates);
        }
        return true;
    case FeedbackCueID::Heal:
    case FeedbackCueID::Revive:
        if (has_target)
        {
            DispatchHealOrReviveCue(ev, target, origin, has_origin, plevel, battle_modern_fx_level,
                                    exp_spell_aura_mode, gates);
        }
        return true;
    default:
        return false;
    }
}

void DispatchLevelUpCue(const NormPos& target, int plevel, const Gates& gates) noexcept
{
    PillarTuning pillar = kLevelUpPillar;
    pillar.beam_count =
        static_cast<std::size_t>(std::min(kLevelUpBeamCap, kLevelUpBeamBase + plevel));
    platform::gfx::VisualMotifDesc motif = MakePillar(
        target, pillar,
        static_cast<std::size_t>(std::min(kLevelUpStarCap, kLevelUpStarBase + (plevel * 2))));
    motif.cascade_animated_lifetime = true;
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kLevelUpImpulse);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void DispatchBossRoarCue(const NormPos& target, int battle_modern_fx_level,
                         const Gates& gates) noexcept
{
    if (battle_modern_fx_level <= 0)
    {
        return;
    }
    platform::gfx::VisualMotifDesc motif{};
    motif.anchor = target;
    AttachWave(motif, target, kBossRoarWaveIntensity * LevelScale(battle_modern_fx_level),
               kBossRoarWaveRadius, kBossRoarWaveRgb, true, kBossRoarWaveSec);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

bool DispatchOutcomeCue(const FeedbackEvent& ev, const NormPos& target, const NormPos& origin,
                        bool has_target, bool has_origin, int plevel, int battle_modern_fx_level,
                        const Gates& gates) noexcept
{
    switch (ev.cue)
    {
    case FeedbackCueID::LevelUp:
        DispatchLevelUpCue(target, plevel, gates);
        return true;
    case FeedbackCueID::Preemptive:
    {
        ResetAoeDedupe();
        platform::gfx::VisualMotifDesc motif =
            MakePillar(target, kPreemptivePillar, LevelPlus(plevel, kOutcomeStarBonus));
        motif.cascade_animated_lifetime = true;
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return true;
    }
    case FeedbackCueID::Victory:
    {
        ResetAoeDedupe();
        platform::gfx::VisualMotifDesc motif =
            MakePillar(target, kVictoryPillar, LevelPlus(plevel, kOutcomeStarBonus));
        motif.cascade_animated_lifetime = true;
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return true;
    }
    case FeedbackCueID::Heartbeat:
        DispatchHeartbeatCue(ev, target, plevel, gates);
        return true;
    case FeedbackCueID::PartyKO:
    {
        platform::gfx::VisualMotifDesc motif = MakeBurst(target, kPartyKoBurst, kPartyKoBurstCount);
        motif.primary.animated_lifetime = true;
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return true;
    }
    case FeedbackCueID::EnemyDefeat:
        DispatchEnemyDefeatCue(ev, target, plevel, battle_modern_fx_level, gates);
        return true;
    case FeedbackCueID::DragonShift:
    case FeedbackCueID::DragonRevert:
        HandleDragonShiftBurst(ev, target, plevel, battle_modern_fx_level, gates);
        return true;
    case FeedbackCueID::BossRoar:
        DispatchBossRoarCue(target, battle_modern_fx_level, gates);
        return true;
    case FeedbackCueID::StatusInflict:
    case FeedbackCueID::PoisonTick:
        if (has_target)
        {
            HandleStatusEvent(ev, target, origin, has_origin, plevel, gates);
        }
        return true;
    case FeedbackCueID::StatusRecover:
        if (has_target)
        {
            DispatchProfileBurst(LookupAbilityVisualProfile(kStatusRecoverPresetId), target, origin,
                                 has_origin, std::min(plevel, 1), false, false, 0, gates);
        }
        return true;
    default:
        return false;
    }
}

float ResolveAuraAlphaMul(int status_aura_level) noexcept
{
    if (status_aura_level <= 1)
    {
        return kAuraAlphaLow;
    }
    if (status_aura_level == 2)
    {
        return 1.0F;
    }
    return kAuraAlphaHigh;
}

void EmitDragonFormAura(const BattleCombatantVisual& c, const NormPos& pos, std::uint8_t idx,
                        int status_aura_level, std::uint64_t tick, bool exp_ribbons,
                        float alpha_mul, const Gates& aura_gates) noexcept
{
    const std::uint8_t form_id =
        (c.aura_flags & SceneAuraWeretiger) != 0U
            ? kWeretigerFormId
            : static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    const auto& form = LookupDragonFormVisualProfile(form_id);
    const std::uint32_t cadence = std::max<std::uint32_t>(
        kDragonCadenceFloor, form.cadence_ticks / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * kDragonAuraStagger)) % cadence) != 0U)
    {
        return;
    }
    const bool alt = ((tick / cadence) & 1U) != 0U;
    EmitOneSustainedMote(pos, alt ? form.secondary_kind : form.primary_kind, form.start_rgb,
                         form.end_rgb, form.gravity, kDragonMoteSpeed, kDragonMoteLife,
                         kDragonMoteAlpha * alpha_mul, form.emissive);
    if (exp_ribbons)
    {
        const float ribbon_emissive =
            form.emissive > 0.0F ? std::max(kDragonRibbonEmissiveFloor, form.emissive) : 0.0F;
        PillarTuning ribbon{{form.start_rgb, form.end_rgb},
                            1U,
                            kDragonRibbonAlpha * alpha_mul,
                            ribbon_emissive,
                            false};
        DispatchPillar(pos, ribbon, 1U, aura_gates, true);
    }
}

void EmitStanceFocusAura(std::uint8_t hint, const NormPos& pos, std::uint8_t idx,
                         int status_aura_level, std::uint64_t tick, float alpha_mul,
                         const Gates& aura_gates) noexcept
{
    const std::uint32_t cadence = std::max<std::uint32_t>(
        kStanceCadenceFloor, kStanceCadenceBase / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * kStanceAuraStagger)) % cadence) != 0U)
    {
        return;
    }
    if (hint == kStanceHintPillar)
    {
        PillarTuning pillar = kStancePillar;
        pillar.beam_alpha = kStancePillar.beam_alpha * alpha_mul;
        DispatchPillar(pos, pillar, 1U, aura_gates, true);
        return;
    }
    EmitOneSustainedMote(pos, kStanceMote.kind, kStanceMote.pigment.start_rgb,
                         kStanceMote.pigment.end_rgb, kStanceMote.gravity, kStanceMote.speed,
                         kStanceMote.life_sec, kStanceMote.alpha_scale * alpha_mul,
                         kStanceMote.emissive);
}

void EmitCombatantAura(const FieldEnvironment& field, std::uint8_t idx, int status_aura_level,
                       std::uint64_t tick, bool exp_ribbons, float alpha_mul,
                       const Gates& aura_gates) noexcept
{
    const BattleCombatantVisual& c = field.combatants[idx];
    if ((c.aura_flags & SceneAuraActive) == 0U)
    {
        return;
    }
    // A combatant without a projected foot cannot use the screen-center UI fallback.
    const NormPos pos = platform::gfx::MapScreenToVisualCoord(
        static_cast<float>(c.screen_x), static_cast<float>(c.screen_y - kAuraAnchorLiftPx));
    if (!pos.in_view)
    {
        return;
    }
    if ((c.aura_flags & (SceneAuraDragonForm | SceneAuraWeretiger)) != 0U)
    {
        EmitDragonFormAura(c, pos, idx, status_aura_level, tick, exp_ribbons, alpha_mul,
                           aura_gates);
        return;
    }
    const auto hint = static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    if ((c.aura_flags & SceneAuraStanceFocus) != 0U && hint >= kStanceHintMin)
    {
        EmitStanceFocusAura(hint, pos, idx, status_aura_level, tick, alpha_mul, aura_gates);
        return;
    }
    bool found = false;
    const SustainedStatusKind sk = PickPrimaryAilmentOrAura(c, found);
    if (!found)
    {
        return;
    }
    const auto& prof = LookupSustainedStatusProfile(sk);
    const std::uint32_t cadence = std::max<std::uint32_t>(
        kStatusCadenceFloor, prof.cadence_ticks / static_cast<std::uint32_t>(status_aura_level));
    if (((tick + (static_cast<std::uint64_t>(idx) * kStatusAuraStagger)) % cadence) == 0U)
    {
        const bool battle = field.region == SceneBattle || field.region == SceneOutdoorBattle;
        EmitOneSustainedMote(pos, prof.kind, prof.start_rgb, prof.end_rgb, prof.gravity, prof.speed,
                             prof.life_sec, prof.alpha_scale * alpha_mul, prof.emissive, battle);
    }
}

} // namespace

void DispatchVisualFeedbackEvent(const FeedbackEvent& ev, int combat_particles_level,
                                 int battle_modern_fx_level,
                                 int experimental_spell_aura_mode) noexcept
{
    if (platform::gfx::IsWeatherVanillaDisabled() ||
        (combat_particles_level <= 0 && battle_modern_fx_level <= 0))
    {
        return;
    }
    const Gates gates{
        .allow_particles = combat_particles_level > 0,
        .allow_impulses = combat_particles_level > 0 || battle_modern_fx_level > 0,
        .allow_waves = battle_modern_fx_level > 0,
    };
    const NormPos target = ToNormPos(ev.screen_x, ev.screen_y);
    const NormPos origin = ToNormPos(ev.origin_x, ev.origin_y);
    const bool has_target =
        ev.screen_x != kFeedbackCoordUnset && ev.screen_y != kFeedbackCoordUnset;
    const bool has_origin =
        ev.origin_x != kFeedbackCoordUnset && ev.origin_y != kFeedbackCoordUnset;
    const int plevel = std::max(0, combat_particles_level);
    if (DispatchCombatCue(ev, target, origin, has_target, has_origin, plevel,
                          battle_modern_fx_level, experimental_spell_aura_mode, gates))
    {
        return;
    }
    if (DispatchOutcomeCue(ev, target, origin, has_target, has_origin, plevel,
                           battle_modern_fx_level, gates))
    {
        return;
    }
    HandleFieldOrMinigame(ev, target, plevel, gates);
}

void EmitSustainedBattleAuras(const FieldEnvironment& field, int status_aura_level,
                              std::uint64_t tick, int experimental_spell_aura_mode) noexcept
{
    if (status_aura_level <= 0 || platform::gfx::IsWeatherVanillaDisabled() ||
        field.region == SceneMap || field.combatant_count == 0U)
    {
        return;
    }
    const bool exp_ribbons = experimental_spell_aura_mode >= 2;
    const float alpha_mul = ResolveAuraAlphaMul(status_aura_level);
    const std::uint8_t count =
        std::min<std::uint8_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    const Gates aura_gates{.allow_particles = true, .allow_impulses = false, .allow_waves = false};
    for (std::uint8_t i = 0U; i < count; ++i)
    {
        EmitCombatantAura(field, i, status_aura_level, tick, exp_ribbons, alpha_mul, aura_gates);
    }
}

} // namespace runtime
