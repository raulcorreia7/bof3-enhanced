#include "engine/input/keybindings.h"

#include "compat/psx/pad/pad_bits.h"
#include "engine/core/fs/fs.h"
#include "engine/core/text/strings.h"
#include "engine/core/toml/toml.h"
#include "engine/settings/options.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr float kMaxStickThreshold = 0.95F;
constexpr float kMinTriggerThreshold = 0.05F;
constexpr ActionMask kLow16Mask = 0xFFFFU;

constexpr auto& kPad = psx::kDefaultPadBindings;

constexpr std::array<ActionSpec, kInputActionCount> kActionSpecs = {{
    {InputAction::Up, "up", kPad[0].key, "dpad_up, left_stick_up", "RetroArch / DuckStation", true},
    {InputAction::Down, "down", kPad[1].key, "dpad_down, left_stick_down",
     "RetroArch / DuckStation", true},
    {InputAction::Left, "left", kPad[2].key, "dpad_left, left_stick_left, right_stick_left",
     "RetroArch / DuckStation", true},
    {InputAction::Right, "right", kPad[3].key, "dpad_right, left_stick_right, right_stick_right",
     "RetroArch / DuckStation", true},
    {InputAction::Cross, "cross", kPad[4].key, "south", "RetroArch / PS1", true},
    {InputAction::Circle, "circle", kPad[5].key, "east", "RetroArch / PS1", true},
    {InputAction::Square, "square", kPad[6].key, "west", "RetroArch / PS1", true},
    {InputAction::Triangle, "triangle", kPad[7].key, "north", "RetroArch / PS1", true},
    {InputAction::L1, "l1", kPad[8].key, "left_shoulder", "Switch leader", true},
    {InputAction::R1, "r1", kPad[9].key, "right_shoulder, right_stick_left, right_stick_right",
     "RetroArch / camera turn", true},
    {InputAction::L2, "l2", kPad[10].key, "left_trigger", "RetroArch / SDL", true},
    {InputAction::R2, "r2", kPad[11].key, "right_trigger", "RetroArch / SDL", true},
    {InputAction::L3, "l3", kPad[12].key, "left_stick", "PS1 / SDL", true},
    {InputAction::R3, "r3", kPad[13].key, "right_stick", "PS1 / SDL", true},
    {InputAction::Start, "start", kPad[14].key, "start", "RetroArch / PS1", true},
    {InputAction::Select, "select", kPad[15].key, "back", "PlayStation / SDL", true},
    {InputAction::Menu, "menu", "Escape", "left_stick+right_stick", "RetroArch / Steam", false},
    {InputAction::Help, "help", "F1", "back+start", "Desktop / RetroArch", false},
    {InputAction::Radial, "radial", "G", "right_stick", "Quick radial menu", false},
    {InputAction::FastForward, "fast_forward", "Tab", "", "Fast-forward speed toggle/hold", false,
     ActionScope::Game},
    {InputAction::QuickSave, "quick_save", "F5", "", "Quick save active state slot", false},
    {InputAction::QuickLoad, "quick_load", "F9", "", "Quick load active state slot", false},
    {InputAction::PrevSlot, "prev_slot", "F2", "", "Previous save state slot", false},
    {InputAction::NextSlot, "next_slot", "F3", "", "Next save state slot", false},
    {InputAction::Rewind, "rewind", "F4", "", "Open rewind timeline bar", false},
    {InputAction::Fullscreen, "fullscreen", "F11, Alt+Return", "", "Toggle fullscreen display",
     false},
    {InputAction::Screenshot, "screenshot", "F12", "", "Save PNG screenshot", false},
    {InputAction::Pause, "pause", "P", "", "Toggle quick pause", false},
    {InputAction::SoftReset, "soft_reset", "Ctrl+R", "", "Soft reset game", false},
    {InputAction::FastForwardCycle, "fast_forward_cycle", "Shift+Tab", "",
     "Cycle fast-forward multiplier", false},
    {InputAction::MetricsHUD, "metrics_hud", "F8", "", "Cycle live metrics HUD mode", false},
    {InputAction::FastForwardHold, "fast_forward_hold", "", "left_stick", "Hold to fast-forward",
     false, ActionScope::Game},
    {InputAction::PocketGuide, "pocket_guide", "F6", "back+north",
     "Open in-overlay BOF3 Pocket Guide", false},
}};

constexpr std::array<PadChipSpec, 14> kPadInputChips = {{
    {psx::detail::kUp, "U", PadToken::DpadUp},
    {psx::detail::kDown, "D", PadToken::DpadDown},
    {psx::detail::kLeft, "L", PadToken::DpadLeft},
    {psx::detail::kRight, "R", PadToken::DpadRight},
    {psx::detail::kCross, "X", PadToken::South},
    {psx::detail::kCircle, "O", PadToken::East},
    {psx::detail::kSquare, "[]", PadToken::West},
    {psx::detail::kTriangle, "/\\", PadToken::North},
    {psx::detail::kL1, "L1", PadToken::LeftShoulder},
    {psx::detail::kR1, "R1", PadToken::RightShoulder},
    {psx::detail::kL2, "L2", PadToken::LeftTrigger},
    {psx::detail::kR2, "R2", PadToken::RightTrigger},
    {psx::detail::kSelect, "SL", PadToken::Back},
    {psx::detail::kStart, "ST", PadToken::Start},
}};

constexpr std::array<InputSettingSpec, 4> kInputSettingSpecs = {{
    {"left_deadzone", SettingClass::Comfort, kDefaultLeftDeadzone, 0.0F, kMaxStickThreshold,
     "Left stick dead zone before a direction engages"},
    {"left_diagonal", SettingClass::Comfort, kDefaultLeftDiagonal, 0.0F, kMaxStickThreshold,
     "Left stick off-axis threshold for diagonal directions"},
    {"right_deadzone", SettingClass::Comfort, kDefaultRightDeadzone, 0.0F, kMaxStickThreshold,
     "Right stick dead zone for L1/R1 camera turn"},
    {"trigger_threshold", SettingClass::Comfort, kDefaultTriggerThreshold, kMinTriggerThreshold,
     kMaxStickThreshold, "Analog trigger threshold for L2/R2"},
}};

struct TokenEntry
{
    std::string_view name;
    PadToken token = PadToken::None;
};

constexpr std::array<TokenEntry, kPadTokenCount - 1> kPadTokens = {{
    {"south", PadToken::South},
    {"east", PadToken::East},
    {"west", PadToken::West},
    {"north", PadToken::North},
    {"dpad_up", PadToken::DpadUp},
    {"dpad_down", PadToken::DpadDown},
    {"dpad_left", PadToken::DpadLeft},
    {"dpad_right", PadToken::DpadRight},
    {"left_shoulder", PadToken::LeftShoulder},
    {"right_shoulder", PadToken::RightShoulder},
    {"left_trigger", PadToken::LeftTrigger},
    {"right_trigger", PadToken::RightTrigger},
    {"left_stick", PadToken::LeftStick},
    {"right_stick", PadToken::RightStick},
    {"start", PadToken::Start},
    {"back", PadToken::Back},
    {"guide", PadToken::Guide},
    {"left_stick_up", PadToken::LeftStickUp},
    {"left_stick_down", PadToken::LeftStickDown},
    {"left_stick_left", PadToken::LeftStickLeft},
    {"left_stick_right", PadToken::LeftStickRight},
    {"right_stick_up", PadToken::RightStickUp},
    {"right_stick_down", PadToken::RightStickDown},
    {"right_stick_left", PadToken::RightStickLeft},
    {"right_stick_right", PadToken::RightStickRight},
}};

std::vector<std::string> SplitCsvOwned(std::string_view text)
{
    std::vector<std::string> out;
    for (const std::string_view part : core::string::SplitTrimmed(text, ','))
    {
        out.emplace_back(part);
    }
    return out;
}

std::size_t FindActionIndex(std::string_view name)
{
    for (const ActionSpec& spec : kActionSpecs)
    {
        if (spec.name == name)
        {
            return static_cast<std::size_t>(spec.action);
        }
    }
    return kInputActionCount;
}

bool ReadStringList(const toml::node& node, std::vector<std::string>& out)
{
    out.clear();
    if (const auto value = node.value<std::string>())
    {
        if (!value->empty())
        {
            out.push_back(*value);
        }
        return true;
    }
    const toml::array* list = node.as_array();
    if (list == nullptr)
    {
        return false;
    }
    for (const toml::node& item : *list)
    {
        const auto value = item.value<std::string>();
        if (!value)
        {
            return false;
        }
        if (!value->empty())
        {
            out.push_back(*value);
        }
    }
    return true;
}

bool ValidatePadBindings(std::string_view section, std::string_view action,
                         std::span<const std::string> specs, std::string& error)
{
    for (const std::string& spec : specs)
    {
        PadChord chord;
        if (!ParsePadChord(spec, chord))
        {
            error = "unknown gamepad binding \"" + spec + "\" in [" + std::string(section) + "] " +
                    std::string(action);
            return false;
        }
    }
    return true;
}

bool ParseBindingTable(const toml::table* table, std::string_view section,
                       std::array<std::vector<std::string>, kInputActionCount>& target,
                       bool validate_pad, std::string& error)
{
    if (table == nullptr)
    {
        return true;
    }
    for (const auto& [name, node] : *table)
    {
        const std::size_t index = FindActionIndex(name.str());
        if (index == kInputActionCount)
        {
            error = "unknown action [" + std::string(section) + "] " + std::string(name.str());
            return false;
        }
        if (!ReadStringList(node, target[index]))
        {
            error = "[" + std::string(section) + "] " + std::string(name.str()) +
                    " must be a string or list";
            return false;
        }
        if (validate_pad && !ValidatePadBindings(section, name.str(), target[index], error))
        {
            return false;
        }
    }
    return true;
}

bool HasCustomStickClick(const Keybindings& bindings)
{
    return std::ranges::any_of(
        kActionSpecs,
        [&](const ActionSpec& spec)
        {
            const auto& buttons = bindings.pad[static_cast<std::size_t>(spec.action)];
            return spec.action != InputAction::L3 && spec.action != InputAction::FastForwardHold &&
                   std::ranges::find(buttons, PadToken::LeftStick, ParsePadToken) != buttons.end();
        });
}

bool ReadStickFloat(const toml::table& table, const InputSettingSpec& spec, float& dst,
                    std::string& error)
{
    const toml::node* node = table.get(spec.key);
    if (node == nullptr)
    {
        return true;
    }
    const auto raw = node->value<double>();
    if (!raw)
    {
        error = "[input] " + std::string(spec.key) + " must be a number";
        return false;
    }
    const auto value = static_cast<float>(*raw);
    if (!std::isfinite(value) || value < spec.min_value || value > spec.max_value)
    {
        error = "[input] " + std::string(spec.key) + " is out of range";
        return false;
    }
    dst = value;
    return true;
}

bool ParseStickSettings(const toml::table* input, StickConfig& out, std::string& error)
{
    if (input == nullptr)
    {
        return true;
    }
    const std::array<float*, 4> fields = {&out.left_deadzone, &out.left_diagonal,
                                          &out.right_deadzone, &out.trigger_threshold};
    for (std::size_t i = 0; i < kInputSettingSpecs.size(); ++i)
    {
        if (!ReadStickFloat(*input, kInputSettingSpecs[i], *fields[i], error))
        {
            return false;
        }
    }
    return true;
}

void EvalLeftStick(const PadDeviceState& pad, const StickConfig& sticks,
                   std::array<bool, kPadTokenCount>& tokens)
{
    const float mag = std::hypot(pad.left_x, pad.left_y);
    if (mag < sticks.left_deadzone || mag <= 0.0F)
    {
        return;
    }
    const float nx = pad.left_x / mag;
    const float ny = pad.left_y / mag;
    const float ax = std::abs(nx);
    const float ay = std::abs(ny);
    bool horiz = ax >= sticks.left_diagonal;
    bool vert = ay >= sticks.left_diagonal;
    if (!horiz && !vert)
    {
        horiz = ax >= ay;
        vert = !horiz;
    }
    if (horiz)
    {
        tokens[static_cast<std::size_t>(nx < 0.0F ? PadToken::LeftStickLeft
                                                  : PadToken::LeftStickRight)] = true;
    }
    if (vert)
    {
        tokens[static_cast<std::size_t>(ny < 0.0F ? PadToken::LeftStickUp
                                                  : PadToken::LeftStickDown)] = true;
    }
}

void EvalRightStick(const PadDeviceState& pad, const StickConfig& sticks,
                    std::array<bool, kPadTokenCount>& tokens)
{
    const float mag = std::hypot(pad.right_x, pad.right_y);
    if (mag < sticks.right_deadzone || mag <= 0.0F)
    {
        return;
    }
    if (std::abs(pad.right_x) >= std::abs(pad.right_y))
    {
        tokens[static_cast<std::size_t>(pad.right_x < 0.0F ? PadToken::RightStickLeft
                                                           : PadToken::RightStickRight)] = true;
    }
    else
    {
        tokens[static_cast<std::size_t>(pad.right_y < 0.0F ? PadToken::RightStickUp
                                                           : PadToken::RightStickDown)] = true;
    }
}

std::array<bool, kPadTokenCount> EvaluatePadTokens(const PadDeviceState& pad,
                                                   const StickConfig& sticks)
{
    std::array<bool, kPadTokenCount> tokens = pad.buttons;
    EvalLeftStick(pad, sticks, tokens);
    EvalRightStick(pad, sticks, tokens);
    if (pad.left_trigger >= sticks.trigger_threshold)
    {
        tokens[static_cast<std::size_t>(PadToken::LeftTrigger)] = true;
    }
    if (pad.right_trigger >= sticks.trigger_threshold)
    {
        tokens[static_cast<std::size_t>(PadToken::RightTrigger)] = true;
    }
    return tokens;
}

bool ChordMatches(const PadChord& chord, const std::array<bool, kPadTokenCount>& flags,
                  bool require_all)
{
    if (chord.tokens.empty())
    {
        return false;
    }
    const auto is_set = [&](PadToken token) { return flags[static_cast<std::size_t>(token)]; };
    return require_all ? std::ranges::all_of(chord.tokens, is_set)
                       : std::ranges::any_of(chord.tokens, is_set);
}

void HideTokens(std::span<const PadToken> tokens, std::array<bool, kPadTokenCount>& hidden)
{
    for (const PadToken token : tokens)
    {
        hidden[static_cast<std::size_t>(token)] = true;
    }
}

bool ApplyShellChord(const PadChord& chord, const std::array<bool, kPadTokenCount>& tokens,
                     std::array<bool, kPadTokenCount>& hidden, bool multi_token)
{
    const bool is_multi = chord.tokens.size() >= 2U;
    if (is_multi != multi_token)
    {
        return false;
    }
    if (is_multi && chord.tokens[0] == PadToken::Guide &&
        tokens[static_cast<std::size_t>(PadToken::Guide)])
    {
        HideTokens(std::span<const PadToken>(chord.tokens).subspan(1), hidden);
    }
    if (!ChordMatches(chord, tokens, true))
    {
        return false;
    }
    if (!is_multi && ChordMatches(chord, hidden, false))
    {
        return false;
    }
    HideTokens(chord.tokens, hidden);
    return true;
}

void CollectShellAction(const std::vector<PadChord>& chords,
                        const std::array<bool, kPadTokenCount>& tokens, bool multi_token,
                        ActionMask action_bit, ActionMask& shell_active,
                        std::array<bool, kPadTokenCount>& hidden)
{
    for (const PadChord& chord : chords)
    {
        if (ApplyShellChord(chord, tokens, hidden, multi_token))
        {
            shell_active |= action_bit;
        }
    }
}

void CollectShellAndHidden(const std::array<std::vector<PadChord>, kInputActionCount>& pad_chords,
                           const std::array<bool, kPadTokenCount>& tokens, InputLayer layer,
                           ActionMask& shell_active, std::array<bool, kPadTokenCount>& hidden)
{
    const ActionMask allowed = ShellActionsForLayer(layer);
    for (const bool multi_token : {true, false})
    {
        for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i)
        {
            const ActionMask action_bit = ActionMask{1U} << i;
            if ((allowed & action_bit) != 0U)
            {
                CollectShellAction(pad_chords[i], tokens, multi_token, action_bit, shell_active,
                                   hidden);
            }
        }
    }
    if ((shell_active & ActionBit(InputAction::Radial)) != 0U)
    {
        constexpr std::array<PadToken, 4> kRightStick = {
            PadToken::RightStickUp,
            PadToken::RightStickDown,
            PadToken::RightStickLeft,
            PadToken::RightStickRight,
        };
        HideTokens(kRightStick, hidden);
    }
}

std::uint16_t
EvalRawGameButtons(const std::array<std::vector<PadChord>, kInputActionCount>& pad_chords,
                   const std::array<bool, kPadTokenCount>& tokens,
                   const std::array<bool, kPadTokenCount>& hidden, ActionMask keyboard_action_mask)
{
    auto raw_game = static_cast<std::uint16_t>(keyboard_action_mask & kLow16Mask);
    for (std::size_t i = 0; i < kPadButtonCount; ++i)
    {
        for (const PadChord& chord : pad_chords[i])
        {
            if (ChordMatches(chord, tokens, true) && !ChordMatches(chord, hidden, false))
            {
                raw_game = static_cast<std::uint16_t>(raw_game | (1U << i));
                break;
            }
        }
    }
    return raw_game;
}

std::uint16_t CancelOpposites(std::uint16_t pressed)
{
    constexpr std::uint16_t kUpDown = (1U << static_cast<std::size_t>(PadButton::Up)) |
                                      (1U << static_cast<std::size_t>(PadButton::Down));
    constexpr std::uint16_t kLeftRight = (1U << static_cast<std::size_t>(PadButton::Left)) |
                                         (1U << static_cast<std::size_t>(PadButton::Right));
    if ((pressed & kUpDown) == kUpDown)
    {
        pressed = static_cast<std::uint16_t>(pressed & ~kUpDown);
    }
    if ((pressed & kLeftRight) == kLeftRight)
    {
        pressed = static_cast<std::uint16_t>(pressed & ~kLeftRight);
    }
    return pressed;
}

std::array<ActionMask, 2> BuildShellLayerMasks() noexcept
{
    std::array<ActionMask, 2> masks{};
    constexpr auto kGame = static_cast<std::size_t>(InputLayer::Game);
    constexpr auto kOverlay = static_cast<std::size_t>(InputLayer::Overlay);
    for (const ActionSpec& spec : kActionSpecs)
    {
        if (spec.is_pad_button)
        {
            continue;
        }
        const ActionMask bit = ActionBit(spec.action);
        switch (spec.scope)
        {
        case ActionScope::Global:
            masks[kGame] |= bit;
            masks[kOverlay] |= bit;
            break;
        case ActionScope::Game:
            masks[kGame] |= bit;
            break;
        case ActionScope::Overlay:
            masks[kOverlay] |= bit;
            break;
        }
    }
    return masks;
}

} // namespace

ActionMask ShellActionsForLayer(InputLayer layer) noexcept
{
    static const auto s_masks = BuildShellLayerMasks();
    return s_masks[static_cast<std::size_t>(layer)];
}

InputRouter::InputRouter()
{
    Configure(DefaultKeybindings());
}

void InputRouter::Configure(const Keybindings& bindings)
{
    m_sticks = bindings.sticks;
    CompileChords(
        bindings.pad, PadToken::None, ParsePadToken, [](const std::string&) {}, m_pad_chords);
}

void InputRouter::SetLayer(InputLayer layer)
{
    if (m_layer == layer)
    {
        return;
    }
    const ActionMask next_allowed = ShellActionsForLayer(layer);
    const ActionMask prev_allowed = ShellActionsForLayer(m_layer);
    m_suppress_shell_on_switch = static_cast<ActionMask>(next_allowed & ~prev_allowed);
    if (m_layer == InputLayer::Overlay && layer == InputLayer::Game)
    {
        m_suppress_next_game = true;
    }
    m_layer = layer;
}

void InputRouter::SuppressCurrentHeld(ActionMask keyboard_action_mask, const PadDeviceState& pad)
{
    const auto tokens = EvaluatePadTokens(pad, m_sticks);
    ActionMask shell_active = keyboard_action_mask & ~((ActionMask{1U} << kPadButtonCount) - 1U);
    std::array<bool, kPadTokenCount> hidden{};
    CollectShellAndHidden(m_pad_chords, tokens, m_layer, shell_active, hidden);
    const std::uint16_t raw_game =
        EvalRawGameButtons(m_pad_chords, tokens, hidden, keyboard_action_mask);
    m_suppressed_game_bits = static_cast<std::uint16_t>(m_suppressed_game_bits | raw_game);
    m_suppressed_shell |= shell_active;
    m_recovery_spent = true;
}

bool InputRouter::MenuRecoveryFired(const PadDeviceState& pad, bool consumed, std::uint64_t now_ms)
{
    const bool held = pad.buttons[static_cast<std::size_t>(PadToken::Start)] &&
                      pad.buttons[static_cast<std::size_t>(PadToken::Back)];
    if (!held)
    {
        m_recovery_timing = false;
        m_recovery_spent = false;
        return false;
    }
    if (m_recovery_spent || consumed || m_layer != InputLayer::Game)
    {
        m_recovery_spent = true;
        return false;
    }
    if (!m_recovery_timing)
    {
        m_recovery_timing = true;
        m_recovery_since_ms = now_ms;
        return false;
    }
    if (now_ms - m_recovery_since_ms < kMenuRecoveryHoldMs)
    {
        return false;
    }
    m_recovery_spent = true;
    return true;
}

RouterOutput InputRouter::Update(ActionMask keyboard_action_mask, const PadDeviceState& pad,
                                 std::uint64_t now_ms, const PadDeviceState* physical)
{
    const auto tokens = EvaluatePadTokens(pad, m_sticks);
    ActionMask shell_active = keyboard_action_mask & ~((ActionMask{1U} << kPadButtonCount) - 1U);
    std::array<bool, kPadTokenCount> hidden{};
    CollectShellAndHidden(m_pad_chords, tokens, m_layer, shell_active, hidden);

    std::uint16_t raw_game = EvalRawGameButtons(m_pad_chords, tokens, hidden, keyboard_action_mask);

    // Held input at reconnect or focus gain stays muted across layers until release.
    m_suppressed_shell &= shell_active;
    shell_active &= ~m_suppressed_shell;
    m_suppressed_game_bits = static_cast<std::uint16_t>(m_suppressed_game_bits & raw_game);
    raw_game = CancelOpposites(static_cast<std::uint16_t>(raw_game & ~m_suppressed_game_bits));
    ActionMask shell_triggers = shell_active & ~m_prev_shell;
    shell_triggers &= ~m_suppress_shell_on_switch;
    m_suppress_shell_on_switch = 0U;
    m_prev_shell = shell_active;
    if (MenuRecoveryFired(physical != nullptr ? *physical : pad, shell_active != 0U, now_ms))
    {
        shell_triggers |= ActionBit(InputAction::Menu);
    }
    const bool radial_held = (shell_active & ActionBit(InputAction::Radial)) != 0U;

    if (m_layer == InputLayer::Overlay)
    {
        return RouterOutput{
            .game_pad = 0,
            .overlay_actions = static_cast<ActionMask>(raw_game) | shell_active,
            .shell_active = shell_active,
            .shell_triggers = shell_triggers,
            .radial_held = radial_held,
        };
    }

    if (m_suppress_next_game)
    {
        m_suppress_next_game = false;
        m_suppressed_game_bits |= raw_game;
        raw_game = 0;
    }
    const std::uint16_t ps1_pad = psx::detail::FromPsyqMask(raw_game);
    return RouterOutput{
        .game_pad = ps1_pad,
        .overlay_actions = 0,
        .shell_active = shell_active,
        .shell_triggers = shell_triggers,
        .radial_held = radial_held,
    };
}

std::vector<std::string_view> SplitChordSpec(std::string_view spec)
{
    return core::string::SplitTrimmed(spec, '+', false);
}

InputLayer InputRouter::Layer() const noexcept
{
    return m_layer;
}

std::span<const ActionSpec> ActionRegistry()
{
    return kActionSpecs;
}

std::span<const PadChipSpec> PadInputChips()
{
    return kPadInputChips;
}

std::span<const InputSettingSpec> InputSettingsRegistry()
{
    return kInputSettingSpecs;
}

void ApplyKeyboardPreset(Keybindings& bindings, bool classic)
{
    bindings.classic_keys = classic;
    for (std::size_t idx = 0; idx < kPad.size(); ++idx)
    {
        bindings.keys[static_cast<std::size_t>(kActionSpecs[idx].action)] =
            SplitCsvOwned(classic ? kPad[idx].classic : kPad[idx].key);
    }
}

Keybindings DefaultKeybindings()
{
    Keybindings out;
    for (const ActionSpec& spec : kActionSpecs)
    {
        const auto idx = static_cast<std::size_t>(spec.action);
        out.keys[idx] = SplitCsvOwned(spec.default_keys);
        out.pad[idx] = SplitCsvOwned(spec.default_pad);
    }
    return out;
}

std::string_view PadButtonName(PadButton button)
{
    return InputActionName(static_cast<InputAction>(button));
}

std::string_view InputActionName(InputAction action)
{
    for (const ActionSpec& spec : kActionSpecs)
    {
        if (spec.action == action)
        {
            return spec.name;
        }
    }
    return {};
}

PadToken ParsePadToken(std::string_view name)
{
    const std::string lower = core::string::LowerAscii(core::string::TrimAscii(name));
    for (const TokenEntry& entry : kPadTokens)
    {
        if (entry.name == lower)
        {
            return entry.token;
        }
    }
    return PadToken::None;
}

std::string_view PadTokenName(PadToken token)
{
    for (const TokenEntry& entry : kPadTokens)
    {
        if (entry.token == token)
        {
            return entry.name;
        }
    }
    return {};
}

bool ParsePadChord(std::string_view spec, PadChord& out)
{
    return ParseChord(spec, PadToken::None, ParsePadToken, out);
}

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error)
{
    toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        error = std::string(parsed.error().description());
        return false;
    }
    out = DefaultKeybindings();
    const toml::table* input = parsed["input"].as_table();
    const auto option = [&parsed](std::string_view key, std::string_view fallback)
    {
        const auto node = parsed["input"][key];
        return node ? node.value_or(std::string_view{}) : fallback;
    };
    const auto preset = option("keymap", kKeymaps.front());
    const auto layout =
        std::ranges::find(kConfirmLayouts, option("confirm_layout", kConfirmLayouts.front()));
    if (!std::ranges::contains(kKeymaps, preset) || layout == kConfirmLayouts.end())
    {
        error = "invalid input keymap or confirm_layout";
        return false;
    }
    if (preset == "classic")
    {
        ApplyKeyboardPreset(out, true);
    }
    out.confirm_layout = static_cast<ConfirmLayout>(layout - kConfirmLayouts.begin());
    if (!ParseStickSettings(input, out.sticks, error))
    {
        return false;
    }
    if (!ParseBindingTable(parsed["input"]["keys"].as_table(), "input.keys", out.keys, false,
                           error))
    {
        return false;
    }
    const auto* pad = parsed["input"]["pad"].as_table();
    if (!ParseBindingTable(pad, "input.pad", out.pad, true, error))
    {
        return false;
    }
    if (pad != nullptr && !pad->contains(InputActionName(InputAction::FastForwardHold)) &&
        HasCustomStickClick(out))
    {
        out.pad[static_cast<std::size_t>(InputAction::FastForwardHold)].clear();
    }
    return true;
}

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error)
{
    if (file.empty() || !core::fs::Exists(file))
    {
        out = DefaultKeybindings();
        return true;
    }
    const auto text = core::fs::ReadTextFile(file);
    if (!text)
    {
        error = "cannot read the file";
        return false;
    }
    return ParseKeybindings(*text, out, error);
}

namespace
{
constexpr std::size_t kKeybindingsTomlReserve = 2048U;

void AppendBindingLine(std::string& out, std::string_view key, const std::vector<std::string>& list)
{
    out.append(key);
    out.append(" = ");
    if (list.size() == 1U)
    {
        core::toml::AppendString(out, list[0]);
    }
    else
    {
        out.append(core::toml::FormatStringList(list));
    }
    out.push_back('\n');
}
} // namespace

bool SaveKeybindingsFile(const std::filesystem::path& file, const Keybindings& bindings)
{
    if (file.empty())
    {
        return false;
    }
    std::string out;
    out.reserve(kKeybindingsTomlReserve);
    out.append("keymap = ");
    core::toml::AppendString(out, kKeymaps[static_cast<std::size_t>(bindings.classic_keys)]);
    out.append("\nconfirm_layout = ");
    core::toml::AppendString(out,
                             kConfirmLayouts[static_cast<std::size_t>(bindings.confirm_layout)]);
    out.append("\nleft_deadzone = ");
    core::toml::AppendFloat(out, static_cast<double>(bindings.sticks.left_deadzone));
    out.append("\nleft_diagonal = ");
    core::toml::AppendFloat(out, static_cast<double>(bindings.sticks.left_diagonal));
    out.append("\nright_deadzone = ");
    core::toml::AppendFloat(out, static_cast<double>(bindings.sticks.right_deadzone));
    out.append("\ntrigger_threshold = ");
    core::toml::AppendFloat(out, static_cast<double>(bindings.sticks.trigger_threshold));
    out.append("\n\n[keys]\n");
    for (const ActionSpec& spec : kActionSpecs)
    {
        AppendBindingLine(out, spec.name, bindings.keys[static_cast<std::size_t>(spec.action)]);
    }
    out.append("\n[pad]\n");
    for (const ActionSpec& spec : kActionSpecs)
    {
        AppendBindingLine(out, spec.name, bindings.pad[static_cast<std::size_t>(spec.action)]);
    }
    return UpdateConfigSection(file, "input", out);
}

}
