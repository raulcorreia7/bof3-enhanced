#pragma once

#include "engine/input/keybindings.h"
#include "runtime/dev_room.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <cstdint>
#include <string>
#include <vector>

namespace runtime
{
}

namespace runtime
{
struct OverlayState;
} // namespace runtime

namespace ui
{
class Localization;

inline constexpr int kDevRoomVisibleRows = 12;

using DevRoomTab = runtime::DevRoomTab;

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

struct DevRoomNpcDialogState
{
    bool open = false;
    int cursor = 0;
    std::string feedback;
    runtime::DevRoomNpcDialog dialog{};
};

enum class DevRoomUiFocusState : std::uint8_t
{
    MapView = 0,
    ListPane,
    ActionPane,
};

struct DevRoomState
{
    bool initialized = false;
    DevRoomUiFocusState focus_state = DevRoomUiFocusState::MapView;
    int map_room = static_cast<int>(DevRoomRoom::Arena);
    int tab = static_cast<int>(DevRoomTab::Areas);
    std::string search;
    int list_cursor = 0;
    int list_scroll = 0;
    int action_cursor = 0;

    [[nodiscard]] bool InMapView() const noexcept
    {
        return focus_state == DevRoomUiFocusState::MapView;
    }

    [[nodiscard]] bool InActionPane() const noexcept
    {
        return focus_state == DevRoomUiFocusState::ActionPane;
    }

    void EnterMapView() noexcept { focus_state = DevRoomUiFocusState::MapView; }

    void EnterListPane() noexcept { focus_state = DevRoomUiFocusState::ListPane; }

    void EnterActionPane() noexcept { focus_state = DevRoomUiFocusState::ActionPane; }

    int formation_choice = 0;
    int target_character = 0;
    std::string result;
    DevRoomNpcDialogState npc_dialog{};

    std::vector<runtime::DevRoomArea> areas;
    std::vector<runtime::DevRoomEncounter> encounters;
    std::vector<runtime::DevRoomItem> items;
    std::vector<runtime::DevRoomAbility> abilities;
    std::vector<runtime::DevRoomShop> shops;
    std::vector<runtime::DevRoomMaster> masters;
    std::vector<runtime::DevRoomEnemy> enemies;
    std::vector<runtime::DevRoomActor> actors;
    std::vector<runtime::DevRoomFlag> flags;
    std::vector<runtime::DevRoomAsset> assets;

    std::vector<DevRoomRow> rows;
    std::vector<int> visible;
    std::vector<std::string> details;
    std::vector<DevRoomActionView> actions;
    const Localization* localization = nullptr;
};

void DevRoomInitState(DevRoomState& st, const runtime::DevRoom& svc);
void DevRoomOpenRoom(DevRoomState& st, int room, const runtime::DevRoom& svc);
void DevRoomOpenRoomAtTab(DevRoomState& st, int room, int tab, const runtime::DevRoom& svc);
void DevRoomScroll(DevRoomState& st, const runtime::DevRoom& svc, int delta);
[[nodiscard]] bool UpdateDevRoom(DevRoomState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                                 runtime::OverlayState& ov);
void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const runtime::Keybindings& bindings, const ui::UITheme& ui_theme);

} // namespace ui
