#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace platform::gfx
{

// Orthogonal surface bitflags shared with scene_surface.slang.
inline constexpr std::uint32_t kSurfaceFlagReceiver = 1U << 0U;
inline constexpr std::uint32_t kSurfaceFlagCaster = 1U << 1U;
inline constexpr std::uint32_t kSurfaceFlagWater = 1U << 2U;
inline constexpr std::uint32_t kSurfaceFlagWorldEmit = 1U << 3U;
inline constexpr std::uint32_t kSurfaceFlagSpellEmit = 1U << 4U;
inline constexpr std::uint32_t kSurfaceFlagUi = 1U << 5U;
inline constexpr std::uint32_t kSurfaceFlagGlassFacet = 1U << 6U;
inline constexpr std::uint32_t kSurfaceFlagRaised = 1U << 7U;

// Budget flags shared with lighting_budget.slang.
inline constexpr std::uint32_t kBudgetFlagHdrActive = 1U << 0U;
inline constexpr std::uint32_t kBudgetFlagArenaMode = 1U << 1U;
inline constexpr std::uint32_t kBudgetFlagPaperRoll = 1U << 2U;

// Scene flags shared with frame_context.slang.
inline constexpr std::uint32_t kSceneFlagOutdoor = 1U << 0U;
inline constexpr std::uint32_t kSceneFlagIndoor = 1U << 1U;
inline constexpr std::uint32_t kSceneFlagHasWater = 1U << 2U;
inline constexpr std::uint32_t kSceneFlagArena = 1U << 3U;
inline constexpr std::uint32_t kSceneFlagWorldMap = 1U << 4U;
inline constexpr std::uint32_t kSceneFlagHdrActive = 1U << 5U;
inline constexpr std::uint32_t kSceneFlagBoatScroll = 1U << 6U;
inline constexpr std::uint32_t kSceneFlagModernShadows = 1U << 7U;
inline constexpr std::uint32_t kSceneFlagModernLighting = 1U << 8U;
inline constexpr std::uint32_t kSceneFlagDetails = 1U << 9U;
inline constexpr std::uint32_t kSceneFlagGlassFacets = 1U << 10U;
inline constexpr std::uint32_t kSceneFlagFilterGlass = 1U << 11U;

// Combat aura flags shared with combat_aura_fx.slang.
inline constexpr std::uint32_t kAuraFlagMuted = 1U << 0U;
inline constexpr std::uint32_t kAuraFlagDepthValid = 1U << 2U;

inline constexpr std::size_t kMaxCombatantAnchors = 6U;

struct alignas(16) ShaderVec4
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 0.0F;
};

struct alignas(16) ShaderInt4
{
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t z = 0;
    std::int32_t w = 0;
};

// Matches LightingBudget in lighting_budget.slang (64 bytes std140).
struct alignas(16) LightingBudgetUbo
{
    float hdrHeadroom = 1.0F;
    float worldAdditiveLimit = 0.30F;
    float battleAdditiveLimit = 0.11F;
    float paperShoulder = 0.72F;

    float shadowMaxOpacity = 0.74F;
    float multiBounceLift = 0.18F;
    float giCeiling = 0.32F;
    float spellAccentCap = 0.18F;

    float actorPaperWhiteGain = 0.025F;
    float actorPigmentGain = 0.06F;
    float actorInkThresholdLo = 0.10F;
    float actorInkThresholdHi = 0.24F;

    float specCap = 0.18F;
    float bloomThreshold = 0.92F;
    float bloomSoftKnee = 0.25F;
    std::uint32_t budgetFlags = kBudgetFlagPaperRoll;
};

// Matches FrameRenderContext in frame_context.slang (240 bytes std140).
struct alignas(16) FrameRenderContextUbo
{
    ShaderVec4 cameraWorldPos{};
    ShaderVec4 cameraDelta{};
    ShaderVec4 boatScrollUV{};
    ShaderVec4 viewportSize{};

    float animTime = 0.0F;
    std::uint32_t sceneFlags = 0U;
    float maxShadowReach = 60.0F;
    float solarHeight = 0.5F;

    ShaderVec4 waterMaskRange{};
    ShaderVec4 oklabGradeShadow{};
    ShaderVec4 oklabGradeMid{};
    ShaderVec4 oklabGradeHigh{};
    ShaderVec4 skyGradeParams{};
    ShaderVec4 indoorDefaultDir{};

    LightingBudgetUbo lightingBudget{};
};

// Matches StylizedShadingParams in stylized_shading.slang (128 bytes std140).
struct alignas(16) StylizedShadingUbo
{
    ShaderVec4 coolShadowTint{};
    ShaderVec4 warmKeyTint{};
    ShaderVec4 velvetCoolTint{};
    ShaderVec4 velvetWarmTint{};
    ShaderVec4 mineralStopA{};
    ShaderVec4 mineralStopB{};
    ShaderVec4 mineralStopC{};
    ShaderVec4 shadowGlazeAndInk{};
};

// Data-driven emitter rule entry uploaded per active scene/arena (64 bytes std140).
struct alignas(16) EmitterRuleEntry
{
    ShaderInt4 match{}; // materialKey, paletteKey, regionSelector, surfaceFlags
    ShaderInt4 uvRect{}; // u0, v0, u1, v1 inclusive texel bounds
    ShaderVec4 emit{}; // linear RGB emission, intensity gain
    ShaderVec4 extra{}; // minPeak, battleFilter, fieldFilter, exactTexel/mode
};

// Matches CombatantAnchor in combat_aura_fx.slang (48 bytes std140).
struct alignas(16) CombatantAnchorUbo
{
    ShaderVec4 anchorPos{};
    ShaderVec4 anchorCol{};
    ShaderVec4 footXY_viewZ_teamSign{};
};

// Matches AuraStyle in combat_aura_fx.slang (48 bytes std140).
struct alignas(16) AuraStyleUbo
{
    float beamGroundGain = 0.056F;
    float presenceFillGain = 0.032F;
    float presenceRimGain = 0.083F;
    float focusGain = 0.085F;

    float arenaRimGain = 0.072F;
    float auraHaloGain = 0.072F;
    float combinedAuraCap = 0.12F;
    float sceneFade = 1.0F;

    float effectLevel = 1.0F;
    float animTime = 0.0F;
    std::uint32_t auraFlags = 0U;
    float focalPixels = 256.0F;
};

[[nodiscard]] constexpr LightingBudgetUbo DefaultLightingBudget() noexcept
{
    return LightingBudgetUbo{
        .hdrHeadroom = 1.0F,
        .worldAdditiveLimit = 0.30F,
        .battleAdditiveLimit = 0.11F,
        .paperShoulder = 0.72F,
        .shadowMaxOpacity = 0.74F,
        .multiBounceLift = 0.18F,
        .giCeiling = 0.32F,
        .spellAccentCap = 0.18F,
        .actorPaperWhiteGain = 0.025F,
        .actorPigmentGain = 0.06F,
        .actorInkThresholdLo = 0.10F,
        .actorInkThresholdHi = 0.24F,
        .specCap = 0.18F,
        .bloomThreshold = 0.92F,
        .bloomSoftKnee = 0.25F,
        .budgetFlags = kBudgetFlagPaperRoll,
    };
}

[[nodiscard]] constexpr FrameRenderContextUbo DefaultFrameRenderContext() noexcept
{
    return FrameRenderContextUbo{
        .cameraWorldPos = {0.0F, 0.0F, 0.0F, 0.0F},
        .cameraDelta = {0.0F, 0.0F, 0.0F, 0.0F},
        .boatScrollUV = {0.0F, 0.0F, 0.0F, 0.0F},
        .viewportSize = {320.0F, 240.0F, 1.0F / 320.0F, 1.0F / 240.0F},
        .animTime = 0.0F,
        .sceneFlags = kSceneFlagOutdoor,
        .maxShadowReach = 60.0F,
        .solarHeight = 0.55F,
        .waterMaskRange = {0.18F, 0.055F, 0.07F, 0.0F},
        .oklabGradeShadow = {0.0F, 0.0F, 0.0F, 0.0F},
        .oklabGradeMid = {0.0F, 0.0F, 0.0F, 0.0F},
        .oklabGradeHigh = {0.0F, 0.0F, 0.0F, 0.0F},
        .skyGradeParams = {1.0F, 0.0F, 0.25F, 0.0F},
        .indoorDefaultDir = {0.32F, 0.46F, 0.80F, 0.0F},
        .lightingBudget = DefaultLightingBudget(),
    };
}

[[nodiscard]] constexpr StylizedShadingUbo DefaultStylizedShading() noexcept
{
    return StylizedShadingUbo{
        .coolShadowTint = {0.90F, 0.93F, 0.98F, 0.45F},
        .warmKeyTint = {1.08F, 1.06F, 1.01F, 0.045F},
        .velvetCoolTint = {0.88F, 0.95F, 1.08F, 0.046F},
        .velvetWarmTint = {1.06F, 0.95F, 0.80F, 0.42F},
        .mineralStopA = {0.76F, 0.54F, 1.00F, 1.15F},
        .mineralStopB = {0.44F, 0.86F, 1.00F, 18.0F},
        .mineralStopC = {1.00F, 0.84F, 0.48F, 6.0F},
        .shadowGlazeAndInk = {1.00F, 0.98F, 0.94F, 3.0F},
    };
}

[[nodiscard]] constexpr AuraStyleUbo DefaultAuraStyle() noexcept
{
    return AuraStyleUbo{
        .beamGroundGain = 0.056F,
        .presenceFillGain = 0.032F,
        .presenceRimGain = 0.083F,
        .focusGain = 0.085F,
        .arenaRimGain = 0.072F,
        .auraHaloGain = 0.072F,
        .combinedAuraCap = 0.12F,
        .sceneFade = 1.0F,
        .effectLevel = 1.0F,
        .animTime = 0.0F,
        .auraFlags = 0U,
        .focalPixels = 256.0F,
    };
}

// POD & std140 layout guarantees verified at compile time.
static_assert(std::is_standard_layout_v<ShaderVec4>);
static_assert(std::is_trivially_copyable_v<ShaderVec4>);
static_assert(sizeof(ShaderVec4) == 16U && alignof(ShaderVec4) == 16U);

static_assert(std::is_standard_layout_v<ShaderInt4>);
static_assert(std::is_trivially_copyable_v<ShaderInt4>);
static_assert(sizeof(ShaderInt4) == 16U && alignof(ShaderInt4) == 16U);

static_assert(std::is_standard_layout_v<LightingBudgetUbo>);
static_assert(std::is_trivially_copyable_v<LightingBudgetUbo>);
static_assert(sizeof(LightingBudgetUbo) == 64U && sizeof(LightingBudgetUbo) % 16U == 0U);
static_assert(alignof(LightingBudgetUbo) == 16U);
static_assert(offsetof(LightingBudgetUbo, hdrHeadroom) == 0U);
static_assert(offsetof(LightingBudgetUbo, worldAdditiveLimit) == 4U);
static_assert(offsetof(LightingBudgetUbo, battleAdditiveLimit) == 8U);
static_assert(offsetof(LightingBudgetUbo, paperShoulder) == 12U);
static_assert(offsetof(LightingBudgetUbo, shadowMaxOpacity) == 16U);
static_assert(offsetof(LightingBudgetUbo, multiBounceLift) == 20U);
static_assert(offsetof(LightingBudgetUbo, giCeiling) == 24U);
static_assert(offsetof(LightingBudgetUbo, spellAccentCap) == 28U);
static_assert(offsetof(LightingBudgetUbo, actorPaperWhiteGain) == 32U);
static_assert(offsetof(LightingBudgetUbo, actorPigmentGain) == 36U);
static_assert(offsetof(LightingBudgetUbo, actorInkThresholdLo) == 40U);
static_assert(offsetof(LightingBudgetUbo, actorInkThresholdHi) == 44U);
static_assert(offsetof(LightingBudgetUbo, specCap) == 48U);
static_assert(offsetof(LightingBudgetUbo, bloomThreshold) == 52U);
static_assert(offsetof(LightingBudgetUbo, bloomSoftKnee) == 56U);
static_assert(offsetof(LightingBudgetUbo, budgetFlags) == 60U);

static_assert(std::is_standard_layout_v<FrameRenderContextUbo>);
static_assert(std::is_trivially_copyable_v<FrameRenderContextUbo>);
static_assert(sizeof(FrameRenderContextUbo) == 240U && sizeof(FrameRenderContextUbo) % 16U == 0U);
static_assert(alignof(FrameRenderContextUbo) == 16U);
static_assert(offsetof(FrameRenderContextUbo, cameraWorldPos) == 0U);
static_assert(offsetof(FrameRenderContextUbo, cameraDelta) == 16U);
static_assert(offsetof(FrameRenderContextUbo, boatScrollUV) == 32U);
static_assert(offsetof(FrameRenderContextUbo, viewportSize) == 48U);
static_assert(offsetof(FrameRenderContextUbo, animTime) == 64U);
static_assert(offsetof(FrameRenderContextUbo, sceneFlags) == 68U);
static_assert(offsetof(FrameRenderContextUbo, maxShadowReach) == 72U);
static_assert(offsetof(FrameRenderContextUbo, solarHeight) == 76U);
static_assert(offsetof(FrameRenderContextUbo, waterMaskRange) == 80U);
static_assert(offsetof(FrameRenderContextUbo, oklabGradeShadow) == 96U);
static_assert(offsetof(FrameRenderContextUbo, oklabGradeMid) == 112U);
static_assert(offsetof(FrameRenderContextUbo, oklabGradeHigh) == 128U);
static_assert(offsetof(FrameRenderContextUbo, skyGradeParams) == 144U);
static_assert(offsetof(FrameRenderContextUbo, indoorDefaultDir) == 160U);
static_assert(offsetof(FrameRenderContextUbo, lightingBudget) == 176U);

static_assert(std::is_standard_layout_v<StylizedShadingUbo>);
static_assert(std::is_trivially_copyable_v<StylizedShadingUbo>);
static_assert(sizeof(StylizedShadingUbo) == 128U && sizeof(StylizedShadingUbo) % 16U == 0U);
static_assert(alignof(StylizedShadingUbo) == 16U);
static_assert(offsetof(StylizedShadingUbo, coolShadowTint) == 0U);
static_assert(offsetof(StylizedShadingUbo, warmKeyTint) == 16U);
static_assert(offsetof(StylizedShadingUbo, velvetCoolTint) == 32U);
static_assert(offsetof(StylizedShadingUbo, velvetWarmTint) == 48U);
static_assert(offsetof(StylizedShadingUbo, mineralStopA) == 64U);
static_assert(offsetof(StylizedShadingUbo, mineralStopB) == 80U);
static_assert(offsetof(StylizedShadingUbo, mineralStopC) == 96U);
static_assert(offsetof(StylizedShadingUbo, shadowGlazeAndInk) == 112U);

static_assert(std::is_standard_layout_v<EmitterRuleEntry>);
static_assert(std::is_trivially_copyable_v<EmitterRuleEntry>);
static_assert(sizeof(EmitterRuleEntry) == 64U && sizeof(EmitterRuleEntry) % 16U == 0U);
static_assert(alignof(EmitterRuleEntry) == 16U);
static_assert(offsetof(EmitterRuleEntry, match) == 0U);
static_assert(offsetof(EmitterRuleEntry, uvRect) == 16U);
static_assert(offsetof(EmitterRuleEntry, emit) == 32U);
static_assert(offsetof(EmitterRuleEntry, extra) == 48U);

static_assert(std::is_standard_layout_v<CombatantAnchorUbo>);
static_assert(std::is_trivially_copyable_v<CombatantAnchorUbo>);
static_assert(sizeof(CombatantAnchorUbo) == 48U && sizeof(CombatantAnchorUbo) % 16U == 0U);
static_assert(alignof(CombatantAnchorUbo) == 16U);
static_assert(offsetof(CombatantAnchorUbo, anchorPos) == 0U);
static_assert(offsetof(CombatantAnchorUbo, anchorCol) == 16U);
static_assert(offsetof(CombatantAnchorUbo, footXY_viewZ_teamSign) == 32U);

static_assert(std::is_standard_layout_v<AuraStyleUbo>);
static_assert(std::is_trivially_copyable_v<AuraStyleUbo>);
static_assert(sizeof(AuraStyleUbo) == 48U && sizeof(AuraStyleUbo) % 16U == 0U);
static_assert(alignof(AuraStyleUbo) == 16U);
static_assert(offsetof(AuraStyleUbo, beamGroundGain) == 0U);
static_assert(offsetof(AuraStyleUbo, presenceFillGain) == 4U);
static_assert(offsetof(AuraStyleUbo, presenceRimGain) == 8U);
static_assert(offsetof(AuraStyleUbo, focusGain) == 12U);
static_assert(offsetof(AuraStyleUbo, arenaRimGain) == 16U);
static_assert(offsetof(AuraStyleUbo, auraHaloGain) == 20U);
static_assert(offsetof(AuraStyleUbo, combinedAuraCap) == 24U);
static_assert(offsetof(AuraStyleUbo, sceneFade) == 28U);
static_assert(offsetof(AuraStyleUbo, effectLevel) == 32U);
static_assert(offsetof(AuraStyleUbo, animTime) == 36U);
static_assert(offsetof(AuraStyleUbo, auraFlags) == 40U);
static_assert(offsetof(AuraStyleUbo, focalPixels) == 44U);

} // namespace platform::gfx
