#include "game/sim_setup.h"

#include "game/sim_save.h"

#include "base/math.h"
#include "runtime/game.h"
#include "runtime/sim_setup.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace game
{
#ifdef NDEBUG

machine::ISimSetup* SimSetupAdapter()
{
    return nullptr;
}

#else

namespace
{
constexpr std::uint32_t kMaxZenny = 9999999U;
constexpr std::int32_t kDefaultCoord = kBof3SimDefaultCoord;

void ApplyInventory(const std::string& mode)
{
    if (mode == "empty")
    {
        Bof3SimClearInventory();
        return;
    }
    if (mode == "full")
    {
        Bof3SimFillInventory();
    }
}

void ApplySaveMutations(const sim::SimSetup& setup)
{
    if (setup.video_mode == "pal")
    {
        Bof3SimSetVideoMode(1);
    }
    else if (setup.video_mode == "ntsc")
    {
        Bof3SimSetVideoMode(0);
    }
    if (setup.has_rng_seed)
    {
        std::srand(setup.rng_seed);
    }
    if (setup.level >= 0)
    {
        Bof3SimApplyCharacterLevels(setup.level);
    }
    if (!setup.party.empty())
    {
        Bof3SimApplyParty(setup.party.data(), setup.party.size());
    }
    if (!setup.inventory.empty())
    {
        ApplyInventory(setup.inventory);
    }
    if (setup.zenny >= 0)
    {
        const auto capped = static_cast<std::uint32_t>(
            core::Clamp<std::int32_t>(setup.zenny, 0, static_cast<std::int32_t>(kMaxZenny)));
        Bof3SimSetZenny(capped);
    }
    if (setup.counters == "max")
    {
        Bof3SimApplyMaxCounters();
    }
    if (setup.magic >= 0)
    {
        Bof3SimApplyMagic(setup.magic);
    }
}

void ApplyRequests(const sim::SimSetup& setup)
{
    if (setup.scenario >= 0)
    {
        Bof3SimSetScenario(setup.scenario);
    }
    if (setup.area >= 0)
    {
        const std::int32_t x = setup.area_x >= 0 ? setup.area_x : kDefaultCoord;
        const std::int32_t y = setup.area_y >= 0 ? setup.area_y : kDefaultCoord;
        Bof3SimRequestArea(static_cast<std::uint16_t>(setup.area), x, y,
                           static_cast<std::uint8_t>(setup.area_facing));
    }
    if (setup.battle_group >= 0)
    {
        Bof3SimStartBattle(static_cast<std::uint32_t>(setup.battle_group));
    }
    if (setup.menu >= 0)
    {
        Bof3SimSetGameRequest(static_cast<std::uint8_t>(setup.menu));
    }
}

class CSimSetupAdapter final : public machine::ISimSetup
{
public:
    bool Load(const std::filesystem::path& path, std::string& error) override
    {
        return sim::LoadSimSetupToml(path, m_setup, error);
    }

    [[nodiscard]] bool Active() const noexcept override { return m_setup.Active(); }

    bool Apply() override
    {
        ApplySaveMutations(m_setup);
        ApplyRequests(m_setup);
        return true;
    }

private:
    sim::SimSetup m_setup;
};

}

machine::ISimSetup* SimSetupAdapter()
{
    static CSimSetupAdapter s_setup;
    return &s_setup;
}

#endif

}
