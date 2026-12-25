#include "game/sim/sim_setup.h"

#include "game/sim/sim_save.h"

#include "base/math/math.h"
#include "runtime/game.h"
#include "runtime/sim_setup.h"
#include "runtime/sim_setup_iface.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace bof3
{
#ifdef NDEBUG

runtime::ISimSetup* SimSetupAdapter()
{
    return nullptr;
}

#else

namespace
{
constexpr std::uint32_t kMaxZenny = 9999999U;
constexpr std::int32_t kDefaultCoord = kSimDefaultCoord;

void ApplyInventory(const std::string& mode)
{
    if (mode == "empty")
    {
        SimClearInventory();
        return;
    }
    if (mode == "full")
    {
        SimFillInventory();
    }
}

void ApplySaveMutations(const runtime::SimSetup& setup)
{
    if (setup.video_mode == "pal")
    {
        SimSetVideoMode(1);
    }
    else if (setup.video_mode == "ntsc")
    {
        SimSetVideoMode(0);
    }
    if (setup.has_rng_seed)
    {
        std::srand(setup.rng_seed);
    }
    if (setup.level >= 0)
    {
        SimApplyCharacterLevels(setup.level);
    }
    if (!setup.party.empty())
    {
        SimApplyParty(setup.party.data(), setup.party.size());
    }
    if (!setup.inventory.empty())
    {
        ApplyInventory(setup.inventory);
    }
    if (setup.zenny >= 0)
    {
        const auto capped = static_cast<std::uint32_t>(
            core::Clamp<std::int32_t>(setup.zenny, 0, static_cast<std::int32_t>(kMaxZenny)));
        SimSetZenny(capped);
    }
    if (setup.counters == "max")
    {
        SimApplyMaxCounters();
    }
    if (setup.magic >= 0)
    {
        SimApplyMagic(setup.magic);
    }
}

void ApplyRequests(const runtime::SimSetup& setup)
{
    if (setup.scenario >= 0)
    {
        SimSetScenario(setup.scenario);
    }
    if (setup.area >= 0)
    {
        const std::int32_t x = setup.area_x >= 0 ? setup.area_x : kDefaultCoord;
        const std::int32_t y = setup.area_y >= 0 ? setup.area_y : kDefaultCoord;
        SimRequestArea(static_cast<std::uint16_t>(setup.area), x, y,
                       static_cast<std::uint8_t>(setup.area_facing));
    }
    if (setup.battle_group >= 0)
    {
        SimStartBattle(static_cast<std::uint32_t>(setup.battle_group));
    }
    if (setup.menu >= 0)
    {
        SimSetGameRequest(static_cast<std::uint8_t>(setup.menu));
    }
}

class SimSetupAdapterImpl final : public runtime::ISimSetup
{
public:
    bool Load(const std::filesystem::path& path, std::string& error) override
    {
        return runtime::LoadSimSetupTOML(path, m_setup, error);
    }

    [[nodiscard]] bool Active() const noexcept override { return m_setup.Active(); }

    bool Apply() override
    {
        ApplySaveMutations(m_setup);
        ApplyRequests(m_setup);
        return true;
    }

private:
    runtime::SimSetup m_setup;
};

}

runtime::ISimSetup* SimSetupAdapter()
{
    static SimSetupAdapterImpl s_setup;
    return &s_setup;
}

#endif

}
