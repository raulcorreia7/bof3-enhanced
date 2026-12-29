#pragma once

// Pure-C++ layout, geometry, room/NPC table accessors, and explicit state machines
// for the Breath of Fire III Developer Sanctuary (Area 190).
// Kept free of decomp globals so unit tests can exercise every invariant directly.

#include "sdk/runtime/dev_room.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>

namespace bof3::detail
{

using Phase = runtime::DevRoomPhase;
bool ValidSandboxStage(const runtime::SandboxStage&, int areas, int encounters) noexcept;

// ---- Map geometry and room identifiers ---------------------------------------

inline constexpr int kAreaID = 190;
inline constexpr int kMapWidth = 100;
inline constexpr int kMapHeight = 80;
inline constexpr int kGrandHallID = runtime::kDevRoomGrandHallID;
inline constexpr int kCustomRoomIDBase = runtime::kDevRoomCustomIDBase;
inline constexpr int kBuiltInWingCount = 9;
inline constexpr int kBuiltInContentRoomCount = 12;
static_assert(kBuiltInContentRoomCount <= runtime::kDevRoomMaxHUDDoorways);
inline constexpr int kMaxRoomStations = 4;

inline constexpr int kHubX = 50;
inline constexpr int kHubY = 40;
inline constexpr int kPadX0 = 48;
inline constexpr int kPadX1 = 53;
inline constexpr int kPadY0 = 39;
inline constexpr int kPadY1 = 42;
inline constexpr int kStationPadHalfExtent = 1; // 3x3 walkable pad around each station anchor.

inline constexpr int kSubRoomX0 = 30;
inline constexpr int kSubRoomY0 = 24;
inline constexpr int kSubRoomX1 = 70;
inline constexpr int kSubRoomY1 = 56;
inline constexpr int kSubRoomSpawnX = 50;
inline constexpr int kSubRoomSpawnY = 48;
inline constexpr int kSubRoomReturnX = 50;
inline constexpr int kSubRoomReturnY = 53;

// Field actors use the eight-way guest facing codes, including diagonal poses.
inline constexpr std::uint8_t kFacingNorth = 1U;
inline constexpr std::uint8_t kFacingSouth = 5U;
inline constexpr std::uint8_t kFacingEast = 3U;
inline constexpr std::uint8_t kFacingWest = 7U;

inline constexpr std::uint16_t kTileWall = 1;
inline constexpr std::uint16_t kTileCorridor = 2;
inline constexpr std::uint16_t kTilePad = 3;
inline constexpr std::uint16_t kTileStation = 4;
inline constexpr std::uint16_t kTileWingBase = 5;
inline constexpr std::uint16_t kTileWingMax = 13;
inline constexpr std::uint16_t kTileDoorway = 14;
inline constexpr std::uint16_t kTileReturnDoorway = 15;
inline constexpr std::uint16_t kTileSubRoomFloor = 16;
inline constexpr std::uint16_t kTileCarpet = 17;
inline constexpr std::uint16_t kTileWalkway = 18;
inline constexpr std::uint16_t kTileColumn = 19;
inline constexpr std::uint16_t kTileArena = 20;

// Stable IDs for the built-in Sanctuary rooms.
inline constexpr int kRoomCombatLab = 1;
inline constexpr int kRoomSpellVfxLab = 2;
inline constexpr int kRoomPartyArmoryLab = 3;
inline constexpr int kRoomSpriteGallery = 4;
inline constexpr int kRoomRenderCameraLab = 5;
inline constexpr int kRoomAudioReverbLab = 6;
inline constexpr int kRoomLocalizationUILab = 7;
inline constexpr int kRoomModderSandbox = 8;
inline constexpr int kRoomRetailPreview = 9;
inline constexpr int kRoomEnemyMenagerie = 10;
inline constexpr int kRoomDojo = 11;
inline constexpr int kRoomDarkLab = 12;

// ---- Wing colors and tile swatches -------------------------------------------

inline constexpr std::uint32_t kColorControlBlue = 0x4E89B8FFU;
inline constexpr std::uint32_t kColorControlAccent = 0x5FA8E0FFU;
inline constexpr std::uint32_t kColorWorldEmerald = 0x47A37DFFU;
inline constexpr std::uint32_t kColorWorldAccent = 0x58C79BFFU;
inline constexpr std::uint32_t kColorCombatRed = 0xC45B4BFFU;
inline constexpr std::uint32_t kColorCombatAccent = 0xE07463FFU;
inline constexpr std::uint32_t kColorArmoryAmber = 0xC99A3EFFU;
inline constexpr std::uint32_t kColorArmoryAccent = 0xE6B856FFU;
inline constexpr std::uint32_t kColorTrainingGreen = 0x67A857FFU;
inline constexpr std::uint32_t kColorTrainingAccent = 0x80C76DFFU;
inline constexpr std::uint32_t kColorVisualViolet = 0x8C6CC4FFU;
inline constexpr std::uint32_t kColorVisualAccent = 0xA98AE0FFU;
inline constexpr std::uint32_t kColorAudioTeal = 0x3FA5A5FFU;
inline constexpr std::uint32_t kColorAudioAccent = 0x54C4C4FFU;
inline constexpr std::uint32_t kColorScenarioOchre = 0xC77C43FFU;
inline constexpr std::uint32_t kColorScenarioAccent = 0xE0965EFFU;
inline constexpr std::uint32_t kColorModderCyan = 0x52B5D9FFU;
inline constexpr std::uint32_t kColorModderAccent = 0x6FD1F2FFU;
inline constexpr std::uint32_t kColorMenagerieMagenta = 0xB85284FFU;
inline constexpr std::uint32_t kColorMenagerieAccent = 0xD872A4FFU;
inline constexpr std::uint32_t kColorCorridorSlate = 0x535D6BFFU;
inline constexpr std::uint32_t kColorReturnBeacon = 0xE0EBF8FFU;

inline constexpr std::uint32_t kSwatchScenario = 0x03800000U;
inline constexpr std::uint32_t kSwatchCombat = 0x04800000U;
inline constexpr std::uint32_t kSwatchVisual = 0x05800000U;
inline constexpr std::uint32_t kSwatchAudio = 0x08800000U;
inline constexpr std::uint32_t kSwatchArmory = 0x09800000U;
inline constexpr std::uint32_t kSwatchWorld = 0x0A800000U;
inline constexpr std::uint32_t kSwatchTraining = 0x0B800000U;
inline constexpr std::uint32_t kSwatchControl = 0x0E800000U;
inline constexpr std::uint32_t kSwatchModder = 0x0F800000U;
inline constexpr std::uint32_t kSwatchMenagerie = 0x04800000U;

// ---- Declarative layout structs ----------------------------------------------

struct GridPoint
{
    int x = 0;
    int y = 0;

    [[nodiscard]] constexpr bool operator==(const GridPoint&) const noexcept = default;
};

struct RoomRect
{
    int x0;
    int y0;
    int x1;
    int y1;
    std::uint16_t tile;
    int wing_index;
    const char* name;
    std::uint32_t minimap_rgba;
};

struct DoorwaySpec
{
    int target_room_id;
    int home_wing;
    GridPoint pos;
    GridPoint return_pos;
    std::uint8_t return_facing;
    const char* label;
    std::uint32_t accent_rgba;
    bool is_retail_preview;
};

struct DevRoomNpcChoiceSpec
{
    const char* label = nullptr;
    runtime::DevRoomNpcAction action = runtime::DevRoomNpcAction::None;
    int param = 0;
};

// Private programs for the stage control action. Zero retains the weather stage.
enum StageProgram : int
{
    kWeatherCycle,
    kLightBankCycle,
    kChrysmPulse
};

enum class LabLighting
{
    Mixed,
    Amber,
    Chrysm
};

struct StationSpec
{
    const char* id;
    int x;
    int y;
    int workbench_room;
    int default_tab;
    const char* label;
    const char* detail;
    std::uint32_t accent_rgba;
    std::span<const DevRoomNpcChoiceSpec> shortcuts{};
};

struct RoomSpec
{
    int id;
    const char* slug;
    const char* name;
    const char* subtitle;
    int home_wing;
    int workbench_room;
    int default_tab;
    std::uint32_t accent_rgba;
    std::uint32_t tile_color;
    bool is_retail_preview;
    std::array<StationSpec, kMaxRoomStations> stations;
    int station_count;

    [[nodiscard]] constexpr std::span<const StationSpec> Stations() const noexcept
    {
        return std::span(stations).first(static_cast<std::size_t>(station_count));
    }
};

struct DevRoomNpcSpec
{
    const char* id;
    const char* name;
    const char* role;
    const char* greeting;
    int room_id;
    int x;
    int y;
    std::uint16_t scene_id;
    std::uint8_t animation;
    int workbench_room;
    int default_tab;
    std::array<DevRoomNpcChoiceSpec, runtime::kDevRoomMaxNpcChoices> choices;
    int choice_count;
    int enemy_slot = -1;
    std::uint8_t greeting_pose = 0;
};

struct DevRoomTestLoadoutSpec
{
    const char* name;
    int level;
    int hp;
    int ap;
    bool unlock_genes;
    bool status_kit;
};

inline constexpr int kNpcInteractRadius = 2;
inline constexpr int kScenarioTitleID = 16;
inline constexpr int kScenarioEndingID = 17;
inline constexpr int kAreaTitleIntroID = 31;
inline constexpr int kAreaEndGameSaveID = 199;

// ---- Static table accessors (defined in dev_room_world.cpp) ------------------

[[nodiscard]] std::span<const RoomRect> Rooms() noexcept;
[[nodiscard]] std::span<const RoomRect> OuterSouthCorridors() noexcept;
[[nodiscard]] std::span<const StationSpec> BuiltInStations() noexcept;
[[nodiscard]] std::span<const DoorwaySpec> GrandHallDoorways() noexcept;
[[nodiscard]] std::span<const GridPoint> ModderPedestalSlots() noexcept;
[[nodiscard]] std::span<const GridPoint> SubRoomCustomSlots() noexcept;
[[nodiscard]] std::span<const RoomSpec> ContentRooms() noexcept;
[[nodiscard]] std::span<const DevRoomNpcSpec> SanctuaryNpcs() noexcept;
[[nodiscard]] std::span<const DevRoomTestLoadoutSpec> TestLoadouts() noexcept;

// ---- Geometry and catalog lookup helpers -------------------------------------

[[nodiscard]] constexpr bool InRect(int x, int y, int x0, int y0, int x1, int y1) noexcept
{
    return x >= x0 && x < x1 && y >= y0 && y < y1;
}

[[nodiscard]] constexpr bool ReturnPadContains(int x, int y) noexcept
{
    return InRect(x, y, kPadX0, kPadY0, kPadX1, kPadY1);
}

[[nodiscard]] constexpr bool SubRoomContains(int x, int y) noexcept
{
    return InRect(x, y, kSubRoomX0, kSubRoomY0, kSubRoomX1, kSubRoomY1);
}

[[nodiscard]] constexpr bool SubRoomReturnDoorwayContains(int x, int y) noexcept
{
    return InRect(
        x, y, kSubRoomReturnX - kStationPadHalfExtent, kSubRoomReturnY - kStationPadHalfExtent,
        kSubRoomReturnX + kStationPadHalfExtent + 1, kSubRoomReturnY + kStationPadHalfExtent + 1);
}

[[nodiscard]] constexpr bool StationPadContains(const StationSpec& station, int x, int y) noexcept
{
    return InRect(x, y, station.x - kStationPadHalfExtent, station.y - kStationPadHalfExtent,
                  station.x + kStationPadHalfExtent + 1, station.y + kStationPadHalfExtent + 1);
}

[[nodiscard]] constexpr bool DoorwayContains(const DoorwaySpec& doorway, int x, int y) noexcept
{
    return x == doorway.pos.x && y == doorway.pos.y;
}

[[nodiscard]] constexpr bool IsValidCustomRoomID(int room_id) noexcept
{
    return room_id >= kCustomRoomIDBase;
}

[[nodiscard]] constexpr int EncodeAreaFormationParam(int area, int formation) noexcept
{
    return ((area & 0xFF) << 8) | (formation & 0xFF);
}

[[nodiscard]] constexpr int DecodeFormationArea(int param) noexcept
{
    return (param >> 8) & 0xFF;
}

[[nodiscard]] constexpr int DecodeFormationIndex(int param) noexcept
{
    return param & 0xFF;
}

[[nodiscard]] const RoomRect* RoomAt(int x, int y) noexcept;
[[nodiscard]] const RoomSpec* FindRoomSpec(int room_id) noexcept;
[[nodiscard]] const DoorwaySpec* FindDoorwayForWing(int wing_index) noexcept;
[[nodiscard]] const DoorwaySpec* FindDoorwayForRoom(int room_id) noexcept;
[[nodiscard]] const DoorwaySpec* FindDoorwayAt(int x, int y) noexcept;
inline constexpr std::size_t kGalleryPageSize = 8;
inline constexpr GridPoint kGalleryNext{50, 48};

[[nodiscard]] constexpr GridPoint GalleryBay(std::size_t index, bool portal) noexcept
{
    const int slot = static_cast<int>(index % kGalleryPageSize);
    return {34 + slot * 4 + (slot >= 4 ? 4 : 0), portal ? 48 : 36};
}

[[nodiscard]] GridPoint ResolveModderSlot(int auto_index) noexcept;
[[nodiscard]] GridPoint ResolveSubRoomModderSlot(int auto_index) noexcept;
[[nodiscard]] int BuiltInStationNear(int x, int y, int radius) noexcept;
[[nodiscard]] const DevRoomNpcSpec* FindNpcSpec(int index) noexcept;
[[nodiscard]] int SanctuaryInteraction(int room_id, int x, int y, DevRoomNpcSpec& out) noexcept;
[[nodiscard]] int FindNearbyNpc(int room_id, int px, int py,
                                int radius = kNpcInteractRadius) noexcept;
[[nodiscard]] GridPoint ClampToWalkableRoomCell(int room_id, int x, int y) noexcept;

[[nodiscard]] constexpr const char* PhaseName(Phase phase) noexcept
{
    switch (phase)
    {
    case Phase::Inactive:
        return "Inactive";
    case Phase::GrandHall:
        return "Grand Hall";
    case Phase::SubRoom:
        return "SubRoom";
    case Phase::BattlePreview:
        return "Battle Preview";
    case Phase::Transitioning:
        return "Transitioning";
    }
    return "Unknown";
}

// ---- Blocking-area / safe-entry gate predicate -------------------------------

struct DevRoomEntryGateInputs
{
    bool is_game_update_main = false;
    bool is_field_mode = false;
    int scenario_id = 0;
    int area_id = -1;
    std::uint32_t blocking_game_flags = 0U;
    std::uint32_t blocking_walk_flags = 0U;
    std::uint8_t area_scroll_mode = 0U;
    int scene_event_mode = 0;
    int area_request_id = 0;
};

[[nodiscard]] constexpr bool
CanSafelyEnterDevRoomFromField(const DevRoomEntryGateInputs& in) noexcept
{
    if (!in.is_game_update_main || !in.is_field_mode)
    {
        return false;
    }
    if (in.scenario_id == kScenarioTitleID || in.scenario_id == kScenarioEndingID)
    {
        return false;
    }
    if (in.area_id < 0 || in.area_id == kAreaTitleIntroID || in.area_id == kAreaEndGameSaveID ||
        in.area_id == kAreaID)
    {
        return false;
    }
    return in.blocking_game_flags == 0U && in.blocking_walk_flags == 0U &&
           in.area_scroll_mode == 0U && in.scene_event_mode == 0 && in.area_request_id == 0;
}

// ---- Explicit Dev Room state machine -----------------------------------------

struct Context
{
    int active_room_id = kGrandHallID;
    int target_room_id = kGrandHallID;
    int return_wing = -1;
    GridPoint return_position{kHubX, kHubY};
    std::uint8_t return_facing = kFacingEast;
    int return_field_area = -1;
    int return_field_x = 0;
    int return_field_y = 0;
    int return_field_z = 0;
    int saved_last_area_id = -1;
    int saved_last_x = 0;
    int saved_last_y = 0;
    std::uint8_t saved_last_cell_type = 0U;
    int battle_return_room_id = kGrandHallID;
    GridPoint battle_return_position{kHubX, kHubY};
    std::uint8_t battle_return_facing = kFacingEast;
    std::uint8_t return_field_facing = kFacingEast;
    bool return_pad_armed = false;
    int preview_area = -1;
};

struct Fsm
{
    Phase phase = Phase::Inactive;
    Phase next_phase = Phase::Inactive;
    Phase prev_phase = Phase::Inactive;
    Context ctx{};

    [[nodiscard]] bool IsInDevRoom() const noexcept;
    [[nodiscard]] bool CanTransitionTo(Phase target) const noexcept;
    bool TransitionTo(Phase target) noexcept;
    void Reset() noexcept;
    bool BeginEnterGrandHall(int field_area, int fx, int fy, int fz,
                             std::uint8_t facing = kFacingEast) noexcept;
    bool BeginEnterSubRoom(int room_id, int wing_index, GridPoint return_pos,
                           std::uint8_t return_facing) noexcept;
    bool BeginReturnToHall() noexcept;
    bool BeginBattlePreview(GridPoint current_pos, std::uint8_t facing) noexcept;
    bool BeginReturnFromBattle() noexcept;
    bool BeginExitToField() noexcept;
    bool CompleteTransition() noexcept;
    bool RollbackPending(bool in_dev_area) noexcept;
    [[nodiscard]] bool InvariantsHold() const noexcept;
};

enum class DevRoomLifecyclePhase : std::uint8_t
{
    Disabled = 0,
    Idle,
    Entering,
    GrandHall,
    SubRoom,
    BattlePreview,
    Returning,
};

enum class MapBuildState : std::uint8_t
{
    Unbuilt = 0,
    Ready,
};

enum class BattlePreviewState : std::uint8_t
{
    Inactive = 0,
    WaitingForBattle,
    Active,
};

struct WorkbenchRequestState
{
    enum class Kind : std::uint8_t
    {
        None = 0,
        Open,
    };

    Kind kind = Kind::None;
    int room = -1;
    int tab = -1;

    constexpr void Request(int target_room, int target_tab = -1) noexcept
    {
        kind = Kind::Open;
        room = target_room;
        tab = target_tab;
    }

    constexpr int TakeRoom() noexcept
    {
        if (kind == Kind::None)
        {
            return -1;
        }
        const int out = room;
        room = -1;
        kind = Kind::None;
        return out;
    }

    constexpr int TakeTab() noexcept
    {
        const int out = tab;
        tab = -1;
        return out;
    }

    constexpr void Reset() noexcept
    {
        kind = Kind::None;
        room = -1;
        tab = -1;
    }
};

struct StationLatchState
{
    int active_key = -1;

    [[nodiscard]] constexpr bool Latch(int key) noexcept
    {
        if (active_key == key)
        {
            return false;
        }
        active_key = key;
        return true;
    }

    constexpr void Clear() noexcept { active_key = -1; }
};

struct EntryBlockerSnapshot
{
    bool captured = false;
    std::uint32_t game_flags_masked = 0U;
    std::uint32_t walk_flags_masked = 0U;
    std::uint8_t scroll_mode = 0U;
    std::uint8_t scroll_step = 0U;
    std::uint8_t scene_event_mode = 0U;
    std::uint16_t encounter_steps = 0U;
    std::uint16_t last_encounter_steps = 0U;

    constexpr void Capture(std::uint32_t game_flags, std::uint32_t walk_flags,
                           std::uint8_t in_scroll_mode, std::uint8_t in_scroll_step,
                           std::uint8_t in_scene_event_mode, std::uint16_t in_encounter_steps,
                           std::uint16_t in_last_encounter_steps) noexcept
    {
        captured = true;
        game_flags_masked = game_flags;
        walk_flags_masked = walk_flags;
        scroll_mode = in_scroll_mode;
        scroll_step = in_scroll_step;
        scene_event_mode = in_scene_event_mode;
        encounter_steps = in_encounter_steps;
        last_encounter_steps = in_last_encounter_steps;
    }

    constexpr void Clear() noexcept { *this = {}; }
};

enum class PendingActionKind : std::uint8_t
{
    None = 0,
    Warp,
    Encounter,
    Formation,
    Join,
    Remove,
    Return,
};

struct DevRoomStateMachine
{
    bool enabled = false;
    bool menu_transition_armed = false;
    PendingActionKind pending_kind = PendingActionKind::None;
    Fsm fsm{};
    LabLighting lab_lighting = LabLighting::Mixed;
    MapBuildState map_state = MapBuildState::Unbuilt;
    BattlePreviewState battle_preview_state = BattlePreviewState::Inactive;
    int battle_preview_ticks = 0;
    WorkbenchRequestState workbench_request{};
    StationLatchState station_latch{};
    EntryBlockerSnapshot entry_blockers{};

    [[nodiscard]] constexpr bool IsMenuTransitionArmed() const noexcept
    {
        return menu_transition_armed;
    }

    constexpr void ArmMenuTransition() noexcept { menu_transition_armed = true; }

    constexpr void DisarmMenuTransition() noexcept { menu_transition_armed = false; }

    constexpr void SetPendingKind(PendingActionKind kind) noexcept { pending_kind = kind; }

    constexpr void ClearPendingKind() noexcept { pending_kind = PendingActionKind::None; }

    constexpr void SetEnabled(bool value) noexcept { enabled = value; }

    constexpr void BeginBattlePreviewWait() noexcept
    {
        battle_preview_state = BattlePreviewState::WaitingForBattle;
        battle_preview_ticks = 0;
    }

    constexpr void MarkBattlePreviewActive() noexcept
    {
        battle_preview_state = BattlePreviewState::Active;
    }

    [[nodiscard]] bool IsEntryAuthorized() const noexcept;
    bool RollbackPending(bool in_dev_area) noexcept;
    [[nodiscard]] bool CanEnterAreaFromWorld(int area_id) const noexcept;
    [[nodiscard]] DevRoomLifecyclePhase LifecyclePhase() const noexcept;
    [[nodiscard]] bool CanTransitionTo(DevRoomLifecyclePhase target) const noexcept;
    bool TransitionTo(DevRoomLifecyclePhase target) noexcept;
    void ResetWorldRoom() noexcept;
    void ResetAll() noexcept;
};

struct FieldLine
{
    GridPoint lead{-1, -1};
    GridPoint step;
};

inline constexpr int kMaxFieldStep = 64; // Area_IsStepTooHighAt
inline constexpr GridPoint kCardinalSteps[]{{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
using FieldSample = std::optional<int> (*)(int, int);
[[nodiscard]] FieldLine ClearStageLine(FieldLine line, int count, FieldSample floor,
                                       FieldSample height) noexcept;

// The two diagonals perpendicular to the camera leave the most room between sprites.
template <typename Floor>
[[nodiscard]] FieldLine ResolveFieldLine(GridPoint anchor, int width, int height, int count,
                                         Floor&& floor, bool fixed_lead = false) noexcept
{
    // At a Sanctuary doorway preserve the leader's bookmark and favor the
    // diagonal away from the raised south gate. Retail previews can move.
    const GridPoint start = fixed_lead ? anchor : GridPoint{};
    const GridPoint end =
        fixed_lead ? GridPoint{anchor.x + 1, anchor.y + 1} : GridPoint{width, height};
    const int side = fixed_lead ? 1 : -1;
    const GridPoint steps[]{{side, -side}, {-side, side}, {-1, 0}, {0, 1}, {1, 0}, {0, -1}};
    auto reachable = [&](GridPoint p, int z)
    {
        const auto next = floor(p.x, p.y);
        return next && std::abs(*next - z) <= kMaxFieldStep;
    };
    FieldLine best;
    int score = width + height + 32;
    for (int y = start.y; y < end.y; ++y)
    {
        for (int x = start.x; x < end.x; ++x)
        {
            int cost = std::abs(x - anchor.x) + std::abs(y - anchor.y);
            const auto base = cost < score ? floor(x, y) : std::nullopt;
            if (!base)
            {
                continue;
            }
            // Avoid an edge or a wall when a nearby clear patch exists.
            for (const GridPoint n : kCardinalSteps)
            {
                cost += reachable({x + n.x, y + n.y}, *base) ? 0 : 4;
            }
            for (const auto step : steps)
            {
                const bool diagonal = step.x != 0 && step.y != 0;
                const int rank = cost + (diagonal ? 0 : 3);
                if (rank >= score)
                {
                    break;
                }
                int z = *base;
                int slot = 1;
                for (; slot < count; ++slot)
                {
                    const GridPoint p{x + step.x * slot, y + step.y * slot};
                    const auto next = floor(p.x, p.y);
                    if (!next || std::abs(*next - z) > kMaxFieldStep ||
                        (diagonal && !reachable({p.x - step.x, p.y}, z) &&
                         !reachable({p.x, p.y - step.y}, z)))
                    {
                        break;
                    }
                    z = *next;
                }
                if (slot == count)
                {
                    best = {{x, y}, step};
                    score = rank;
                    break;
                }
            }
        }
    }
    return best;
}

// ---- Safe field cell resolver ------------------------------------------------

template <typename PassableFn>
[[nodiscard]] constexpr bool HasPassableNeighbor(int x, int y, int width, int height,
                                                 PassableFn&& passable_fn) noexcept
{
    for (const GridPoint d : kCardinalSteps)
    {
        const int nx = x + d.x;
        const int ny = y + d.y;
        if (nx >= 0 && ny >= 0 && nx < width && ny < height && passable_fn(nx, ny))
        {
            return true;
        }
    }
    return false;
}

template <typename PassableFn, typename IsExitFn>
[[nodiscard]] GridPoint SearchSafeRing(int anchor_x, int anchor_y, int width, int height,
                                       bool require_non_exit, bool require_neighbor,
                                       PassableFn&& passable_fn, IsExitFn&& is_exit_fn) noexcept
{
    const int max_r = (width > height ? width : height);
    for (int r = 0; r <= max_r; ++r)
    {
        for (int dy = -r; dy <= r; ++dy)
        {
            const int y = anchor_y + dy;
            if (y < 0 || y >= height)
            {
                continue;
            }
            for (int dx = -r; dx <= r; ++dx)
            {
                if (r > 0 && (dx != -r && dx != r && dy != -r && dy != r))
                {
                    continue;
                }
                const int x = anchor_x + dx;
                if (x < 0 || x >= width || !passable_fn(x, y))
                {
                    continue;
                }
                if (require_non_exit && is_exit_fn(x, y))
                {
                    continue;
                }
                if (require_neighbor && !HasPassableNeighbor(x, y, width, height, passable_fn))
                {
                    continue;
                }
                return {x, y};
            }
        }
    }
    return {-1, -1};
}

template <typename PassableFn, typename IsExitFn>
[[nodiscard]] GridPoint ResolveSafeFieldCell(int target_x, int target_y, int width, int height,
                                             PassableFn&& passable_fn,
                                             IsExitFn&& is_exit_fn) noexcept
{
    if (width <= 0 || height <= 0)
    {
        return {0, 0};
    }
    const int lo_x = width > 2 ? 1 : 0;
    const int hi_x = width > 2 ? (width - 2) : (width - 1);
    const int lo_y = height > 2 ? 1 : 0;
    const int hi_y = height > 2 ? (height - 2) : (height - 1);
    const int anchor_x = std::clamp(target_x, lo_x, hi_x);
    const int anchor_y = std::clamp(target_y, lo_y, hi_y);
    const int center_x = width / 2;
    const int center_y = height / 2;

    if (const GridPoint p =
            SearchSafeRing(anchor_x, anchor_y, width, height, true, true, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p =
            SearchSafeRing(anchor_x, anchor_y, width, height, true, false, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p =
            SearchSafeRing(center_x, center_y, width, height, true, false, passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    if (const GridPoint p = SearchSafeRing(center_x, center_y, width, height, false, false,
                                           passable_fn, is_exit_fn);
        p.x >= 0)
    {
        return p;
    }
    return {anchor_x, anchor_y};
}

} // namespace bof3::detail
