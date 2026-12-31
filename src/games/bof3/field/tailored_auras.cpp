#include "games/bof3/field/tailored_auras.h"

#include "games/bof3/hooks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

extern "C"
{
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/state.h"

#include "battle/records.h"
#include "overlays/battle/battle.h"
}

namespace bof3
{
namespace
{

constexpr float kTwoPi = 6.28318530717958647692F;

struct LinearColor
{
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
};

float SrgbChannelToLinear(std::uint8_t c) noexcept
{
    static const auto channels = []
    {
        std::array<float, 256> values{};
        for (std::size_t i = 0; i < values.size(); ++i)
        {
            const float s = static_cast<float>(i) / 255.0F;
            values[i] = s <= 0.04045F ? s / 12.92F : std::pow((s + 0.055F) / 1.055F, 2.4F);
        }
        return values;
    }();
    return channels[c];
}

inline LinearColor SrgbHexToLinear(std::uint32_t hex) noexcept
{
    return {
        SrgbChannelToLinear(static_cast<std::uint8_t>((hex >> 16U) & 0xFFU)),
        SrgbChannelToLinear(static_cast<std::uint8_t>((hex >> 8U) & 0xFFU)),
        SrgbChannelToLinear(static_cast<std::uint8_t>(hex & 0xFFU)),
    };
}

struct SocketStrip
{
    float sx = 0.0F;
    float sy = 0.0F;
    float ex = 0.0F;
    float ey = 0.0F;
    float nx = 1.0F;
    float ny = 0.0F;
    float seed_dist = 3.2F;
    float half_w = 0.78F;
};

struct ArchetypeRig
{
    std::uint8_t body_height = 30U;
    float lean = 0.0F;
    float reach_scale = 1.0F;
    float guard_face[4]{-5.0F, -28.0F, 5.0F, -20.0F};
    float guard_gap[4]{0.0F, 0.0F, 0.0F, 0.0F};
    SocketStrip primary{};
    SocketStrip secondary{};
};

constexpr ArchetypeRig MakeRig(std::uint8_t h, float lean, float reach_scale,
                               std::array<float, 4> face, std::array<float, 4> gap, SocketStrip p,
                               SocketStrip s) noexcept
{
    ArchetypeRig r{};
    r.body_height = h;
    r.lean = lean;
    r.reach_scale = reach_scale;
    for (int i = 0; i < 4; ++i)
    {
        r.guard_face[i] = face[static_cast<std::size_t>(i)];
        r.guard_gap[i] = gap[static_cast<std::size_t>(i)];
    }
    r.primary = p;
    r.secondary = s;
    return r;
}

constexpr std::array<ArchetypeRig, static_cast<std::size_t>(AuraArchetype::kCount)> kArchetypeRigs =
    {{
        // kGenericEnemy
        MakeRig(34U, 0.0F, 1.0F, {-5.0F, -30.0F, 5.0F, -22.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {4.0F, -26.0F, 8.0F, -10.0F, 0.94F, -0.34F, 4.0F, 0.80F},
                {-7.0F, -24.0F, -4.0F, -12.0F, -0.94F, -0.34F, 3.6F, 0.72F}),
        // kRyuYoung: short broken stroke over outside wrist; oversized hair left clear
        MakeRig(28U, 0.05F, 0.95F, {-5.0F, -27.0F, 5.0F, -19.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {4.0F, -17.0F, 10.0F, -11.0F, 0.88F, -0.47F, 3.4F, 0.74F},
                {-5.0F, -18.0F, -2.0F, -10.0F, -0.92F, -0.39F, 3.0F, 0.68F}),
        // kRyuAdult: low diagonal at sword guard
        MakeRig(33U, 0.06F, 1.0F, {-4.5F, -31.0F, 4.5F, -23.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {3.0F, -22.0F, 11.0F, -12.0F, 0.86F, -0.51F, 3.6F, 0.78F},
                {-6.0F, -24.0F, -3.0F, -13.0F, -0.92F, -0.39F, 3.2F, 0.70F}),
        // kRei: trailing forearm and tail tip
        MakeRig(32U, 0.14F, 1.0F, {-4.5F, -29.0F, 4.5F, -22.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-8.0F, -21.0F, -3.0F, -11.0F, -0.90F, -0.43F, 3.6F, 0.76F},
                {4.0F, -15.0F, 9.0F, -7.0F, 0.90F, 0.43F, 3.4F, 0.70F}),
        // kWeretiger: hunched spine & shoulder claws
        MakeRig(38U, 0.22F, 1.08F, {-5.0F, -34.0F, 5.0F, -26.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-9.0F, -31.0F, -2.0F, -18.0F, -0.82F, -0.57F, 4.0F, 0.84F},
                {5.0F, -26.0F, 12.0F, -14.0F, 0.88F, -0.47F, 3.8F, 0.78F}),
        // kNinaYoung: single soft down-feather at outer wing hinge
        MakeRig(29U, -0.04F, 0.95F, {-4.5F, -27.0F, 4.5F, -20.0F}, {-2.0F, -22.0F, 2.0F, -15.0F},
                {-9.0F, -23.0F, -4.0F, -12.0F, -0.92F, -0.39F, 3.6F, 0.72F},
                {4.0F, -22.0F, 8.0F, -13.0F, 0.92F, -0.39F, 3.2F, 0.68F}),
        // kNinaAdult: tapered segments on separated outer primaries, inner wing gap clear
        MakeRig(33U, -0.05F, 1.02F, {-4.5F, -31.0F, 4.5F, -24.0F}, {-3.0F, -25.0F, 3.0F, -16.0F},
                {-12.0F, -29.0F, -6.0F, -13.0F, -0.94F, -0.34F, 4.0F, 0.76F},
                {6.0F, -27.0F, 11.0F, -14.0F, 0.94F, -0.34F, 3.6F, 0.70F}),
        // kMomo: squared reflection along breech
        MakeRig(32U, 0.02F, 0.96F, {-4.5F, -30.0F, 4.5F, -22.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {3.0F, -20.0F, 12.0F, -16.0F, 0.74F, -0.67F, 3.4F, 0.74F},
                {-6.0F, -21.0F, -2.0F, -13.0F, -0.90F, -0.43F, 3.0F, 0.68F}),
        // kGarr: angular chips beside forward bracer and weapon base
        MakeRig(40U, 0.08F, 1.05F, {-5.5F, -38.0F, 5.5F, -29.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {5.0F, -28.0F, 12.0F, -14.0F, 0.92F, -0.39F, 4.0F, 0.84F},
                {-9.0F, -30.0F, -4.0F, -17.0F, -0.90F, -0.43F, 3.6F, 0.76F}),
        // kPeco: narrow reflection under one leaf; round body left incomplete
        MakeRig(24U, 0.0F, 0.88F, {-4.0F, -16.0F, 4.0F, -9.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {2.0F, -22.0F, 7.0F, -15.0F, 0.78F, -0.62F, 3.0F, 0.68F},
                {-6.0F, -20.0F, -2.0F, -14.0F, -0.78F, -0.62F, 2.8F, 0.64F}),
        // kTeepo: short inward curl at free hand
        MakeRig(28U, 0.04F, 0.95F, {-4.5F, -26.0F, 4.5F, -19.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {3.0F, -19.0F, 8.0F, -11.0F, 0.88F, -0.47F, 3.4F, 0.74F},
                {-7.0F, -21.0F, -3.0F, -13.0F, -0.88F, -0.47F, 3.2F, 0.68F}),
        // kDragonWhelp: uneven dorsal comb toward jaw, feet dark
        MakeRig(34U, 0.12F, 1.0F, {-5.0F, -28.0F, 5.0F, -20.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-6.0F, -29.0F, 5.0F, -21.0F, 0.58F, -0.81F, 3.8F, 0.78F},
                {4.0F, -24.0F, 11.0F, -17.0F, 0.90F, -0.43F, 3.5F, 0.74F}),
        // kDragonStandard: spine plates tail-to-neck + near wing
        MakeRig(46U, 0.10F, 1.10F, {-6.0F, -42.0F, 6.0F, -33.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-10.0F, -40.0F, 4.0F, -26.0F, 0.56F, -0.83F, 4.4F, 0.86F},
                {6.0F, -36.0F, 14.0F, -20.0F, 0.90F, -0.43F, 4.0F, 0.80F}),
        // kDragonWarrior: angular forearm braces
        MakeRig(42U, 0.08F, 1.05F, {-5.5F, -39.0F, 5.5F, -30.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {5.0F, -30.0F, 13.0F, -16.0F, 0.92F, -0.39F, 4.0F, 0.84F},
                {-10.0F, -31.0F, -4.0F, -18.0F, -0.92F, -0.39F, 3.8F, 0.78F}),
        // kDragonKaiser: controlled crest above horn gap + leading side
        MakeRig(52U, 0.06F, 1.12F, {-6.5F, -47.0F, 6.5F, -37.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-4.0F, -50.0F, 8.0F, -36.0F, 0.60F, -0.80F, 4.4F, 0.86F},
                {7.0F, -40.0F, 14.0F, -20.0F, 0.94F, -0.34F, 4.0F, 0.78F}),
        // kDragonBehemoth: pressure wave under shoulder armor toward front limb
        MakeRig(48U, 0.16F, 1.10F, {-7.0F, -41.0F, 7.0F, -31.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {4.0F, -32.0F, 14.0F, -12.0F, 0.88F, 0.47F, 4.5F, 0.88F},
                {-11.0F, -34.0F, -4.0F, -16.0F, -0.88F, 0.47F, 4.0F, 0.80F}),
        // kDragonPygmy: 2 logical px reach cap, tiny ear/tip tick
        MakeRig(20U, 0.0F, 0.45F, {-3.5F, -18.0F, 3.5F, -11.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {2.0F, -19.0F, 5.0F, -13.0F, 0.84F, -0.54F, 2.5F, 0.60F},
                {-5.0F, -18.0F, -2.0F, -13.0F, -0.84F, -0.54F, 2.5F, 0.56F}),
        // kDragonTiamat: staggered segmented neck curves
        MakeRig(50U, 0.10F, 1.10F, {-6.5F, -45.0F, 6.5F, -35.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-12.0F, -44.0F, -3.0F, -25.0F, -0.86F, -0.51F, 4.4F, 0.84F},
                {5.0F, -42.0F, 13.0F, -24.0F, 0.86F, -0.51F, 4.2F, 0.80F}),
        // kDragonMyrmidon: angular plate joint cut
        MakeRig(44U, 0.10F, 1.06F, {-5.5F, -40.0F, 5.5F, -31.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {4.0F, -33.0F, 13.0F, -17.0F, 0.90F, -0.43F, 4.0F, 0.84F},
                {-9.0F, -32.0F, -3.0F, -18.0F, -0.90F, -0.43F, 3.8F, 0.78F}),
        // kBossMyria: opposing upper wing feather strokes, face & crown clear
        MakeRig(64U, 0.0F, 1.15F, {-8.0F, -58.0F, 8.0F, -44.0F}, {-5.0F, -64.0F, 5.0F, -56.0F},
                {-18.0F, -58.0F, -9.0F, -34.0F, -0.92F, -0.39F, 5.0F, 0.86F},
                {9.0F, -58.0F, 18.0F, -34.0F, 0.92F, -0.39F, 5.0F, 0.82F}),
        // kBossGazer: outside eyelid inward fold, pupil protected
        MakeRig(48U, 0.0F, 1.05F, {-9.0F, -38.0F, 9.0F, -20.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {10.0F, -36.0F, 14.0F, -22.0F, 0.96F, -0.28F, 4.2F, 0.82F},
                {-14.0F, -36.0F, -10.0F, -22.0F, -0.96F, -0.28F, 4.2F, 0.78F}),
        // kBossAngler: dorsal spine to raised lure glint
        MakeRig(46U, 0.08F, 1.08F, {-7.0F, -34.0F, 7.0F, -22.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-6.0F, -44.0F, 8.0F, -34.0F, 0.50F, -0.87F, 4.4F, 0.82F},
                {6.0F, -28.0F, 14.0F, -18.0F, 0.92F, -0.39F, 4.0F, 0.76F}),
        // kBossNue: supporting shoulder shift
        MakeRig(44U, 0.14F, 1.06F, {-6.0F, -38.0F, 6.0F, -28.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-11.0F, -34.0F, -4.0F, -16.0F, -0.90F, -0.43F, 4.2F, 0.82F},
                {5.0F, -32.0F, 12.0F, -15.0F, 0.90F, -0.43F, 3.8F, 0.76F}),
        // kBossElder: long quiet crest facet + short jaw glint
        MakeRig(56U, 0.04F, 1.12F, {-8.0F, -48.0F, 8.0F, -36.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-8.0F, -54.0F, 6.0F, -42.0F, 0.54F, -0.84F, 4.6F, 0.84F},
                {7.0F, -40.0F, 14.0F, -28.0F, 0.92F, -0.39F, 4.0F, 0.76F}),
        // kBossGaist: two forged ember seams along upper wing
        MakeRig(48U, 0.06F, 1.08F, {-6.0F, -42.0F, 6.0F, -32.0F}, {-3.0F, -34.0F, 3.0F, -24.0F},
                {-14.0F, -44.0F, -6.0F, -24.0F, -0.90F, -0.43F, 4.4F, 0.84F},
                {6.0F, -42.0F, 14.0F, -24.0F, 0.90F, -0.43F, 4.2F, 0.78F}),
        // kBossZombieDragon: slow interrupted ash threads along ribs
        MakeRig(50U, 0.12F, 1.08F, {-7.0F, -44.0F, 7.0F, -34.0F}, {0.0F, 0.0F, 0.0F, 0.0F},
                {-10.0F, -36.0F, -4.0F, -14.0F, -0.90F, 0.43F, 4.4F, 0.82F},
                {5.0F, -34.0F, 11.0F, -14.0F, 0.90F, 0.43F, 4.0F, 0.76F}),
    }};

struct StateRecipe
{
    std::uint8_t recipe = 1U;
    std::uint8_t secondary_recipe = 0U;
    std::int8_t cycles_per_16s = 4;
    std::int8_t side_rule = 0;
    float centre_h = 0.56F;
    float half_h = 0.22F;
    float bend = 0.30F;
    float reach_px = 6.0F;
    float peak = 0.018F;
    float bounce_share = 0.03F;
    std::uint32_t srgb = 0xFFFFFFU;
    std::uint32_t trim_srgb = 0U;
    float trim_mix = 0.0F;
};

constexpr std::array<StateRecipe, static_cast<std::size_t>(AuraStatusState::kCount)> kStateRecipes =
    {{
        // kNone
        {},
        // kParalysis: angular fork locked at loaded joint, amber #E9B644
        {3U, 0U, 3, 1, 0.54F, 0.20F, 0.26F, 5.8F, 0.019F, 0.025F, 0xE9B644U, 0U, 0.0F},
        // kBlind: dim retreating band away from eyes, slate #8783A2
        {7U, 0U, -2, -1, 0.58F, 0.16F, 0.18F, 4.5F, 0.014F, 0.015F, 0x8783A2U, 0U, 0.0F},
        // kSilence: two parallel steel slivers converging with central gap, #8FA6BC
        {6U, 6U, 3, 0, 0.62F, 0.14F, 0.14F, 5.0F, 0.016F, 0.020F, 0x8FA6BCU, 0U, 0.0F},
        // kConfusion: unequal opposed hooks trading direction, mauve #D68FBB
        {5U, 8U, 5, 0, 0.66F, 0.20F, 0.44F, 6.2F, 0.018F, 0.025F, 0xD68FBBU, 0U, 0.0F},
        // kSleep: two long soft arcs lifting slowly off the back below head, lavender #B9B2DA
        {1U, 0U, 2, -1, 0.52F, 0.24F, 0.48F, 6.5F, 0.015F, 0.020F, 0xB9B2DAU, 0U, 0.0F},
        // kPoison: broken downward wisp + trailing droplet, rose #CC79A7
        {1U, 4U, -4, -1, 0.44F, 0.24F, 0.36F, 6.0F, 0.018F, 0.028F, 0xCC79A7U, 0U, 0.0F},
        // kPetrified: stationary stone bevels split at elbows, stone #ADA99C
        {2U, 6U, 0, 0, 0.46F, 0.22F, 0.10F, 4.8F, 0.015F, 0.020F, 0xADA99CU, 0U, 0.0F},
        // kEgg: curved pearl seam on top-left shell, straw #DAC789
        {2U, 0U, 2, -1, 0.68F, 0.16F, 0.24F, 4.8F, 0.016F, 0.020F, 0xDAC789U, 0U, 0.0F},
        // kBarrier: travelling prism facet doubling back on defending side, ice #8CE4FF
        {2U, 5U, 4, 1, 0.64F, 0.22F, 0.34F, 6.4F, 0.020F, 0.038F, 0x8CE4FFU, 0xD4F6FFU, 0.18F},
        // kShield: overlapping cool steel facets, #87B6CF
        {6U, 2U, 3, 1, 0.58F, 0.20F, 0.22F, 5.6F, 0.018F, 0.032F, 0x87B6CFU, 0U, 0.0F},
        // kFocus: inward draw + rising amber harmonic wisp, gold #E8CE72
        {7U, 1U, 4, 1, 0.56F, 0.22F, 0.28F, 6.2F, 0.020F, 0.035F, 0xE8CE72U, 0xFFF2C2U, 0.20F},
        // kExamine: short cool glint moving up forward edge, periwinkle #ADA7EB
        {8U, 0U, 5, 1, 0.62F, 0.18F, 0.22F, 5.4F, 0.017F, 0.025F, 0xADA7EBU, 0U, 0.0F},
        // kLearn: glint returning to shoulder as paired notch, periwinkle #ADA7EB
        {7U, 2U, -5, 1, 0.66F, 0.18F, 0.24F, 5.8F, 0.019F, 0.030F, 0xADA7EBU, 0xE8CE72U, 0.22F},
        // kOffenseUp: forward ember barbs leaning up, vermilion #D55E00
        {3U, 8U, 6, 1, 0.60F, 0.22F, 0.32F, 6.4F, 0.020F, 0.035F, 0xD55E00U, 0xF0E442U, 0.22F},
        // kDefenseUp: broad planted gold bevel under guard, ochre #D5A553
        {6U, 0U, 3, 1, 0.48F, 0.22F, 0.18F, 5.8F, 0.018F, 0.032F, 0xD5A553U, 0U, 0.0F},
        // kSpeedUp: unequal rearward feather pair, sky #56B4E9
        {5U, 8U, 7, -1, 0.58F, 0.22F, 0.38F, 6.8F, 0.019F, 0.032F, 0x56B4E9U, 0U, 0.0F},
        // kMindUp: two short cool threads rising to different heights, periwinkle #ADA7EB
        {1U, 5U, 5, 0, 0.68F, 0.20F, 0.28F, 6.0F, 0.018F, 0.030F, 0xADA7EBU, 0U, 0.0F},
        // kStatDown: descending pair collapsing into hip and going quiet, muted violet #9876B3
        {7U, 4U, -5, -1, 0.28F, 0.18F, 0.26F, 5.4F, 0.017F, 0.022F, 0x9876B3U, 0U, 0.0F},
        // kHolyVuln: broken clasp opening outward and dimming, pale lilac #C6B3DE
        {2U, 8U, 4, 1, 0.58F, 0.22F, 0.36F, 6.4F, 0.018F, 0.026F, 0xC6B3DEU, 0xF2EAFFU, 0.18F},
        // kFireVuln: broken downward ember with no flame jet, umber #BE754D
        {4U, 8U, -4, 1, 0.42F, 0.20F, 0.30F, 5.6F, 0.017F, 0.024F, 0xBE754DU, 0U, 0.0F},
        // kRegen: rising bead dividing into upward leaf pair, green #009E73
        {4U, 1U, 4, 0, 0.52F, 0.22F, 0.28F, 5.8F, 0.018F, 0.030F, 0x009E73U, 0x95D6BCU, 0.20F},
        // kCurse: hooked barb turning in on itself below elbow, plum #A778BB
        {3U, 7U, -3, -1, 0.38F, 0.18F, 0.40F, 5.5F, 0.017F, 0.022F, 0xA778BBU, 0U, 0.0F},
        // kDragonForm: spine crest & shoulder wisps, warm gold #F0D88C
        {5U, 2U, 5, 1, 0.64F, 0.26F, 0.34F, 7.2F, 0.022F, 0.042F, 0xF0D88CU, 0xFFEEC2U, 0.22F},
        // kWeretigerForm: hunched shoulder kinks pulling inward, amber #D3AD74
        {3U, 7U, 6, -1, 0.62F, 0.24F, 0.38F, 6.8F, 0.021F, 0.038F, 0xD3AD74U, 0xF2CFA0U, 0.20F},
    }};

struct PhaseBudget
{
    float max_y = 0.020F;
    float max_alpha = 0.10F;
    float max_bounce_y = 0.004F;
    float max_delta_c = 0.035F;
    psx::AuraPhaseEnvelope envelope{};
};

constexpr std::array<PhaseBudget, static_cast<std::size_t>(AuraActionType::kCount)> kPhaseBudgets =
    {{
        // kIdle: gentle 4 cycles/16s breath with >=40% silent interval
        {0.020F,
         0.10F,
         0.004F,
         0.035F,
         {{600U, 600U, 600U, 2200U},
          {0.0F, 0.94F, 1.0F, 0.0F, 0.0F},
          {0.10F, 0.40F, 0.70F, 0.90F, 0.10F},
          {-0.02F, 0.00F, 0.02F, 0.00F, -0.02F}}},
        // kAnticipation: inward draw toward working hand
        {0.030F,
         0.15F,
         0.008F,
         0.045F,
         {{180U, 60U, 120U, 160U},
          {0.20F, 0.78F, 1.00F, 0.65F, 0.20F},
          {0.00F, 0.35F, 0.65F, 0.85F, 1.00F},
          {-0.12F, -0.06F, 0.00F, 0.02F, 0.00F}}},
        // kChannel: sustained cast charge
        {0.040F,
         0.18F,
         0.010F,
         0.055F,
         {{200U, 120U, 280U, 200U},
          {0.35F, 0.85F, 1.00F, 0.62F, 0.35F},
          {0.10F, 0.45F, 0.80F, 0.95F, 1.00F},
          {-0.08F, 0.00F, 0.06F, 0.04F, 0.00F}}},
        // kRelease: brief peak then settle to zero
        {0.075F,
         0.26F,
         0.012F,
         0.080F,
         {{180U, 80U, 150U, 300U},
          {0.00F, 0.58F, 1.00F, 0.47F, 0.00F},
          {0.00F, 0.32F, 0.77F, 1.00F, 1.00F},
          {-0.16F, -0.05F, 0.04F, 0.09F, 0.11F}}},
        // kAttack: crisp contact accent + follow-through
        {0.060F,
         0.22F,
         0.012F,
         0.065F,
         {{120U, 66U, 110U, 180U},
          {0.15F, 0.72F, 1.00F, 0.42F, 0.00F},
          {0.00F, 0.40F, 0.82F, 1.00F, 1.00F},
          {-0.10F, 0.00F, 0.08F, 0.10F, 0.10F}}},
        // kGuard: compressed facet while guarding
        {0.050F,
         0.20F,
         0.008F,
         0.060F,
         {{100U, 66U, 120U, 140U},
          {0.35F, 0.88F, 1.00F, 0.55F, 0.30F},
          {0.20F, 0.55F, 0.35F, 0.20F, 0.20F},
          {0.00F, 0.02F, -0.02F, 0.00F, 0.00F}}},
        // kHitReaction: brief opposite-edge catch, no full-body flash
        {0.044F,
         0.16F,
         0.008F,
         0.050F,
         {{50U, 66U, 100U, 180U},
          {0.00F, 0.90F, 0.55F, 0.20F, 0.00F},
          {0.00F, 0.65F, 0.90F, 1.00F, 1.00F},
          {0.00F, -0.06F, -0.08F, -0.04F, 0.00F}}},
        // kSettle: ease-out to exact zero
        {0.018F,
         0.08F,
         0.004F,
         0.030F,
         {{100U, 100U, 120U, 200U},
          {0.60F, 0.38F, 0.18F, 0.05F, 0.00F},
          {0.50F, 0.70F, 0.85F, 0.95F, 1.00F},
          {0.04F, 0.02F, 0.00F, 0.00F, 0.00F}}},
    }};

// Character-specific recipe overrides so the same state (e.g. Barrier) reads
// differently in grayscale across Garr (bracer prism), Adult Nina (wing feather), and Peco (leaf
// bead).
void ApplyArchetypeStateOverride(AuraArchetype archetype, AuraStatusState state,
                                 AuraActionType action, StateRecipe& recipe) noexcept
{
    if (state == AuraStatusState::kNone && action != AuraActionType::kIdle)
    {
        recipe.cycles_per_16s = 5;
        recipe.side_rule = 1;
        recipe.centre_h = 0.62F;
        recipe.half_h = 0.22F;
        recipe.bend = 0.32F;
        recipe.reach_px = 6.2F;
        recipe.peak = 0.028F;
        recipe.bounce_share = 0.04F;
        switch (archetype)
        {
        case AuraArchetype::kRyuYoung:
        case AuraArchetype::kRyuAdult:
        case AuraArchetype::kDragonWhelp:
        case AuraArchetype::kDragonStandard:
        case AuraArchetype::kDragonKaiser:
            recipe.srgb = 0xE9B768U;
            break;
        case AuraArchetype::kNinaYoung:
        case AuraArchetype::kNinaAdult:
            recipe.srgb = 0x86C9EBU;
            break;
        case AuraArchetype::kGarr:
            recipe.srgb = 0xDEA46AU;
            break;
        case AuraArchetype::kMomo:
            recipe.srgb = 0x70B7DAU;
            break;
        case AuraArchetype::kPeco:
            recipe.srgb = 0x71BE98U;
            break;
        case AuraArchetype::kTeepo:
            recipe.srgb = 0xB190D0U;
            break;
        case AuraArchetype::kBossGazer:
            recipe.srgb = 0xDA915BU;
            break;
        case AuraArchetype::kBossMyria:
            recipe.srgb = 0xC6ABDFU;
            break;
        default:
            recipe.srgb = 0xD3AD74U;
            break;
        }
    }
    if (state == AuraStatusState::kBarrier || state == AuraStatusState::kShield)
    {
        if (archetype == AuraArchetype::kNinaAdult || archetype == AuraArchetype::kNinaYoung)
        {
            recipe.recipe = 5U; // tapered feather along outer wing edge
            recipe.secondary_recipe = 2U;
            recipe.centre_h = 0.72F;
            recipe.side_rule = -1;
            recipe.bend = 0.42F;
        }
        else if (archetype == AuraArchetype::kGarr)
        {
            recipe.recipe = 2U; // angular bracer facet closing under guard
            recipe.secondary_recipe = 6U;
            recipe.centre_h = 0.66F;
            recipe.side_rule = 1;
            recipe.bend = 0.36F;
        }
        else if (archetype == AuraArchetype::kPeco)
        {
            recipe.recipe = 4U; // narrow leaf-seam bead
            recipe.secondary_recipe = 0U;
            recipe.centre_h = 0.58F;
            recipe.side_rule = 1;
            recipe.bend = 0.24F;
        }
    }
    if (action == AuraActionType::kHitReaction)
    {
        recipe.side_rule = -1;
    }
    if (archetype == AuraArchetype::kDragonPygmy)
    {
        recipe.reach_px = 2.0F;
    }
    else if (archetype == AuraArchetype::kBossZombieDragon)
    {
        recipe.recipe = 1U;
        recipe.cycles_per_16s = -2;
        recipe.srgb = 0xB5A3C6U;
    }
    else if (archetype == AuraArchetype::kBossGazer && state == AuraStatusState::kNone)
    {
        recipe.recipe = action == AuraActionType::kRelease ? 0U : 7U;
        recipe.centre_h = 0.62F;
        recipe.srgb = 0xDA915BU;
    }
}

float DeterministicOffsetTurns(std::uint64_t instance, std::uint32_t serial) noexcept
{
    std::uint32_t h =
        static_cast<std::uint32_t>(instance ^ (instance >> 32U)) ^ (serial * 0x9E3779B9U);
    h ^= h >> 16U;
    h *= 0x85EBCA6BU;
    h ^= h >> 13U;
    return static_cast<float>(h & 0xFFFFU) / 65536.0F;
}

void FillLayerSample(const SocketStrip& strip, const StateRecipe& recipe, std::uint8_t recipe_id,
                     float facing, float reach_scale, std::uint8_t body_h, float peak_gain,
                     float phase_rad, float travel, float centre_shift,
                     EngineAuraLayerSample& dst) noexcept
{
    if (recipe_id == 0U || peak_gain <= 0.0F)
    {
        dst = {};
        return;
    }
    const LinearColor lin = SrgbHexToLinear(recipe.srgb);
    const LinearColor trim =
        recipe.trim_srgb != 0U ? SrgbHexToLinear(recipe.trim_srgb) : LinearColor{};
    const float seed_dist = std::max(strip.seed_dist, static_cast<float>(body_h) * 0.42F);
    dst.radiance[0] = lin.r;
    dst.radiance[1] = lin.g;
    dst.radiance[2] = lin.b;
    dst.radiance[3] = peak_gain;
    dst.motion[0] = static_cast<float>(recipe_id);
    dst.motion[1] = phase_rad;
    dst.motion[2] = std::clamp(travel, 0.0F, 1.0F);
    dst.motion[3] = std::clamp(recipe.reach_px * reach_scale, 2.0F, 12.0F);
    dst.band[0] = std::clamp(recipe.centre_h + centre_shift, 0.08F, 1.15F);
    dst.band[1] = std::max(recipe.half_h, 0.06F);
    dst.band[2] = recipe.bend;
    dst.band[3] = static_cast<float>(recipe.side_rule);
    dst.segment[0] = strip.sx * facing;
    dst.segment[1] = strip.sy;
    dst.segment[2] = strip.ex * facing;
    dst.segment[3] = strip.ey;
    dst.shape[0] = strip.nx * facing;
    dst.shape[1] = strip.ny;
    dst.shape[2] = seed_dist;
    dst.shape[3] = strip.half_w;
    dst.trim[0] = trim.r;
    dst.trim[1] = trim.g;
    dst.trim[2] = trim.b;
    dst.trim[3] = recipe.trim_mix;
}

struct CompiledAuraAtlas
{
    static constexpr std::uint32_t kArchCount = static_cast<std::uint32_t>(AuraArchetype::kCount);
    static constexpr std::uint32_t kStateCount =
        static_cast<std::uint32_t>(AuraStatusState::kCount);
    static constexpr std::uint32_t kActionCount =
        static_cast<std::uint32_t>(AuraActionType::kCount);

    std::array<psx::AuraHandle, kArchCount * kStateCount> page_of{};
    std::array<psx::AuraHandle, kStateCount * kActionCount> profile_of{};
    std::array<psx::AuraProfile, kStateCount * kActionCount> profiles{};
    psx::AuraAtlasView view{};

    CompiledAuraAtlas() noexcept
    {
        // A live gesture replaces the second stroke. Profile zero is explicit silence.
        constexpr std::array gestures{0U, 7U, 1U, 8U, 5U, 6U, 3U, 7U};
        static_assert(gestures.size() == kActionCount);
        for (std::uint32_t i = 0; i < page_of.size(); ++i)
        {
            page_of[i] = i % kStateCount;
        }
        for (std::uint32_t i = 1; i < profiles.size(); ++i)
        {
            const auto state = i / kActionCount;
            const auto action = i % kActionCount;
            profile_of[i] = i;
            profiles[i] = {.foundation = state, .gesture = gestures[action]};
        }
        view = psx::AuraAtlasView{
            .page_of = page_of,
            .profile_of = profile_of,
            .profiles = profiles,
            .states = kStateCount,
            .actions = kActionCount,
        };
    }
};

const psx::AuraAtlasView& Bof3AuraAtlas() noexcept
{
    static const CompiledAuraAtlas kAtlas{};
    return kAtlas.view;
}

struct ActionLatch
{
    std::uint32_t key = 0;
    std::uint32_t start = 0;
    std::uint32_t serial = 0;
    AuraActionType action = AuraActionType::kIdle;
};

struct BattleTracker
{
    std::uint16_t area = 0xffffU;
    std::uint32_t start = 0;
    std::uint32_t frame = 0;
    std::array<ActionLatch, SCENE_MAX_BATTLE_COMBATANTS> actors{};
};

BattleTracker s_tracker{};

AuraActionType ObserveAction(unsigned slot, unsigned damage, const FieldEnvironment& env) noexcept
{
    using Action = AuraActionType;
    if ((damage & BATTLER_DAMAGE_REACT_BLOCKED) != 0U)
    {
        return Action::kGuard;
    }
    if ((damage & (BATTLER_DAMAGE_HURT_REACTION | BATTLER_DAMAGE_REACT_ANIM)) != 0U)
    {
        return Action::kHitReaction;
    }
    if (g_Battle.phase.mode != BATTLE_MODE_TURNS || g_Battle.active_battler != slot ||
        g_Battle.phase.step == 0U || g_Battle.phase.step > 2U)
    {
        return Action::kIdle;
    }
    if (g_Battle.action_type == BATTLE_ACTION_DEFEND)
    {
        return Action::kGuard;
    }
    if (g_Battle.action_type == BATTLE_ACTION_ATTACK)
    {
        return Action::kAttack;
    }
    if (g_Battle.action_type != BATTLE_ACTION_ABILITY && g_Battle.action_type != BATTLE_ACTION_ITEM)
    {
        return Action::kIdle;
    }
    if (g_Battle.phase.step == 1U)
    {
        return Action::kAnticipation;
    }
    if ((g_Battle.flags & BATTLE_STATE_EFFECT_PLAYING) != 0U)
    {
        return Action::kSettle;
    }
    return env.active_bmagic_id != 0U ? Action::kRelease : Action::kChannel;
}

psx::AuraQuery SampleAction(const ActionLatch& latch, std::uint32_t frame) noexcept
{
    const auto& envelope = kPhaseBudgets[static_cast<std::size_t>(latch.action)].envelope;
    const bool idle = latch.action == AuraActionType::kIdle;
    const auto ticks = idle ? frame % 120U : frame - latch.start;
    float ms = static_cast<float>(ticks) * (1000.0F / 30.0F);
    for (std::uint32_t i = 0; i < 4U; ++i)
    {
        const float span = envelope.duration_ms[i];
        if (ms < span)
        {
            return {.anim_phase = i, .anim_progress = ms / span};
        }
        ms -= span;
    }
    return {.anim_phase = 3U, .anim_progress = 1.0F};
}

} // namespace

AuraArchetype ResolveAuraArchetype(const BattleCombatantVisual& c) noexcept
{
    const bool is_enemy = (c.form_or_stat_hint & SceneCombatantEnemyFlag) != 0U;
    const std::uint8_t hint =
        static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    const std::uint32_t id = (c.instance_key >> 16U) & 0xFFFFU;
    if ((c.aura_flags & SceneAuraDragonForm) != 0U)
    {
        switch (hint)
        {
        case 0U:
        case DRAGON_FORM_WHELP:
            return AuraArchetype::kDragonWhelp;
        case 2U:
            return AuraArchetype::kDragonWarrior;
        case 3U:
        case DRAGON_FORM_MAMMOTH:
            return AuraArchetype::kDragonBehemoth;
        case DRAGON_FORM_PYGMY:
            return AuraArchetype::kDragonPygmy;
        case DRAGON_FORM_TRUE_KAISER:
        case DRAGON_FORM_FAILURE_KAISER:
        case DRAGON_FORM_BERSERK_KAISER:
            return AuraArchetype::kDragonKaiser;
        case DRAGON_FORM_TIAMAT:
            return AuraArchetype::kDragonTiamat;
        case DRAGON_FORM_MYRMIDON:
            return AuraArchetype::kDragonMyrmidon;
        default:
            return AuraArchetype::kDragonStandard;
        }
    }
    if ((c.aura_flags & SceneAuraWeretiger) != 0U)
    {
        return AuraArchetype::kWeretiger;
    }
    if (!is_enemy)
    {
        constexpr std::array party{
            AuraArchetype::kRyuYoung, AuraArchetype::kNinaYoung,  AuraArchetype::kGarr,
            AuraArchetype::kTeepo,    AuraArchetype::kRei,        AuraArchetype::kMomo,
            AuraArchetype::kPeco,     AuraArchetype::kRyuAdult,   AuraArchetype::kNinaAdult,
            AuraArchetype::kRyuYoung, AuraArchetype::kDragonWhelp};
        return id < party.size() ? party[id] : AuraArchetype::kGenericEnemy;
    }
    // The high byte identifies the slayer family. These are battler IDs, not encounter IDs.
    switch (id)
    {
    case ENEMY_ID_NUE_MOUNT_GLAUS:
    case ENEMY_ID_NUE_CAVE:
        return AuraArchetype::kBossNue;
    case ENEMY_ID_GAZER:
        return AuraArchetype::kBossGazer;
    case ENEMY_ID_ZOMBIE_DRAGON:
    case ENEMY_ID_D_ZOMBIE:
        return AuraArchetype::kBossZombieDragon;
    case ENEMY_ID_ANGLER:
        return AuraArchetype::kBossAngler;
    case ENEMY_ID_ELDER:
        return AuraArchetype::kBossElder;
    case ENEMY_ID_GAIST:
        return AuraArchetype::kBossGaist;
    case ENEMY_ID_MYRIA:
        return AuraArchetype::kBossMyria;
    default:
        return AuraArchetype::kGenericEnemy;
    }
}

AuraStatusState ResolveAuraStatus(const BattleCombatantVisual& c) noexcept
{
    if ((c.aura_flags & SceneAuraActive) == 0U)
    {
        return AuraStatusState::kNone;
    }
    // A transformed actor's hint is a form ID, even when it overlaps a stance or stat ID.
    const std::uint8_t hint =
        (c.aura_flags & (SceneAuraDragonForm | SceneAuraWeretiger)) != 0U
            ? 0U
            : static_cast<std::uint8_t>(c.form_or_stat_hint & SceneCombatantHintMask);
    using State = AuraStatusState;
    static constexpr std::pair<unsigned, State> ailments[]{
        {STATUS_PETRIFIED, State::kPetrified}, {STATUS_EGG, State::kEgg},
        {STATUS_PARALYZED, State::kParalysis}, {STATUS_SLEEPING, State::kSleep},
        {STATUS_CONFUSED, State::kConfusion},  {STATUS_POISONED, State::kPoison},
        {STATUS_BLIND, State::kBlind},         {STATUS_SILENCED, State::kSilence}};
    for (auto [mask, state] : ailments)
    {
        if ((c.status_flags & mask) != 0U)
        {
            return state;
        }
    }
    // The form already selects the rig. A ward or ailment can still occupy that rig.
    if ((c.aura_flags & SceneAuraWardBarrier) != 0U)
    {
        return State::kBarrier;
    }
    if ((c.aura_flags & SceneAuraStanceFocus) != 0U)
    {
        return hint == 10U ? State::kExamine : hint == 11U ? State::kLearn : State::kFocus;
    }
    if ((c.aura_flags & SceneAuraStatBuff) != 0U)
    {
        constexpr std::array buffs{State::kOffenseUp, State::kDefenseUp, State::kSpeedUp,
                                   State::kMindUp};
        return hint < buffs.size() ? buffs[hint] : State::kOffenseUp;
    }
    static constexpr std::pair<unsigned, State> statuses[]{
        {SceneAuraVulnFire, State::kFireVuln},     {SceneAuraStatDebuff, State::kStatDown},
        {SceneAuraVulnCurse, State::kHolyVuln},    {SceneAuraRegen, State::kRegen},
        {SceneAuraDragonForm, State::kDragonForm}, {SceneAuraWeretiger, State::kWeretigerForm}};
    for (auto [mask, state] : statuses)
    {
        if ((c.aura_flags & mask) != 0U)
        {
            return state;
        }
    }
    return State::kNone;
}

bool BuildTailoredAuraSample(const BattleCombatantVisual& combatant, AuraArchetype archetype,
                             AuraStatusState state, AuraActionType action, std::uint32_t anim_phase,
                             float anim_progress, float time_sec, std::uint32_t scene_generation,
                             std::uint32_t action_serial, EngineAuraSample& out,
                             float facing) noexcept
{
    out = {};
    if (!std::isfinite(time_sec) || !std::isfinite(anim_progress) || std::abs(facing) != 1.0F ||
        anim_phase >= 4U || combatant.slot_id == 0U ||
        combatant.slot_id > SCENE_MAX_BATTLE_COMBATANTS)
    {
        return false;
    }
    const auto arch_idx = static_cast<std::uint32_t>(archetype);
    const auto state_idx = static_cast<std::uint32_t>(state);
    const auto act_idx = static_cast<std::uint32_t>(action);
    const psx::AuraQuery q{
        .character_archetype = static_cast<std::uint32_t>(arch_idx),
        .status_state = static_cast<std::uint32_t>(state_idx),
        .action_type = static_cast<std::uint32_t>(act_idx),
        .anim_phase = anim_phase,
        .palette_anchor = 0U,
        .anim_progress = std::clamp(anim_progress, 0.0F, 1.0F),
    };
    const psx::AuraProfile selected = psx::SelectAuraProfile(Bof3AuraAtlas(), q);
    if (selected.foundation == 0U && selected.gesture == 0U)
    {
        return false;
    }

    const ArchetypeRig& rig = kArchetypeRigs[arch_idx];
    StateRecipe recipe = kStateRecipes[selected.foundation];
    if (selected.foundation == 0U)
    {
        recipe.recipe = static_cast<std::uint8_t>(selected.gesture);
    }
    ApplyArchetypeStateOverride(archetype, state, action, recipe);
    if (selected.foundation != 0U && selected.gesture != 0U)
    {
        recipe.secondary_recipe = static_cast<std::uint8_t>(selected.gesture);
    }
    if (recipe.recipe == 0U)
    {
        return false;
    }

    const PhaseBudget& budget = kPhaseBudgets[act_idx];
    const psx::AuraCurvePoint curve = psx::EvaluateAuraCurve(budget.envelope, q);
    if (curve.gain <= 0.0001F)
    {
        return false;
    }

    const std::uint8_t body_h =
        combatant.body_height_px >= 6U ? combatant.body_height_px : rig.body_height;
    const std::uint64_t instance =
        (static_cast<std::uint64_t>(scene_generation) << 32U) |
        (combatant.instance_key != 0U ? combatant.instance_key
                                      : static_cast<std::uint32_t>(combatant.slot_id));

    const float offset = DeterministicOffsetTurns(instance, action_serial);
    const float wrapped_t = std::fmod(std::max(time_sec, 0.0F), 16.0F);
    const float turns = offset + (static_cast<float>(recipe.cycles_per_16s) * wrapped_t / 16.0F);
    const float phase_rad = kTwoPi * (turns - std::floor(turns));

    // Align primary/secondary socket strips with side_rule so rear/front bands never cancel out.
    SocketStrip primary_strip = rig.primary;
    SocketStrip secondary_strip = rig.secondary;
    if ((recipe.side_rule < 0 && primary_strip.nx > 0.0F) ||
        (recipe.side_rule > 0 && primary_strip.nx < 0.0F))
    {
        std::swap(primary_strip, secondary_strip);
    }

    out.abi_version = psx::kEngineAuraAbiVersion;
    out.struct_size = sizeof(EngineAuraSample);
    out.instance = instance;
    out.owner = combatant.slot_id;
    out.scene_generation = scene_generation;
    out.action_serial = action_serial;
    out.flags = 0U;
    out.pose[0] = facing;
    out.pose[1] = rig.lean * facing;
    out.pose[2] = std::clamp(recipe.bounce_share, 0.0F, 0.08F);
    out.pose[3] = 1.0F;
    for (int i = 0; i < 4; ++i)
    {
        out.guard[0][i] = rig.guard_face[i];
        out.guard[1][i] = rig.guard_gap[i];
    }
    out.limits[0] = budget.max_y;
    out.limits[1] = budget.max_alpha;
    out.limits[2] = budget.max_bounce_y;
    out.limits[3] = budget.max_delta_c;

    const float primary_gain = std::min(recipe.peak, budget.max_y) * curve.gain;
    FillLayerSample(primary_strip, recipe, recipe.recipe, facing, rig.reach_scale, body_h,
                    primary_gain, phase_rad, curve.travel, curve.shift, out.layer[0]);
    if (recipe.secondary_recipe != 0U)
    {
        // Reserve at most 25% of actor budget for secondary stroke on opposite socket.
        const float secondary_gain = primary_gain * 0.25F;
        recipe.side_rule = -recipe.side_rule;
        FillLayerSample(secondary_strip, recipe, recipe.secondary_recipe, facing, rig.reach_scale,
                        body_h, secondary_gain, phase_rad + 1.04719755F, curve.travel, curve.shift,
                        out.layer[1]);
    }
    return true;
}

void ResetTailoredAuraTracker() noexcept
{
    s_tracker = {};
}

void SubmitTailoredBattleAuras(FieldEnvironment& env) noexcept
{
    const auto [host, submit] = HookSystem::AuraHost();
    if (!submit)
    {
        return;
    }
    const auto controls = HookSystem::AuraControls();
    if (env.combatant_count == 0U || (controls & EngineAuraDisabled) != 0U)
    {
        ResetTailoredAuraTracker();
        return;
    }
    if (env.area_id != s_tracker.area || env.frame < s_tracker.frame)
    {
        s_tracker = {.area = env.area_id, .start = env.frame};
    }
    s_tracker.frame = env.frame;
    const bool still = (controls & EngineAuraStill) != 0U;
    const float time = still ? 0.0F : static_cast<float>(env.frame % 480U) / 30.0F;
    std::array<EngineAuraSample, SCENE_MAX_BATTLE_COMBATANTS> samples{};
    std::uint32_t count = 0;
    for (auto& c : std::span{env.combatants}.first(env.combatant_count))
    {
        if (c.slot_id == 0 || c.slot_id > samples.size())
        {
            continue;
        }
        const unsigned slot = c.slot_id - 1U;
        const bool party = slot < BATTLE_PARTY_CHARACTERS_COUNT;
        const auto& turn = party ? g_Game.members[slot].u.turn
                                 : g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT].turn;
        const auto dir = party ? g_Game.members[slot].facing
                               : g_BattleEnemyBattlers[slot - BATTLE_PARTY_CHARACTERS_COUNT].facing;
        const float facing = dir == 0 || dir == 3 ? 1.0F : -1.0F;
        const auto arch = ResolveAuraArchetype(c);
        c.body_height_px = kArchetypeRigs[static_cast<std::size_t>(arch)].body_height;
        auto& latch = s_tracker.actors[slot];
        const auto action =
            still ? AuraActionType::kIdle : ObserveAction(slot, turn.damage_flags.value, env);
        if (latch.key != c.instance_key || latch.action != action)
        {
            latch = {c.instance_key, env.frame, env.frame, action};
        }
        const auto phase =
            still ? psx::AuraQuery{.anim_phase = 1U} : SampleAction(latch, env.frame);
        const auto state = ResolveAuraStatus(c);
        if (BuildTailoredAuraSample(c, arch, state, action, phase.anim_phase, phase.anim_progress,
                                    time, s_tracker.start,
                                    action == AuraActionType::kIdle ? 0U : latch.serial,
                                    samples[count], facing))
        {
            ++count;
        }
    }
    (void)submit(host, samples.data(), count);
}

} // namespace bof3
