#include "game/hooks.h"
#include "game/mods/data_tables.h"
#include "game/text/text_inventory.h"
#include "game/text/text_service.h"

#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/scaling/formulas.h"
#include "psx/bus/arena.h"
#include "psx/gpu/precision.h"
#include "psx/gpu/video.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

extern "C"
{
#include "game/field/field_camera.h"
#include "game/field/world_state.h"
#include "game/functions.h"
#include "game/game.h"
#include "game/port.h"
#include "game/state.h"

#include "area/area.h"
#include "area/map.h"
#include "battle/functions.h"
#include "battle/records.h"
#include "engine/area/map/map.h"
#include "engine/slus/slus.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "precision.h"
#include "psx/gpu/scene.h"
#include "qol/auto_battle.h"
#include "slus/data.h"
#include "slus/exports.h"
#include "sys/actor.h"
#include "sys/cd.h"
#include "sys/math.h"
#include "sys/sched.h"

#include <common/util.h>
#include <engine/emi/loader/emi.h>
#include <engine/party/item/item.h>
#include <engine/sys/boot/boot.h>
#include <engine/ui/menu/menu.h>
#include <engine/ui/text/text.h>
#include <game/ability.h>
#include <game/character.h>
#include <game/encoding.h>
#include <game/item.h>
#include <game/records.h>
#include <hooks/runtime.h>
#include <libgpu.h>
#include <libgte.h>
#include <libsnd.h>
#include <match/bss_aliases.h>
#include <menu/panel.h>
#include <platform/config.h>
#include <platform/mem.h>
#include <platform/native/mem.h>
#include <platform/native/types.h>
#include <scenario/flags.h>
#include <scenario/state.h>

    constexpr unsigned kNibbleBits = 4U;
    constexpr std::size_t kSetupConditionBytes = 3U;

    // A record may contain 0xff operands. Only an opcode at a record boundary
    // can terminate a stream. Carry any partial record into the next region.
    int SetupPartEndsStream(const u8* bytes, size_t size, size_t* offset)
    {
        while (*offset < size)
        {
            const u8 op = bytes[*offset];
            if (op == AREA_SETUP_CONTROL_STREAM_END)
            {
                return 1;
            }
            if (op < AREA_SETUP_CONTROL_IF)
            {
                *offset += s_ScriptOpcodeLengths[op >> kNibbleBits];
            }
            else if (op == AREA_SETUP_CONTROL_IF || op == AREA_SETUP_CONTROL_IF_NOT)
            {
                *offset += kSetupConditionBytes;
            }
            else if (op == AREA_SETUP_CONTROL_IF_CHAIN || op == AREA_SETUP_CONTROL_CHAIN_ELSE_IF ||
                     op == AREA_SETUP_CONTROL_SET_SCENARIO_ID_BYTE)
            {
                *offset += 2;
            }
            else
            {
                ++*offset;
            }
        }
        *offset -= size;
        return 0;
    }

    u16 ObservedArea(void)
    {
        return g_GameArea.area_id;
    }

    static void ReadWorldEnemies(WorldState& world)
    {
        if (g_Battle.enemy_count > kWorldEnemyCapacity)
        {
            return;
        }
        world.is_random = BATTLE_IS_RANDOM();
        for (unsigned slot = 0; slot < g_Battle.enemy_count; ++slot)
        {
            const EnemyBattler* enemy = &g_BattleEnemyBattlers[slot];
            if (!enemy->header.flags || enemy->stats.max_hp == 0)
            {
                continue;
            }
            world.enemies[world.enemy_count++] = (WorldEnemy){
                .slot = enemy->slot,
                .type = enemy->enemy_id.byte.type,
                .hp = enemy->hp,
                .max_hp = enemy->stats.max_hp,
                .status = enemy->status,
            };
        }
    }

    static void ReadWorldParty(WorldState& world, int has_battle, int live_battlers)
    {
        const unsigned party_count = live_battlers ? g_Battle.party_count : g_Game.party_size;
        const u8* ids = g_SaveData.party.order[has_battle ? PARTY_ORDER_BATTLE : PARTY_ORDER_FIELD];
        for (unsigned slot = 0; slot < party_count && slot < kWorldPartyCapacity; ++slot)
        {
            const u8 id = live_battlers ? g_Game.members[slot].chr.character_id : ids[slot];
            if (id > CHAR_ID_WHELP)
            {
                continue;
            }
            const Character* member =
                live_battlers ? &g_Game.members[slot].chr : &g_SaveData.characters[g_CharSlot[id]];
            if (member->stats.max_hp == 0)
            {
                continue;
            }
            world.party[world.party_count++] = (WorldPartyMember){
                .id = id,
                .level = member->level,
                .hp = member->hp,
                .max_hp = member->stats.max_hp,
                .ap = member->ap,
                .max_ap = member->stats.max_ap,
            };
        }
    }

    WorldState ReadWorld(void)
    {
        const int has_battle = g_GameMode == GAME_MODE_BATTLE &&
                               g_GameEntrySubstate <= kBattleUpdateStep &&
                               g_Battle.phase.mode <= BATTLE_MODE_RESULT;
        const int live_battlers = has_battle && g_Battle.phase.mode >= BATTLE_MODE_COMMANDS;
        WorldState world = {
            .scenario_id = g_ScenarioState.scenario_id,
            .scenario_step = g_ScenarioState.step,
            .zenny = g_SaveData.zenny,
            .battle_count = g_SaveData.battle_count,
            .has_battle = has_battle,
            .has_position = g_GameMode == GAME_MODE_FIELD,
        };
        if (world.has_battle)
        {
            world.encounter = g_Battle.encounter;
            // The entrance hook can run before the battle overlay initializes the round counter.
            world.round = live_battlers ? g_Battle.round : 0;
        }
        if (live_battlers)
        {
            ReadWorldEnemies(world);
        }
        ReadWorldParty(world, has_battle, live_battlers);
        return world;
    }

    // Only compare HP during combat. Party setup and post-battle cleanup replace whole rows.
    void BattleHealthRead(u32* current, u32* maximum)
    {
        *current = 0;
        *maximum = 0;
        if (g_GameMode != GAME_MODE_BATTLE || g_Battle.phase.mode < BATTLE_MODE_COMMANDS ||
            g_Battle.phase.mode > BATTLE_MODE_ROUND_END ||
            g_Battle.party_count > BATTLE_PARTY_CHARACTERS_COUNT)
        {
            return;
        }
        for (unsigned i = 0; i < g_Battle.party_count; ++i)
        {
            *current += g_Game.members[i].chr.hp;
            *maximum += g_Game.members[i].chr.stats.max_hp;
        }
    }

    int NativeIsGPUTag(const void* base, unsigned long offset)
    {
        if (base == g_AreaCellPrims)
        {
            return offset == offsetof(POLY_FT4, tag);
        }
        // The list head is an encoded ordering-table link (P_TAG* sized). Only the tail is a host
        // pointer.
        if (base == g_AreaCellPacketLists)
        {
            return offset == offsetof(AreaCellPacketList, head) ? 2 : 0;
        }
        return (base == g_GfxLayerLinks && offset == 0) ||
               (base == g_GfxBuffers &&
                (offset == offsetof(GfxFrame, draw.dr_env.tag) ||
                 (offset >= offsetof(GfxFrame, ot) &&
                  offset - offsetof(GfxFrame, ot) < sizeof(g_GfxBuffers[0].ot))));
    }

    int IsTitleLoad(u8 site)
    {
        return site == HOOK_RESUME_FIRST_LOAD || site == HOOK_RESUME_GAME_LOAD ||
               site == HOOK_RESUME_TITLE_LOAD;
    }

    // Resume immediately after the outer SYS_ThreadWait in Game_UpdateMain.
    // Running its initialization again would erase the restored mode and UI tasks.
    s32 ResumeGameLoop(void)
    {
        for (;;)
        {
            g_GameModeHandlers[g_GameMode]();
            Game_UpdateClock();
            HOOK_RESUME_SITE(HOOK_RESUME_GAME_LOOP);
            SYS_ThreadWait(1U);
        }
    }

    static int FieldLeaderIsIdle()
    {
        // Party_LeaderRun dispatches step zero to Party_LeaderIdle.
        const u32 blocked = AREA_WALK_ENTRY_ACTIVE | AREA_WALK_ENTRY_PENDING |
                            AREA_WALK_LEADER_SWITCH_ACTIVE | AREA_WALK_MENU_ACTIVE |
                            AREA_WALK_TRANSITION | AREA_WALK_MAP_LOADING;
        return g_Game.members[0].header.mode == 1 && g_Game.members[0].header.step == 0 &&
               !(g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) &&
               !(g_Game.walk_flags & blocked) &&
               !(g_GameArea.request_flags & (AREA_LOAD_FLAG_WORLD_MAP | AREA_LOAD_FLAG_FISHING));
    }

    enum : std::uint8_t
    {
        kCardSaveReady = 0,
        kCardSaveSettleNeutral = 1,
        kCardSaveCloseFieldMenu = 2,
        kCardSaveDeferredBattle = 3,
        kCardSaveDeferredShop = 4,
        kCardSaveDeferredWorldMap = 5,
        kCardSaveDeferredCutscene = 6,
        kCardSaveDeferredMenu = 7,
        kCardSaveDeferredMinigame = 8,
        kCardSaveUnavailable = 9,
    };

    static int ModeCardSaveReadiness()
    {
        switch (g_GameMode)
        {
        case GAME_MODE_BATTLE:
            return kCardSaveDeferredBattle;
        case GAME_MODE_SHOP:
            return kCardSaveDeferredShop;
        case GAME_MODE_FISHING:
            return kCardSaveDeferredMinigame;
        case GAME_MODE_MENU:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
            return kCardSaveDeferredMenu;
        case GAME_MODE_MESSAGE:
        case GAME_MODE_CAMERA_LOOK:
        case GAME_MODE_SCENE_CAMERA:
            return kCardSaveDeferredCutscene;
        case GAME_MODE_AREA_LOAD:
        case GAME_MODE_NEW_GAME:
            return kCardSaveSettleNeutral;
        case GAME_MODE_FIELD:
            return kCardSaveReady;
        default:
            return kCardSaveUnavailable;
        }
    }

    int NativeCardSaveReadiness(void)
    {
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return kCardSaveUnavailable;
        }
        const int mode_status = ModeCardSaveReadiness();
        if (mode_status != kCardSaveReady)
        {
            return mode_status;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_WORLD_MAP)
        {
            return kCardSaveDeferredWorldMap;
        }
        if (g_GameArea.request_flags & AREA_LOAD_FLAG_FISHING)
        {
            return kCardSaveDeferredMinigame;
        }
        const bool script_busy =
            (g_Game.flags & (GAME_FLAG_MENU_LOCK | GAME_FLAG_SCRIPT_ACTIVE)) != 0U ||
            (g_ScenarioState.flags_01 & SCENARIO_STATE_SCRIPT_ACTIVE) != 0U ||
            g_ScenarioState.step != 0 || g_SaveData.scene_event.mode != SCENE_EVENT_NONE;
        if (script_busy)
        {
            return kCardSaveDeferredCutscene;
        }
        if (g_Game.walk_flags & AREA_WALK_MENU_ACTIVE)
        {
            return kCardSaveCloseFieldMenu;
        }
        if (g_GameRequest != GAME_REQUEST_IDLE || WINDOW_EFFECT_BUSY() || !EMI_IsReady() ||
            !FieldLeaderIsIdle())
        {
            return kCardSaveSettleNeutral;
        }
        return kCardSaveReady;
    }

    int OpenCardSaveNative(void)
    {
        if (NativeCardSaveReadiness() != kCardSaveReady)
        {
            return 0;
        }
        // Scene_RunInn's save-only shop request. The game owns card selection and writes.
        g_MenuFontParam = -2;
        g_ShopScreenType = 1;
        g_ShopStockParam = 0;
        g_MenuStep.step = 0;
        g_GameEntrySubstate = 0;
        g_GameMode = GAME_MODE_SHOP;
        return 1;
    }

    int NativeHasResumeSites(void)
    {
        return 1;
    }

    void NativeTextSource(uint32_t* file, uint32_t* entry)
    {
        *file = g_EmiStream.requested_slot;
        *entry = (uint32_t)g_EmiStream.next_slot - 2U;
    }

    u32* NativeEmiStepPointer(void)
    {
        return &g_EmiStep;
    }

    void* NativeSeqStateA(void)
    {
        return D_80148A50;
    }

    void* NativeSeqStateB(void)
    {
        return D_8018E268;
    }

    unsigned long NativeSeqStride(void)
    {
        return (unsigned long)SS_SEQ_TABSIZ;
    }

    unsigned long NativeSeqCount(void)
    {
        return (unsigned long)(sizeof(D_80148A50) / SS_SEQ_TABSIZ);
    }

    enum : std::uint8_t
    {
        kFieldSpeedMin = 1,
        kFieldSpeedWalk = 3,
        kFieldSpeedFastRun = 5,
        kFastRunMemberSlots = 3,
    };

    static int s_fast_run = 0;
    static int s_fast_run_speed = runtime::kFastRunSpeedDefaultPercent;
    static std::array<int, kFastRunMemberSlots> s_fast_run_accum{};
    static int s_pending_scroll_speed = kFieldSpeedWalk;
    static bool s_pending_scroll_active = false;
    static std::uint64_t s_fast_run_hook_handle = 0U;

    void ResetFastRunCadence()
    {
        s_fast_run_accum.fill(0);
        s_pending_scroll_active = false;
    }

    int SelectWalkSpeedIndex(int slot, int base_idx) noexcept
    {
        int& accum = s_fast_run_accum[static_cast<std::size_t>(
            std::clamp(slot, 0, kFastRunMemberSlots - 1))];
        return scaling::SelectHarmonicSpeedIndex(base_idx, s_fast_run_speed, accum,
                                                 static_cast<int>(kFieldSpeedMin),
                                                 static_cast<int>(kFieldSpeedFastRun));
    }

    static Bof3HookResult OnWalkSpeedHook([[maybe_unused]] const Bof3HookEvent* event,
                                          Bof3HookPayload* payload, [[maybe_unused]] void* userdata)
    {
        if (!s_fast_run || s_fast_run_speed == scaling::kPercent || payload == nullptr ||
            payload->argc < 2U)
        {
            return BOF3_HOOK_CONTINUE;
        }
        const int actor = static_cast<int>(payload->args[0]);
        const bool free_walk = payload->args[1] != 0;
        if (!free_walk || actor < 0 || actor >= kFastRunMemberSlots)
        {
            return BOF3_HOOK_CONTINUE;
        }
        const int base_speed = static_cast<int>(payload->value);
        if (base_speed != FIELD_SPEED_RUN)
        {
            if (actor == 0)
            {
                s_pending_scroll_active = false;
            }
            return BOF3_HOOK_CONTINUE;
        }
        if (actor == 0 && s_pending_scroll_active && g_Self != nullptr &&
            reinterpret_cast<const Actor*>(g_Self)->timer > 0)
        {
            s_pending_scroll_active = false;
            payload->value = s_pending_scroll_speed;
            return BOF3_HOOK_MODIFY;
        }
        const int chosen = SelectWalkSpeedIndex(actor, base_speed);
        if (actor == 0)
        {
            s_pending_scroll_speed = chosen;
            s_pending_scroll_active = true;
        }
        payload->value = chosen;
        return BOF3_HOOK_MODIFY;
    }

    void SetFastRun(int enabled)
    {
        const int next = enabled != 0 ? 1 : 0;
        if (next == s_fast_run && (next == 0 || s_fast_run_hook_handle != 0U))
        {
            return;
        }
        if (next != s_fast_run)
        {
            s_fast_run = next;
            ResetFastRunCadence();
        }
        if (s_fast_run_hook_handle != 0U)
        {
            bof3::HookSystem::Unregister(s_fast_run_hook_handle);
            s_fast_run_hook_handle = 0U;
        }
        if (next != 0)
        {
            const Bof3HookRegistration reg =
                Bof3HookMakeRegistration("field.walk_speed", 0, &OnWalkSpeedHook, nullptr);
            s_fast_run_hook_handle = bof3::HookSystem::RegisterRaw(reg);
        }
    }

    void SetFastRunSpeed(int percent)
    {
        const int clamped =
            std::clamp(percent, runtime::kFastRunSpeedMinPercent, runtime::kFastRunSpeedMaxPercent);
        if (clamped != s_fast_run_speed)
        {
            s_fast_run_speed = clamped;
            ResetFastRunCadence();
        }
    }

    static bool IsBlockingEmiDataLoad() noexcept
    {
        return EMI_IsReady() == 0 && g_EmiStreamMode == 1U &&
               g_SndXA.emi_service_state == SND_XA_STATE_IDLE;
    }

    int NativeIsLoadingTransition(void)
    {
        if (WINDOW_EFFECT_BUSY() || !IsBlockingEmiDataLoad())
        {
            return 0;
        }
        if (g_SysThreads[0].entry == Game_UpdateCampMenu && g_GameMode == 0)
        {
            return 1;
        }
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return 0;
        }
        const auto substate = static_cast<unsigned>(g_GameEntrySubstate);
        switch (g_GameMode)
        {
        case GAME_MODE_NEW_GAME:
        case GAME_MODE_AREA_LOAD:
            return 1;
        case GAME_MODE_MENU:
        case GAME_MODE_SHOP:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
            return (substate == 0U || substate == 2U) ? 1 : 0;
        case GAME_MODE_BATTLE:
            // Archive load (3) and battle return (7) while camera is idle are pure blocking loads.
            return ((substate == 3U || substate == 7U) && g_AreaCameraMoving == 0) ? 1 : 0;
        default:
            return 0;
        }
    }

    int NativeReadScenePhase(void)
    {
        constexpr u16 kDevRoomAreaID = 190U;
        if (g_SysThreads[0].entry != Game_UpdateMain)
        {
            return static_cast<int>(runtime::ScenePhase::BootOrFrontend);
        }
        if (g_ScenarioState.scenario_id == SCENARIO_TITLE)
        {
            return static_cast<int>(runtime::ScenePhase::AttractDemo);
        }
        if (g_ScenarioState.scenario_id == SCENARIO_ENDING)
        {
            return static_cast<int>(runtime::ScenePhase::Credits);
        }
        switch (g_GameMode)
        {
        case GAME_MODE_NEW_GAME:
        case GAME_MODE_AREA_LOAD:
            return static_cast<int>(runtime::ScenePhase::Loading);
        case GAME_MODE_MENU:
        case GAME_MODE_ABILITY_MENU:
        case GAME_MODE_SHISU:
        case GAME_MODE_SHOP:
            return static_cast<int>(runtime::ScenePhase::InGameMenu);
        case GAME_MODE_FIELD:
            return static_cast<int>(g_GameArea.area_id == kDevRoomAreaID
                                        ? runtime::ScenePhase::DevRoom
                                        : runtime::ScenePhase::Gameplay);
        default:
            return static_cast<int>(runtime::ScenePhase::Gameplay);
        }
    }

    void Port_HookTextSprite(int16_t x, int16_t y, uint8_t id, uint8_t flags, const UvRect* tile)
    {
        auto* text = bof3::HookSystem::ActiveTextPresentation();
        if (!text || !tile || (flags & UI_SPRITE_ALT_CLUT) != 0)
        {
            return;
        }
        const bool window = (flags & UI_SPRITE_ALT_PAGE) != 0;
        const bool panel =
            (id >= MENU_FRAME_SPRITE_TOP_LEFT && id <= MENU_FRAME_SPRITE_BOTTOM_RIGHT) ||
            (id >= MENU_FRAME_SPRITE_FLAT_BOTTOM_LEFT && id <= MENU_FRAME_SPRITE_FLAT_BOTTOM_RIGHT);
        if (window ? id <= UI_SPRITE_BOX_RIGHT_EDGE : panel)
        {
            using enum bof3::TextFrameSprite::Source;
            text->CoverFrame({{x, y, tile->w, tile->h}, tile->u, tile->v, window ? Window : Panel});
        }
    }

    void Port_HookTextWindowTile(const void* sprite, const void* window)
    {
        if (auto* text = bof3::HookSystem::ActiveTextPresentation())
        {
            const auto& strip = *static_cast<const SPRT*>(sprite);
            const auto& tile = *static_cast<const RECT*>(window);
            text->CoverFrame({{strip.x0, strip.y0, strip.w, strip.h},
                              tile.x,
                              tile.y,
                              bof3::TextFrameSprite::Source::WindowTile});
        }
    }
} // extern "C"

namespace bof3
{

TextNameRows NativeTextNames(std::string_view table)
{
    if (table == "characters")
    {
        return {g_SaveData.characters, CHAR_INDEX_COUNT, sizeof(Character), CHARACTER_NAME_LENGTH,
                HOOK_TEXT_PARTY};
    }

    struct Binding
    {
        std::string_view name;
        std::uint16_t row;
        int group;
    };

    static constexpr std::array kNames{
        Binding{"items", HOOK_ROW_ITEMS, ITEM_CATEGORY_ITEM},
        Binding{"weapons", HOOK_ROW_WEAPONS, ITEM_CATEGORY_WEAPON},
        Binding{"armor", HOOK_ROW_ARMORS, ITEM_CATEGORY_ARMOR},
        Binding{"accessories", HOOK_ROW_ACCESSORIES, ITEM_CATEGORY_ACCESSORY},
        Binding{"vital-items", HOOK_ROW_VITAL_ITEMS, ITEM_CATEGORY_VITAL},
        Binding{"abilities", HOOK_ROW_ABILITIES, -1},
    };
    const auto it = std::ranges::find(kNames, table, &Binding::name);
    // Only the retail backing rows live as long as the loaded archive. A mod may replace its
    // expanded storage during a script reload without an EMI transfer.
    const auto* rows = it == kNames.end() ? nullptr : DataTables_Find(it->row);
    if (!rows)
    {
        return {};
    }
    static_assert(ABILITY_NAME_LENGTH == kGameNameBytes && ITEM_NAME_LENGTH == kGameNameBytes);
    return {rows->base, rows->count, rows->size, ITEM_NAME_LENGTH, it->group};
}
} // namespace bof3
