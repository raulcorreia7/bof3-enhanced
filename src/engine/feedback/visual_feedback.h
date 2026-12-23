#pragma once

#include "console/gpu/scene.h"

#include "api/runtime/feedback.h"

#include <cstdint>

namespace runtime
{

void DispatchVisualFeedbackEvent(const FeedbackEvent& ev, int combat_particles_level,
                                 int battle_modern_fx_level,
                                 int experimental_spell_aura_mode = 0) noexcept;

void EmitSustainedBattleAuras(const FieldEnvironment& field, int status_aura_level,
                              std::uint64_t tick, int experimental_spell_aura_mode = 0) noexcept;

} // namespace runtime
