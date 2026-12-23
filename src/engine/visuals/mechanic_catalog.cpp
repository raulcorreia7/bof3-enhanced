#include "engine/visuals/mechanic_catalog.h"

#include "platform/video/render_overrides.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace runtime
{
namespace
{

using PK = platform::ParticleKind;
using LP = platform::LightImpulsePreset;
using MF = MechanicFamily;
using LC = LuminanceClass;

// NOLINTBEGIN(readability-magic-numbers)
constexpr AbilityVisualProfile MakePlaceholder(std::uint16_t id) noexcept
{
    return {id,
            MF::Placeholder,
            LC::NonLuminous,
            0U,
            PK::ShimmerGlint,
            PK::ShimmerGlint,
            0x0U,
            0x0U,
            0.0F,
            3.0F,
            0.0F,
            0.2F,
            0.0F,
            LP::Custom,
            false,
            false};
}

constexpr AbilityVisualProfile MakePhys(std::uint16_t id, MF fam, std::uint8_t tier,
                                        std::uint32_t c0, std::uint32_t c1, float speed = 0.40F,
                                        float grav = 0.90F, PK p = PK::ShimmerGlint,
                                        PK s = PK::Ember) noexcept
{
    return {id,    fam,        tier >= 2U ? LC::SubtleGlint : LC::NonLuminous,
            tier,  p,          s,
            c0,    c1,         grav,
            3.8F,  speed,      0.30F,
            0.85F, LP::Custom, true,
            false};
}

constexpr AbilityVisualProfile MakeElem(std::uint16_t id, MF fam, LC lum, std::uint8_t tier, PK p,
                                        PK s, std::uint32_t c0, std::uint32_t c1, float grav,
                                        float drag, float speed, float life, LP preset,
                                        bool dir = false, bool wave = false,
                                        float alpha = 0.88F) noexcept
{
    return {id, fam, lum, tier, p, s, c0, c1, grav, drag, speed, life, alpha, preset, dir, wave};
}

constexpr AbilityVisualProfile Fire(std::uint16_t id, std::uint8_t tier, bool strike = false,
                                    bool wave = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::FireSpell, LC::ElementalGlow, tier,
                    PK::FlameCinder, PK::Ember, 0xFFE07AU, 0xE84418U, -0.34F, 2.8F,
                    0.34F + (0.04F * static_cast<float>(tier)),
                    0.42F + (0.08F * static_cast<float>(tier)), LP::Fire, strike, wave, 0.90F);
}

constexpr AbilityVisualProfile Frost(std::uint16_t id, std::uint8_t tier,
                                     bool strike = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::FrostSpell, LC::ElementalGlow, tier,
                    PK::FrostShard, PK::ShimmerGlint, 0xD8F6FFU, 0x3AA0F0U, 0.72F, 2.4F,
                    0.32F + (0.03F * static_cast<float>(tier)), 0.48F, LP::Frost, strike, false,
                    0.88F);
}

constexpr AbilityVisualProfile Thunder(std::uint16_t id, std::uint8_t tier,
                                       bool strike = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::ThunderSpell, LC::ElementalGlow, tier,
                    PK::ArcaneSpark, PK::ShimmerGlint, 0xFFF2A8U, 0x4E8BFFU, 0.05F, 5.2F,
                    0.50F + (0.05F * static_cast<float>(tier)), 0.28F, LP::Thunder, strike, false,
                    0.92F);
}

constexpr AbilityVisualProfile Wind(std::uint16_t id, std::uint8_t tier,
                                    bool strike = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::WindSpell, LC::NonLuminous, tier,
                    PK::LeafPetal, PK::ShimmerGlint, 0xC6F0B4U, 0x76B892U, -0.14F, 2.0F, 0.42F,
                    0.56F, LP::Custom, strike, false, 0.74F);
}

constexpr AbilityVisualProfile Earth(std::uint16_t id, std::uint8_t tier,
                                     bool glowing = false) noexcept
{
    return MakeElem(id, MF::EarthSpell, glowing ? LC::ElementalGlow : LC::SubtleGlint, tier,
                    PK::DesertSand, PK::Ember, 0xE2BA78U, 0x9C6834U, 0.68F, 2.6F, 0.36F, 0.46F,
                    glowing ? LP::Earth : LP::Custom, false, tier >= 3U, 0.80F);
}

constexpr AbilityVisualProfile ScorchWind(std::uint16_t id, std::uint8_t tier) noexcept
{
    return MakeElem(id, MF::EarthSpell, LC::ElementalGlow, tier, PK::DesertSand, PK::FlameCinder,
                    0xFFD06EU, 0xD85020U, -0.18F, 2.2F, 0.42F, 0.50F, LP::Fire, false, tier >= 3U,
                    0.82F);
}

constexpr AbilityVisualProfile Holy(std::uint16_t id, std::uint8_t tier, bool strike = false,
                                    bool wave = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::HolyDivine,
                    wave ? LC::RadiantUltimate : LC::ElementalGlow, tier, PK::HolyMote,
                    PK::ShimmerGlint, 0xFFF4C4U, 0x8EF0B8U, -0.28F, 2.4F, 0.30F, 0.58F, LP::Holy,
                    strike, wave, 0.86F);
}

constexpr AbilityVisualProfile Psionic(std::uint16_t id, std::uint8_t tier,
                                       bool strike = false) noexcept
{
    return MakeElem(id, strike ? MF::ElementalStrike : MF::ShadowCurse, LC::SubtleGlint, tier,
                    PK::ChrysmSparkle, PK::ArcaneSpark, 0xD8B8FFU, 0x6280E8U, -0.16F, 3.0F, 0.34F,
                    0.46F, LP::Custom, strike, false, 0.80F);
}

constexpr AbilityVisualProfile Summon(std::uint16_t id, std::uint32_t c0, std::uint32_t c1, PK p,
                                      PK s, LP preset, float grav = -0.22F) noexcept
{
    return MakeElem(id, MF::SummonUltimate, LC::RadiantUltimate, 3U, p, s, c0, c1, grav, 2.2F,
                    0.44F, 0.62F, preset, false, true, 0.92F);
}

constexpr AbilityVisualProfile DragonBreath(std::uint16_t id, LC lum, std::uint8_t tier, PK p, PK s,
                                            std::uint32_t c0, std::uint32_t c1, float grav,
                                            LP preset, bool wave = false) noexcept
{
    return MakeElem(id, MF::DragonBreath, lum, tier, p, s, c0, c1, grav, 2.2F, 0.44F, 0.52F, preset,
                    true, wave, 0.88F);
}

constexpr AbilityVisualProfile MonsterBreath(std::uint16_t id, PK p, std::uint32_t c0,
                                             std::uint32_t c1, float grav = -0.10F) noexcept
{
    return MakeElem(id, MF::MonsterBreath, LC::NonLuminous, 1U, p, PK::AuraMote, c0, c1, grav, 2.0F,
                    0.32F, 0.58F, LP::Custom, true, false, 0.62F);
}

constexpr AbilityVisualProfile Heal(std::uint16_t id, std::uint8_t tier) noexcept
{
    return MakeElem(id, MF::HealHP, LC::SubtleGlint, tier, PK::HolyMote, PK::LightBeam, 0x9AFFC2U,
                    0xFFF098U, -0.32F, 2.1F, 0.16F, 0.68F, LP::Heal, false, false, 0.78F);
}

constexpr AbilityVisualProfile Revive(std::uint16_t id, std::uint8_t tier) noexcept
{
    return MakeElem(id, MF::ReviveBless, LC::ElementalGlow, tier, PK::HolyMote, PK::LightBeam,
                    0xFFEFA8U, 0x76F5B8U, -0.36F, 1.8F, 0.22F, 0.82F, LP::Holy, false, tier >= 3U,
                    0.86F);
}

constexpr AbilityVisualProfile Cleanse(std::uint16_t id) noexcept
{
    return MakeElem(id, MF::CleansePurify, LC::SubtleGlint, 1U, PK::StarGlimmer, PK::LightBeam,
                    0xE8FFF8U, 0x8CE8D8U, -0.30F, 2.4F, 0.18F, 0.56F, LP::Heal, false, false,
                    0.76F);
}

constexpr AbilityVisualProfile Buff(std::uint16_t id, MF fam, std::uint8_t tier, std::uint32_t c0,
                                    std::uint32_t c1, LC lum = LC::SubtleGlint) noexcept
{
    PK primary = PK::AuraMote;
    PK secondary = PK::StarGlimmer;
    if (fam == MF::WardBarrier)
    {
        primary = PK::LightBeam;
        secondary = PK::StarGlimmer;
    }
    else if (fam == MF::StanceFocus)
    {
        secondary = PK::LightBeam;
    }
    return MakeElem(id, fam, lum, tier, primary, secondary, c0, c1, -0.24F, 2.4F, 0.16F, 0.58F,
                    LP::Custom, false, false, 0.68F);
}

constexpr AbilityVisualProfile Debuff(std::uint16_t id, std::uint32_t c0, std::uint32_t c1) noexcept
{
    return MakeElem(id, MF::DebuffStat, LC::NonLuminous, 1U, PK::AuraMote, PK::DesertSand, c0, c1,
                    0.34F, 2.2F, 0.14F, 0.58F, LP::Custom, false, false, 0.62F);
}

constexpr AbilityVisualProfile Drain(std::uint16_t id, bool mana) noexcept
{
    return MakeElem(id, mana ? MF::DrainMana : MF::DrainLife, LC::SubtleGlint, 1U,
                    mana ? PK::ArcaneSpark : PK::Ember, PK::AuraMote, mana ? 0x8CE0FFU : 0xFF7272U,
                    mana ? 0x5C4CE0U : 0x9E2438U, -0.06F, 1.8F, 0.36F, 0.50F, LP::Custom, true,
                    false, 0.78F);
}

constexpr AbilityVisualProfile Ailment(std::uint16_t id, PK p, std::uint32_t c0,
                                       std::uint32_t c1) noexcept
{
    return MakeElem(id, MF::AilmentInflict, LC::NonLuminous, 1U, p, PK::AuraMote, c0, c1, -0.08F,
                    2.6F, 0.18F, 0.56F, LP::Custom, false, false, 0.60F);
}

constexpr AbilityVisualProfile Trick(std::uint16_t id) noexcept
{
    return MakeElem(id, MF::TacticalTrick, LC::NonLuminous, 1U, PK::ShimmerGlint, PK::AuraMote,
                    0xE8EEF8U, 0x9FB2CCU, -0.10F, 3.6F, 0.22F, 0.34F, LP::Custom, false, false,
                    0.66F);
}

using AbilityTable = std::array<AbilityVisualProfile, kMechanicAbilityCount>;

constexpr void FillPhysicalAndSkills(AbilityTable& t) noexcept
{
    // Physical techniques and weapon skills.
    t[1] = MakePhys(1, MF::HeavySlam, 2U, 0xE8C894U, 0x987444U, 0.36F, 0.75F, PK::DesertSand,
                    PK::ShimmerGlint);
    t[2] = MakePhys(2, MF::PhysicalStrike, 1U, 0xFFE2A2U, 0xC87834U);
    t[3] = MakePhys(3, MF::PrecisionBlade, 2U, 0xFFF2C8U, 0xFF9844U, 0.48F, 0.90F);
    t[4] = Thunder(4, 1U, true);
    t[5] = Fire(5, 1U, true);
    t[6] = Psionic(6, 1U, true);
    t[7] = Debuff(7, 0x8A78B8U, 0x4E4278U);
    t[8] = Ailment(8, PK::AuraMote, 0x7A7488U, 0x3A3446U);
    t[9] = Ailment(9, PK::AuraMote, 0xA8C868U, 0x5A7432U);
    t[10] = Debuff(10, 0xB89878U, 0x6E5642U);
    t[11] = MakePhys(11, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U);
    t[12] = MakePhys(12, MF::PhysicalStrike, 1U, 0xFFF0C2U, 0xD88A3EU, 0.44F);
    t[13] = MakePhys(13, MF::PhysicalStrike, 1U, 0xF4E2B8U, 0xB88A56U, 0.38F);
    t[14] = MakePhys(14, MF::HeavySlam, 1U, 0xF2D498U, 0xA87A40U, 0.44F, 0.85F);
    t[15] = MakePhys(15, MF::HeavySlam, 2U, 0xFFE09AU, 0xC0762EU, 0.46F, 0.70F);
    t[16] = MakePhys(16, MF::HeavySlam, 2U, 0xE8F2FFU, 0x8CA8D4U, 0.48F, 0.80F);
    t[17] =
        Summon(17, 0xB8F0FFU, 0x8C6CFFU, PK::ChrysmSparkle, PK::StarGlimmer, LP::Thunder, -0.16F);
    t[18] = Buff(18, MF::BuffOffense, 2U, 0xFFB068U, 0xD85028U);
    t[19] = Holy(19, 2U, true);
    t[20] = MakePhys(20, MF::PrecisionBlade, 2U, 0xFF9C7AU, 0xB02C34U, 0.46F, 0.95F);
    t[21] = MakePhys(21, MF::HeavySlam, 2U, 0xFFD292U, 0xB85228U, 0.44F, 1.05F);
    t[22] = Psionic(22, 2U, false);
    t[23] = MakePhys(23, MF::PhysicalStrike, 1U, 0xD8C8B2U, 0x8A765CU, 0.30F);
    t[24] = Trick(24);
    t[26] = Buff(26, MF::StanceFocus, 1U, 0xDCEEFFU, 0x7FA8E0U);
    t[26].secondary_kind = PK::StarGlimmer;
    t[27] = Ailment(27, PK::AuraMote, 0xB8A6E8U, 0x625098U);
    t[28] = Drain(28, false);
    t[29] = Wind(29, 1U, true);
    t[30] = Debuff(30, 0x8E7A56U, 0x4E3E28U);
    t[31] = Debuff(31, 0x5A5662U, 0x2A2630U);
    t[32] = Drain(32, false);
    t[33] = Heal(33, 1U);
    t[34] = Buff(34, MF::BuffOffense, 1U, 0xFFA45CU, 0xD64E28U);
    t[35] = Buff(35, MF::BuffDefense, 1U, 0xE6CE88U, 0x9C8446U);
    t[36] = Trick(36);
    t[37] = Trick(37);
    t[38] = Buff(38, MF::BuffOffense, 2U, 0xFF984CU, 0xC83A22U);
    t[39] = Buff(39, MF::StanceFocus, 1U, 0xFFE49AU, 0xF08430U);
    t[40] = Buff(40, MF::BuffMind, 1U, 0x98DCFFU, 0x5C7CE8U);
    t[41] = Buff(41, MF::StanceFocus, 1U, 0xFF7A52U, 0xB02820U);
    t[42] = Buff(42, MF::StanceFocus, 1U, 0xDCEEFFU, 0x86B4F0U);
    t[42].secondary_kind = PK::StarGlimmer;
    t[43] = Buff(43, MF::WardBarrier, 2U, 0xFFF2C8U, 0xA8E0FFU, LC::ElementalGlow);
    t[44] = Ailment(44, PK::AuraMote, 0x9060A8U, 0x402050U);
    t[45] = MakePhys(45, MF::PhysicalStrike, 1U, 0xE8E2D0U, 0xA49880U, 0.46F, 0.65F);
}

constexpr void FillMiscFieldSkills(AbilityTable& t) noexcept
{
    t[46] = DragonBreath(46, LC::ElementalGlow, 1U, PK::FlameCinder, PK::Ember, 0xFFD474U,
                         0xE44218U, -0.26F, LP::Fire);
    t[47] = DragonBreath(47, LC::ElementalGlow, 1U, PK::FrostShard, PK::ShimmerGlint, 0xD8F4FFU,
                         0x389CF0U, 0.56F, LP::Frost);
    t[48] = MonsterBreath(48, PK::AuraMote, 0xC4B4E8U, 0x6C5C9EU, -0.14F);
    t[49] = Frost(49, 1U, true);
    t[50] = Ailment(50, PK::LeafPetal, 0xD8C668U, 0x8A9848U);
    t[51] = MonsterBreath(51, PK::AuraMote, 0x98C054U, 0x4E682EU, 0.08F);
    t[52] = Ailment(52, PK::AuraMote, 0xEEDFA8U, 0xA8925EU);
    t[53] = Fire(53, 2U, false, false);
    t[54] = Ailment(54, PK::AuraMote, 0xC49AB8U, 0x70486CU);
    t[55] =
        MakeElem(55, MF::DarkFlame, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xC86BFFU,
                 0xE02848U, -0.30F, 2.6F, 0.36F, 0.52F, LP::Fire, false, false, 0.88F);
    t[56] = Summon(56, 0xFF8C74U, 0x7A2044U, PK::FlameCinder, PK::ChrysmSparkle, LP::Fire, -0.26F);
    t[57] =
        MakeElem(57, MF::ShadowCurse, LC::SubtleGlint, 2U, PK::ChrysmSparkle, PK::AuraMote,
                 0xD8C4E0U, 0x5E4074U, -0.18F, 2.8F, 0.34F, 0.50F, LP::Custom, false, false, 0.76F);
    t[58] =
        MakeElem(58, MF::DispelSanctuary, LC::SubtleGlint, 2U, PK::StarGlimmer, PK::LightBeam,
                 0xF4F8FFU, 0xA8C8E8U, -0.22F, 2.6F, 0.24F, 0.56F, LP::Holy, false, false, 0.76F);
    t[59] = Wind(59, 2U);
    t[60] = Trick(60);
    t[61] = Trick(61);
    t[62] = Buff(62, MF::BuffSpeed, 2U, 0xA4FFD2U, 0x4CC8A8U);
    t[63] = Ailment(63, PK::ChrysmSparkle, 0x9E84B8U, 0x382848U);
    t[64] =
        MakeElem(64, MF::WeretigerTransform, LC::ElementalGlow, 2U, PK::Ember, PK::ShimmerGlint,
                 0xFFC05AU, 0xC83A20U, -0.26F, 2.6F, 0.42F, 0.58F, LP::Fire, false, true, 0.86F);
    t[65] = Trick(65);
    t[66] =
        MakeElem(66, MF::WaterTidal, LC::SubtleGlint, 3U, PK::FrostShard, PK::RainSplash, 0xA8EAFFU,
                 0x2A78C8U, 0.52F, 2.0F, 0.44F, 0.52F, LP::Frost, false, false, 0.76F);
    t[67] = Frost(67, 1U, false);
    t[68] = Trick(68);
    t[69] = Trick(69);
}

constexpr void FillCoreSpells(AbilityTable& t) noexcept
{
    // Core spells 70..119 (and mirrored SKILL entries 174..215 below).
    t[70] = Heal(70, 1U);
    t[71] = Heal(71, 2U);
    t[72] = Heal(72, 3U);
    t[73] = Heal(73, 2U);
    t[74] = Heal(74, 3U);
    t[75] = Cleanse(75);
    t[76] = Revive(76, 2U);
    t[77] = Revive(77, 3U);
    t[78] = Drain(78, true);
    t[79] = Drain(79, false);
    t[81] = MonsterBreath(81, PK::AuraMote, 0x9AA852U, 0x4E5A28U, 0.14F);
    t[82] = Buff(82, MF::BuffDefense, 1U, 0xE6D088U, 0xA08242U);
    t[83] = Buff(83, MF::WardBarrier, 1U, 0xA8E2FFU, 0x5C98E8U);
    t[84] = Buff(84, MF::BuffSpeed, 1U, 0xA6FFD4U, 0x4CC89EU);
    t[85] = Buff(85, MF::BuffOffense, 1U, 0xFFB068U, 0xE05028U);
    t[86] = Buff(86, MF::WardBarrier, 1U, 0xC8F0FFU, 0x7AACEEU);
    t[87] = Ailment(87, PK::AuraMote, 0x929AB8U, 0x4A5268U);
    t[88] = Debuff(88, 0x7CA2B8U, 0x3E586EU);
    t[89] = Debuff(89, 0xB89476U, 0x6A4E38U);
    t[90] = Debuff(90, 0x94A0B4U, 0x4E586CU);
    t[91] = Fire(91, 1U);
    t[92] = Fire(92, 2U);
    t[93] = Fire(93, 3U, false, true);
    t[94] = Frost(94, 1U);
    t[95] = Frost(95, 2U);
    t[96] = Frost(96, 3U);
    t[97] = Thunder(97, 1U);
    t[98] = Thunder(98, 2U);
    t[99] = Summon(99, 0xFFF2A0U, 0x4880FFU, PK::ArcaneSpark, PK::LightBeam, LP::Thunder, 0.12F);
    t[100] = Wind(100, 1U);
    t[101] = Wind(101, 2U);
    t[102] = Earth(102, 2U, false);
    t[103] = ScorchWind(103, 2U);
    t[104] = ScorchWind(104, 3U);
    t[105] = Summon(105, 0xFFF8D8U, 0x98F0C4U, PK::HolyMote, PK::LightBeam, LP::Holy, -0.32F);
    t[106] = Ailment(106, PK::ChrysmSparkle, 0x9882B2U, 0x322244U);
    t[107] = Ailment(107, PK::AuraMote, 0xB8B0E8U, 0x5E5898U);
    t[108] = Ailment(108, PK::ChrysmSparkle, 0xE6A2D4U, 0x8A4E94U);
    t[109] = Drain(109, true);
    t[110] = Summon(110, 0xFFE680U, 0xD83820U, PK::FlameCinder, PK::LightBeam, LP::Fire, -0.24F);
    t[114] = Fire(114, 1U, true);
    t[115] = Cleanse(115);
    t[116] = MakePhys(116, MF::HeavySlam, 2U, 0xFFE6A0U, 0xC8682CU, 0.46F, 0.85F);
    t[117] = Heal(117, 1U);
    t[118] = Fire(118, 1U);
    t[119] = MakePhys(119, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U);
}

constexpr void FillDragonAndBossSkills(AbilityTable& t) noexcept
{
    // Dragon breaths, claws, special boss attacks, and ultimates 120..173.
    t[120] = DragonBreath(120, LC::ElementalGlow, 1U, PK::FlameCinder, PK::Ember, 0xFFD87CU,
                          0xE85020U, -0.24F, LP::Fire);
    t[121] = DragonBreath(121, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFE088U,
                          0xE84418U, -0.28F, LP::Fire);
    t[122] = DragonBreath(122, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember, 0xFFD474U,
                          0xDC3814U, -0.32F, LP::Fire);
    t[123] = DragonBreath(123, LC::ElementalGlow, 2U, PK::FrostShard, PK::ShimmerGlint, 0xDCF8FFU,
                          0x389CF0U, 0.60F, LP::Frost);
    t[124] = DragonBreath(124, LC::ElementalGlow, 2U, PK::ArcaneSpark, PK::ShimmerGlint, 0xFFF2A8U,
                          0x4A88FFU, 0.05F, LP::Thunder);
    t[125] = DragonBreath(125, LC::RadiantUltimate, 3U, PK::HolyMote, PK::ShimmerGlint, 0xFFF8D0U,
                          0x8CF2B8U, -0.28F, LP::Holy, true);
    t[126] = MonsterBreath(126, PK::AuraMote, 0x7E6EA8U, 0x2E2448U, -0.06F);
    t[128] = MakePhys(128, MF::PhysicalStrike, 1U, 0xF0D8B2U, 0xB0804CU);
    t[129] = Summon(129, 0xFFB060U, 0x9C1C2CU, PK::FlameCinder, PK::Ember, LP::Fire, -0.30F);
    t[130] = Ailment(130, PK::AuraMote, 0x94C04CU, 0x4E6826U);
    t[131] = DragonBreath(131, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::HolyMote, 0xFFF6C0U,
                          0xE85828U, -0.24F, LP::Dragon, true);
    t[132] = MonsterBreath(132, PK::AuraMote, 0x8A7898U, 0x36243CU, 0.04F);
    t[133] = Fire(133, 1U, true);
    t[134] = Frost(134, 1U, true);
    t[135] = Thunder(135, 1U, true);
    t[136] = Holy(136, 1U, true);
    t[137] = Fire(137, 2U, false, true);
    t[138] = MakeElem(138, MF::ElementalStrike, LC::ElementalGlow, 2U, PK::FlameCinder, PK::Ember,
                      0xFFE08AU, 0xC85424U, 0.12F, 3.0F, 0.52F, 0.42F, LP::Fire, true, true, 0.88F);
    t[139] =
        MakeElem(139, MF::ElementalStrike, LC::SubtleGlint, 1U, PK::ArcaneSpark, PK::ShimmerGlint,
                 0xFFE888U, 0x88A0E8U, 0.08F, 4.4F, 0.42F, 0.34F, LP::Custom, true, false, 0.80F);
    t[140] = MakePhys(140, MF::PhysicalStrike, 1U, 0xFFE8B4U, 0xD08238U);
    t[141] = MakePhys(141, MF::PhysicalStrike, 1U, 0xFFF0C2U, 0xD88A3EU, 0.44F);
    t[142] = Drain(142, true);
    t[143] = Thunder(143, 2U);
    t[144] = Fire(144, 2U);
}

constexpr void FillSpecialAndLateSkills(AbilityTable& t) noexcept
{
    t[149] =
        MakeElem(149, MF::VulnCurse, LC::NonLuminous, 1U, PK::RainSplash, PK::FrostShard, 0x8EC8F0U,
                 0x3E6898U, 0.62F, 2.2F, 0.24F, 0.46F, LP::Custom, false, false, 0.68F);
    t[150] =
        MakeElem(150, MF::ElementalStrike, LC::ElementalGlow, 2U, PK::ArcaneSpark, PK::FlameCinder,
                 0xFFD8A0U, 0x4CA8FFU, 0.0F, 4.0F, 0.50F, 0.36F, LP::Thunder, true, false, 0.86F);
    t[151] =
        MakeElem(151, MF::DragonTransform, LC::RadiantUltimate, 3U, PK::ChrysmSparkle, PK::HolyMote,
                 0xFFF0B4U, 0x62C8FFU, -0.26F, 2.4F, 0.46F, 0.64F, LP::Dragon, false, true, 0.90F);
    t[152] = Heal(152, 1U);
    t[153] = Buff(153, MF::WardBarrier, 2U, 0xE8F6FFU, 0x80C6FFU, LC::ElementalGlow);
    t[154] = MakePhys(154, MF::HeavySlam, 1U, 0xF0D298U, 0xA8763CU, 0.40F, 0.95F);
    t[155] = Fire(155, 1U);
    t[156] = Holy(156, 1U, true);
    t[157] = Holy(157, 2U, true);
    t[158] = Trick(158);
    t[159] =
        MakeElem(159, MF::VulnCurse, LC::NonLuminous, 1U, PK::AuraMote, PK::ChrysmSparkle,
                 0x9078B8U, 0x3E2E58U, 0.24F, 2.2F, 0.16F, 0.54F, LP::Custom, false, false, 0.64F);
    t[160] = MakePhys(160, MF::HeavySlam, 1U, 0xE8D8B0U, 0x9C8656U, 0.42F, 1.05F);
    t[161] = MakePhys(161, MF::PrecisionBlade, 2U, 0xFFF2C8U, 0xFF9844U, 0.48F, 0.85F);
    t[162] =
        MakeElem(162, MF::RestoreAP, LC::SubtleGlint, 1U, PK::ArcaneSpark, PK::AuraMote, 0xA8E8FFU,
                 0x5288F0U, -0.26F, 2.2F, 0.20F, 0.56F, LP::Custom, true, false, 0.76F);
    t[163] = Buff(163, MF::StanceFocus, 1U, 0xA8ECFFU, 0x568CE8U);
    t[164] = MakePhys(164, MF::PhysicalStrike, 1U, 0xE8D8B8U, 0x9A8664U);
    t[165] = MakePhys(165, MF::PhysicalStrike, 1U, 0xF2DCB8U, 0xB48A58U);
    t[166] = Buff(166, MF::StanceFocus, 1U, 0xE6D8FFU, 0x8A78D8U);
    t[167] = MakePhys(167, MF::PhysicalStrike, 2U, 0xFFD298U, 0xC84E2CU);
    t[168] = Heal(168, 2U);
    t[169] = Summon(169, 0xFFF6C8U, 0x74F2B0U, PK::HolyMote, PK::AuraMote, LP::Holy, -0.34F);
    t[170] = MakePhys(170, MF::PhysicalStrike, 2U, 0xFFE298U, 0xD04628U);
    t[171] = MakePhys(171, MF::PrecisionBlade, 2U, 0xD8ECFFU, 0x6C98E8U, 0.50F, 0.72F);
    t[172] = Psionic(172, 1U, false);
    t[173] = Debuff(173, 0xB0886CU, 0x5C4234U);
}

constexpr void FillMirroredAndUltimateSkills(AbilityTable& t) noexcept
{
    // SKILL duplicates 174..215 mirror base spells 70..115 (skipping removed slots 80, 111..113).
    for (std::uint16_t skill = 174U; skill <= 183U; ++skill)
    {
        const auto base = static_cast<std::uint16_t>(skill - 104U);
        t[skill] = t[base];
        t[skill].ability_id = skill;
    }
    for (std::uint16_t skill = 184U; skill <= 212U; ++skill)
    {
        const auto base = static_cast<std::uint16_t>(skill - 102U);
        t[skill] = t[base];
        t[skill].ability_id = skill;
    }
    t[215] = t[115];
    t[215].ability_id = 215U;

    // Steal, Restore Form, Ultimate Breaths, Tempest/Hurricane, Temptation, and Meteor Strike.
    t[216] = Trick(216);
    t[217] =
        MakeElem(217, MF::DragonTransform, LC::SubtleGlint, 1U, PK::AuraMote, PK::ShimmerGlint,
                 0xD8E8FFU, 0x7FA6D8U, -0.18F, 2.6F, 0.24F, 0.48F, LP::Custom, false, false, 0.70F);
    t[218] = DragonBreath(218, LC::ElementalGlow, 2U, PK::HolyMote, PK::ChrysmSparkle, 0xE6F8FFU,
                          0x76D8FFU, -0.22F, LP::Holy);
    t[219] = DragonBreath(219, LC::RadiantUltimate, 3U, PK::FlameCinder, PK::Ember, 0xFFCE6CU,
                          0xD82C18U, -0.26F, LP::Fire, true);
    t[220] = DragonBreath(220, LC::ElementalGlow, 3U, PK::DesertSand, PK::Ember, 0xF0C878U,
                          0xB0682CU, 0.56F, LP::Earth, true);
    t[221] = DragonBreath(221, LC::RadiantUltimate, 3U, PK::HolyMote, PK::LeafPetal, 0xE0FFB8U,
                          0x48C884U, -0.24F, LP::Holy, true);
    t[222] = Fire(222, 3U, false, true);
    t[223] = Wind(223, 3U);
    t[224] = Wind(224, 3U);
    t[225] = Ailment(225, PK::LeafPetal, 0xFF9AC8U, 0xA84880U);
    t[226] = Summon(226, 0xFFF098U, 0xDC3818U, PK::FlameCinder, PK::LightBeam, LP::Fire, 0.42F);
    t[227] = t[226];
    t[227].ability_id = 227U;
}

constexpr AbilityTable BuildAbilityTable() noexcept
{
    AbilityTable t{};
    for (std::size_t i = 0; i < t.size(); ++i)
    {
        t[i] = MakePlaceholder(static_cast<std::uint16_t>(i));
    }
    FillPhysicalAndSkills(t);
    FillMiscFieldSkills(t);
    FillCoreSpells(t);
    FillDragonAndBossSkills(t);
    FillSpecialAndLateSkills(t);
    FillMirroredAndUltimateSkills(t);
    return t;
}

constexpr std::array<AbilityVisualProfile, kMechanicAbilityCount> kAbilityProfiles =
    BuildAbilityTable();

constexpr std::array<GeneVisualProfile, kMechanicGeneCount> kGeneProfiles = {{
    {0U, LC::ElementalGlow, PK::FlameCinder, 0xFFE07AU, 0xE84418U}, // Flame
    {1U, LC::ElementalGlow, PK::FrostShard, 0xDCF8FFU, 0x389CF0U}, // Frost
    {2U, LC::ElementalGlow, PK::ArcaneSpark, 0xFFF2A8U, 0x4A88FFU}, // Thunder
    {3U, LC::NonLuminous, PK::AuraMote, 0x8E78C0U, 0x3A2C5CU}, // Shadow
    {4U, LC::ElementalGlow, PK::HolyMote, 0xFFF8D0U, 0x8CF2B8U}, // Radiance
    {5U, LC::SubtleGlint, PK::ShimmerGlint, 0xFFD288U, 0xD8682CU}, // Force
    {6U, LC::SubtleGlint, PK::AuraMote, 0xA8E0FFU, 0x5C98E0U}, // Defender
    {7U, LC::SubtleGlint, PK::ChrysmSparkle, 0xD8B0FFU, 0x6280E8U}, // Eldritch
    {8U, LC::ElementalGlow, PK::HolyMote, 0xFFEFA0U, 0x74F2B8U}, // Miracle
    {9U, LC::NonLuminous, PK::AuraMote, 0x98B854U, 0x526830U}, // Gross
    {10U, LC::NonLuminous, PK::LeafPetal, 0xB8D87AU, 0x688844U}, // Thorn
    {11U, LC::SubtleGlint, PK::ChrysmSparkle, 0xE8C8FFU, 0x6EA4E8U}, // Reverse
    {12U, LC::NonLuminous, PK::AuraMote, 0xC898E8U, 0x6A4888U}, // Mutant
    {13U, LC::SubtleGlint, PK::ChrysmSparkle, 0xC8F0FFU, 0x9A78E8U}, // Unknown
    {14U, LC::ElementalGlow, PK::ChrysmSparkle, 0xFFF0C0U, 0x74B8FFU}, // Trance
    {15U, LC::NonLuminous, PK::Ember, 0xC8A888U, 0x6C5642U}, // Failure
    {16U, LC::ElementalGlow, PK::AuraMote, 0x98F4D8U, 0x6C98FFU}, // Fusion
    {17U, LC::RadiantUltimate, PK::HolyMote, 0xFFF8D8U, 0xFF9C5AU}, // Infinity
}};

constexpr DragonFormVisualProfile MakeDragonForm(std::uint8_t id, LC lum, PK p, PK s, float grav,
                                                 float em, std::uint32_t cad) noexcept
{
    const platform::PigmentPair pigment = platform::ResolveDragonFormPigment(id);
    return {id, lum, p, s, pigment.start_rgb, pigment.end_rgb, grav, em, cad};
}

constexpr std::array<DragonFormVisualProfile, kMechanicDragonFormCount> kDragonFormProfiles = {{
    MakeDragonForm(0U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.14F, 0.28F, 98U),
    MakeDragonForm(1U, LC::SubtleGlint, PK::Ember, PK::ShimmerGlint, -0.18F, 0.30F, 94U),
    // 2: Warrior
    MakeDragonForm(2U, LC::SubtleGlint, PK::ShimmerGlint, PK::StarGlimmer, -0.14F, 0.30F, 92U),
    MakeDragonForm(3U, LC::SubtleGlint, PK::DesertSand, PK::Ember, -0.10F, 0.26F, 102U),
    // 4: True Kaiser (radiant ivory-gold + light beam)
    MakeDragonForm(4U, LC::ElementalGlow, PK::HolyMote, PK::LightBeam, -0.22F, 0.42F, 82U),
    // 5: Trygon (alternates Flame/StarGlimmer)
    MakeDragonForm(5U, LC::ElementalGlow, PK::FlameCinder, PK::StarGlimmer, -0.18F, 0.38F, 86U),
    // 6: Wildfire
    MakeDragonForm(6U, LC::ElementalGlow, PK::FlameCinder, PK::Ember, -0.26F, 0.40F, 84U),
    // 7: Failure Kaiser
    MakeDragonForm(7U, LC::SubtleGlint, PK::Ember, PK::AuraMote, -0.16F, 0.30F, 94U),
    // 8: Berserk Kaiser
    MakeDragonForm(8U, LC::ElementalGlow, PK::FlameCinder, PK::LightBeam, -0.24F, 0.40F, 78U),
    // 9: Whelp
    MakeDragonForm(9U, LC::SubtleGlint, PK::Ember, PK::ShimmerGlint, -0.16F, 0.28F, 104U),
    // 10: Hybrid
    MakeDragonForm(10U, LC::SubtleGlint, PK::ChrysmSparkle, PK::AuraMote, -0.16F, 0.34F, 90U),
    // 11: Tiamat (shadow-violet)
    MakeDragonForm(11U, LC::NonLuminous, PK::AuraMote, PK::StarGlimmer, -0.12F, 0.0F, 92U),
    // 12: Myrmidon (steel-azure)
    MakeDragonForm(12U, LC::SubtleGlint, PK::ShimmerGlint, PK::StarGlimmer, -0.14F, 0.32F, 90U),
    // 13: Mammoth (earth-gold)
    MakeDragonForm(13U, LC::SubtleGlint, PK::DesertSand, PK::HolyMote, -0.10F, 0.28F, 102U),
    // 14: Pygmy (playful emerald-sparkle)
    MakeDragonForm(14U, LC::SubtleGlint, PK::ChrysmSparkle, PK::LeafPetal, -0.18F, 0.26F, 98U),
    // 15..24: Party fusion variants
    MakeDragonForm(15U, LC::SubtleGlint, PK::AuraMote, PK::ChrysmSparkle, -0.16F, 0.30F, 92U),
    MakeDragonForm(16U, LC::SubtleGlint, PK::AuraMote, PK::ChrysmSparkle, -0.16F, 0.30F, 92U),
    MakeDragonForm(17U, LC::SubtleGlint, PK::Ember, PK::AuraMote, -0.16F, 0.30F, 92U),
    MakeDragonForm(18U, LC::SubtleGlint, PK::FlameCinder, PK::AuraMote, -0.18F, 0.32F, 90U),
    MakeDragonForm(19U, LC::SubtleGlint, PK::ArcaneSpark, PK::AuraMote, -0.16F, 0.32F, 90U),
    MakeDragonForm(20U, LC::SubtleGlint, PK::ChrysmSparkle, PK::ArcaneSpark, -0.16F, 0.32F, 90U),
    MakeDragonForm(21U, LC::SubtleGlint, PK::HolyMote, PK::AuraMote, -0.16F, 0.30F, 92U),
    MakeDragonForm(22U, LC::SubtleGlint, PK::LeafPetal, PK::HolyMote, -0.16F, 0.28F, 94U),
    MakeDragonForm(23U, LC::SubtleGlint, PK::FrostShard, PK::AuraMote, -0.12F, 0.30F, 92U),
    MakeDragonForm(24U, LC::SubtleGlint, PK::AuraMote, PK::ShimmerGlint, -0.14F, 0.28F, 96U),
    // 25: Rei Weretiger
    MakeDragonForm(25U, LC::ElementalGlow, PK::Ember, PK::ShimmerGlint, -0.22F, 0.36F, 82U),
}};

constexpr std::array<SustainedStatusVisualProfile,
                     static_cast<std::size_t>(SustainedStatusKind::Count)>
    kStatusProfiles = {{
        {SustainedStatusKind::Poison, LC::NonLuminous, PK::AuraMote, 0x9BC44EU, 0x4E6828U, -0.14F,
         0.04F, 0.95F, 0.44F, 0.0F, 96U},
        {SustainedStatusKind::Sleep, LC::NonLuminous, PK::AuraMote, 0xC4B8F0U, 0x6E64A8U, -0.16F,
         0.04F, 1.05F, 0.42F, 0.0F, 108U},
        {SustainedStatusKind::Paralysis, LC::NonLuminous, PK::ArcaneSpark, 0xFFE87AU, 0xB89A3CU,
         0.02F, 0.08F, 0.38F, 0.46F, 0.0F, 88U},
        {SustainedStatusKind::Confuse, LC::NonLuminous, PK::ChrysmSparkle, 0xE8A8D8U, 0x8C5898U,
         -0.10F, 0.07F, 0.72F, 0.42F, 0.0F, 94U},
        {SustainedStatusKind::Blind, LC::NonLuminous, PK::AuraMote, 0x7A7488U, 0x3A3446U, 0.08F,
         0.04F, 0.86F, 0.38F, 0.0F, 110U},
        {SustainedStatusKind::Silence, LC::NonLuminous, PK::AuraMote, 0x98A2B8U, 0x525C72U, -0.06F,
         0.04F, 0.82F, 0.38F, 0.0F, 110U},
        {SustainedStatusKind::Egg, LC::NonLuminous, PK::ShimmerGlint, 0xF0E4B8U, 0xB8A472U, -0.08F,
         0.05F, 0.75F, 0.40F, 0.0F, 112U},
        {SustainedStatusKind::WardBarrier, LC::SubtleGlint, PK::StarGlimmer, 0xB0E6FFU, 0x6CA4F0U,
         -0.12F, 0.04F, 0.90F, 0.46F, 0.24F, 92U},
        {SustainedStatusKind::StanceFocus, LC::SubtleGlint, PK::LightBeam, 0xFFE49AU, 0xF08C34U,
         -0.18F, 0.05F, 0.72F, 0.34F, 0.28F, 86U},
        {SustainedStatusKind::BuffOffense, LC::SubtleGlint, PK::Ember, 0xFFB068U, 0xDC4C28U, -0.18F,
         0.05F, 0.74F, 0.42F, 0.20F, 98U},
        {SustainedStatusKind::BuffDefense, LC::SubtleGlint, PK::AuraMote, 0xE8D28CU, 0xA48844U,
         -0.12F, 0.04F, 0.84F, 0.42F, 0.18F, 102U},
        {SustainedStatusKind::BuffSpeed, LC::SubtleGlint, PK::StarGlimmer, 0xA6FFD4U, 0x4CC89EU,
         -0.16F, 0.08F, 0.56F, 0.42F, 0.18F, 90U},
        {SustainedStatusKind::BuffMind, LC::SubtleGlint, PK::StarGlimmer, 0x9CE0FFU, 0x6280E8U,
         -0.16F, 0.04F, 0.78F, 0.42F, 0.20F, 100U},
        {SustainedStatusKind::DebuffStat, LC::NonLuminous, PK::AuraMote, 0x9A8C98U, 0x524658U,
         0.20F, 0.04F, 0.80F, 0.38F, 0.0F, 108U},
        {SustainedStatusKind::VulnFireDouse, LC::NonLuminous, PK::RainSplash, 0x8EC8F0U, 0x4A6E96U,
         0.22F, 0.04F, 0.60F, 0.40F, 0.0F, 104U},
        {SustainedStatusKind::VulnHolyGloom, LC::NonLuminous, PK::AuraMote, 0x9078B8U, 0x3E2E58U,
         0.16F, 0.04F, 0.86F, 0.40F, 0.0F, 104U},
        {SustainedStatusKind::Petrified, LC::NonLuminous, PK::DesertSand, 0xB8B4ACU, 0x5E5A54U,
         0.18F, 0.03F, 0.78F, 0.42F, 0.0F, 106U},
    }};
// NOLINTEND(readability-magic-numbers)

} // namespace

const AbilityVisualProfile& LookupAbilityVisualProfile(std::uint16_t ability_id) noexcept
{
    if (ability_id < kAbilityProfiles.size())
    {
        return kAbilityProfiles[ability_id];
    }
    return kAbilityProfiles[0];
}

const GeneVisualProfile& LookupGeneVisualProfile(std::uint8_t gene_id) noexcept
{
    if (gene_id < kGeneProfiles.size())
    {
        return kGeneProfiles[gene_id];
    }
    return kGeneProfiles[0];
}

const DragonFormVisualProfile& LookupDragonFormVisualProfile(std::uint8_t form_id) noexcept
{
    if (form_id < kDragonFormProfiles.size())
    {
        return kDragonFormProfiles[form_id];
    }
    return kDragonFormProfiles[0];
}

const SustainedStatusVisualProfile& LookupSustainedStatusProfile(SustainedStatusKind kind) noexcept
{
    const auto idx = static_cast<std::size_t>(kind);
    if (idx < kStatusProfiles.size())
    {
        return kStatusProfiles[idx];
    }
    return kStatusProfiles[0];
}

} // namespace runtime
