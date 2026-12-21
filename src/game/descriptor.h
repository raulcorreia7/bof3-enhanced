#pragma once

#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/images.h"

#include <span>
#include <utility>
#include <vector>

namespace game
{

[[nodiscard]] const machine::Game& GameDescriptor();
[[nodiscard]] machine::Gameplay GameplayServices() noexcept;
[[nodiscard]] machine::DevRoom DevRoomServices();
void Bof3DevRoomTick();
void LoadMasterLessons(psx::IDiscSource& disc);

inline void AppendResidentState(machine::Game& game, std::span<const machine::StateRegion> regions)
{
    static std::vector<machine::StateRegion> s_regions;
    std::vector<machine::StateRegion> joined(game.resident_state.begin(),
                                             game.resident_state.end());
    joined.insert(joined.end(), regions.begin(), regions.end());
    s_regions = std::move(joined);
    game.resident_state = s_regions;
}

}
