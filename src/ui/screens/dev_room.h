#pragma once

#include "engine/input/keybindings.h"
#include "runtime/dev_room.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <cstdint>
#include <string>
#include <vector>

namespace engine
{
struct OverlayState;
}

namespace engine::ui
{

inline constexpr int kDevRoomVisibleRows = 12;

using DevRoomTab = machine::DevRoomTab;

enum class DevRoomRoom : std::uint8_t
{
    Arena = 0,
    World,
    Bestiary,
    Inventory,
    Training,
    Count,
};

struct DevRoomRow
{
    int id = 0;
    int category = 0;
    int area = 0;
    int slot = 0;
    int formation = -1;
    int max_hp = 0;
    int max_ap = 0;
    bool synthetic = false;
    bool disabled = false;
    bool enemy = false;
    bool party = false;
    int extension = -1;
    int extension_record = -1;
    std::string label;
    std::string search;
};

struct DevRoomActionView
{
    int id = 0;
    bool choice = false;
    bool disabled = false;
    std::string label;
};

struct DevRoomState
{
    bool initialized = false;
    bool map_view = true;
    int map_room = static_cast<int>(DevRoomRoom::Arena);
    int tab = static_cast<int>(DevRoomTab::Areas);
    std::string search;
    int list_cursor = 0;
    int list_scroll = 0;
    bool action_focus = false;
    int action_cursor = 0;
    int formation_choice = 0;
    int target_character = 0;
    std::string result;

    std::vector<machine::DevRoomArea> areas;
    std::vector<machine::DevRoomEncounter> encounters;
    std::vector<machine::DevRoomItem> items;
    std::vector<machine::DevRoomAbility> abilities;
    std::vector<machine::DevRoomShop> shops;
    std::vector<machine::DevRoomMaster> masters;
    std::vector<machine::DevRoomEnemy> enemies;
    std::vector<machine::DevRoomActor> actors;
    std::vector<machine::DevRoomFlag> flags;
    std::vector<machine::DevRoomAsset> assets;

    std::vector<DevRoomRow> rows;
    std::vector<int> visible;
    std::vector<std::string> details;
    std::vector<DevRoomActionView> actions;
};

void DevRoomInitState(DevRoomState& st, const machine::DevRoom& svc);
void DevRoomOpenRoom(DevRoomState& st, int room, const machine::DevRoom& svc);
void DevRoomOpenRoomAtTab(DevRoomState& st, int room, int tab, const machine::DevRoom& svc);
void DevRoomScroll(DevRoomState& st, const machine::DevRoom& svc, int delta);
[[nodiscard]] bool UpdateDevRoom(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                                 OverlayState& ov);
void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const Keybindings& bindings, const theme::UITheme& ui_theme);

} // namespace engine::ui
