#pragma once

#include "compat/psx/gpu/video.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace bof3
{

// The palette entries that hold a sprite's painted ground shadow. The artists drew it into the
// sheet, so a renderer that casts its own shadow has to leave these entries out.
struct PaintedShadow
{
    static constexpr std::int16_t kAnyRow = std::numeric_limits<std::int16_t>::min();

    psx::HiddenSlots slots{};
    // Only cells whose top edge is this far below the actor's origin, or lower. Some sheets share
    // the shadow entry with an outline, and there the ground cells are the only ones to touch.
    std::int16_t min_y = kAnyRow;

    bool operator==(const PaintedShadow&) const = default;
};

// Nearly every sheet, the party's included, keeps the shadow in the last entry of a 32-color row.
inline constexpr PaintedShadow kDefaultPaintedShadow{.slots = {31, 31}};

struct PaintedShadowRule
{
    std::uint16_t sprite = 0; // AreaActorDef::id
    PaintedShadow shadow{};
};

// The sheets that differ, sorted by sprite. No slots means that the entry is part of the body and
// the sheet has no separate shadow to remove.
inline constexpr auto kPaintedShadowRules = std::to_array<PaintedShadowRule>({
    {0x003, {}},                                    // pot
    {0x01F, {.slots = {17, 17}, .min_y = -11}},     // scarecrow
    {0x04B, {}},                                    // treasure chest
    {0x088, {.slots = {15, 15}, .min_y = -4}},      // ghosts
    {0x0BF, {.slots = {15, 15}, .min_y = -4}},      //
    {0x0C0, {.slots = {15, 15}, .min_y = -4}},      //
    {0x0C1, {.slots = {15, 15}, .min_y = -4}},      //
    {0x0C2, {.slots = {15, 15}, .min_y = -4}},      //
    {0x0F8, {.slots = {31, 31, 63, 63}}},           // scene pieces with packed palettes
    {0x115, {.slots = {31, 31, 95, 95}}},           //
    {0x12F, {}},                                    // small item
    {0x154, {.slots = {63, 63}}},                   // scene piece with packed palettes
    {0x159, {.slots = {95, 95}}},                   // dinner scene
    {0x15E, {}},                                    // beetle
    {0x163, {.slots = {95, 95}}},                   // dinner scene
    {0x185, {}},                                    // horned sea boss
    {0x189, {}},                                    // feast boss
    {0x18B, {.slots = {95, 95}}},                   // dinner scene
    {0x1AA, {}},                                    // teal dragon
    {0x231, {}},                                    // orbs
    {0x232, {}},                                    //
    {0x2C0, {}},                                    // pale disc
    {0x2CE, {}},                                    // orb
    {0x2D6, {.slots = {37, 39}}},                   // Ryu, with a soft edge
    {0x2DB, {}},                                    // sword
    {0x309, {.slots = {33, 35, 37, 39}}},           // Nina, with a soft edge
    {0x30C, {}},                                    // Myria, body and wings
    {0x30D, {}},                                    // Myria, coils
    {0x30F, {.slots = {29, 31}}},                   // Rei, with a soft edge
    {0x311, {.slots = {44, 46}, .min_y = -26}},     // Momo, with a soft edge
});
static_assert(std::ranges::is_sorted(kPaintedShadowRules, {}, &PaintedShadowRule::sprite));

[[nodiscard]] constexpr PaintedShadow PaintedShadowFor(std::uint16_t sprite) noexcept
{
    const auto it =
        std::ranges::lower_bound(kPaintedShadowRules, sprite, {}, &PaintedShadowRule::sprite);
    return it != kPaintedShadowRules.end() && it->sprite == sprite ? it->shadow
                                                                  : kDefaultPaintedShadow;
}

} // namespace bof3
