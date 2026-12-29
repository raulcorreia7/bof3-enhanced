#pragma once

#include "compat/psx/gpu/scene.h"

#include <cstdint>

namespace runtime
{

struct FeedbackEvent;

void DispatchSpellImpactRing(const FeedbackEvent& ev, int level) noexcept;

void DispatchVisualFeedbackEvent(const FeedbackEvent& ev, int combat_particles_level,
                                 int battle_modern_fx_level,
                                 int experimental_spell_aura_mode = 0) noexcept;

void EmitSustainedBattleAuras(const FieldEnvironment& field, int status_aura_level,
                              std::uint64_t tick, int experimental_spell_aura_mode = 0) noexcept;

} // namespace runtime
