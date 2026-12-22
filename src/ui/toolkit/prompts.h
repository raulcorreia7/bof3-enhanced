#pragma once

#include "engine/input/keybindings.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

enum class Device : std::uint8_t
{
    Keyboard,
    PlayStation,
    Xbox,
    Switch,
};

struct Chip
{
    std::string text;
    Color32 color = 0;
    bool keycap = false;
    int game_symbol_index = -1;
    std::string game_label;
};

[[nodiscard]] Chip PadChip(Device device, runtime::PadToken token);
[[nodiscard]] Chip KeyChip(std::string_view name);
[[nodiscard]] std::vector<Chip> NavChips(NavKey key, Device device);
[[nodiscard]] std::vector<Chip> BindingChips(const runtime::Keybindings& bindings,
                                             runtime::InputAction action, Device device);
[[nodiscard]] std::vector<Chip> SpecChips(std::string_view spec, Device device);

struct HintSpec
{
    const char* label = "";
    std::array<NavKey, 2> nav{NavKey::Count, NavKey::Count};
    runtime::InputAction action = runtime::InputAction::Count;
    const char* literal = nullptr;
};

inline constexpr std::array<HintSpec, 5> kMenuHints = {{
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Move", {NavKey::Up, NavKey::Down}},
    {"Tabs", {NavKey::TabPrev, NavKey::TabNext}},
    {"Change", {NavKey::Left, NavKey::Right}},
}};
inline constexpr HintSpec kSearchHint{"Search", {NavKey::Search, NavKey::Count}};

inline constexpr std::array<HintSpec, 3> kRewindHints = {{
    {"Scrub", {NavKey::Left, NavKey::Right}},
    {"Resume here", {NavKey::Confirm, NavKey::Count}},
    {"Cancel", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 2> kPauseHints = {{
    {"Resume", {NavKey::Count, NavKey::Count}, runtime::InputAction::Pause},
    {"Menu", {NavKey::Count, NavKey::Count}, runtime::InputAction::Menu},
}};
inline constexpr std::array<HintSpec, 3> kRadialHints = {{
    {"Close", {NavKey::Count, NavKey::Count}, runtime::InputAction::Radial},
    {"Slot", {NavKey::TabPrev, NavKey::TabNext}},
    {"Step", {NavKey::Left, NavKey::Right}},
}};
inline constexpr std::array<HintSpec, 6> kGridHints = {{
    {"Load/Save", {NavKey::Confirm, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Save", {NavKey::Search, NavKey::Count}},
    {"Delete", {NavKey::Secondary, NavKey::Count}},
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Action", {NavKey::TabPrev, NavKey::TabNext}},
}};
inline constexpr std::array<HintSpec, 4> kPickerHints = {{
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Folder", {NavKey::Count, NavKey::Count}, runtime::InputAction::Count, "F"},
    {"Exit", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 4> kPickerSuccessHints = {{
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Folder", {NavKey::Count, NavKey::Count}, runtime::InputAction::Count, "F"},
    {"Continue", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 2> kPickerPathHints = {{
    {"Confirm", {NavKey::Confirm, NavKey::Count}},
    {"Cancel", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 3> kPickerSheetHints = {{
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Back", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 2> kFatalHints = {{
    {"Close", {NavKey::Confirm, NavKey::Count}},
    {"Exit", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 3> kUpdateModalHints = {{
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Later", {NavKey::Back, NavKey::Count}},
}};

[[nodiscard]] std::vector<Chip> HintChips(const HintSpec& hint,
                                          const runtime::Keybindings& bindings, Device device);

[[nodiscard]] float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size,
                               const ui::UITheme* ui_theme = nullptr);
float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const ui::UITheme* ui_theme = nullptr);

Rect DrawHints(const Canvas& c, const Rect& area, float size, std::span<const HintSpec> hints,
               const runtime::Keybindings& bindings, Device device, bool draw = true,
               const ui::UITheme* ui_theme = nullptr);

}
