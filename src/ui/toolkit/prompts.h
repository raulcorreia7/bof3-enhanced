#pragma once

#include "engine/input/keybindings.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/theme.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ui
{

enum class NavKey : std::uint8_t
{
    Up,
    Down,
    Left,
    Right,
    Confirm,
    Back,
    TabPrev,
    TabNext,
    First,
    Last,
    Secondary,
    Search,
    CoarsePrev,
    CoarseNext,
    Count,
};

constexpr std::size_t kNavKeyCount = static_cast<std::size_t>(NavKey::Count);

using NavMask = std::uint16_t;

[[nodiscard]] constexpr NavMask Bit(NavKey k)
{
    return static_cast<NavMask>(1U << static_cast<unsigned>(k));
}

struct NavBinding
{
    PadToken pad = PadToken::None;
    std::string_view key;
    std::string_view alt;
};

inline constexpr std::array<NavBinding, kNavKeyCount> kNavBindings = {{
    {PadToken::DpadUp, "Up", {}},
    {PadToken::DpadDown, "Down", {}},
    {PadToken::DpadLeft, "Left", {}},
    {PadToken::DpadRight, "Right", {}},
    {PadToken::South, "Return", "Space"},
    {PadToken::East, "Escape", "Backspace"},
    {PadToken::LeftShoulder, "Q", "PageUp"},
    {PadToken::RightShoulder, "E", "PageDown"},
    {PadToken::None, "Home", {}},
    {PadToken::None, "End", {}},
    {PadToken::West, "Delete", {}},
    {PadToken::North, "/", {}},
    {PadToken::LeftTrigger, {}, {}},
    {PadToken::RightTrigger, {}, {}},
}};

inline constexpr NavMask kNavDirections =
    Bit(NavKey::Up) | Bit(NavKey::Down) | Bit(NavKey::Left) | Bit(NavKey::Right);

[[nodiscard]] NavMask SampleNav(const PadDeviceState& pad, const bool* keys, int key_count,
                                float deadzone);

class NavInput
{
public:
    static constexpr std::size_t kRepeatKeyCount = 6U;

    [[nodiscard]] NavMask Update(NavMask held, float dt);
    [[nodiscard]] int StepMultiplier(NavMask fired) const noexcept;
    void Rearm(NavMask held);
    void Rearm();

private:
    NavMask m_prev = 0;
    NavMask m_blocked = 0;
    std::array<float, kRepeatKeyCount> m_timer{};
    std::array<int, kRepeatKeyCount> m_repeats{};
};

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

[[nodiscard]] Chip PadChip(Device device, PadToken token);
[[nodiscard]] Chip KeyChip(std::string_view name);
[[nodiscard]] std::vector<Chip> NavChips(NavKey key, Device device);
[[nodiscard]] std::vector<Chip> BindingChips(const Keybindings& bindings, InputAction action,
                                             Device device);
[[nodiscard]] std::vector<Chip> SpecChips(std::string_view spec, Device device);

struct HintSpec
{
    const char* label = "";
    std::array<NavKey, 2> nav{NavKey::Count, NavKey::Count};
    InputAction action = InputAction::Count;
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
    {"Resume", {NavKey::Count, NavKey::Count}, InputAction::Pause},
    {"Menu", {NavKey::Count, NavKey::Count}, InputAction::Menu},
}};
inline constexpr std::array<HintSpec, 3> kRadialHints = {{
    {"Close", {NavKey::Count, NavKey::Count}, InputAction::Radial},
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
    {"Folder", {NavKey::Count, NavKey::Count}, InputAction::Count, "F"},
    {"Exit", {NavKey::Back, NavKey::Count}},
}};
inline constexpr std::array<HintSpec, 4> kPickerSuccessHints = {{
    {"Move", {NavKey::Left, NavKey::Right}},
    {"Select", {NavKey::Confirm, NavKey::Count}},
    {"Folder", {NavKey::Count, NavKey::Count}, InputAction::Count, "F"},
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

[[nodiscard]] std::vector<Chip> HintChips(const HintSpec& hint, const Keybindings& bindings,
                                          Device device);

[[nodiscard]] float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size,
                               const theme::UITheme* ui_theme = nullptr);
float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const theme::UITheme* ui_theme = nullptr);

Rect DrawHints(const Canvas& c, const Rect& area, float size, std::span<const HintSpec> hints,
               const Keybindings& bindings, Device device, bool draw = true,
               const theme::UITheme* ui_theme = nullptr);

}
