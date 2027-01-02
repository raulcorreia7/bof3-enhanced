#pragma once

#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/images.h"

#include <span>
#include <utility>
#include <vector>

namespace bof3
{

[[nodiscard]] const runtime::Game& GameDescriptor();
[[nodiscard]] runtime::Gameplay GameplayServices() noexcept;
[[nodiscard]] runtime::DevRoom DevRoomServices();
void DevRoomTick();
void LoadMasterLessons(psx::IDiscSource& disc);

inline void AppendResidentState(runtime::Game& game, std::span<const runtime::StateRegion> regions)
{
    static std::vector<runtime::StateRegion> s_regions;
    std::vector<runtime::StateRegion> joined(game.resident_state.begin(),
                                             game.resident_state.end());
    joined.insert(joined.end(), regions.begin(), regions.end());
    s_regions = std::move(joined);
    game.resident_state = s_regions;
}

}
