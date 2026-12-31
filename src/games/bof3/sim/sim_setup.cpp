#include "games/bof3/sim/sim_setup.h"

#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/runtime/sim_setup.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/dev/dev_room_layout.h"
#include "games/bof3/feedback/feedback_queue.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/sim/sim_save.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/sim_setup_iface.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>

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
static_assert(runtime::SimSetup::kLastPreviewRoom == detail::kBuiltInContentRoomCount);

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
    const bof3::ScopedFeedbackSuppress suppress_feedback;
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
            core::math::Clamp<std::int32_t>(setup.zenny, 0, static_cast<std::int32_t>(kMaxZenny)));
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
        m_stage_area = m_observe_area = -1;
        m_preview_suppress.Release();
        if (!runtime::LoadSimSetupTOML(path, m_setup, error))
        {
            return false;
        }
        if (m_setup.preview_aura >= static_cast<int>(runtime::kPreviewAuras.size()))
        {
            error = "preview_aura is outside the aura catalog";
            return false;
        }
        if (m_setup.preview_aura >= 0 && m_setup.preview_encounter < 0)
        {
            // SimPreviewAura runs in Dauna Mine Encounter 1 (Gary & Mogu).
            m_setup.preview_encounter = 1;
        }
        if (m_setup.preview_ability > 0 && !SimPreviewAbilityValid(m_setup.preview_ability))
        {
            error = "Use a named action available in Dauna Mine or specify preview_caster and "
                    "preview_encounter";
            return false;
        }
        if (m_setup.preview_bmagic > 0 && !SimBattleEffectSelection(m_setup.preview_bmagic))
        {
            error = "preview_bmagic requires a standalone overlay";
            return false;
        }
        if (m_setup.preview_area >= static_cast<std::int32_t>(kFieldAreas))
        {
            error = "preview_area is outside the field catalog";
            return false;
        }
        return true;
    }

    [[nodiscard]] bool Active() const noexcept override { return m_setup.Active(); }

    bool Apply() override
    {
        const auto& preview = m_setup.battle_preview;
        if (preview.ability >= 0 || preview.bmagic > 0)
        {
            std::string error;
            if (m_battle.Queue(preview, error))
            {
                return true;
            }
            core::Log::Error("sim", "{}", error);
            return false;
        }

        if (m_setup.preview_area < 0 && m_setup.preview_encounter < 0 && m_setup.preview_room < 0)
        {
            ApplySaveMutations(m_setup);
            ApplyRequests(m_setup);
            return true;
        }

        const int encounter = m_setup.preview_encounter;
        int area = m_setup.preview_room > 0 ? detail::kAreaID : m_setup.preview_area;
        if (encounter > 0)
        {
            runtime::DevRoomEncounter fight{};
            if (!DevRoomServices().scripted(encounter, fight))
            {
                return false;
            }
            area = fight.area;
        }

        if (m_setup.verify_preview)
        {
            return Report(area, true);
        }
        m_stage_area = area;
        return true;
    }

    void Resume()
    {
        if (m_stage_area < 0)
        {
            return;
        }
        const int area = std::exchange(m_stage_area, -1);
        const int encounter = m_setup.preview_encounter;
        m_preview_suppress.Engage();
        const bool ok = SimStartStage(area, encounter) != 0;
        m_observe_area = ok ? area : -1;
        if (!ok)
        {
            m_preview_suppress.Release();
        }
        core::Log::Info("sim", "Preview area={} encounter={} queued={}", area, encounter, ok);
    }

    void Observe()
    {
        m_battle.Observe();
        if (m_setup.resolve_battle && m_setup.preview_encounter > 0)
        {
            SimResolveBattleStep(m_setup.preview_encounter);
        }
        if (m_saved_selection >= 0)
        {
            SimRestorePreviewSelection(&m_saved_selection);
        }
        if (m_setup.preview_aura >= 0)
        {
            const auto& aura =
                runtime::kPreviewAuras[static_cast<std::size_t>(m_setup.preview_aura)];
            if (SimPreviewAura(aura.status, aura.flags, aura.hint))
            {
                core::Log::Info("sim", "Preview aura={} in Dauna Mine", aura.label);
                m_setup.preview_aura = -1;
            }
        }
        if ((m_setup.preview_ability > 0 || m_setup.preview_bmagic > 0) &&
            SimPreviewAbility(m_setup.preview_ability, m_setup.preview_bmagic, &m_saved_selection))
        {
            core::Log::Info("sim", "Preview {}={} in Dauna Mine",
                            m_setup.preview_bmagic > 0 ? "bmagic" : "ability",
                            std::max(m_setup.preview_ability, m_setup.preview_bmagic));
            m_setup.preview_bmagic = -1;
            m_setup.preview_ability = -1;
        }
        if (m_observe_area < 0)
        {
            return;
        }
        // The authorized field transition owns the Plaza. Only a live Plaza can
        // open a doorway. Restoring a snapshot never arms this path.
        if (m_setup.preview_room > 0)
        {
            static const auto rooms = DevRoomServices();
            const auto phase = rooms.phase();
            if (phase == runtime::DevRoomPhase::GrandHall)
            {
                if (!rooms.enter_room(m_setup.preview_room))
                {
                    core::Log::Warn("sim", "Unable to enter room {}", m_setup.preview_room);
                    m_observe_area = -1;
                    m_preview_suppress.Release();
                }
                return;
            }
            if (phase != runtime::DevRoomPhase::SubRoom ||
                rooms.active_room_id() != m_setup.preview_room)
            {
                return;
            }
        }
        if (Report(m_observe_area, false))
        {
            if (m_setup.preview_room > 0)
            {
                core::Log::Info("sim", "Loaded room id={}", m_setup.preview_room);
            }
            m_observe_area = -1;
            m_preview_suppress.Release();
        }
    }

private:
    // The survey checks the actual lineup and active enemy records after
    // loading. A later restore must independently confirm the same state.
    bool Report(int area, bool restored)
    {
        const int encounter = m_setup.preview_encounter;
        SimStage state{};
        const bool valid = SimReadStage(area, encounter, &state) != 0 && state.area == area;
        if (restored || valid)
        {
            std::string ids;
            for (int i = 0; i < state.enemies; ++i)
            {
                if (i > 0)
                {
                    ids += ',';
                }
                ids += std::to_string(state.enemy_types[i]);
            }
            core::Log::Info("sim",
                            "{} stage area={} encounter={} chapter={} party={},{},{} level={} "
                            "genes={} enemies={}/{} mode={} valid={} ids={}",
                            restored ? "Checked" : "Loaded", state.area, encounter, state.chapter,
                            state.party[0], state.party[1], state.party[2], state.level,
                            state.genes, state.enemies, state.expected_enemies, state.mode, valid,
                            ids);
        }
        return valid;
    }

    SimBattle m_battle;
    runtime::SimSetup m_setup;
    bof3::ScopedFeedbackSuppress m_preview_suppress{false};
    int m_observe_area = -1;
    int m_saved_selection = -1;
    int m_stage_area = -1;
};

SimSetupAdapterImpl& StageAdapter()
{
    static SimSetupAdapterImpl s_setup;
    return s_setup;
}
}

void ObserveSimPreview()
{
    StageAdapter().Observe();
}

void PrepareSimPreview()
{
    StageAdapter().Resume();
}

runtime::ISimSetup* SimSetupAdapter()
{
    return &StageAdapter();
}

#endif

}
