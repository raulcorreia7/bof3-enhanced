#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "games/bof3/dev/dev_room_internal.h"
#include "games/bof3/dev/sanctuary_terrain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

extern "C"
{
#include "game/ability.h"
#include "game/character.h"
#include "game/enemy.h"
#include "game/game.h"
#include "game/gene.h"
#include "game/item.h"
#include "game/records.h"
#include "game/state.h"

#include "area/area.h"
// area/map.h defines WorldMapPoint consumed while parsing engine data.h.
// NOLINTNEXTLINE(misc-include-cleaner)
#include "area/map.h"
#include "audio/audio.h"
#include "audio/bgm.h"
#include "battle/records.h"
#include "common/facing.h"
#include "engine/area/collision/collision.h"
#include "engine/area/encounter/encounter.h"
#include "engine/area/map/map.h"
#include "engine/emi/loader/emi.h"
#include "engine/game/00/data.h"
#include "engine/party/character/character.h"
#include "engine/party/item/item.h"
#include "engine/party/party/party.h"
#include "engine/state/battle/battle.h"
#include "engine/state/mode/mode.h"
#include "engine/state/scene/scene.h"
#include "gfx/palette.h"
#include "gfx/prim.h"
#include "gfx/vram.h"
#include "match/bss_aliases.h"
#include "menu/gameui.h"
#include "menu/panel.h"
#include "menu/save_data.h"
#include "overlays/battle/battle/03/battle_03.h"
#include "overlays/bmagic/magic151/03/magic151_03.h"
#include "slus/actor.h"
#include "sys/cd_format.h"

#include <libgpu.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/data.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/exports.h"
// NOLINTNEXTLINE(misc-include-cleaner)
#include "slus/sound.h"

#include <platform/native/types.h>
// NOLINTNEXTLINE(misc-include-cleaner)
#include "scenario/flags.h"
#include "scenario/state.h"
#include "sys/actor.h"
}

#undef g_AreaLoads

namespace bof3::detail
{
namespace
{
namespace layout = bof3::detail;
static_assert(kFacingNorth == FACING_UP && kFacingSouth == FACING_DOWN &&
              kFacingEast == FACING_RIGHT && kFacingWest == FACING_LEFT);
constexpr std::size_t kDevAreaMapOffsetUnitBytes = 4U;
constexpr std::size_t kDevWorldMapArenaBytes = 0x13000U;
constexpr std::size_t kDevWorldCornerHeightOffset = 0x30U;
constexpr std::size_t kDevWorldCornerHeightStride = 4U;
constexpr std::size_t kDevStationResultCap = 192U;
constexpr int kDevCustomStationLatchBase = 3000;

int s_spawned_npc_room = -1;
std::vector<int> s_spawned_npc_actors;

void EnsureNpcActorSlots()
{
    const std::size_t needed = layout::SanctuaryNpcs().size();
    if (s_spawned_npc_actors.size() != needed)
    {
        s_spawned_npc_actors.assign(needed, -1);
    }
}

// One placement list drives painting, proximity labels and activation. Provider
// strings may be scratch buffers, so only the HUD copies survive enumeration.
struct SanctuaryStation
{
    runtime::DevRoomHUDStation hud;
    int tab = -1;
    void* context = nullptr;
    bool (*invoke)(void*, char*, std::size_t) = nullptr;
    bool pager = false;
    std::size_t next_page = 0;
};

std::vector<SanctuaryStation> s_stations;
std::vector<runtime::DevRoomHUDDoorway> s_portals;
std::size_t s_gallery_page = 0;

void BuildModGallery(SanctuaryFloor& floor)
{
    const auto first = s_gallery_page * kGalleryPageSize;
    for (std::size_t i = first; i < Runtime().registry.rooms.size() && i < first + kGalleryPageSize;
         ++i)
    {
        const auto& room = Runtime().registry.rooms[i].value;
        const auto pt = GalleryBay(i, true);
        auto& portal = s_portals.emplace_back();
        portal.x = pt.x;
        portal.y = pt.y;
        portal.target_room_id = room.id;
        portal.accent_rgba = room.accent_rgba;
        CopyText(portal.label, sizeof(portal.label), room.name);
        floor.Gate(pt.x, pt.y);
    }
    std::size_t total = 0;
    for (const auto& entry : Runtime().registry.extensions)
    {
        const auto& ext = entry.value;
        const auto count = static_cast<std::size_t>(std::max(0, ext.count(ext.context)));
        for (auto index = std::max(total, first);
             index < total + count && index < first + kGalleryPageSize; ++index)
        {
            runtime::DevRoomExtensionRecord row{};
            if (!ext.record(ext.context, static_cast<int>(index - total), row))
            {
                continue;
            }
            const auto pt = GalleryBay(index, false);
            auto& station = s_stations.emplace_back();
            station.tab = row.tab;
            station.hud = {pt.x, pt.y, 1, true};
            CopyText(station.hud.label, sizeof(station.hud.label),
                     row.label ? row.label : ext.name);
            CopyText(station.hud.detail, sizeof(station.hud.detail),
                     row.summary ? row.summary : ext.name);
        }
        total += count;
    }
    if (std::max(total, Runtime().registry.rooms.size()) > kGalleryPageSize)
    {
        auto& pager = s_stations.emplace_back();
        pager.pager = true;
        pager.hud = {kGalleryNext.x, kGalleryNext.y,   1,
                     true,           "Rotate gallery", "Show more custom rooms and exhibits"};
        pager.next_page =
            std::max(total, Runtime().registry.rooms.size()) > first + kGalleryPageSize
                ? s_gallery_page + 1
                : 0;
    }
}

void BuildSanctuaryStations(int room, SanctuaryFloor& floor)
{
    s_stations.clear();
    s_portals.clear();
    int slot = 0;
    const auto place = [&](const runtime::DevRoomCustomStation& row)
    {
        GridPoint pt{row.x, row.y};
        if (!InRect(pt.x, pt.y, 0, 0, kMapWidth, kMapHeight))
        {
            pt =
                room == kGrandHallID ? ResolveModderSlot(slot++) : ResolveSubRoomModderSlot(slot++);
        }
        if (floor[pt.y * kMapWidth + pt.x] <= kTileWall)
        {
            return;
        }
        auto& station = s_stations.emplace_back();
        station.hud = {pt.x, pt.y, row.workbench_room, true};
        CopyText(station.hud.label, sizeof(station.hud.label),
                 row.label ? row.label : "Mod station");
        CopyText(station.hud.detail, sizeof(station.hud.detail),
                 row.detail ? row.detail : "Modder Wing");
        station.tab = row.default_tab;
        station.invoke = row.invoke;
        station.context = row.context;
    };
    if (room == kGrandHallID)
    {
        for (const auto& entry : Runtime().registry.world_extensions)
        {
            const auto& provider = entry.value;
            const int count = provider.count(provider.context);
            for (int i = 0; i < count; ++i)
            {
                runtime::DevRoomWorldStation row{};
                if (provider.station(provider.context, i, row))
                {
                    place({row.id, room, row.x, row.y, row.room, -1, row.label, row.detail,
                           kColorModderAccent, row.context, row.invoke});
                }
            }
        }
    }
    for (const auto& entry : Runtime().registry.stations)
    {
        if (entry.value.room_id == room)
        {
            place(entry.value);
        }
    }
    if (room == kRoomModderSandbox)
    {
        BuildModGallery(floor);
    }
    else
    {
        s_gallery_page = 0;
    }
    for (const auto& station : s_stations)
    {
        const auto& hud = station.hud;
        floor.Station(hud.x, hud.y, room == kGrandHallID ? 0 : kStationPadHalfExtent,
                      station.pager);
    }
}

bool PlaceSanctuaryParty(int room, GridPoint anchor, std::uint8_t facing)
{
    constexpr int kCell = 1 << kDevPositionFixedShift;
    const auto center = [](int cell) { return cell * kCell + kDevAreaSafeCellFraction; };
    const auto floor = [=](int x, int y) -> std::optional<int>
    {
        if (!SafeCellPassable(x, y, kMapWidth, kMapHeight) || FindNearbyNpc(room, x, y, 0) >= 0 ||
            (room == kGrandHallID ? FindDoorwayAt(x, y) != nullptr
                                  : SubRoomReturnDoorwayContains(x, y)))
        {
            return {};
        }
        return Area_HeightRead(center(x), center(y));
    };
    const int count = std::clamp<int>(g_Game.party_size, 1, PARTY_SLOT_COUNT);
    auto line = ResolveFieldLine(anchor, kMapWidth, kMapHeight, count, floor, true);
    if (line.lead.x < 0)
    {
        line = ResolveFieldLine(anchor, kMapWidth, kMapHeight, count, floor);
        if (line.lead.x < 0)
        {
            return false;
        }
    }
    for (int slot = 0; slot < count; ++slot)
    {
        auto& member = g_Game.members[slot];
        member.pos.x.fixed = center(line.lead.x + slot * line.step.x);
        member.pos.y.fixed = center(line.lead.y + slot * line.step.y);
        member.pos.z.fixed = Area_HeightRead(member.pos.x.fixed, member.pos.y.fixed) * kCell;
        member.facing = facing;
        // The guest start handlers reset velocity, idle pose and follower links.
        // Old walk ticks would project the previous room's step into the new one.
        member.arg.count = 0;
        member.header.mode = 0;
    }
    g_AreaScrollTargetX = g_Game.members[0].pos.x.fixed;
    g_AreaScrollTargetY = g_Game.members[0].pos.y.fixed;
    return true;
}

// The weather stage uses one ordinary world-space sprite with a multi-cell
// frame. Neither the global renderer nor the player's settings need an override.
struct StageWeather
{
    static constexpr u8 kPalette = 12;
    static constexpr u8 kDrops = 60;
    static constexpr u8 kMotes = 32;
    static constexpr int kMaskSide = 8;
    static constexpr int kSheetPage = 21;
    static_assert(kMotes <= kDrops);
    std::array<u8, 2> steps{8, 0};
    u16 frame = sizeof(u16);
    u8 count = kDrops;
    std::array<SpriteCell, kDrops> drops{};
    int slot = -1;
    enum class Effect
    {
        Rain,
        Snow,
        Motes,
        Pulse
    };
    Effect effect = Effect::Rain;
    unsigned tick = 0;

    void Update()
    {
        if (slot < 0)
        {
            return;
        }
        ++tick;
        if (effect == Effect::Motes)
        {
            Rise();
            return;
        }
        if (effect == Effect::Pulse)
        {
            Pulse();
            return;
        }
        const bool snow = effect == Effect::Snow;
        for (unsigned i = 0; i < count; ++i)
        {
            const unsigned speed = snow ? 1U + i % 2 : 6U + i % 4;
            const unsigned phase = (tick * speed + i * 37U) % 236U;
            const unsigned drift = (tick + i * 13) % 32;
            const unsigned sway = snow ? std::min(drift, 32 - drift) : phase / 4;
            drops[i] = {0, static_cast<u8>((i * 97U + sway) % 250U - 125U),
                        static_cast<u8>(phase - 120U), static_cast<u8>(snow ? kMaskSide : 0), 0};
        }
    }

    // Two staggered rings expand from the calibration pad in field sprite space.
    void Pulse()
    {
        constexpr unsigned kSpokes = kMotes / 2;
        constexpr unsigned kPeriod = 72;
        constexpr float kStep = 2.0F * std::numbers::pi_v<float> / kSpokes;
        constexpr int kLift = 28;
        for (unsigned i = 0; i < kMotes; ++i)
        {
            const unsigned ring = i / kSpokes;
            const auto radius = static_cast<float>((tick + ring * kPeriod / 2) % kPeriod);
            const float angle = kStep * (static_cast<float>(i % kSpokes) + radius / kPeriod);
            const int x = static_cast<int>(std::cos(angle) * radius);
            const int y = static_cast<int>(std::sin(angle) * radius / 2) - kLift;
            drops[i] = {0, static_cast<u8>(x), static_cast<u8>(y),
                        static_cast<u8>(ring * kMaskSide), 0};
        }
    }

    // Staggered lifetimes keep the little crystal glints out of lockstep.
    void Rise()
    {
        constexpr unsigned kSpan = 240;
        constexpr unsigned kRise = 112;
        constexpr unsigned kDrift = 24;
        constexpr unsigned kGlintTicks = 5;
        constexpr unsigned kAgeStride = 31;
        constexpr unsigned kColumnStride = 73;
        constexpr unsigned kPhaseStride = 7;
        for (unsigned i = 0; i < count; ++i)
        {
            const unsigned age = (tick / (2 + i % 3) + i * kAgeStride) % kRise;
            const unsigned phase = (age + i * kPhaseStride) % (2 * kDrift);
            const unsigned drift = std::min(phase, 2 * kDrift - phase);
            const unsigned u = phase < kGlintTicks ? kMaskSide : 0;
            drops[i] = {0, static_cast<u8>((i * kColumnStride + drift) % kSpan - kSpan / 2),
                        static_cast<u8>(kRise / 2 - age), static_cast<u8>(u), 0};
        }
    }
};

StageWeather s_weather;

void ReleaseFieldActor(int slot)
{
    if (slot >= 0 && slot < ACTOR_COUNT && std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        g_Actors[slot].header.flags &= static_cast<u8>(~ACTOR_FLAG_IN_USE);
        g_Actors[slot].header.flags |= ACTOR_FLAG_HIDDEN;
    }
}

void ReleaseRoomActors()
{
    for (int& slot : s_spawned_npc_actors)
    {
        ReleaseFieldActor(slot);
        slot = -1;
    }
    ReleaseFieldActor(s_weather.slot);
    s_weather = {};
    s_spawned_npc_room = -1;
}

// Only complete, looping area animations may enter the retail actor scheduler.
bool ValidPose(const Actor& actor, u8 record)
{
    const std::span<const u8> data{MEM_PTR(u8, AREA_SCRIPT_TABLE), Runtime().scene_script_bytes};
    const std::size_t section = actor.script_section * sizeof(u32);
    if (section + sizeof(u32) > data.size())
    {
        return false;
    }
    const std::size_t base = core::ReadLe32(data.data() + section);
    if (base + 2 > data.size() || record * 2 >= core::ReadLe16(data.data() + base) ||
        base + record * 2 + 2 > data.size())
    {
        return false;
    }
    const auto offset = base + core::ReadLe16(data.data() + base + record * 2);
    if (offset + 2 > data.size() || (offset & 1U))
    {
        return false;
    }
    const auto* steps = data.data() + offset + 2;
    const auto count = data[offset + 1];
    const auto table = offset + 2 + count * 2;
    if (count == 0 || table > data.size())
    {
        return false;
    }
    for (int i = 0; i < count; ++i)
    {
        const auto frame = steps[i * 2 + 1];
        if (steps[i * 2] >= 128)
        {
            if (i == 0 || frame >= count || steps[frame * 2] >= 128)
            {
                return false;
            }
            continue;
        }
        if (table + frame * 2 + 2 > data.size())
        {
            return false;
        }
        const auto cells = table + core::ReadLe16(data.data() + table + frame * 2);
        if (cells >= data.size() || cells + 1 + data[cells] * sizeof(SpriteCell) > data.size())
        {
            return false;
        }
    }
    return true;
}

void AnchorFieldActor(Actor& actor, int x, int y)
{
    actor.header.mode = ACTOR_MODE_ROUTE_WAIT;
    actor.vars[0] = ACTOR_MODE_ROUTE_WAIT;
    actor.option_flags = ACTOR_OPT_ROUTE_LOCKED | ACTOR_OPT_NO_TARGET | ACTOR_OPT_NO_SCRIPT_START;
    actor.action_index = ACTOR_ACTION_NONE;
    actor.callback_index = GAME_NONE;
    actor.draw_layer = GFX_LAYER_FIELD_SCENE;
    actor.scale.x = actor.scale.y = 1 << kDevPositionFixedShift;
    actor.walk_dest_x = actor.pos.x.fixed =
        (x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    actor.walk_dest_y = actor.pos.y.fixed =
        (y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
    actor.pos.z.fixed = static_cast<s32>(Area_HeightRead(actor.pos.x.fixed, actor.pos.y.fixed)) *
                        (1 << kDevPositionFixedShift);
    actor.header.flags = ACTOR_FLAG_IN_USE;
}

// Two 8x8 masks share the unused corner of page 21. Rain and snow
// occupy the same actor slot as the motes, in a different room.
void InstallWeatherMasks(bool motes)
{
    constexpr int kSide = StageWeather::kMaskSide;
    constexpr int kPitch = 2 * kSide;
    constexpr int kMid = kSide / 2;
    constexpr int kRay = 2;
    std::array<u32, kPitch * kSide / sizeof(u32)> masks{};
    auto* pixels = reinterpret_cast<u8*>(masks.data());
    for (int delta = -kRay; delta <= kRay; ++delta)
    {
        pixels[(kMid + delta) * kPitch + kSide + kMid] = 2;
        pixels[kMid * kPitch + kSide + kMid + delta] = 2;
    }
    if (motes)
    {
        pixels[kMid * kPitch + kMid] = 1;
        pixels[kMid * kPitch + kSide + kMid] = 1;
    }
    else
    {
        for (int row = 0; row < kSide; ++row)
        {
            pixels[row * kPitch + row / kMid] = 1;
        }
    }
    constexpr int kPageX = 320;
    constexpr int kPageY = 256;
    RECT rect{kPageX, kPageY, kPitch / 2, kSide};
    LoadImage(&rect, masks.data());
    auto& palette = g_AreaPaletteArena[StageWeather::kPalette];
    palette[0] = 0;
    constexpr u16 kRain = 0x7f30;
    constexpr u16 kSnow = 0x7fff;
    constexpr u16 kCyan = 0x7FEF;
    constexpr u16 kOrchid = 0x7E77;
    palette[1] = motes ? kCyan : kRain;
    palette[2] = motes ? kOrchid : kSnow;
    GFX_PaletteCopy(StageWeather::kPalette);
}

bool StartStageWeather(int x, int y, StageWeather::Effect effect)
{
    int slot = ACTOR_COUNT - 1;
    while (slot >= 0 && ACTOR_IN_USE(g_Actors[slot]))
    {
        --slot;
    }
    if (slot < 0)
    {
        return false;
    }
    const bool motes = effect == StageWeather::Effect::Motes;
    s_weather.effect = effect;
    s_weather.count = motes ? StageWeather::kMotes : StageWeather::kDrops;
    InstallWeatherMasks(motes);
    s_weather.slot = slot;
    s_weather.Update();
    Actor& actor = g_Actors[slot];
    actor = {};
    actor.sheet_page = StageWeather::kSheetPage;
    actor.palette_8bit = PALETTE_TYPE_ROW;
    actor.clut_select = StageWeather::kPalette;
    actor.script = s_weather.steps.data();
    actor.script_step_count = 1;
    actor.script_pc = 2;
    actor.anim_delay = s_weather.steps.front();
    actor.range_54.table = reinterpret_cast<s8*>(&s_weather.frame);
    actor.frame_cells = s_weather.frame;
    AnchorFieldActor(actor, x, y);
    return true;
}

// Scripted opponents inherit their scene and palette from a type 7 field
// actor at the formation position. Wild enemies carry their own scene ID.
std::optional<u8> ExhibitRole(const DevRoomNpcSpec& spec)
{
    const auto& choice = spec.choices.back();
    if (choice.action != runtime::DevRoomNpcAction::FightBoss || choice.param < 1 ||
        choice.param >= BATTLE_ENC_COUNT)
    {
        return {};
    }
    const auto group = s_BattleEncounters[choice.param].enemy_group;
    if (group >= kDevFormationSlots)
    {
        return {};
    }
    const auto& enemies = ENCOUNTER_FORMATIONS[group].enemies;
    const auto found = std::ranges::find(enemies, spec.enemy_slot);
    if (found == std::end(enemies))
    {
        return {};
    }
    return static_cast<u8>(found - std::begin(enemies));
}

u16 SanctuaryScene(const DevRoomNpcSpec& spec)
{
    if (spec.enemy_slot < 0)
    {
        return spec.scene_id;
    }
    if (spec.enemy_slot >= ENCOUNTER_ENEMY_COUNT)
    {
        return 0;
    }
    if (const auto role = ExhibitRole(spec))
    {
        const auto scene = Runtime().chamber_cast[*role].scene;
        if (scene != 0)
        {
            return scene;
        }
    }
    const auto scene = ENCOUNTER_ENEMIES[spec.enemy_slot].scene_id;
    return scene == std::numeric_limits<u16>::max() ? 0 : scene;
}

bool SelectNpcPose(Actor& actor, const layout::DevRoomNpcSpec& spec)
{
    auto* saved = g_Self;
    g_Self = reinterpret_cast<Self*>(&actor);
    const auto scene = SanctuaryScene(spec);
    const bool found =
        scene != 0 && !Area_SceneSelectRecord(scene) && ValidPose(actor, spec.animation);
    if (found)
    {
        Script_Select(spec.animation);
    }
    g_Self = saved;
    if (!found)
    {
        core::Log::Warn("dev", "Unavailable Sanctuary scene {} for {}", scene, spec.name);
        return false;
    }
    return true;
}

void InstallNpc(std::size_t npc_index, int slot, const DevRoomNpcSpec& spec, const Actor& actor)
{
    g_Actors[slot] = actor;
    AnchorFieldActor(g_Actors[slot], spec.x, spec.y);
    s_spawned_npc_actors[npc_index] = slot;
}

void UpdateNpcFacing(int slot, const DevRoomNpcSpec& spec, int px, int py)
{
    Actor& actor = g_Actors[slot];
    const int dx = px - spec.x, dy = py - spec.y;
    if (spec.enemy_slot >= 0)
    {
        // A gallery pose faces the doorway. It must not flip as a visitor passes the plinth.
        actor.mirror = spec.x > kHubX;
        return;
    }
    const bool near = std::abs(dx) <= kNpcInteractRadius && std::abs(dy) <= kNpcInteractRadius;
    if (near && dx != dy)
    {
        actor.mirror = dx < dy;
    }
    const auto pose = near && spec.greeting_pose ? spec.greeting_pose : spec.animation;
    if (actor.script_record != pose && ValidPose(actor, pose))
    {
        auto* saved = g_Self;
        g_Self = reinterpret_cast<Self*>(&actor);
        Script_Select(pose);
        g_Self = saved;
    }
}

void SpawnRoomNpcs(int room_id)
{
    ReleaseRoomActors();
    EnsureNpcActorSlots();
    s_spawned_npc_room = room_id;
    int next_actor = 0;
    for (std::size_t i = 0; i < layout::SanctuaryNpcs().size() && next_actor < ACTOR_COUNT; ++i)
    {
        const layout::DevRoomNpcSpec& spec = layout::SanctuaryNpcs()[i];
        if (spec.room_id == room_id && !IsLectern(spec))
        {
            while (next_actor < ACTOR_COUNT && ACTOR_IN_USE(g_Actors[next_actor]))
            {
                ++next_actor;
            }
            Actor actor{};
            if (next_actor < ACTOR_COUNT && SelectNpcPose(actor, spec))
            {
                InstallNpc(i, next_actor++, spec, actor);
            }
        }
    }
    if (room_id == kGrandHallID || room_id == kRoomDarkLab)
    {
        const auto anchor = SanctuaryArrival(room_id);
        StartStageWeather(anchor.x, anchor.y, StageWeather::Effect::Motes);
    }
}

} // namespace

void SyncDevRoomNpcs(int room_id)
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return;
    }
    if (Runtime().state.map_state != MapBuildState::Ready ||
        ActiveMapPhase() == Phase::BattlePreview)
    {
        return;
    }
    if (Runtime().registry.dirty && Runtime().fsm.IsInDevRoom())
    {
        if (!RoomExists(room_id) && room_id != kGrandHallID)
        {
            (void)DevRoomReturnToHall();
            return;
        }
        if (!PrepareWorldRoomMap())
        {
            return;
        }
        Area_InitMapRenderer();
    }
    if (s_spawned_npc_room != room_id)
    {
        SpawnRoomNpcs(room_id);
    }
    s_weather.Update();
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    for (std::size_t i = 0; i < layout::SanctuaryNpcs().size(); ++i)
    {
        const int slot = s_spawned_npc_actors[i];
        if (slot >= 0 && slot < ACTOR_COUNT)
        {
            UpdateNpcFacing(slot, layout::SanctuaryNpcs()[i], px, py);
        }
    }
}

void EnforceDevRoomBounds()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        Runtime().state.map_state != layout::MapBuildState::Ready ||
        Runtime().pending.kind != PendingKind::None)
    {
        return;
    }
    const int room_id = Runtime().fsm.ctx.active_room_id;
    const int count = std::clamp((int)g_Game.party_size, 1, (int)PARTY_SLOT_COUNT);
    for (int slot = 0; slot < count; ++slot)
    {
        auto& pos = g_Game.members[slot].pos;
        const int cx = pos.x.fixed >> kDevPositionFixedShift;
        const int cy = pos.y.fixed >> kDevPositionFixedShift;
        const layout::GridPoint clamped = layout::ClampToWalkableRoomCell(room_id, cx, cy);
        if (clamped.x != cx || clamped.y != cy)
        {
            const s32 fx = (clamped.x << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s32 fy = (clamped.y << kDevPositionFixedShift) | kDevAreaSafeCellFraction;
            const s16 hz = Area_HeightRead(fx, fy);
            pos.x.fixed = fx;
            pos.y.fixed = fy;
            pos.z.fixed = static_cast<s32>(hz) * (1 << kDevPositionFixedShift);
            if (slot == 0)
            {
                g_AreaScrollTargetX = fx;
                g_AreaScrollTargetY = fy;
            }
        }
    }
}

bool RebuildActiveWorldRoomMap(int x, int y, std::uint8_t facing)
{
    if (!PrepareWorldRoomMap())
    {
        return false;
    }
    ForceFieldPartyState();
    const int active_room = ActiveMapRoomID();
    const layout::GridPoint safe = layout::ClampToWalkableRoomCell(active_room, x, y);
    if (!PlaceSanctuaryParty(active_room, safe, facing))
    {
        return false;
    }
    Area_InitMapRenderer();
    SyncDevRoomNpcs(active_room);
    Runtime().state.station_latch.Clear();
    return true;
}

namespace
{
bool EnterSubRoomInPlace(int room_id, int wing_index, layout::GridPoint return_pos,
                         std::uint8_t return_facing)
{
    if (!RoomExists(room_id) || g_GameMode != GAME_MODE_FIELD ||
        !std::cmp_equal(g_GameAreaId, kDevRoomAreaID))
    {
        return false;
    }
    if (!Runtime().fsm.BeginEnterSubRoom(room_id, wing_index, return_pos, return_facing))
    {
        return false;
    }
    const auto entry = layout::SanctuaryArrival(room_id);
    if (!RebuildActiveWorldRoomMap(entry.x, entry.y, layout::kFacingNorth))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!Runtime().fsm.CompleteTransition())
    {
        ResetWorldRoomState();
        return false;
    }
    if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id);
        custom != nullptr && custom->on_enter != nullptr)
    {
        char result[kDevStationResultCap] = {};
        (void)custom->on_enter(custom->context, result, sizeof(result));
    }
    core::Log::Info("dev", "Entered Dev Room content room {} (wing {})", room_id, wing_index);
    return true;
}

} // namespace

bool DevRoomReturnToHall()
{
    if (g_GameMode != GAME_MODE_FIELD || !std::cmp_equal(g_GameAreaId, kDevRoomAreaID) ||
        Runtime().fsm.phase != layout::Phase::SubRoom)
    {
        return false;
    }
    const layout::GridPoint ret_pos = Runtime().fsm.ctx.return_position;
    const std::uint8_t ret_facing = Runtime().fsm.ctx.return_facing;
    if (!Runtime().fsm.BeginReturnToHall())
    {
        return false;
    }
    if (!RebuildActiveWorldRoomMap(ret_pos.x, ret_pos.y, ret_facing))
    {
        ResetWorldRoomState();
        return false;
    }
    if (!Runtime().fsm.CompleteTransition())
    {
        ResetWorldRoomState();
        return false;
    }
    core::Log::Info("dev", "Returned to Dev Room Grand Hall ({},{})", ret_pos.x, ret_pos.y);
    return true;
}

namespace
{
bool TryEnterSanctuaryStation(int px, int py)
{
    const int radius = ActiveMapRoomID() == kGrandHallID ? 0 : kStationPadHalfExtent;
    for (std::size_t i = 0; i < s_stations.size(); ++i)
    {
        const auto& station = s_stations[i];
        if (std::abs(px - station.hud.x) > radius || std::abs(py - station.hud.y) > radius)
        {
            continue;
        }
        if (!Runtime().state.station_latch.Latch(kDevCustomStationLatchBase + static_cast<int>(i)))
        {
            return true;
        }
        if (station.pager)
        {
            s_gallery_page = station.next_page;
            Runtime().registry.dirty = true;
        }
        else if (station.invoke)
        {
            char result[kDevStationResultCap]{};
            const bool ok = station.invoke(station.context, result, sizeof(result));
            core::Log::Info("dev", "Sanctuary station {} {}", ok ? "ok" : "failed", result);
        }
        else
        {
            Runtime().state.workbench_request.Request(station.hud.room, station.tab);
        }
        return true;
    }
    return false;
}

bool TryEnterGrandHallDoorway(int px, int py)
{
    for (std::size_t i = 0; i < layout::GrandHallDoorways().size(); ++i)
    {
        const layout::DoorwaySpec& doorway = layout::GrandHallDoorways()[i];
        if (!layout::DoorwayContains(doorway, px, py))
        {
            continue;
        }
        const int latch_key = kDevDoorwayLatchBase + static_cast<int>(i);
        if (Runtime().state.station_latch.Latch(latch_key))
        {
            (void)EnterSubRoomInPlace(doorway.target_room_id, doorway.home_wing, doorway.return_pos,
                                      doorway.return_facing);
        }
        return true;
    }
    return false;
}

void UpdateGrandHallDoorwaysAndStations(int px, int py)
{
    if (TryEnterGrandHallDoorway(px, py))
    {
        return;
    }
    if (layout::FindNearbyNpc(layout::kGrandHallID, px, py) >= 0)
    {
        Runtime().state.station_latch.Clear();
        return;
    }
    if (!TryEnterSanctuaryStation(px, py))
    {
        Runtime().state.station_latch.Clear();
    }
}

void UpdateSubRoomDoorwaysAndStations(int px, int py)
{
    if (layout::SubRoomReturnDoorwayContains(px, py))
    {
        if (Runtime().state.station_latch.Latch(kDevReturnDoorLatchKey))
        {
            (void)DevRoomReturnToHall();
        }
        return;
    }
    for (const auto& portal : s_portals)
    {
        if (px == portal.x && py == portal.y)
        {
            (void)DevRoomEnterRoom(portal.target_room_id);
            return;
        }
    }
    const int room_id = Runtime().fsm.ctx.active_room_id;
    if (layout::FindNearbyNpc(room_id, px, py) >= 0)
    {
        Runtime().state.station_latch.Clear();
        return;
    }
    if (!TryEnterSanctuaryStation(px, py))
    {
        Runtime().state.station_latch.Clear();
    }
}

} // namespace

void UpdateWorldRoomStations()
{
    if (!Runtime().state.enabled || g_GameMode != GAME_MODE_FIELD ||
        g_GameAreaId != kDevRoomAreaID || Runtime().state.map_state != layout::MapBuildState::Ready)
    {
        return;
    }
    if (Runtime().registry.dirty || Runtime().pending.kind != PendingKind::None)
    {
        return;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    if (Runtime().fsm.phase == layout::Phase::SubRoom)
    {
        UpdateSubRoomDoorwaysAndStations(px, py);
    }
    else if (Runtime().fsm.phase == layout::Phase::GrandHall)
    {
        UpdateGrandHallDoorwaysAndStations(px, py);
    }
}

namespace
{
// Area 190 has only a handful of stock descriptors. The empty object,
// opcode and cell lists share a zero terminator beyond the new tile faces.
// The Sanctuary owns this field bank only while its custom cell map is
// installed. Use ordinary indexed terrain so palette fades, rotation, saves
// and replacement packs follow the same path as the disc tiles.
static void InstallSanctuaryTrim(int room)
{
    constexpr auto slot = 3 + kGlassPalette;
    constexpr int kPageLeft = 448;
    constexpr int kPageTop = 256;
    static_assert(slot < StageWeather::kPalette && kEnamels.size() <= AREA_PALETTE_COLORS);
    std::ranges::fill(g_AreaPaletteArena[slot], 0);
    std::ranges::copy(kEnamels, g_AreaPaletteArena[slot]);
    GFX_PaletteCopy(slot);
    const auto pixels = MakeTrimSheet(RoomGlass(room));
    std::array<u32, sizeof(pixels) / sizeof(u32)> words{};
    std::memcpy(words.data(), pixels.data(), sizeof(pixels));
    RECT rect{kPageLeft, kPageTop + kTrimTop, kTrimWidth / 2, kTrimHeight};
    LoadImage(&rect, words.data());
}

void WriteTileFaces(const SanctuaryTileSet& tiles)
{
    for (std::size_t i = 0; i < tiles.size(); ++i)
    {
        auto* faces = AREA_MAP_TILES + i * kFaceStride;
        faces[0] = tiles[i].surface;
        faces[1] = tiles[i].south;
        faces[2] = tiles[i].east;
    }
}

} // namespace

bool PrepareWorldRoomMap()
{
    auto& bundle = g_AreaMapBundle;
    constexpr auto codes_offset =
        kDevWorldCornerHeightOffset + kSanctuaryCells * kDevWorldCornerHeightStride;
    constexpr auto grid_offset = codes_offset + kSanctuaryCells;
    constexpr auto tile_offset = grid_offset + kSanctuaryCells * sizeof(u16);
    constexpr auto terminator = tile_offset + kSanctuaryTileWords * sizeof(u32);
    constexpr auto heights = terminator + sizeof(u32);
    static_assert(heights + kSanctuaryCells <= kDevWorldMapArenaBytes);
    if (bundle.width != kMapWidth || bundle.height != kMapHeight ||
        bundle.grid_offset * kDevAreaMapOffsetUnitBytes != grid_offset ||
        bundle.byte_code_offset * kDevAreaMapOffsetUnitBytes != codes_offset)
    {
        return false;
    }
    const int room = ActiveMapRoomID();
    ReleaseRoomActors();
    if (!LoadSanctuaryArt(room))
    {
        core::Log::Warn("dev", "Missing Sanctuary field art for room {}", room);
        return false;
    }
    InstallSanctuaryTrim(room);
    auto* base = AREA_MAP_BYTES;
    bundle.object_list_28 = bundle.cell_record_offset = bundle.record_list_offset =
        bundle.opcode_list_offset = terminator / sizeof(u32);
    bundle.height_offset = heights / sizeof(u32);
    std::memset(base + terminator, 0, sizeof(u32) + kSanctuaryCells);
    auto* grid = AREA_MAP_GRID;
    auto* codes = base + codes_offset;
    g_AreaMap.cell_codes = codes;
    SanctuaryFloor floor(room);
    BuildSanctuaryStations(room, floor);
    const auto* custom = FindCustomRoom(room);
    const auto tiles = SanctuaryTiles(room, custom ? custom->tile_color : 0);
    Runtime().state.lab_lighting = LabLighting::Mixed;
    WriteTileFaces(tiles);
    // Collision uses the fixture height above the deck. Only the service
    // shafts and the space outside the rails stay at the vault datum.
    constexpr int kDeckRise = 8;
    const int deck = room == kGrandHallID || room == kRoomDarkLab ? kDeckRise : 0;
    for (int i = 0; i < kSanctuaryCells; ++i)
    {
        const auto tile = floor[i];
        const auto height = tiles[tile].height;
        codes[i] = (tile == 0 || height != 0) ? AREA_CELL_SOLID : AREA_CELL_OPEN;
        std::memset(base + kDevWorldCornerHeightOffset + i * kDevWorldCornerHeightStride,
                    tile ? deck + height : 0, kDevWorldCornerHeightStride);
        // The unoccupied cells frame the diorama even in very wide views.
        // They remain solid at ground level, outside the room and station graph.
        const bool stud = (i % kMapWidth) % 4 == 0 && (i / kMapWidth) % 4 == 0;
        const auto surface = tile != 0 ? tile : (stud ? kTileStud : kTileVault);
        grid[i] = surface * kFaceStride;
    }
    Runtime().state.map_state = layout::MapBuildState::Ready;
    Runtime().registry.dirty = false;
    return true;
}

namespace
{
// ---- HUD snapshot and room queries ------------------------------------------

int DevRoomHallStationCount()
{
    return static_cast<int>(layout::BuiltInStations().size());
}

bool DevRoomHallStation(int index, runtime::DevRoomWorldStation& out)
{
    if (index < 0 || std::cmp_greater_equal(index, layout::BuiltInStations().size()))
    {
        return false;
    }
    const auto& src = layout::BuiltInStations()[static_cast<std::size_t>(index)];
    out = {};
    out.id = src.id;
    out.room = src.workbench_room;
    out.x = src.x;
    out.y = src.y;
    out.label = src.label;
    out.detail = src.detail;
    return true;
}

void RecordNearbyHUDPrompt(runtime::DevRoomHUDSnapshot& out, int px, int py, int tx, int ty,
                           const char* label, const char* detail, int station_index,
                           int& best_dist_sq)
{
    const int dx = tx - px;
    const int dy = ty - py;
    const int dist_sq = (dx * dx) + (dy * dy);
    constexpr int kPromptRadius = kStationPadHalfExtent + 1;
    if (std::abs(dx) <= kPromptRadius && std::abs(dy) <= kPromptRadius && dist_sq < best_dist_sq)
    {
        best_dist_sq = dist_sq;
        out.nearby_station_index = station_index;
        CopyText(out.nearby_label, sizeof(out.nearby_label), label);
        CopyText(out.nearby_detail, sizeof(out.nearby_detail), detail);
    }
}

void RecordNearbyHUDStation(runtime::DevRoomHUDSnapshot& out, const runtime::DevRoomHUDStation& dst,
                            int px, int py, int& best_dist_sq)
{
    RecordNearbyHUDPrompt(out, px, py, dst.x, dst.y, dst.label, dst.detail, out.station_count,
                          best_dist_sq);
}

void AppendGrandHallDoorways(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    for (const layout::DoorwaySpec& dw : layout::GrandHallDoorways())
    {
        if (out.doorway_count >= runtime::kDevRoomMaxHUDDoorways)
        {
            break;
        }
        runtime::DevRoomHUDDoorway& dst = out.doorways[out.doorway_count++];
        dst.x = dw.pos.x;
        dst.y = dw.pos.y;
        dst.target_room_id = dw.target_room_id;
        dst.accent_rgba = dw.accent_rgba;
        dst.is_return = false;
        dst.is_retail_preview = dw.is_retail_preview;
        CopyText(dst.label, sizeof(dst.label), dw.label);
        const auto* room = layout::FindRoomSpec(dw.target_room_id);
        const char* detail = room ? room->subtitle : "Step through the door";
        RecordNearbyHUDPrompt(out, px, py, dw.pos.x, dw.pos.y, dw.label, detail, -1, best_dist_sq);
    }
}

void AppendStations(runtime::DevRoomHUDSnapshot& out, std::span<const StationSpec> stations, int px,
                    int py, int& best_dist_sq)
{
    for (const auto& src : stations)
    {
        if (out.station_count >= runtime::kDevRoomMaxHUDStations)
        {
            break;
        }
        runtime::DevRoomHUDStation& dst = out.stations[out.station_count];
        dst.x = src.x;
        dst.y = src.y;
        dst.room = src.workbench_room;
        dst.is_modder = false;
        CopyText(dst.label, sizeof(dst.label), src.label);
        CopyText(dst.detail, sizeof(dst.detail), src.detail);
        RecordNearbyHUDStation(out, dst, px, py, best_dist_sq);
        ++out.station_count;
    }
}

void FillGrandHallHUDSnapshot(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    out.return_pad_x = (kPadX0 + kPadX1) / 2;
    out.return_pad_y = (kPadY0 + kPadY1) / 2;
    out.has_return_doorway = false;
    CopyText(out.room_name, sizeof(out.room_name), "Dark Chrysm Lab");
    CopyText(out.room_subtitle, sizeof(out.room_subtitle),
             "Follow the power lines to a test station");
    if (const layout::RoomRect* room = layout::RoomAt(px, py); room != nullptr)
    {
        out.active_wing = room->wing_index;
        CopyText(out.wing_name, sizeof(out.wing_name), room->name);
        out.wing_color = room->minimap_rgba;
    }
    else
    {
        CopyText(out.wing_name, sizeof(out.wing_name), "Dev Room");
        out.wing_color = layout::kColorControlAccent;
    }
    AppendStations(out, BuiltInStations(), px, py, best_dist_sq);

    AppendGrandHallDoorways(out, px, py, best_dist_sq);
    if (out.nearby_station_index < 0 && out.nearby_label[0] == '\0' &&
        layout::ReturnPadContains(px, py))
    {
        CopyText(out.nearby_label, sizeof(out.nearby_label), "Return Pad");
        CopyText(out.nearby_detail, sizeof(out.nearby_detail), "Press R to return to the field");
    }
}

void FillSubRoomHUDSnapshot(runtime::DevRoomHUDSnapshot& out, int px, int py, int& best_dist_sq)
{
    const int room_id = Runtime().fsm.ctx.active_room_id;
    out.active_room_id = room_id;
    out.return_wing = Runtime().fsm.ctx.return_wing;
    out.has_return_doorway = true;
    out.return_doorway_x = layout::kSubRoomReturnX;
    out.return_doorway_y = layout::kSubRoomReturnY;
    out.return_pad_x = layout::kSubRoomReturnX;
    out.return_pad_y = layout::kSubRoomReturnY;
    if (const layout::RoomSpec* spec = layout::FindRoomSpec(room_id); spec != nullptr)
    {
        out.active_wing = spec->home_wing;
        out.wing_color = spec->accent_rgba;
        CopyText(out.wing_name, sizeof(out.wing_name), spec->name);
        CopyText(out.room_name, sizeof(out.room_name), spec->name);
        CopyText(out.room_subtitle, sizeof(out.room_subtitle), spec->subtitle);
        AppendStations(out, spec->Stations(), px, py, best_dist_sq);
        for (const auto& npc : SanctuaryNpcs())
        {
            if (npc.room_id != room_id)
            {
                continue;
            }
            if (IsLectern(npc) && out.station_count < runtime::kDevRoomMaxHUDStations)
            {
                auto& marker = out.stations[out.station_count];
                marker.x = npc.x;
                marker.y = npc.y;
                marker.room = npc.workbench_room;
                CopyText(marker.label, sizeof(marker.label), npc.name);
                CopyText(marker.detail, sizeof(marker.detail), npc.greeting);
                RecordNearbyHUDStation(out, marker, px, py, best_dist_sq);
                ++out.station_count;
            }
            if (npc.enemy_slot < 0 || out.doorway_count >= runtime::kDevRoomMaxHUDDoorways)
            {
                continue;
            }
            const auto entrance = ChamberDoor(npc);
            auto& marker = out.doorways[out.doorway_count++];
            marker.x = entrance.x;
            marker.y = entrance.y;
            marker.target_room_id = room_id;
            marker.accent_rgba = spec->accent_rgba;
            CopyText(marker.label, sizeof(marker.label), npc.name);
            RecordNearbyHUDPrompt(out, px, py, entrance.x, entrance.y, npc.name,
                                  "Walk in to inspect or challenge", -1, best_dist_sq);
        }
    }
    else if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id); custom != nullptr)
    {
        out.active_wing = custom->home_wing;
        out.wing_color = custom->accent_rgba;
        CopyText(out.wing_name, sizeof(out.wing_name), custom->name);
        CopyText(out.room_name, sizeof(out.room_name), custom->name);
        CopyText(out.room_subtitle, sizeof(out.room_subtitle),
                 custom->subtitle != nullptr ? custom->subtitle : "Custom modder content room");
    }
    for (const auto& portal : s_portals)
    {
        out.doorways[out.doorway_count++] = portal;
        RecordNearbyHUDPrompt(out, px, py, portal.x, portal.y, portal.label, "Enter custom room",
                              -1, best_dist_sq);
    }
    if (out.doorway_count < runtime::kDevRoomMaxHUDDoorways)
    {
        runtime::DevRoomHUDDoorway& ret = out.doorways[out.doorway_count++];
        ret.x = layout::kSubRoomReturnX;
        ret.y = layout::kSubRoomReturnY;
        ret.target_room_id = layout::kGrandHallID;
        ret.accent_rgba = layout::kColorReturnBeacon;
        ret.is_return = true;
        CopyText(ret.label, sizeof(ret.label), "Return to Grand Hall");
    }
    RecordNearbyHUDPrompt(out, px, py, layout::kSubRoomReturnX, layout::kSubRoomReturnY,
                          "Return Doorway", "Step on pad to return to Grand Hall", -1,
                          best_dist_sq);
}

bool DevRoomHUDSnapshotQuery(runtime::DevRoomHUDSnapshot& out)
{
    constexpr int kDevHUDMaxDistSq = 1000;
    out = runtime::DevRoomHUDSnapshot{};
    if (!Runtime().state.enabled || g_GameMode != GAME_MODE_FIELD || g_GameAreaId != kDevRoomAreaID)
    {
        return false;
    }
    const int px = g_Game.members[0].pos.x.fixed >> kDevPositionFixedShift;
    const int py = g_Game.members[0].pos.y.fixed >> kDevPositionFixedShift;
    out.in_dev_room = true;
    out.phase = Runtime().fsm.phase;
    out.player_x = px;
    out.player_y = py;
    int best_dist_sq = kDevHUDMaxDistSq;
    if (Runtime().fsm.phase == layout::Phase::SubRoom)
    {
        FillSubRoomHUDSnapshot(out, px, py, best_dist_sq);
    }
    else
    {
        FillGrandHallHUDSnapshot(out, px, py, best_dist_sq);
    }
    const int room_id = Runtime().fsm.phase == layout::Phase::SubRoom
                            ? Runtime().fsm.ctx.active_room_id
                            : layout::kGrandHallID;
    for (const auto& station : s_stations)
    {
        if (out.station_count >= runtime::kDevRoomMaxHUDStations)
        {
            break;
        }
        out.stations[out.station_count] = station.hud;
        RecordNearbyHUDStation(out, station.hud, px, py, best_dist_sq);
        ++out.station_count;
    }
    DevRoomNpcSpec npc{};
    const int nearby_npc = SanctuaryInteraction(room_id, px, py, npc);
    if (nearby_npc >= 0)
    {
        out.has_nearby_npc = true;
        out.nearby_npc_index = nearby_npc;
        CopyText(out.nearby_npc_name, sizeof(out.nearby_npc_name), npc.name);
        CopyText(out.nearby_npc_role, sizeof(out.nearby_npc_role), npc.role);
    }
    return true;
}

runtime::DevRoomPhase DevRoomPhaseQuery()
{
    return Runtime().fsm.phase;
}

int DevRoomActiveRoomIDQuery()
{
    return Runtime().fsm.ctx.active_room_id;
}

int DevRoomRoomCountQuery()
{
    return static_cast<int>(layout::ContentRooms().size() + Runtime().registry.rooms.size());
}

bool DevRoomRoomInfoQuery(int index, runtime::DevRoomCustomRoom& out)
{
    if (index < 0)
    {
        return false;
    }
    const auto idx = static_cast<std::size_t>(index);
    if (idx < layout::ContentRooms().size())
    {
        const layout::RoomSpec& spec = layout::ContentRooms()[idx];
        out = {};
        out.id = spec.id;
        out.name = spec.name;
        out.subtitle = spec.subtitle;
        out.home_wing = spec.home_wing;
        out.workbench_room = spec.workbench_room;
        out.default_tab = spec.default_tab;
        out.accent_rgba = spec.accent_rgba;
        out.tile_color = spec.tile_color;
        return true;
    }
    const std::size_t custom_idx = idx - layout::ContentRooms().size();
    if (custom_idx < Runtime().registry.rooms.size())
    {
        out = Runtime().registry.rooms[custom_idx].value;
        return true;
    }
    return false;
}

} // namespace

bool DevRoomEnterRoom(int room_id)
{
    if (room_id == layout::kGrandHallID)
    {
        return DevRoomReturnToHall();
    }
    if (!RoomExists(room_id))
    {
        return false;
    }
    constexpr int kDevModderWingIndex = 8;
    int home_wing = kDevModderWingIndex;
    layout::GridPoint ret_pos{layout::kHubX, layout::kHubY};
    std::uint8_t ret_facing = layout::kFacingEast;
    if (const layout::DoorwaySpec* dw = layout::FindDoorwayForRoom(room_id); dw != nullptr)
    {
        home_wing = dw->home_wing;
        ret_pos = dw->return_pos;
        ret_facing = dw->return_facing;
    }
    else if (const runtime::DevRoomCustomRoom* custom = FindCustomRoom(room_id); custom != nullptr)
    {
        home_wing = custom->home_wing;
        if (const layout::DoorwaySpec* wing_dw = layout::FindDoorwayForWing(home_wing);
            wing_dw != nullptr)
        {
            ret_pos = wing_dw->return_pos;
            ret_facing = wing_dw->return_facing;
        }
    }
    return EnterSubRoomInPlace(room_id, home_wing, ret_pos, ret_facing);
}

namespace
{
// Starting from a pedestal can leave a moving camera with zero speed.
// The court gives the combat camera a stationary half-cell origin.
void StageSanctuaryArena()
{
    BookmarkBattlePreviewIfInDevRoom();
    ReleaseRoomActors();
    PlacePartyAtFixedCell(kHubX, kHubY);
    Area_InitMapRenderer();
    g_AreaCameraMoving = 0;
    g_EncounterAverageHeight = 0;
}

} // namespace

bool CycleStageProgram(int program, int x, int y, char* result, std::size_t cap)
{
    if (program == kLightBankCycle)
    {
        auto& lights = Runtime().state.lab_lighting;
        lights = lights == LabLighting::Mixed   ? LabLighting::Amber
                 : lights == LabLighting::Amber ? LabLighting::Chrysm
                                                : LabLighting::Mixed;
        WriteTileFaces(SanctuaryTiles(kGrandHallID, 0, lights));
        Area_InitMapRenderer();
        CopyText(result, cap,
                 lights == LabLighting::Amber    ? "Amber work lamps"
                 : lights == LabLighting::Chrysm ? "Chrysm pylons"
                                                 : "All lamp banks");
        return true;
    }
    if (program == kChrysmPulse && s_weather.slot >= 0)
    {
        const bool active = s_weather.effect == StageWeather::Effect::Pulse;
        s_weather.effect = active ? StageWeather::Effect::Motes : StageWeather::Effect::Pulse;
        s_weather.tick = 0;
        AnchorFieldActor(g_Actors[s_weather.slot], active ? kHubX : x, active ? kHubY : y);
        CopyText(result, cap, active ? "Pulse off" : "Chrysm pulse");
        return true;
    }
    if (program != kWeatherCycle)
    {
        return false;
    }
    if (s_weather.slot < 0)
    {
        if (!StartStageWeather(x, y, StageWeather::Effect::Rain))
        {
            return false;
        }
    }
    else if (s_weather.effect == StageWeather::Effect::Rain)
    {
        s_weather.effect = StageWeather::Effect::Snow;
    }
    else
    {
        ReleaseFieldActor(s_weather.slot);
        s_weather = {};
    }
    CopyText(result, cap,
             s_weather.slot < 0                               ? "Clear sky"
             : s_weather.effect == StageWeather::Effect::Snow ? "Snow"
                                                              : "Rain");
    return true;
}

// Retail scripted battles promote a field actor tagged with the enemy's
// formation index. Other encounters use the regular preview route.
bool ChallengeSanctuaryBoss(int encounter, int area)
{
    const auto npcs = SanctuaryNpcs();
    const auto it =
        std::ranges::find_if(npcs,
                             [encounter, area](const auto& npc)
                             {
                                 const auto& challenge = npc.choices.back();
                                 return npc.enemy_slot >= 0 &&
                                        challenge.action == runtime::DevRoomNpcAction::FightBoss &&
                                        challenge.param == encounter &&
                                        SanctuaryActorArea(npc.room_id) == area;
                             });
    if (it == npcs.end())
    {
        return false;
    }
    auto npc = *it;
    if (npc.room_id != ActiveMapRoomID())
    {
        return false;
    }
    if (!LoadEncounterBlockIntoRam(area))
    {
        return false;
    }
    const auto& battle = s_BattleEncounters[encounter];
    const auto role = ExhibitRole(npc);
    // A missing disc pose must leave the party and room intact for the regular preview route.
    Actor actor{};
    if (!role || !SelectNpcPose(actor, npc))
    {
        return false;
    }
    const auto delta = s_BattleScrollCellSteps[battle.scroll_dir];
    npc.x = kHubX + delta.x;
    npc.y = kHubY + delta.y;
    StageSanctuaryArena();
    InstallNpc(static_cast<std::size_t>(it - npcs.begin()), 0, npc, actor);
    constexpr u8 kBattleEntryType = 7;
    g_Actors[0].vars[3] = kBattleEntryType;
    g_Actors[0].fish_row = *role;
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, encounter);
    Game_BattleStartScripted(static_cast<u8>(encounter));
    return true;
}

bool LaunchSanctuaryGroup(int formation)
{
    const auto& group = ENCOUNTER_FORMATIONS[formation];
    const int count = static_cast<int>(
        std::ranges::count_if(group.enemies, [](u8 id) { return id < ENCOUNTER_ENEMY_COUNT; }));
    if (count == 0)
    {
        return false;
    }
    StageSanctuaryArena();
    const auto& leader = g_Game.members[0].pos;
    Game_BattleStartEncounter(leader.x.fixed, leader.y.fixed, BATTLE_ENC_RANDOM);
    // The Bestiary shows the entire formation. Random field rolls can drop
    // the selected creature, so use the retail offsets for the full group.
    int offset = count * (count - 1) / 2;
    for (std::size_t i = 0; i < std::size(group.enemies); ++i)
    {
        auto& enemy = g_EncounterEnemies[i];
        enemy.id = group.enemies[i];
        enemy.active = enemy.id < ENCOUNTER_ENEMY_COUNT;
        if (enemy.active)
        {
            const auto delta = s_EncounterEnemyOffsets[offset++];
            enemy.pos.x = g_EncounterOriginX + (5 << kDevPositionFixedShift) + delta.x;
            enemy.pos.y = g_EncounterOriginY + delta.y;
        }
    }
    g_EncounterPlacedEnemyCount = g_EncounterRolledEnemyCount = static_cast<u8>(count);
    Game_BattleStartScripted(0);
    return true;
}

void ClearSpawnedDevRoomNpcs()
{
    ReleaseRoomActors();
    s_stations.clear();
    s_portals.clear();
    s_gallery_page = 0;
}

void BindWorldServices(runtime::DevRoom& services)
{
    services.hall_station_count = &DevRoomHallStationCount;
    services.hall_station = &DevRoomHallStation;
    services.hud_snapshot = &DevRoomHUDSnapshotQuery;
    services.phase = &DevRoomPhaseQuery;
    services.active_room_id = &DevRoomActiveRoomIDQuery;
    services.room_count = &DevRoomRoomCountQuery;
    services.room_info = &DevRoomRoomInfoQuery;
    services.enter_room = &DevRoomEnterRoom;
    services.return_to_hall = &DevRoomReturnToHall;
}

bool RefillSandbox()
{
    if (Runtime().sandbox.step == SandboxStep::Idle || g_GameMode != GAME_MODE_BATTLE ||
        g_Battle.phase.mode == BATTLE_MODE_ENTRANCE || g_Battle.phase.mode == BATTLE_MODE_RESULT)
    {
        return false;
    }
    for (int i = 0; i < std::min<int>(g_Battle.party_count, PARTY_SLOT_COUNT); ++i)
    {
        auto& chr = g_Game.members[i].chr;
        chr.hp = chr.stats.max_hp;
        chr.ap = chr.stats.max_ap;
        chr.status &= ~STATUS_KO;
    }
    for (int i = 0; i < std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT); ++i)
    {
        auto& enemy = g_BattleEnemyBattlers[i];
        enemy.hp = enemy.stats.max_hp;
        enemy.ap = enemy.stats.max_ap;
        enemy.status &= ~STATUS_KO;
    }
    return true;
}

namespace
{
using runtime::SandboxKind;
using runtime::SandboxStage;

void ApplySandboxAura(const runtime::PreviewAura& aura)
{
    auto& receiver = g_BattleEnemyBattlers[0];
    receiver.status |= aura.status;
    switch (aura.flags)
    {
    case SceneAuraWardBarrier:
        receiver.turn.damage_flags.value |= BATTLER_DAMAGE_DEFENDING;
        break;
    case SceneAuraStanceFocus:
        if (!aura.hint)
        {
            receiver.focus_counter = 1;
        }
        else
        {
            receiver.turn.damage_flags.value |=
                aura.hint == 11 ? BATTLER_DAMAGE_LEARNING : BATTLER_DAMAGE_EXAMINING;
        }
        break;
    case SceneAuraStatBuff:
        receiver.stat_multipliers[aura.hint] = 1;
        break;
    case SceneAuraStatDebuff:
        receiver.stat_multipliers[0] = -1;
        break;
    case SceneAuraVulnCurse:
        receiver.turn.action_flags.value |= BATTLER_ACTION_HOLY_RESIST_ZERO;
        break;
    case SceneAuraVulnFire:
        receiver.turn.action_flags.value |= BATTLER_ACTION_FIRE_RESIST_ZERO;
        break;
    default:
        break;
    }
}

u8 SandboxTarget(int ability, bool enemy)
{
    const int flags = ability == runtime::kSandboxAttack ? static_cast<int>(ABILITY_AIM_ONE_ENEMY)
                                                         : g_Abilities[ability].targeting_flags;
    const bool enemy_side = ((flags & ABILITY_TARGET_FLAG_OPPONENT) != 0) != enemy;
    if (!(flags & ABILITY_TARGET_FLAG_ALL))
    {
        return enemy_side ? BATTLE_PARTY_CHARACTERS_COUNT : 0;
    }
    if ((flags & ABILITY_TARGET_FLAG_BOTH_SIDES) && !(flags & ABILITY_TARGET_FLAG_SELECT))
    {
        return BATTLE_TARGET_BOTH_SIDES;
    }
    return enemy_side ? BATTLE_TARGET_ENEMY_SIDE : BATTLE_TARGET_PARTY_SIDE;
}

// Keep the retail command, archive load, action animation and round-end handlers.
// One turn per round prevents a second actor from interrupting a loop.
void TickSandboxAction(const SandboxStage& stage)
{
    const bool enemy = stage.caster == runtime::kSandboxEnemy;
    const u8 caster = enemy ? BATTLE_PARTY_CHARACTERS_COUNT : 0;
    auto& step = Runtime().sandbox.step;
    const auto& phase = g_Battle.phase;
    if (!g_Battle.enemy_count || !g_Battle.party_count || step == SandboxStep::Finished)
    {
        return;
    }
    if (phase.mode == BATTLE_MODE_COMMANDS && phase.step == 0)
    {
        if ((stage.kind == SandboxKind::Ability || stage.kind == SandboxKind::EffectModule) &&
            step == SandboxStep::Watching)
        {
            // A low-level party must survive ordinary damage between practice rounds.
            if (stage.loop)
            {
                for (int i = 0; i < std::min<int>(g_Battle.party_count, PARTY_SLOT_COUNT); ++i)
                {
                    auto& hp = g_Game.members[i].chr.stats.max_hp;
                    hp = std::max<u16>(hp, 999);
                }
                for (int i = 0; i < std::min<int>(g_Battle.enemy_count, BATTLE_ENEMY_SLOT_COUNT);
                     ++i)
                {
                    auto& hp = g_BattleEnemyBattlers[i].stats.max_hp;
                    hp = std::max<u16>(hp, 9999);
                }
            }
            (void)RefillSandbox();
            g_Battle.flags |= BATTLE_STATE_COMMAND_ARMED;
            step = SandboxStep::Armed;
        }
        return;
    }
    if (stage.kind == SandboxKind::Aura && phase.mode == BATTLE_MODE_COMMANDS && phase.step >= 2)
    {
        ApplySandboxAura(runtime::kPreviewAuras[static_cast<std::size_t>(stage.effect)]);
        step = SandboxStep::Finished;
        return;
    }
    if (step == SandboxStep::Playing && phase.mode == BATTLE_MODE_ROUND_END)
    {
        RestoreSandboxSelection();
        step = stage.loop ? SandboxStep::Watching : SandboxStep::Finished;
        return;
    }
    if (step != SandboxStep::Armed)
    {
        return;
    }
    const bool effect_module = stage.kind == SandboxKind::EffectModule;
    const int ability_id = effect_module ? static_cast<int>(ABILITY_NOTING_111) : stage.effect;
    const u8 action = !effect_module && stage.effect == runtime::kSandboxAttack
                          ? BATTLE_ACTION_ATTACK
                          : BATTLE_ACTION_ABILITY;
    u8 target = SandboxTarget(ability_id, enemy);
    const bool revive =
        !effect_module &&
        (stage.effect == ABILITY_RAISE_DEAD || stage.effect == ABILITY_RESURRECT ||
         stage.effect == ABILITY_RAISE_DEAD_SKILL || stage.effect == ABILITY_RESURRECT_SKILL);
    if (revive)
    {
        target = enemy ? 0 : BATTLE_PARTY_CHARACTERS_COUNT;
    }
    if (phase.mode == BATTLE_MODE_TURN_SETUP && phase.step > 0)
    {
        g_Battle.flags &= ~BATTLE_STATE_COMMAND_ARMED;
        g_Battle.turn_cursor = 0;
        g_Battle.turn_count = 1;
        g_Battle.turn_order[0] = caster;
        if (!enemy)
        {
            auto& command = g_Game.members[0].u.turn.command;
            command.type = action;
            command.id = static_cast<u8>(ability_id);
            command.target = target;
        }
    }
    if (phase.mode != BATTLE_MODE_TURNS || phase.step != 0 || phase.sub_step != 1 ||
        g_Battle.active_battler != caster || !g_Battle.action)
    {
        return;
    }
    if (effect_module)
    {
        const int selection = runtime::SandboxEffectModuleSelection(stage.effect);
        if (selection <= 0)
        {
            return;
        }
        if (Runtime().sandbox.saved_selection < 0)
        {
            Runtime().sandbox.saved_selection = g_BattleActionSelection[ABILITY_NOTING_111];
        }
        g_BattleActionSelection[ABILITY_NOTING_111] = static_cast<u8>(selection);
    }
    if (revive)
    {
        if (enemy)
        {
            g_Game.members[0].chr.status |= STATUS_KO;
            g_Game.members[0].chr.hp = 0;
        }
        else
        {
            g_BattleEnemyBattlers[0].status |= STATUS_KO;
            g_BattleEnemyBattlers[0].hp = 0;
        }
    }
    if (!effect_module && stage.effect == ABILITY_ACCESSION)
    {
        // The command menu normally seeds the message panel. Accession shows
        // the disc form name before the queued event selects its text slot.
        Battle_SetSlotEvent(0, 1, 1, 0, 1, g_TextVariable14);
        const int form = stage.dragon < 0 ? DRAGON_FORM_TRYGON : stage.dragon;
        g_Battle.gene_count = 0;
        g_Battle.gene_ap_cost = 0;
        for (const auto gene : g_DragonFormRecipes[form - DRAGON_FORM_TRUE_KAISER])
        {
            if (gene < GENE_ID_COUNT)
            {
                g_Battle.genes[g_Battle.gene_count++] = gene;
                g_Battle.gene_ap_cost += g_GeneAPCosts[gene];
            }
        }
        auto& ryu = g_Game.members[0].chr;
        ryu.stats.max_ap = std::max<u16>(ryu.stats.max_ap, g_Battle.gene_ap_cost + 100);
        ryu.ap = ryu.stats.max_ap;
    }
    if (!effect_module &&
        (stage.effect == ABILITY_RESTORE_FORM || stage.effect == ABILITY_ACCESSION))
    {
        s_BattleBattlerTemplates[0] = g_Game.members[0];
        g_Battle.saved_party_count = g_Battle.party_count;
    }
    auto& ap = enemy ? g_BattleEnemyBattlers[0].ap : g_Game.members[0].chr.ap;
    ap = std::max<u16>(ap, g_Abilities[ability_id].cost);
    // Enemy AI chooses its action during TurnNextPick. Replace it only after that choice.
    g_Battle.action_type = action;
    g_Battle.action->type = action;
    g_Battle.action->ability_id = static_cast<u16>(ability_id);
    g_Battle.target_selector = target;
    if (enemy)
    {
        g_BattleEnemyBattlers[0].turn.command.target = target;
    }
    step = SandboxStep::Playing;
    core::Log::Info("dev", "Sandbox turn {}={} caster={} target={}",
                    effect_module ? "bmagic" : "ability", stage.effect, caster, target);
}

void LaunchSandbox(const SandboxStage& stage)
{
    if (stage.kind == SandboxKind::Menu || stage.kind == SandboxKind::Shop)
    {
        if (stage.kind == SandboxKind::Menu)
        {
            g_GameRequest = GAME_REQUEST_MENU;
        }
        else
        {
            // GAME_REQUEST_SHOP opens the party swap screen. The shop overlay
            // dispatches its merchant screen from step zero with a stock record.
            g_MenuFontParam = -2;
            g_ShopScreenType = 0;
            g_ShopStockParam = SHOP_MCNEIL_GENERAL;
            g_MenuStep = {};
            g_GameEntrySubstate = 0;
            g_GameMode = GAME_MODE_SHOP;
        }
        return;
    }
    if (stage.kind == SandboxKind::Field && stage.area == AREA_ID_ANGEL_TOWER_OUTSIDE)
    {
        // Use the seal chamber entrance after Garr's flashback. The ordinary
        // area warp centers the party on the exterior treasure balcony.
        SYS_ClearFlag(g_SceneFlags, 0x3D);
        SYS_ClearFlag(g_SceneFlags, 4);
        SYS_SetFlag(g_SceneFlags, 5);
        Game_RequestAreaChange(AREA_ID_ANGEL_TOWER_OUTSIDE, TO_COORD(72), TO_COORD(88),
                               AREA_ENTRY_MAP_LOADING | FACING_UP);
        g_GamePrevSelection = GAME_NONE;
        return;
    }
    // The retail arena owns backdrop, encounter data, lights and scripted actors.
    const auto kind = stage.encounter > 0    ? PendingKind::Encounter
                      : stage.formation >= 0 ? PendingKind::Formation
                                             : PendingKind::Warp;
    QueuePending(kind, stage.area, stage.formation, stage.encounter, 0);
    Runtime().pending.stage_preview = true;
    if (stage.encounter == BATTLE_ENC_GAIST)
    {
        for (u32 flag = 55; flag <= 58; ++flag)
        {
            SYS_SetFlag(g_SceneFlags, flag);
        }
    }
    if (stage.encounter == BATTLE_ENC_MYRIA || stage.encounter == BATTLE_ENC_DRAGON_LORD)
    {
        const bool myria = stage.encounter == BATTLE_ENC_MYRIA;
        Game_RequestAreaChange(static_cast<u16>(stage.area),
                               myria ? TO_COORD(22) : TO_COORD_HALF(32),
                               myria ? TO_COORD(18) : TO_COORD_HALF(38),
                               static_cast<u8>(AREA_ENTRY_MAP_LOADING | (myria ? 0 : 9)));
        g_GamePrevSelection = GAME_NONE;
        if (myria)
        {
            g_GameEntryMode = GAME_NONE;
            g_GameRequestType = GAME_NONE;
        }
    }
}

void PrepareSandboxChapter(const SandboxStage& stage)
{
    int chapter = -1;
    switch (stage.area)
    {
    case AREA_ID_ANGEL_TOWER_OUTSIDE:
    case AREA_ID_CLIFF_GAIST:
        chapter = SCENARIO_JUNK_TOWN;
        break;
    case AREA_ID_ZIG_BOAT_ARRIVAL:
        chapter = SCENARIO_SHISU;
        break;
    case AREA_ID_MYRIA_STATION_MYRIA_FIGHT:
        chapter = SCENARIO_MYRIA_STATION;
        break;
    case AREA_ID_EDEN_TEEPO_FIGHT:
        chapter = SCENARIO_DESERT_OF_DEATH;
        break;
    default:
        return;
    }
    g_ScenarioState.scenario_id = static_cast<s8>(chapter);
    g_ScenarioState.step = 0;
    g_ScenarioState.sub_step = 0;
    g_SceneFlags = reinterpret_cast<u32*>(g_SaveData.scene_flag_rows[chapter]);
    Scene_LoadOverlay();
}

} // namespace

void RestoreSandboxSelection()
{
    int& saved = Runtime().sandbox.saved_selection;
    if (saved >= 0)
    {
        g_BattleActionSelection[ABILITY_NOTING_111] = static_cast<u8>(saved);
        saved = -1;
    }
}

void TickSandbox()
{
    auto& step = Runtime().sandbox.step;
    const auto& stage = Runtime().sandbox.stage;
    if (g_GameMode == GAME_MODE_BATTLE)
    {
        Runtime().sandbox.entered_battle = true;
        if (g_Battle.phase.mode == BATTLE_MODE_RESULT)
        {
            RestoreSandboxSelection();
            step = SandboxStep::Return;
        }
        else if (stage.kind == SandboxKind::Ability || stage.kind == SandboxKind::EffectModule ||
                 stage.kind == SandboxKind::Aura)
        {
            TickSandboxAction(stage);
        }
        return;
    }
    if (Runtime().sandbox.entered_battle)
    {
        RestoreSandboxSelection();
        step = SandboxStep::Return;
        return;
    }
    if (!FieldIdle() || !EMI_IsReady())
    {
        return;
    }
    const auto id = static_cast<u8>(stage.caster);
    switch (step)
    {
    case SandboxStep::Chapter:
        PrepareSandboxChapter(stage);
        step = stage.caster >= 0 ? SandboxStep::PartyCode : SandboxStep::Launch;
        break;
    case SandboxStep::PartyCode:
        EMI_PartyLoadCode(id, GAME_NONE, GAME_NONE);
        step = SandboxStep::PartyArt;
        break;
    case SandboxStep::PartyArt:
        EMI_PartyLoad(id, GAME_NONE, GAME_NONE, EMI_FAMILY_PL);
        step = SandboxStep::Launch;
        break;
    case SandboxStep::Launch:
        if (stage.caster >= 0)
        {
            g_Game.party_size = 1;
            for (auto& order : g_SaveData.party.order)
            {
                std::ranges::fill(order, GAME_NONE);
                order[0] = id;
            }
            Party_BattlersBuild(PARTY_ORDER_FIELD);
            Party_LoadPalettes();
            (void)DevRoomHealParty();
            (void)DevRoomUnlockGenes();
        }
        LaunchSandbox(stage);
        step = SandboxStep::Watching;
        break;
    default:
        break;
    }
}

} // namespace bof3::detail
