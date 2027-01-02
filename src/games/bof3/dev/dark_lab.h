#pragma once

#include "games/bof3/dev/sanctuary_terrain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace bof3::detail
{
// The first bank is diffuse metal. Only the glass and return pad banks have
// emissive UVs in the Sanctuary light mask.
enum LabCell : unsigned
{
    Reactor = kTrimTop,
    Plate = Reactor + kReactorSide * kReactorSide,
    Grate,
    Rim,
    Ribs,
    Shadow,
    Stud,
    Seam,
    Reflection,
    Lamp = kLampCell,
    Vessel,
    Spine,
    Display,
    LampCap,
    VesselCap,
    SpineCap,
    Socket,
    CyanLine,
    VioletLine,
    Book,
    TerminalPlate,
    Seal = kReturnSeal,
    Sign = Seal + kSealCells,
    Crest = Sign + kSignCount
};

constexpr unsigned kReflectionCells = 2;
static_assert(Reflection + kReflectionCells * kPoolColors <= Lamp);
static_assert(Crest < kTrimTop + kTrimHeight);

constexpr unsigned kGlassStart = 10;
constexpr unsigned kGlassShades = 4;
constexpr unsigned kInk = 1;
constexpr unsigned kSteel = 4;
constexpr unsigned kBrass = 8;
constexpr unsigned kMirror = 26;

constexpr unsigned Glow(Glass glass, unsigned shade)
{
    return kGlassStart + static_cast<unsigned>(glass) * kGlassShades + shade;
}

[[nodiscard]] constexpr std::uint16_t Enamel(unsigned r, unsigned g, unsigned b) noexcept
{
    return static_cast<std::uint16_t>(r | (g << 5U) | (b << 10U));
}

constexpr auto MakeEnamels()
{
    std::array<std::uint16_t, kPaletteSize> palette{
        Enamel(0, 0, 0),    Enamel(1, 1, 3),    Enamel(2, 3, 5),  Enamel(4, 5, 8),
        Enamel(8, 10, 14),  Enamel(15, 18, 22), Enamel(7, 4, 4),  Enamel(13, 8, 6),
        Enamel(21, 14, 8),  Enamel(29, 22, 12), Enamel(14, 4, 1), Enamel(29, 10, 1),
        Enamel(31, 20, 3),  Enamel(31, 30, 17), Enamel(7, 3, 15), Enamel(14, 6, 26),
        Enamel(23, 13, 31), Enamel(30, 26, 31), Enamel(1, 8, 14), Enamel(1, 17, 25),
        Enamel(4, 29, 31),  Enamel(24, 31, 31), Enamel(1, 9, 10), Enamel(3, 18, 16),
        Enamel(10, 31, 23), Enamel(27, 31, 25), Enamel(1, 2, 4),  Enamel(2, 3, 6),
        Enamel(3, 4, 7),    Enamel(4, 5, 8),    Enamel(6, 8, 12), Enamel(9, 12, 16)};

    // A separate low-intensity ramp preserves shadow detail in the reflected glass.
    for (unsigned color = 0; color < kPoolColors; ++color)
    {
        const auto glass = static_cast<Glass>(color);
        const auto light = palette[Glow(glass, 2)];
        const auto slate = palette[kMirror + 1];
        for (unsigned i = 0; i < kPoolShades; ++i)
        {
            const auto channel = [=](unsigned shift)
            {
                constexpr unsigned kChannel = 31;
                const auto base = (slate >> shift) & kChannel;
                const auto peak = (light >> shift) & kChannel;
                return (base * (2 * kPoolShades - i) + peak * i) / (2 * kPoolShades);
            };
            palette[kBaseColors + color * kPoolShades + i] =
                Enamel(channel(0), channel(5), channel(10));
        }
    }
    return palette;
}

// Each half-face is mirrored at the centre seam. A-D are four shades
// of backlit glass, from the dark rim to the specular highlight.
using Face = std::array<std::string_view, kCellPixels>;
constexpr Face kLamp{"14555555", "13788888", "14222222", "13111111", "171AABBB", "181ABCCC",
                     "181BCDCD", "171BCCDD", "171BCCDD", "181BCDCD", "181ABCCC", "171AABBB",
                     "13111111", "14222222", "13788888", "11111111"};
constexpr Face kCrest{"12223333", "18888888", "17111111", "171DC111", "171CDC11", "1711CDC1",
                      "17111CDC", "171111CD", "171111BD", "17119BD1", "17111911", "17119191",
                      "17181111", "17111111", "18888888", "11111111"};
constexpr Face kVessel{"15555444", "13888877", "121AABBB", "1ABCCCCC", "15DCAABA", "14DBA1AC",
                       "14DB1ACD", "14DB1BCD", "14CBA1CB", "14CBBA1B", "14BBAAAA", "15CAABAA",
                       "1ABCCCCC", "12144433", "13877999", "11222222"};
constexpr Face kSpine{"15554444", "13422222", "161BCCCD", "17112222", "131ABCAD", "141ABCAD",
                      "141ABCCD", "141ABCCD", "141ABCCD", "141ABCCD", "141ABCAD", "131ABCAD",
                      "17112222", "161BCCCD", "13422222", "11222222"};
constexpr Face kDisplay{"15555555", "14222222", "131ABBBB", "131AAAAA", "131ABAAC", "131ABCAC",
                        "131ACCCC", "131ACAAA", "131AAAAA", "131ABBBC", "14111111", "15544444",
                        "12222222", "13487991", "13433333", "11111111"};
constexpr Face kCap{"12344444", "25321111", "34118877", "42187222", "41871ABC", "4182ACDD",
                    "4172BDCC", "4172CDCB", "4172CDCB", "4172BDCC", "4182ACDD", "41871ABC",
                    "42187222", "34118877", "25321111", "12344444"};
constexpr Face kSocket{"12223444", "24544111", "25211887", "24187111", "34171BBC", "4181BCAA",
                       "4181CAAC", "4171CACD", "4171CACD", "4181CAAC", "4181BCAA", "34171BBC",
                       "24187111", "25211887", "24544111", "12223444"};
constexpr Face kRibs{"15554444", "14433222", "17777777", "12111111", "13145211", "14134214",
                     "13134213", "13134213", "13134213", "13134213", "14134214", "13145211",
                     "12111111", "17777777", "14433222", "11111111"};
constexpr Face kBook{"11223333", "12788887", "17899998", "17989899", "17999999", "17987777",
                     "17999999", "17988889", "17999999", "17987888", "17999999", "17998989",
                     "17999999", "17888887", "16666666", "11111111"};

constexpr unsigned FaceInk(const Face& face, Glass glass, unsigned x, unsigned y)
{
    const char c = face[y][std::min(x, kCellPixels - 1 - x)];
    return c < 'A' ? static_cast<unsigned>(c - '0') : Glow(glass, static_cast<unsigned>(c - 'A'));
}

constexpr unsigned PlateInk(unsigned x, unsigned y)
{
    const unsigned u = std::min(x, kCellPixels - 1 - x);
    const unsigned v = std::min(y, kCellPixels - 1 - y);
    if (!u || !v)
    {
        return x == 0 || y == 0 ? kInk : kMirror + 1;
    }
    if (u + v == 2)
    {
        return kSteel;
    }
    const unsigned glint = (x + 2 * y) % kCellPixels;
    return kMirror + 1 + (glint < 8) + (glint < 2);
}

constexpr unsigned ConduitInk(Glass glass, unsigned x, unsigned y)
{
    constexpr std::array profile{3U, 2U, 1U, 5U, 3U, 1U, 0U, 0U};
    const unsigned edge = std::min(x, kCellPixels - 1 - x);
    if (edge < profile.size() - 2)
    {
        return edge < 2 && y == 1 ? kBrass : profile[edge];
    }
    return Glow(glass, edge == 6 ? 0 : (y == 0 ? 1 : 2));
}

// Concentric rings use doubled texel centres so the arcs meet exactly
// across map cells. A separate inner dial also marks every return door.
inline unsigned DialInk(int x, int y, int side, Glass glass)
{
    const int dx = std::abs(2 * x + 1 - side);
    const int dy = std::abs(2 * y + 1 - side);
    const int radius = static_cast<int>(std::sqrt(dx * dx + dy * dy));
    const int axis = std::min(dx, dy);
    const int diagonal = std::abs(dx - dy);
    constexpr int kInnerRim = kSealSide * kCellPixels - 2;
    if (side == kReactorSide * kCellPixels && radius < kInnerRim)
    {
        // The engraved centre is diffuse so boots can cast across the dial.
        constexpr int kHalo = 39;
        constexpr int kOrbit = 32;
        constexpr int kBezelInner = 21;
        constexpr int kBezelOuter = 25;
        constexpr int kCut = 17;
        constexpr int kGlint = 8;
        constexpr int kSpoke = 4;
        const int facet = std::max(dx, dy) + 2 * axis;
        if (radius > kHalo || (facet >= kBezelInner && facet <= kBezelOuter))
        {
            return axis < kSpoke || diagonal < kSpoke ? kBrass : Glow(glass, 1);
        }
        if (radius == kOrbit || (axis < kSpoke - 1 && radius > kBezelOuter))
        {
            return kBrass;
        }
        if (facet < kCut)
        {
            return Glow(glass, facet < kGlint ? 2 : 1);
        }
        return kMirror + 2 + (radius < kOrbit) + (diagonal < kSpoke);
    }
    if (radius <= kInnerRim)
    {
        if (radius >= kInnerRim - 2 || radius == 32)
        {
            return kBrass;
        }
        if (radius >= 36)
        {
            return axis < 4 || diagonal < 5 ? kSteel : Glow(glass, radius < 41 ? 2 : 0);
        }
        const int facet = std::max(dx, dy) + 2 * axis;
        if (facet < 30)
        {
            return Glow(glass, facet < 12 ? 3 : facet < 24 ? 1 : 2);
        }
        return axis < 3 ? Glow(glass, 2) : kInk + (radius > 26);
    }
    constexpr int kOuterRim = kReactorSide * kCellPixels - 6;
    if (radius > kOuterRim)
    {
        return PlateInk(static_cast<unsigned>(x) % kCellPixels,
                        static_cast<unsigned>(y) % kCellPixels);
    }
    const auto band = dx > dy ? Glass::Ice : Glass::Iris;
    if (axis < 5 || diagonal < 6)
    {
        return radius < 64 || radius > 90 ? kBrass : Glow(band, axis < 3 || diagonal < 3 ? 2 : 0);
    }
    if (radius >= 99 || radius < 54)
    {
        return radius == 100 || radius == 53 ? kBrass : kSteel - 1;
    }
    if (radius >= 84)
    {
        return radius < 88 || (radius > 92 && axis % 8 < 2) ? Glow(band, 2) : kInk;
    }
    if (radius >= 75)
    {
        return radius < 79 ? kMirror + 4 : kSteel;
    }
    return radius < 58 || radius == 69 ? Glow(band, 1) : kMirror + 1;
}

// A recessed waveform monitor with brass switches and a cyan trace.
constexpr Face kMonitor{"15555444", "18111111", "131ABAAA", "141AAABA", "141AAABA", "131ABABC",
                        "131ABBAC", "131ABAAA", "131AAAAA", "14111111", "15444444", "12222222",
                        "13917199", "13417144", "11223333", "11111111"};

// The centre terminal has a monitor instead of a text panel.
using Stencil = std::array<std::string_view, 5>;
constexpr std::array<Stencil, kSignCount - 1> kStencils{{
    {"###  #  ### ###", "#   # #  #  #  ", "# # ###  #  ###", "# # # #  #  #  ", "### # #  #  ###"},
    {"##  ### ### ###", "# # # # #   #  ", "##  # # ### ###", "# # # #   #   #", "##  ### ### ###"},
    {"### ### ### # #", " #   #  #   ###", " #   #  ### ###", " #   #  #   # #", "###  #  ### # #"},
    {"### ### ##  ###", "#   #   # # #  ", "# # ### # # ###", "# # #   # # #  ", "### ### # # ###"},
    {"  # # ### # #  ", "  # # #   # #  ", "  # # ###  #   ", "  # # #   # #  ", "   #  #   # #  "},
}};

constexpr unsigned SignInk(unsigned sign, unsigned x, unsigned y)
{
    constexpr unsigned kTextTop = 5;
    if (sign == 0)
    {
        return FaceInk(kMonitor, Glass::Ice, x, y);
    }
    const auto& text = kStencils[sign - 1];
    if (y >= kTextTop && y < kTextTop + text.size())
    {
        const auto row = text[y - kTextTop];
        return x < row.size() && row[x] == '#' ? Glow(Glass::Ice, 3) : kInk;
    }
    return y == 2 || y == 12 ? Glow(Glass::Ice, 1) : y == 14 && x % 4 == 1 ? kBrass : kInk;
}

// A fixture leaves a broad pool along its base and a narrow, broken
// specular streak on the polished panel between its two visible faces.
constexpr unsigned PoolInk(unsigned index, unsigned x, unsigned y)
{
    const bool streak = index % kReflectionCells;
    constexpr unsigned kHalf = kCellPixels / 2;
    const unsigned distance = streak ? (x + y) / 2 : x;
    const auto cross =
        static_cast<unsigned>(std::abs(static_cast<int>(streak ? x : kHalf) - static_cast<int>(y)));
    const unsigned width = kHalf - std::min(cross, kHalf);
    const unsigned glint = streak && cross <= 1 && distance % 4 != 0 ? kHalf : 0;
    const unsigned intensity = streak ? width + glint : width + kHalf / 2;
    const unsigned level =
        intensity * (kCellPixels - distance) * (kPoolShades - 1) / (kCellPixels * kCellPixels);
    return x == 0 || y == 0 ? kInk : kBaseColors + (index / kReflectionCells) * kPoolShades + level;
}

// The four UV banks match the four glass ramps in the field palette.
inline unsigned LabInk(unsigned cell, unsigned x, unsigned y, Glass glass)
{
    if (cell >= Reactor && cell < Plate)
    {
        const auto index = cell - Reactor;
        return DialInk(static_cast<int>((index % kReactorSide) * kCellPixels + x),
                       static_cast<int>((index / kReactorSide) * kCellPixels + y),
                       kReactorSide * kCellPixels, glass);
    }
    if (cell >= Seal && cell < Seal + kSealCells)
    {
        const auto index = cell - Seal;
        return DialInk(static_cast<int>((index % kSealSide) * kCellPixels + x),
                       static_cast<int>((index / kSealSide) * kCellPixels + y),
                       kSealSide * kCellPixels, glass);
    }
    if (cell >= Sign && cell < Sign + kSignCount)
    {
        return SignInk(cell - Sign, x, y);
    }
    if (cell >= Reflection && cell < Reflection + kPoolColors * kReflectionCells)
    {
        return PoolInk(cell - Reflection, x, y);
    }
    switch (cell)
    {
    case Crest:
        return FaceInk(kCrest, Glass::Honey, x, y);
    case Lamp:
        return FaceInk(kLamp, Glass::Honey, x, y);
    case Vessel:
        return FaceInk(kVessel, Glass::Iris, x, y);
    case Spine:
        return FaceInk(kSpine, Glass::Ice, x, y);
    case Display:
        return FaceInk(kDisplay, Glass::Ice, x, y);
    case LampCap:
        return FaceInk(kCap, Glass::Honey, x, y);
    case VesselCap:
        return FaceInk(kCap, Glass::Iris, x, y);
    case SpineCap:
        return FaceInk(kCap, Glass::Ice, x, y);
    case Socket:
        return FaceInk(kSocket, glass, x, y);
    case CyanLine:
        return ConduitInk(Glass::Ice, x, y);
    case VioletLine:
        return ConduitInk(Glass::Iris, x, y);
    case Book:
        return FaceInk(kBook, glass, x, y);
    case Ribs:
        return FaceInk(kRibs, glass, x, y);
    case Grate:
        return x % 4 == 0 ? kMirror + 3 : y % 4 == 0 ? kMirror + 2 : kInk;
    case Seam:
        return x == 0 || y == 0 ? kBrass : x == 2 || y == 2 ? kSteel : PlateInk(x, y);
    case TerminalPlate:
        if ((x == 2 || x == 13) && (y == 2 || y == 13))
        {
            return kBrass;
        }
        return y == 13 && x >= 6 && x <= 9 ? Glow(Glass::Ice, 1) : PlateInk(x, y);
    case Rim:
        return x < 2 || x > 13 ? kSteel : (x + y) % 8 < 4 ? kInk : kBrass;
    case Shadow:
        return kInk;
    case Stud:
        return x + y == 14 && x > 5 && x < 9 ? kSteel : kInk;
    default:
        return PlateInk(x, y);
    }
}
} // namespace bof3::detail
