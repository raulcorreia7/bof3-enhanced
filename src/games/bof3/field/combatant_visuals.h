#pragma once

#include "compat/psx/gpu/scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bof3
{

[[nodiscard]] inline uint16_t
ComputeBattlerFormAura(uint8_t slot, uint32_t action_flags, uint8_t dragon_form, uint8_t char_id,
                       uint8_t party_count, uint8_t char_id_rei, uint32_t dragon_form_flag,
                       uint32_t charging_or_berserk_flags, uint8_t& out_hint) noexcept
{
    constexpr unsigned kMaxDragonFormHint = 24U;
    constexpr uint8_t kWeretigerHint = 25U;
    if ((action_flags & dragon_form_flag) != 0U)
    {
        out_hint = static_cast<uint8_t>(std::min<unsigned>(dragon_form, kMaxDragonFormHint));
        return SceneAuraDragonForm;
    }
    if (slot < party_count && char_id == char_id_rei &&
        (action_flags & charging_or_berserk_flags) != 0U)
    {
        out_hint = kWeretigerHint;
        return SceneAuraWeretiger;
    }
    return 0U;
}

[[nodiscard]] inline uint16_t ComputeBattlerStatAura(const int8_t* stat_mults,
                                                     uint8_t& out_hint) noexcept
{
    constexpr uint8_t kStatMultiplierCount = 7U;
    uint16_t aura = 0U;
    int8_t best_buff = 0;
    uint8_t best_stat = 0U;
    for (uint8_t k = 0U; k < kStatMultiplierCount; ++k)
    {
        if (stat_mults[k] > best_buff)
        {
            best_buff = stat_mults[k];
            best_stat = k;
            aura |= SceneAuraStatBuff;
        }
        else if (stat_mults[k] < 0)
        {
            aura |= SceneAuraStatDebuff;
        }
    }
    if (out_hint == 0U && best_buff > 0)
    {
        out_hint = best_stat;
    }
    return aura;
}

[[nodiscard]] inline float ResolveNearestCombatantViewZ(const FieldEnvironment& environment,
                                                        int16_t sx, int16_t sy) noexcept
{
    float best_z = 0.0F;
    int best_dist = 1000000;
    for (uint8_t i = 0U; i < environment.combatant_count; ++i)
    {
        const BattleCombatantVisual& c = environment.combatants[i];
        if (c.view_z <= 0.0F || !std::isfinite(c.view_z))
        {
            continue;
        }
        const int dx = static_cast<int>(c.screen_x) - static_cast<int>(sx);
        const int dy = static_cast<int>(c.screen_y) - static_cast<int>(sy);
        const int dist = (dx * dx) + (dy * dy);
        if (dist < best_dist)
        {
            best_dist = dist;
            best_z = c.view_z;
        }
    }
    return best_z;
}

[[nodiscard]] inline float FallbackDepthViewZ(int16_t depth) noexcept
{
    return depth > 0 ? static_cast<float>(depth) * 4.0F : 0.0F;
}

[[nodiscard]] inline float ComputeViewZFromCameraRow(double m20, double m21, double m22, double t2,
                                                     double inv_one, double origin, double focal,
                                                     int32_t x_fixed, int32_t y_fixed,
                                                     int32_t z_fixed) noexcept
{
    if (focal <= 0.0)
    {
        return 0.0F;
    }
    constexpr double kXyScale = 1.0 / 512.0;
    constexpr double kZScale = -1.0 / 131072.0;
    const double vx = (static_cast<double>(x_fixed) * kXyScale) - origin;
    const double vy = (static_cast<double>(y_fixed) * kXyScale) - origin;
    const double vz = static_cast<double>(z_fixed) * kZScale;
    const double view_z = t2 + (((m20 * vx) + (m21 * vy) + (m22 * vz)) * inv_one);
    return (std::isfinite(view_z) && view_z > focal * 0.5) ? static_cast<float>(view_z) : 0.0F;
}

} // namespace bof3
