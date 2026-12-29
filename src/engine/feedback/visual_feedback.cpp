#include "engine/feedback/visual_feedback.h"

#include "compat/psx/gpu/scene.h"
#include "engine/feedback/mechanic_catalog.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "sdk/runtime/feedback.h"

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

constexpr std::size_t kMaxSpellBurstCount = 24U;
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

// Okabe-Ito CVD-safe feedback palette
constexpr std::uint32_t kOkabeBluishGreen = 0x009E73U;
constexpr std::uint32_t kOkabeWarmCream = 0xFFEFA8U;
constexpr std::uint32_t kOkabeOrangeGold = 0xE69F00U;
constexpr std::uint32_t kOkabeVermilion = 0xD55E00U;
constexpr std::uint32_t kOkabeYellow = 0xF0E442U;
constexpr std::uint32_t kOkabeSkyBlue = 0x56B4E9U;
constexpr std::uint32_t kOkabeBlue = 0x0072B2U;
constexpr std::uint32_t kOkabeRedPurple = 0xCC79A7U;
constexpr std::uint32_t kChrysmAzure = 0x56B4E9U;
constexpr std::uint32_t kChrysmGold = 0xFFF4C8U;

constexpr BurstTuning kBasicHitBurst{platform::gfx::ParticleKind::ShimmerGlint,
                                     platform::gfx::ParticleLayer::Effect,
                                     0.020F,
                                     0.018F,
                                     0.32F,
                                     0.78F,
                                     0.22F,
                                     0.58F,
                                     kOkabeVermilion,
                                     kOkabeYellow,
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
                                      1.10F,
                                      0.28F,
                                      0.80F,
                                      kOkabeYellow,
                                      kOkabeVermilion,
                                      0.90F,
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

constexpr ImpulseTuning kBasicPlainImpulse{kOkabeVermilion, 32.0F, 0.10F, 0.14F};
constexpr BasicHitExtras kBasicCritExtras{{kOkabeYellow, 48.0F, 0.22F, 0.22F}, 0.44F, 0.46F, 52.0F};
constexpr BasicHitExtras kBasicComboExtras{
    {kOkabeVermilion, 38.0F, 0.15F, 0.16F}, 0.36F, 0.38F, 40.0F};
constexpr float kBasicExtrasCascadeEmissive = 0.68F;
constexpr int kBasicGlimmerCap = 4;

constexpr BurstTuning kParryBurst{platform::gfx::ParticleKind::FrostShard,
                                  platform::gfx::ParticleLayer::EffectFront,
                                  0.018F,
                                  0.018F,
                                  0.42F,
                                  0.92F,
                                  0.26F,
                                  0.52F,
                                  0xE8F6FFU,
                                  kOkabeSkyBlue,
                                  0.86F,
                                  0.0F,
                                  0.52F,
                                  0.80F,
                                  4.2F,
                                  true};
constexpr ImpulseTuning kParryImpulse{kOkabeSkyBlue, 34.0F, 0.12F, 0.14F};
constexpr ImpulseTuning kBlockImpulse{kOkabeBlue, 30.0F, 0.08F, 0.14F};
constexpr ImpulseTuning kCounterImpulse{kOkabeYellow, 38.0F, 0.15F, 0.16F};
constexpr std::uint16_t kBlockStatusMask = 1U;
constexpr std::uint16_t kCounterStatusMask = 2U;
constexpr float kParryDirLeft = -0.45F;
constexpr float kParryDirRight = -2.69F;
constexpr std::uint8_t kParryLeftSlotLimit = 3U;
constexpr std::size_t kParryMinCount = 3U;
constexpr int kParryCountPerLevel = 3;

constexpr BurstTuning kDragonShiftBurst{platform::gfx::ParticleKind::ChrysmSparkle,
                                        platform::gfx::ParticleLayer::EffectFront,
                                        0.048F,
                                        0.042F,
                                        0.18F,
                                        0.84F,
                                        0.30F,
                                        0.56F,
                                        kChrysmAzure,
                                        kChrysmGold,
                                        0.70F,
                                        kUpAngle,
                                        kPi,
                                        -0.06F,
                                        3.8F};
constexpr BurstTuning kDragonRevertBurst{platform::gfx::ParticleKind::ShimmerGlint,
                                         platform::gfx::ParticleLayer::EffectFront,
                                         0.048F,
                                         0.042F,
                                         0.16F,
                                         0.66F,
                                         0.30F,
                                         0.26F,
                                         0U,
                                         0U,
                                         0.54F,
                                         kUpAngle,
                                         kPi,
                                         0.16F,
                                         3.2F};
constexpr int kDragonBaseCount = 4;
constexpr int kDragonCountPerLevel = 2;
constexpr int kDragonBeamCap = 4;
constexpr float kDragonBeamAlpha = 0.44F;
constexpr float kDragonBeamSize = 1.24F;
constexpr float kDragonGlimmerSize = 0.72F;
constexpr float kDragonCascadeEmissive = 0.70F;
constexpr float kDragonWaveIntensity = 0.48F;
constexpr float kDragonWaveRadius = 56.0F;
constexpr float kDragonWaveSec = 0.34F;

constexpr float kStatusBurstSpreadX = 0.038F;
constexpr float kStatusBurstSpreadY = 0.032F;
constexpr float kStatusBurstSpeed = 0.14F;
constexpr float kStatusBurstSize = 1.1F;
constexpr float kStatusBurstLifeScale = 0.75F;
constexpr float kStatusBurstDrag = 2.0F;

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

constexpr BurstTuning kApRestoreBurst{platform::gfx::ParticleKind::ChrysmSparkle,
                                      platform::gfx::ParticleLayer::EffectFront,
                                      0.032F,
                                      0.026F,
                                      0.14F,
                                      0.72F,
                                      0.42F,
                                      0.42F,
                                      kOkabeSkyBlue,
                                      kOkabeBlue,
                                      0.74F,
                                      kUpAngle,
                                      0.75F,
                                      -0.18F,
                                      2.4F};
constexpr CascadeTuning kApRestoreCascade{{kOkabeSkyBlue, kOkabeBlue}, 0U, 0.0F, 0.40F};
constexpr ImpulseTuning kApRestoreImpulse{kOkabeSkyBlue, 28.0F, 0.08F, 0.24F};
constexpr std::uint32_t kHealStatusMask = 2U;
constexpr std::size_t kHealStatusGlimmers = 2U;

constexpr BurstTuning kApDrainBurst{platform::gfx::ParticleKind::VoidWisp,
                                    platform::gfx::ParticleLayer::EffectFront,
                                    0.030F,
                                    0.024F,
                                    0.08F,
                                    0.68F,
                                    0.40F,
                                    0.28F,
                                    kOkabeRedPurple,
                                    kOkabeBlue,
                                    0.64F,
                                    kPi * 0.5F,
                                    0.65F,
                                    0.18F,
                                    2.2F};
constexpr ImpulseTuning kApDrainImpulse{kOkabeRedPurple, 26.0F, 0.06F, 0.24F};

constexpr BurstTuning kHpRegenBurst{platform::gfx::ParticleKind::HolyMote,
                                    platform::gfx::ParticleLayer::EffectFront,
                                    0.024F,
                                    0.018F,
                                    0.048F,
                                    1.10F,
                                    0.46F,
                                    0.34F,
                                    kOkabeBluishGreen,
                                    kOkabeWarmCream,
                                    0.74F,
                                    kUpAngle,
                                    0.45F,
                                    -0.06F,
                                    2.0F,
                                    false,
                                    true};
constexpr ImpulseTuning kHpRegenImpulse{kOkabeBluishGreen, 28.0F, 0.05F, 0.30F};
constexpr BurstTuning kHpGainBurst{platform::gfx::ParticleKind::HolyMote,
                                   platform::gfx::ParticleLayer::EffectFront,
                                   0.034F,
                                   0.026F,
                                   0.16F,
                                   0.78F,
                                   0.44F,
                                   0.44F,
                                   kOkabeBluishGreen,
                                   kOkabeOrangeGold,
                                   0.80F,
                                   kUpAngle,
                                   0.65F,
                                   -0.22F,
                                   2.4F};
constexpr ImpulseTuning kHpGainImpulse{kOkabeBluishGreen, 34.0F, 0.10F, 0.28F};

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

constexpr float kDefaultWaveSec = 0.28F;
constexpr float kWaveMaxIntensity = 0.50F;
constexpr float kRetailPowerRef = 120.0F;
constexpr float kRetailPowerBase = 0.88F;
constexpr float kRetailPowerGain = 0.36F;
constexpr float kAoeCountMul = 1.18F;
constexpr float kCritCountMul = 1.45F;
constexpr float kCritImpulseScale = 1.25F;
constexpr float kHitImpulseScale = 0.85F;
constexpr std::uint8_t kHighTier = 3U;
constexpr std::size_t kTierBaseCount = 3U;
constexpr std::size_t kSummonBaseCount = 8U;

constexpr std::size_t kSecondaryMinCount = 4U;
constexpr std::size_t kSecondaryCountDiv = 3U;
constexpr float kSecondarySpreadX = 0.04F;
constexpr float kSecondarySpreadY = 0.03F;
constexpr float kSecondarySpeedMul = 0.72F;
constexpr float kSecondarySize = 1.12F;
constexpr float kSecondaryLifeMul = 1.12F;
constexpr float kSecondaryEmissiveMul = 0.75F;
constexpr float kSecondaryAlphaMul = 0.78F;
constexpr float kSecondaryGravityMul = 0.8F;
constexpr float kSecondaryDragMul = 0.9F;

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

constexpr std::uint32_t kAuraCadenceDivisor = 3U;
constexpr std::uint32_t kDragonCadenceFloor = 10U;
constexpr std::uint64_t kDragonAuraStagger = 19U;
constexpr float kDragonMoteSpeed = 0.055F;
constexpr float kDragonMoteLife = 0.58F;
constexpr float kDragonMoteAlpha = 0.82F;
constexpr float kDragonRibbonAlpha = 0.48F;
constexpr float kDragonRibbonEmissiveFloor = 0.32F;
constexpr std::uint32_t kStanceCadenceFloor = 12U;
constexpr std::uint32_t kStanceCadenceBase = 48U;
constexpr std::uint64_t kStanceAuraStagger = 17U;
constexpr MoteTuning kStanceMote{platform::gfx::ParticleKind::StarGlimmer,
                                 {0xC4F4FFU, 0xFFE28AU},
                                 -0.14F,
                                 0.055F,
                                 0.68F,
                                 0.44F,
                                 0.32F};
constexpr std::uint32_t kStatusCadenceFloor = 12U;
constexpr std::uint64_t kStatusAuraStagger = 23U;
constexpr float kAuraAlphaLow = 0.98F;
constexpr float kAuraAlphaHigh = 1.52F;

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
        .animated_lifetime = true,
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
                    const Gates& gates) noexcept
{
    auto motif = MakePillar(target, p, stars);
    motif.cascade_animated_lifetime = true;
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
    motif.cascade_animated_lifetime = true;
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

float ResolveRetailPowerMul(std::uint8_t retail_power) noexcept
{
    const float power_ratio =
        std::clamp(static_cast<float>(retail_power) / kRetailPowerRef, 0.0F, 1.0F);
    return retail_power > 0U ? (kRetailPowerBase + (kRetailPowerGain * power_ratio)) : 1.0F;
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
    const float scale = LevelScale(level > 0 ? level : battle_modern_fx_level);
    const float retail_power_mul = ResolveRetailPowerMul(retail_power);
    const float count_f = static_cast<float>(ResolveProfileBaseCount(prof)) * scale *
                          retail_power_mul * PickF(retail_aoe, kAoeCountMul, 1.0F) *
                          CritMul(crit_boost, kCritCountMul);
    const auto count =
        std::min<std::size_t>(kMaxSpellBurstCount, static_cast<std::size_t>(std::lround(count_f)));
    auto motif = BuildAbilityBurst(prof, target, origin, has_origin, is_hit, crit_boost, count);
    const auto& anchor = motif.anchor;
    // Only a visible receiver can claim the shared impulse and crest for an area spell.
    if (!anchor.in_view)
    {
        return;
    }
    const auto& primary = motif.primary;
    AttachProfileSecondary(motif, prof, anchor, count, primary.emissive, primary.dir_angle_rad,
                           primary.cone_half_angle_rad);
    if (ShouldAttachAoeUnifiedFx(prof.ability_id, retail_aoe, action_serial))
    {
        // A monster breath has a short contact glint even when the cloud itself is dark.
        const auto contact = prof.family == MechanicFamily::MonsterBreath
                                 ? LuminanceClass::SubtleGlint
                                 : prof.luminance;
        AttachPresetImpulse(motif, contact, prof.impulse_preset,
                            scale * retail_power_mul *
                                PickF(crit_boost, kCritImpulseScale, kHitImpulseScale),
                            prof.start_rgb);
        AttachProfileCascadeAndWave(motif, prof, anchor, level, crit_boost, battle_modern_fx_level,
                                    retail_aoe, exp_spell_aura_mode);
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void AttachImpactMark(platform::gfx::VisualMotifDesc& motif, platform::gfx::ParticleKind kind,
                      float size) noexcept
{
    constexpr float kMarkDuration = 0.32F;
    motif.emit_secondary = true;
    auto& mark = motif.secondary;
    mark = motif.primary;
    mark.kind = kind;
    mark.count = 1U;
    mark.size = size;
    mark.life_sec = kMarkDuration;
    mark.spread_x = mark.spread_y = mark.speed = mark.gravity = 0.0F;
    mark.velocity_aligned = false;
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
    if (crit && !motif.emit_secondary)
    {
        constexpr float kBladeSize = 3.8F;
        AttachImpactMark(motif, platform::gfx::ParticleKind::SlashArc, kBladeSize);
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
    std::uint32_t c0 = tune.color_rgb;
    std::uint32_t c1 = tune.end_color_rgb;
    const bool use_elem = ev.spell_id == 0U && ev.element_mask != 0U && level > 0;
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    if (use_elem)
    {
        const auto sig = platform::gfx::ResolveElementalSignature(ev.element_mask);
        c0 = sig.pigment.start_rgb;
        c1 = sig.pigment.end_rgb;
        motif.primary.kind = sig.primary_kind;
        motif.primary.color_rgb = c0;
        motif.primary.end_color_rgb = c1;
        motif.primary.gravity = sig.gravity;
        motif.primary.drag = sig.drag;
        motif.primary.speed = sig.speed * combo_mul;
        motif.primary.emissive = sig.emissive;
        if (count >= 2U)
        {
            const std::size_t accent_count = std::max<std::size_t>(1U, count / 3U);
            motif.primary.count = count - accent_count;
            motif.emit_secondary = true;
            motif.secondary = motif.primary;
            motif.secondary.kind = sig.accent_kind;
            motif.secondary.layer = platform::gfx::ParticleLayer::EffectFront;
            motif.secondary.count = accent_count;
            motif.secondary.emissive = std::max(emit.emissive, sig.emissive * 0.75F);
            motif.secondary.velocity_aligned = false;
        }
        if (!crit && !combo)
        {
            AttachPresetImpulse(motif, LuminanceClass::SubtleGlint, sig.impulse_preset, scale, c0);
        }
    }
    if (!use_elem || crit || combo)
    {
        AttachBasicHitExtras(motif, target, c0, c1, level, crit, combo, battle_modern_fx_level);
    }
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void HandleParryBurst(const FeedbackEvent& ev, const NormPos& target, int level,
                      const Gates& gates) noexcept
{
    const bool is_block = ev.status_mask == kBlockStatusMask;
    const bool is_counter = ev.status_mask == kCounterStatusMask;
    const std::size_t count = std::max<std::size_t>(
        kParryMinCount, static_cast<std::size_t>(kParryCountPerLevel * std::max(1, level)));
    platform::gfx::ParticleEmitParams emit = MakeEmit(target, kParryBurst, count);
    emit.dir_angle_rad = ev.actor_slot < kParryLeftSlotLimit ? kParryDirLeft : kParryDirRight;
    if (is_block)
    {
        emit.color_rgb = kOkabeSkyBlue;
        emit.end_color_rgb = kOkabeBlue;
        emit.emissive = 0.35F;
        emit.count = std::min<std::size_t>(4U, count);
    }
    else if (is_counter)
    {
        emit.color_rgb = kOkabeYellow;
        emit.end_color_rgb = kOkabeBlue;
        emit.emissive = 0.62F;
    }
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    constexpr float kGuardSize = 3.4F;
    AttachImpactMark(motif, platform::gfx::ParticleKind::ShieldHex, kGuardSize);
    const ImpulseTuning& impulse =
        is_block ? kBlockImpulse : (is_counter ? kCounterImpulse : kParryImpulse);
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, impulse);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

void AttachDragonShiftCascade(platform::gfx::VisualMotifDesc& motif, const NormPos& target,
                              int level, int battle_modern_fx_level, std::uint32_t c0,
                              std::uint32_t end_rgb, float form_emissive) noexcept
{
    const bool luminous = form_emissive > 0.0F;
    // Beat 2 & 3: chrysm beam accent + gentle settling crystal sparks + localized floor bounce.
    motif.cascade_pigment = {c0, end_rgb};
    motif.beam_count = static_cast<std::size_t>(std::min(kDragonBeamCap, 2 + level));
    motif.glimmer_count =
        luminous ? static_cast<std::size_t>(std::min(5, 2 + level)) : std::size_t{2U};
    motif.beam_alpha = kDragonBeamAlpha;
    motif.beam_size = kDragonBeamSize;
    motif.glimmer_size = kDragonGlimmerSize;
    motif.cascade_emissive = luminous ? kDragonCascadeEmissive : 0.0F;
    motif.cascade_animated_lifetime = true;
    const ImpulseTuning shift_impulse =
        luminous ? ImpulseTuning{c0, 56.0F, std::min(0.20F, 0.18F * LevelScale(level)), 0.34F}
                 : ImpulseTuning{c0, 40.0F, 0.08F, 0.24F};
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
    const auto* gene =
        gene_count > 0U && gene0 < kMechanicGeneCount ? &LookupGeneVisualProfile(gene0) : nullptr;
    const auto luminance = gene ? gene->luminance : form.luminance;
    const bool shifting = ev.cue == FeedbackCueID::DragonShift;
    const auto count = std::min<std::size_t>(
        kMaxBurstCount,
        static_cast<std::size_t>(kDragonBaseCount + (level * kDragonCountPerLevel)));
    platform::gfx::ParticleEmitParams emit =
        MakeEmit(target, shifting ? kDragonShiftBurst : kDragonRevertBurst, count);
    emit.kind = shifting ? platform::gfx::ParticleKind::ChrysmSparkle
                         : (gene ? gene->kind : form.primary_kind);
    emit.color_rgb = gene ? gene->start_rgb : form.start_rgb;
    emit.end_color_rgb = gene ? gene->end_rgb : form.end_rgb;
    if (shifting)
    {
        // Beat 1: subtle inward chrysm gather tinted by gene/form palette.
        emit.gravity = -0.06F;
        if (emit.color_rgb == 0U)
        {
            emit.color_rgb = kChrysmAzure;
        }
        if (emit.end_color_rgb == 0U)
        {
            emit.end_color_rgb = kChrysmGold;
        }
    }
    else
    {
        emit.gravity = std::max(0.14F, form.gravity);
    }
    emit.emissive = gene ? ResolveProfileEmissive(luminance)
                         : std::min(form.emissive, ResolveProfileEmissive(luminance));
    platform::gfx::VisualMotifDesc motif = platform::gfx::MakeBurstMotif(target, emit);
    if (shifting)
    {
        constexpr float kTransformSize = 4.6F;
        AttachImpactMark(motif, platform::gfx::ParticleKind::SacredSigil, kTransformSize);
        AttachDragonShiftCascade(motif, target, level, battle_modern_fx_level, emit.color_rgb,
                                 emit.end_color_rgb, emit.emissive);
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
                       bool has_origin, int level, int modern, int aura,
                       const Gates& gates) noexcept
{
    if (ev.cue == FeedbackCueID::PoisonTick && ev.status_mask == kHealStatusMask)
    {
        const std::size_t drain_count = std::clamp<std::size_t>(LevelPlus(level, 1U), 3U, 4U);
        platform::gfx::VisualMotifDesc motif = MakeBurst(target, kApDrainBurst, drain_count);
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kApDrainImpulse);
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return;
    }
    if (ev.spell_id != 0U)
    {
        DispatchProfileBurst(LookupAbilityVisualProfile(ev.spell_id), target, origin, has_origin,
                             level, false, false, modern, gates, ev.power, ev.aoe != 0U, aura,
                             ev.combo_step);
        return;
    }
    const auto& prof = LookupSustainedStatusProfile(
        ResolveStatusKind(ev.status_mask).value_or(SustainedStatusKind::Poison));
    (void)platform::gfx::DispatchVisualMotif(
        platform::gfx::MakeBurstMotif(
            target,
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
                .emissive = std::min(prof.emissive, ResolveProfileEmissive(prof.luminance)),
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
                          float alpha_scale, float emissive, const Gates& gates,
                          bool battle = true) noexcept
{
    auto motif = platform::gfx::MakeSustainedMoteMotif(pos, kind, {c0, c1}, grav, speed, life_sec,
                                                       alpha_scale, emissive);
    motif.primary.world_anchored = !battle;
    motif.primary.size = kind == platform::gfx::ParticleKind::VenomBubble ? 1.65F : 1.24F;
    motif.primary.animated_lifetime = true;
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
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
    platform::gfx::VisualMotifDesc motif = MakeBurst(target, kHpRegenBurst, 4U);
    AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kHpRegenImpulse);
    (void)platform::gfx::DispatchVisualMotif(motif, gates);
}

constexpr BurstTuning kAnticipationBurst{platform::gfx::ParticleKind::HolyMote,
                                         platform::gfx::ParticleLayer::EffectFront,
                                         0.028F,
                                         0.022F,
                                         0.06F,
                                         1.16F,
                                         0.36F,
                                         0.65F,
                                         0U,
                                         0U,
                                         0.82F,
                                         kUpAngle,
                                         1.2F,
                                         -0.04F,
                                         3.4F,
                                         false,
                                         true};
constexpr BurstTuning kAfterglowBurst{platform::gfx::ParticleKind::HolyMote,
                                      platform::gfx::ParticleLayer::EffectFront,
                                      0.032F,
                                      0.024F,
                                      0.055F,
                                      1.12F,
                                      0.42F,
                                      0.45F,
                                      0U,
                                      0U,
                                      0.64F,
                                      kUpAngle,
                                      1.4F,
                                      0.0F,
                                      3.6F,
                                      false,
                                      true};

void EmitSpellAnticipation(const AbilityVisualProfile& prof, const NormPos& origin, int plevel,
                           std::uint8_t power, bool aoe, int exp_spell_aura_mode,
                           const Gates& gates) noexcept
{
    if (prof.family == MechanicFamily::Placeholder || prof.family == MechanicFamily::TacticalTrick)
    {
        return;
    }
    const std::size_t count = static_cast<std::size_t>(std::max(2, plevel + 1)) +
                              static_cast<std::size_t>(power / 60U) + (aoe ? 1U : 0U) +
                              (exp_spell_aura_mode >= 2 ? 2U : 0U);
    auto emit = MakeEmit(origin, kAnticipationBurst, count);
    emit.kind = prof.primary_kind;
    emit.emissive = ResolveProfileEmissive(prof.luminance) * kAnticipationBurst.emissive;
    emit.color_rgb = prof.start_rgb;
    emit.end_color_rgb = prof.end_rgb;
    auto motif = platform::gfx::MakeBurstMotif(origin, emit);
    if (prof.luminance != LuminanceClass::NonLuminous)
    {
        AttachCustomImpulse(motif, prof.luminance, {prof.start_rgb, 34.0F, 0.08F, 0.22F});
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
    auto emit = MakeEmit(target, kAfterglowBurst, 4U);
    emit.kind = prof.secondary_kind;
    emit.emissive = ResolveProfileEmissive(prof.luminance) * kAfterglowBurst.emissive;
    emit.color_rgb = prof.end_rgb;
    emit.end_color_rgb = prof.start_rgb;
    emit.gravity = prof.gravity * 0.25F;
    auto motif = platform::gfx::MakeBurstMotif(target, emit);
    motif.luminance = platform::gfx::VisualLuminanceTier::SubtleGlint;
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
    if (ev.cue == FeedbackCueID::Heal && ev.status_mask == kHealStatusMask)
    {
        const std::size_t ap_count = std::clamp<std::size_t>(LevelPlus(plevel, 2U), 4U, 6U);
        platform::gfx::VisualMotifDesc motif = MakeBurst(target, kApRestoreBurst, ap_count);
        motif.cascade_pigment = kApRestoreCascade.pigment;
        motif.glimmer_count = kHealStatusGlimmers;
        motif.cascade_emissive = kApRestoreCascade.emissive;
        motif.primary.animated_lifetime = true;
        motif.cascade_animated_lifetime = true;
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kApRestoreImpulse);
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return;
    }
    constexpr float kPassiveRegenMaxIntensity = 0.65F;
    if (ev.cue == FeedbackCueID::Heal && ev.intensity <= kPassiveRegenMaxIntensity)
    {
        EmitGentleRegenPulse(target, gates);
        return;
    }
    if (ev.cue == FeedbackCueID::Heal)
    {
        const std::size_t heal_count = std::clamp<std::size_t>(LevelPlus(plevel, 5U), 6U, 8U);
        platform::gfx::VisualMotifDesc motif = MakeBurst(target, kHpGainBurst, heal_count);
        constexpr float kBaseRingSize = 2.6F;
        AttachImpactMark(motif, platform::gfx::ParticleKind::ImpactRing, kBaseRingSize);
        motif.secondary.emissive = 0.32F;
        motif.secondary.color_rgb = kOkabeBluishGreen;
        motif.secondary.end_color_rgb = kOkabeOrangeGold;
        AttachCustomImpulse(motif, LuminanceClass::SubtleGlint, kHpGainImpulse);
        (void)platform::gfx::DispatchVisualMotif(motif, gates);
        return;
    }
    const std::uint16_t fallback_id =
        ev.cue == FeedbackCueID::Revive ? kRevivePresetId : kHealPresetId;
    DispatchProfileBurst(LookupAbilityVisualProfile(fallback_id), target, origin, has_origin,
                         plevel, false, false, battle_modern_fx_level, gates, ev.power,
                         ev.aoe != 0U, exp_spell_aura_mode, ev.combo_step);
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
                        int aura, const Gates& gates) noexcept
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
            HandleStatusEvent(ev, target, origin, has_origin, plevel, battle_modern_fx_level, aura,
                              gates);
        }
        return true;
    case FeedbackCueID::StatusRecover:
        if (has_target)
        {
            DispatchProfileBurst(
                LookupAbilityVisualProfile(ev.spell_id ? ev.spell_id : kStatusRecoverPresetId),
                target, origin, has_origin, plevel, false, false, battle_modern_fx_level, gates,
                ev.power, ev.aoe != 0U, aura, ev.combo_step);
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
        kDragonCadenceFloor,
        form.cadence_ticks / (kAuraCadenceDivisor * static_cast<std::uint32_t>(status_aura_level)));
    if (((tick + (static_cast<std::uint64_t>(idx) * kDragonAuraStagger)) % cadence) != 0U)
    {
        return;
    }
    const bool alt = ((tick / cadence) & 1U) != 0U;
    const float emissive = std::min(form.emissive, ResolveProfileEmissive(form.luminance));
    EmitOneSustainedMote(pos, alt ? form.secondary_kind : form.primary_kind, form.start_rgb,
                         form.end_rgb, form.gravity, kDragonMoteSpeed, kDragonMoteLife,
                         kDragonMoteAlpha * alpha_mul, emissive, aura_gates);
    if (exp_ribbons)
    {
        const float ribbon_emissive =
            emissive > 0.0F ? std::max(kDragonRibbonEmissiveFloor, emissive) : 0.0F;
        PillarTuning ribbon{{form.start_rgb, form.end_rgb},
                            1U,
                            kDragonRibbonAlpha * alpha_mul,
                            ribbon_emissive,
                            false};
        DispatchPillar(pos, ribbon, 1U, aura_gates);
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
        DispatchPillar(pos, pillar, 1U, aura_gates);
        return;
    }
    EmitOneSustainedMote(pos, kStanceMote.kind, kStanceMote.pigment.start_rgb,
                         kStanceMote.pigment.end_rgb, kStanceMote.gravity, kStanceMote.speed,
                         kStanceMote.life_sec, kStanceMote.alpha_scale * alpha_mul,
                         kStanceMote.emissive, aura_gates);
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
        kStatusCadenceFloor,
        prof.cadence_ticks / (kAuraCadenceDivisor * static_cast<std::uint32_t>(status_aura_level)));
    if (((tick + (static_cast<std::uint64_t>(idx) * kStatusAuraStagger)) % cadence) == 0U)
    {
        const bool battle = field.region == SceneBattle || field.region == SceneOutdoorBattle;
        EmitOneSustainedMote(pos, prof.kind, prof.start_rgb, prof.end_rgb, prof.gravity, prof.speed,
                             prof.life_sec, prof.alpha_scale * alpha_mul,
                             std::min(prof.emissive, ResolveProfileEmissive(prof.luminance)),
                             aura_gates, battle);
    }
}

// The mask follows each animated texel. This brief local return lasts only
// while the retail overlay is active and does not add an independent flash cycle.
void IlluminateActiveCast(const FieldEnvironment& field, int level) noexcept
{
    if (level <= 0 || !field.active_bmagic_id ||
        field.active_bmagic_id == platform::gfx::kInfernoModule ||
        field.active_bmagic_id == platform::gfx::kFirebreathModule)
    {
        return;
    }
    const auto& profile = LookupAbilityVisualProfile(field.active_ability_id);
    const auto response = ResolveCastResponse(profile);
    if (response.intensity <= 0.0F)
    {
        return;
    }
    const bool source = profile.anchor_role == SpellAnchorRole::SelfOrigin ||
                        profile.anchor_role == SpellAnchorRole::OriginToTarget ||
                        (field.battle_visual_flags & SceneBattleVisTargetActor) == 0U;
    if (source && (field.battle_visual_flags & SceneBattleVisActiveActor) == 0U)
    {
        return;
    }
    const auto rule = platform::gfx::ResolveRenderSpellRule(field.active_bmagic_id);
    if (rule && rule->suppress.value_or(false))
    {
        return;
    }
    // Thunder starts with a yellow-white spark. Its blue trail supplies the spill.
    const auto color = profile.impulse_preset == platform::gfx::LightImpulsePreset::Thunder
                           ? profile.end_rgb
                           : profile.start_rgb;
    constexpr float kAfterglowSec = 0.045F;
    (void)platform::gfx::TriggerRenderLightImpulse({
        .x = static_cast<float>(source ? field.active_actor_x : field.target_actor_x),
        .y = static_cast<float>(source ? field.active_actor_y : field.target_actor_y),
        .radius = response.radius,
        .peak_intensity = response.intensity * platform::gfx::VisualIntensityScale(level),
        .color_rgb = color,
        .duration_sec = kAfterglowSec,
        .attack_sec = 0.0F,
    });
}

} // namespace

void DispatchSpellImpactRing(const FeedbackEvent& ev, int level) noexcept
{
    const auto& profile = LookupAbilityVisualProfile(ev.spell_id);
    const bool crit =
        ev.cue == FeedbackCueID::IncomingCrit || ev.cue == FeedbackCueID::OutgoingCrit;
    if (level <= 0 || ev.screen_x == kFeedbackCoordUnset || ev.screen_y == kFeedbackCoordUnset ||
        (!crit && (profile.family == MechanicFamily::Placeholder || !profile.impact_wave)) ||
        platform::gfx::IsWeatherVanillaDisabled() ||
        platform::gfx::ResolveActiveVisualFxPolicy().flash_reduction)
    {
        return;
    }
    constexpr float kRingDuration = 0.20F;
    const bool self = profile.anchor_role == SpellAnchorRole::SelfOrigin &&
                      ev.origin_x != kFeedbackCoordUnset && ev.origin_y != kFeedbackCoordUnset;
    const auto target =
        self ? ToNormPos(ev.origin_x, ev.origin_y) : ToNormPos(ev.screen_x, ev.screen_y);
    if (!target.in_view)
    {
        return;
    }
    auto ring = MakeEmit(target, kBasicCritBurst, 1U);
    if (!crit)
    {
        ring.color_rgb = profile.start_rgb;
        ring.end_color_rgb = profile.end_rgb;
        ring.emissive = ResolveProfileEmissive(profile.luminance);
    }
    ring.velocity_aligned = false;
    ring.kind = platform::gfx::ParticleKind::ImpactRing;
    ring.spread_x = ring.spread_y = ring.speed = ring.gravity = 0.0F;
    ring.size = (crit ? 5.2F : 3.2F) * LevelScale(level);
    ring.alpha_scale = crit ? 1.36F : 0.38F;
    ring.life_sec = kRingDuration;
    (void)platform::gfx::DispatchVisualMotif(
        platform::gfx::MakeBurstMotif(target, ring),
        Gates{.allow_particles = true, .allow_impulses = false, .allow_waves = false});
}

void DispatchVisualFeedbackEvent(const FeedbackEvent& ev, int combat_particles_level,
                                 int battle_modern_fx_level,
                                 int experimental_spell_aura_mode) noexcept
{
    if (experimental_spell_aura_mode >= 2 &&
        (ev.spell_id != 0U || ev.cue == FeedbackCueID::SpellCast))
    {
        combat_particles_level = std::max(1, combat_particles_level);
    }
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
                           battle_modern_fx_level, experimental_spell_aura_mode, gates))
    {
        return;
    }
    HandleFieldOrMinigame(ev, target, plevel, gates);
}

void EmitSustainedBattleAuras(const FieldEnvironment& field, int status_aura_level,
                              std::uint64_t tick, int experimental_spell_aura_mode) noexcept
{
    if (platform::gfx::IsWeatherVanillaDisabled() || field.region == SceneMap)
    {
        return;
    }
    const Gates aura_gates{.allow_particles = true, .allow_impulses = false, .allow_waves = false};
    const auto policy = platform::gfx::ResolveActiveVisualFxPolicy();
    if (!policy.flash_reduction &&
        (field.region == SceneBattle || field.region == SceneOutdoorBattle))
    {
        IlluminateActiveCast(field, policy.spell_particles);
        if (const auto trail = BuildActiveSpellTrail(field, tick, policy.spell_particles))
        {
            (void)platform::gfx::DispatchVisualMotif(*trail, aura_gates);
        }
    }
    const bool exp_ribbons = !policy.flash_reduction && experimental_spell_aura_mode >= 2;
    if (exp_ribbons)
    {
        status_aura_level = std::max(1, status_aura_level);
    }
    if (status_aura_level <= 0)
    {
        return;
    }
    const float alpha_mul = ResolveAuraAlphaMul(status_aura_level);
    const std::uint8_t count =
        std::min<std::uint8_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    for (std::uint8_t i = 0U; i < count; ++i)
    {
        EmitCombatantAura(field, i, status_aura_level, tick, exp_ribbons, alpha_mul, aura_gates);
    }
}

} // namespace runtime
