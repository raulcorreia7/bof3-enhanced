#pragma once

// Private internal header shared across dev_room.cpp, dev_room_world.cpp, and dev_room_catalog.cpp.

#include "games/bof3/dev/dev_room_layout.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/hooks.h"
#include "sdk/runtime/dev_room.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace bof3
{
struct EmiTocEntry;
}

namespace bof3::detail
{

inline constexpr int kDevRoomAreaID = kAreaID;
inline constexpr int kDevPositionFixedShift = 16;
inline constexpr int kDevAreaSafeCellFraction = 0x8000;
inline constexpr int kDevFormationSlots = 8;
inline constexpr int kDevForcedFormationWeight = 255;
inline constexpr int kDevPendingDeadlineTicks = 240;
inline constexpr int kDevDoorwayLatchBase = 1000;
inline constexpr int kDevReturnDoorLatchKey = 2000;

using PendingKind = PendingActionKind;

// Registrations retain the caller's identity for unregistration. The copied
// descriptor stays valid if the provider reuses its record buffer.
template <class T> struct Registration
{
    T value;
    const T* key;
};

struct RoomRegistry
{
    std::vector<Registration<runtime::DevRoomExtension>> extensions;
    std::vector<Registration<runtime::DevRoomWorldExtension>> world_extensions;
    std::vector<Registration<runtime::DevRoomCustomRoom>> rooms;
    std::vector<Registration<runtime::DevRoomCustomStation>> stations;
    bool dirty = false;
};

struct PendingAction
{
    PendingKind kind = PendingKind::None;
    int area = 0;
    int formation = 0;
    int encounter = 0;
    int character_id = 0;
    int ticks = 0;
    int return_x = 0;
    int return_y = 0;
    std::uint8_t return_facing = 0U;
    bool stage_preview = false;
    int saved_last_area_id = -1;
    int saved_last_x = 0;
    int saved_last_y = 0;
    std::uint8_t saved_last_cell_type = 0U;
};

enum class SandboxStep : std::uint8_t
{
    Idle,
    Chapter,
    PartyCode,
    PartyArt,
    Launch,
    Watching,
    Armed,
    Playing,
    Finished,
    Return
};

struct SandboxSession
{
    runtime::SandboxStage stage{};
    SandboxStep step = SandboxStep::Idle;
    DevRoomStateMachine bookmark{};
    int bgm = 0;
    bool entered_battle = false;
    int saved_selection = -1;
    ScopedHookSlot protection{};
};

struct DevRoomRuntime
{
    DevRoomStateMachine state{};
    SandboxSession sandbox{};
    Fsm& fsm = state.fsm;
    PendingAction pending{};
    int active_bgm_id = 1;
    bool loading_bgm = false;
    std::size_t scene_script_bytes = 0;
    BattleEntries chamber_cast{};
    RoomRegistry registry{};
};

struct CatalogEnemy
{
    int id = 0;
    int area = 0;
    int slot = 0;
    int formation = 0;
    int level = 0;
    int hp = 0;
    int ap = 0;
    int exp = 0;
    int zenny = 0;
    int power = 0;
    int defense = 0;
    int agility = 0;
    int intelligence = 0;
    char name[runtime::kDevRoomNameChars]{};
    char drop_name[runtime::kDevRoomNameChars]{};
};

struct CatalogAsset
{
    int area = 0;
    int size = 0;
    int entries = 0;
    int enemies = 0;
    char path[runtime::kDevRoomNameMax]{};
};

struct ScriptedEncounterRef
{
    int id;
    int area;
    const char* label;
    // Map cells, including half-cell origins. A missing origin uses a safe field spawn.
    double x = 0;
    double y = 0;
    // Vertical camera offset in world units for tall sprites and riding platforms.
    std::int16_t camera_y = 0;
    int scroll_mode = id;
};

// ---- Shared runtime & utility accessors (dev_room.cpp) -----------------------

[[nodiscard]] DevRoomRuntime& Runtime() noexcept;
[[nodiscard]] psx::IDiscSource*& DiscSource() noexcept;

void CopyText(char* dst, std::size_t cap, const char* src) noexcept;
[[nodiscard]] const runtime::DevRoomCustomRoom* FindCustomRoom(int room_id) noexcept;
[[nodiscard]] bool RoomExists(int room_id) noexcept;
[[nodiscard]] Phase ActiveMapPhase() noexcept;
[[nodiscard]] int ActiveMapRoomID() noexcept;
void ResetWorldRoomState() noexcept;
void SetPartyFixedPosition(int center_x, int center_y, int center_z);
void SetPartyFacing(std::uint8_t facing);
void ForceFieldPartyState();
void PlacePartyAtFixedCell(int x, int y);
[[nodiscard]] bool FieldDataLoaded() noexcept;
[[nodiscard]] bool FieldIdle() noexcept;
[[nodiscard]] bool SafeCellPassable(int x, int y, int width, int height) noexcept;
void PlacePartyOnSafeCell();
void PlacePartyForWarp();
void BookmarkBattlePreviewIfInDevRoom();
[[nodiscard]] bool LaunchInArenaEncounter(int encounter, int area);
[[nodiscard]] bool LaunchInArenaFormation(int area, int formation);
[[nodiscard]] bool QueueWarp(int area);
[[nodiscard]] bool QueueEncounter(int encounter);
[[nodiscard]] bool QueueFormation(int area, int formation);
[[nodiscard]] bool QueueCharacter(int index, PendingKind kind);
void QueuePending(PendingKind kind, int area, int formation, int encounter, int character_id);
[[nodiscard]] bool EnterWorldRoom();
[[nodiscard]] bool ExitWorldRoom();
[[nodiscard]] int TakeDevRoomOpenRequest();
[[nodiscard]] int TakeDevRoomOpenTabRequest();
void SetDevRoomEnabled(bool enabled);

// ---- World map, NPCs, stations, HUD (dev_room_world.cpp) ---------------------

[[nodiscard]] bool CycleStageProgram(int program, int x, int y, char* result, std::size_t cap);
[[nodiscard]] bool ChallengeSanctuaryBoss(int encounter, int area);
[[nodiscard]] bool LaunchSanctuaryGroup(int formation);
void ClearSpawnedDevRoomNpcs();
void SyncDevRoomNpcs(int room_id);
void EnforceDevRoomBounds();
[[nodiscard]] bool PrepareWorldRoomMap();
[[nodiscard]] bool RebuildActiveWorldRoomMap(int x, int y, std::uint8_t facing);
void UpdateWorldRoomStations();
[[nodiscard]] bool DevRoomEnterRoom(int room_id);
[[nodiscard]] bool DevRoomReturnToHall();
void BindWorldServices(runtime::DevRoom& services);

[[nodiscard]] bool CanSafelyEnterDevRoomFromField() noexcept;
[[nodiscard]] runtime::SandboxServices& SandboxAPI();
[[nodiscard]] bool SandboxActive();
void FinishSandbox();
void TickSandbox();
void PrepareDummyParty();

// ---- Catalog, disc scan, and state editors (dev_room_catalog.cpp) ------------

[[nodiscard]] std::optional<ScriptedEncounterRef> ScriptedCatalogEntry(int encounter) noexcept;
void StartScriptedPreview(const ScriptedEncounterRef& fight);
[[nodiscard]] bool LoadEncounterBlockIntoRam(int area);
[[nodiscard]] bool LoadSanctuaryArt(int room);
[[nodiscard]] bool InspectSanctuaryEnemy(int slot, runtime::DevRoomNpcAction action, char* result,
                                         std::size_t cap);
void ClearCatalogCaches();
void ResetPartySnapshot();
[[nodiscard]] bool DevRoomRestorePartySnapshot();
[[nodiscard]] bool DevRoomHealParty();
[[nodiscard]] bool DevRoomRefillPartyAp();
[[nodiscard]] bool DevRoomMaxZenny();
[[nodiscard]] bool DevRoomUnlockGenes();
[[nodiscard]] bool DevRoomGiveAllItems();
[[nodiscard]] bool DevRoomSetBgm(int bgm_id);
[[nodiscard]] bool DevRoomApplyTestLoadout(int loadout_index);
void GrantQuickTestKit();
void BindCatalogServices(runtime::DevRoom& services);

} // namespace bof3::detail
