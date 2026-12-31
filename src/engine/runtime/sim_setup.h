#pragma once

#include "sdk/runtime/sim_setup_iface.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace runtime
{

struct SimSetup
{
    static constexpr std::int32_t kLastPreviewRoom = 12;

    std::int32_t area = -1;
    BattlePreview battle_preview;
    std::int32_t preview_bmagic = -1;
    std::int32_t preview_aura = -1;
    std::int32_t preview_ability = -1;
    std::int32_t preview_area = -1;
    std::int32_t preview_encounter = -1;
    std::int32_t preview_room = -1;
    bool verify_preview = false;
    bool resolve_battle = false;
    std::int32_t area_x = -1;
    std::int32_t area_y = -1;
    std::int32_t area_facing = 0;
    std::int32_t scenario = -1;
    std::int32_t battle_group = -1;
    std::int32_t magic = -1;
    std::int32_t menu = -1;
    std::int32_t level = -1;
    std::int32_t zenny = -1;
    std::vector<std::uint8_t> party;
    std::string inventory;
    std::string counters;
    std::string video_mode;
    std::uint32_t rng_seed = 0;
    bool has_rng_seed = false;

    [[nodiscard]] bool Active() const noexcept;
};

bool LoadSimSetupTOML(const std::filesystem::path& path, SimSetup& out, std::string& error);

}
