#pragma once

#include "engine/settings/video_settings.h"
#include "sdk/runtime/dev_room.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace runtime
{
struct Keybindings;
} // namespace runtime

namespace ui
{
class Canvas;
enum class Device : std::uint8_t;
class Localization;
using NavMask = std::uint16_t;
struct OverlayState;
struct TextInputEvent;
struct UITheme;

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
    bool module = false;
    bool disabled = false;
    bool enemy = false;
    bool party = false;
    int extension = -1;
    int extension_record = -1;
    std::string label;
    std::string search{};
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
    std::string fit_buffer;
    runtime::DevRoomNpcDialog dialog{};
};

enum class DevRoomUIFocusState : std::uint8_t
{
    MapView = 0,
    ListPane,
    ActionPane,
};

struct SandboxPreview
{
    runtime::SandboxStage stage{};
    std::vector<std::uint8_t> bookmark;
    std::optional<runtime::VideoSettings> comparison;
    int caster = 0;
    int encounter = 0;
    int area = -1;
    int formation = -1;
    std::uint64_t started = 0;
    bool loop = false;
    std::size_t replay_offset = 0;
    unsigned replay_index = 0;
    bool replay_started = false;
};

struct DevRoomState
{
    SandboxPreview preview;
    std::vector<std::pair<std::size_t, std::string>> sprite_packs;
    std::size_t active_extensions = 0;
    std::vector<std::string> render_controls;
    bool initialized = false;
    DevRoomUIFocusState focus_state = DevRoomUIFocusState::MapView;
    int map_room = static_cast<int>(DevRoomRoom::Arena);
    int tab = static_cast<int>(DevRoomTab::Areas);
    std::string search;
    int list_cursor = 0;
    int list_scroll = 0;
    int action_cursor = 0;

    [[nodiscard]] bool InMapView() const noexcept
    {
        return focus_state == DevRoomUIFocusState::MapView;
    }

    [[nodiscard]] bool InActionPane() const noexcept
    {
        return focus_state == DevRoomUIFocusState::ActionPane;
    }

    void EnterMapView() noexcept { focus_state = DevRoomUIFocusState::MapView; }

    void EnterListPane() noexcept { focus_state = DevRoomUIFocusState::ListPane; }

    void EnterActionPane() noexcept { focus_state = DevRoomUIFocusState::ActionPane; }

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
                                 OverlayState& ov);
void DrawDevRoom(const Canvas& c, const DevRoomState& st, Device device,
                 const runtime::Keybindings& bindings, const ui::UITheme& ui_theme);

} // namespace ui
