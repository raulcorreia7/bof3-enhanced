#pragma once

#include "compat/psx/pad/pad_bits.h"
#include "engine/core/clock.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
struct Options;
struct Settings;

enum class PadButton : std::uint8_t
{
    L2 = 0,
    R2 = 1,
    L1 = 2,
    R1 = 3,
    Triangle = 4,
    Circle = 5,
    Cross = 6,
    Square = 7,
    Select = 8,
    L3 = 9,
    R3 = 10,
    Start = 11,
    Up = 12,
    Right = 13,
    Down = 14,
    Left = 15,
    Count = 16,
};

constexpr std::size_t kPadButtonCount = static_cast<std::size_t>(PadButton::Count);

enum class InputAction : std::uint8_t
{
    L2 = 0,
    R2 = 1,
    L1 = 2,
    R1 = 3,
    Triangle = 4,
    Circle = 5,
    Cross = 6,
    Square = 7,
    Select = 8,
    L3 = 9,
    R3 = 10,
    Start = 11,
    Up = 12,
    Right = 13,
    Down = 14,
    Left = 15,
    Menu = 16,
    Help = 17,
    Radial = 18,
    FastForward = 19,
    QuickSave = 20,
    QuickLoad = 21,
    PrevSlot = 22,
    NextSlot = 23,
    Rewind = 24,
    Fullscreen = 25,
    Screenshot = 26,
    Pause = 27,
    SoftReset = 28,
    FastForwardCycle = 29,
    MetricsHUD = 30,
    FastForwardHold = 31,
    PocketGuide = 32,
    Count = 33,
};

constexpr std::size_t kInputActionCount = static_cast<std::size_t>(InputAction::Count);
using ActionMask = std::uint64_t;
static_assert(kInputActionCount <= sizeof(ActionMask) * 8U,
              "InputAction count exceeds ActionMask width");

[[nodiscard]] constexpr ActionMask ActionBit(InputAction action) noexcept
{
    return ActionMask{1U} << static_cast<std::size_t>(action);
}

enum class ActionScope : std::uint8_t
{
    Global,
    Game,
    Overlay,
};

using psx::kPadTokenCount;
using psx::PadDeviceState;
using psx::PadToken;

inline constexpr float kDefaultLeftDeadzone = 0.25F;
inline constexpr float kDefaultLeftDiagonal = 0.35F;
inline constexpr float kDefaultRightDeadzone = 0.35F;
inline constexpr float kDefaultTriggerThreshold = 0.25F;

enum class SettingClass : std::uint8_t
{
    Comfort,
    Assist,
};

struct InputSettingSpec
{
    std::string_view key;
    SettingClass kind = SettingClass::Comfort;
    float default_value = 0.0F;
    float min_value = 0.0F;
    float max_value = 0.0F;
    std::string_view description;
};

struct ActionSpec
{
    InputAction action = InputAction::Count;
    std::string_view name;
    std::string_view default_keys;
    std::string_view default_pad;
    std::string_view source;
    bool is_pad_button = false;
    ActionScope scope = ActionScope::Global;
};

struct PadChipSpec
{
    std::uint16_t bit = 0;
    std::string_view label;
    PadToken token = PadToken::None;
};

struct StickConfig
{
    float left_deadzone = kDefaultLeftDeadzone;
    float left_diagonal = kDefaultLeftDiagonal;
    float right_deadzone = kDefaultRightDeadzone;
    float trigger_threshold = kDefaultTriggerThreshold;

    bool operator==(const StickConfig&) const = default;
};

enum class ConfirmLayout : std::uint8_t
{
    Auto,
    Western,
    Japanese
};

inline constexpr std::array<std::string_view, 2> kKeymaps{"modern", "classic"};
inline constexpr std::array<std::string_view, 3> kConfirmLayouts{"auto", "western", "japanese"};

struct Keybindings
{
    std::array<std::vector<std::string>, kInputActionCount> keys;
    std::array<std::vector<std::string>, kInputActionCount> pad;
    StickConfig sticks;
    bool classic_keys = false;
    ConfirmLayout confirm_layout = ConfirmLayout::Auto;

    [[nodiscard]] bool EastConfirms(bool east_label_a) const noexcept
    {
        return confirm_layout == ConfirmLayout::Japanese ||
               (confirm_layout == ConfirmLayout::Auto && east_label_a);
    }

    bool operator==(const Keybindings&) const = default;
};

enum class InputLayer : std::uint8_t
{
    Game,
    Overlay,
};

struct RouterOutput
{
    std::uint16_t game_pad = 0;
    ActionMask overlay_actions = 0;
    ActionMask shell_active = 0;
    ActionMask shell_triggers = 0;
    bool radial_held = false;
};

template <typename Token> struct Chord
{
    std::vector<Token> tokens;
};

using PadChord = Chord<PadToken>;

[[nodiscard]] std::vector<std::string_view> SplitChordSpec(std::string_view spec);

template <typename Token, typename ParseFn>
[[nodiscard]] bool ParseChord(std::string_view spec, Token invalid, ParseFn parse_token,
                              Chord<Token>& out)
{
    out.tokens.clear();
    const auto parts = SplitChordSpec(spec);
    if (parts.empty())
    {
        return false;
    }
    for (const std::string_view part : parts)
    {
        const Token token = parse_token(part);
        if (token == invalid)
        {
            out.tokens.clear();
            return false;
        }
        out.tokens.push_back(token);
    }
    return true;
}

template <typename Token, typename ParseFn, typename OnInvalidFn>
void CompileChords(const std::array<std::vector<std::string>, kInputActionCount>& specs,
                   Token invalid, ParseFn parse_token, OnInvalidFn on_invalid,
                   std::array<std::vector<Chord<Token>>, kInputActionCount>& out)
{
    for (std::size_t i = 0; i < kInputActionCount; ++i)
    {
        out[i].clear();
        for (const std::string& spec : specs[i])
        {
            Chord<Token> chord;
            if (ParseChord(spec, invalid, parse_token, chord))
            {
                out[i].push_back(std::move(chord));
            }
            else
            {
                on_invalid(spec);
            }
        }
    }
}

inline constexpr std::uint64_t kMenuRecoveryHoldMs = 1000U;

class InputRouter
{
public:
    InputRouter();

    void Configure(const Keybindings& bindings);

    void SetLayer(InputLayer layer);

    void SuppressCurrentHeld(ActionMask keyboard_action_mask, const PadDeviceState& pad);

    [[nodiscard]] InputLayer Layer() const noexcept;

    [[nodiscard]] RouterOutput Update(ActionMask keyboard_action_mask, const PadDeviceState& pad,
                                      std::uint64_t now_ms = 0U,
                                      const PadDeviceState* physical = nullptr);

private:
    std::array<std::vector<PadChord>, kInputActionCount> m_pad_chords{};
    StickConfig m_sticks{};
    InputLayer m_layer = InputLayer::Game;
    std::uint16_t m_suppressed_game_bits = 0;
    ActionMask m_prev_shell = 0;
    ActionMask m_suppressed_shell = 0;
    std::uint64_t m_recovery_since_ms = 0;
    bool m_recovery_timing = false;
    bool m_recovery_spent = false;
    bool m_suppress_next_game = false;
    ActionMask m_suppress_shell_on_switch = 0;

    [[nodiscard]] bool MenuRecoveryFired(const PadDeviceState& pad, bool consumed,
                                         std::uint64_t now_ms);
};

using core::clock::ParseVBlankAnchor;
using core::clock::VBlankAnchor;

struct RoutePress
{
    std::uint16_t mask = 0;
    std::int64_t from = 0;
    std::int64_t until = 0;
};

enum class RouteOp : std::uint8_t
{
    Press,
    Release,
    Hold,
    Every,
    WaitVBlanks,
    WaitAt,
    WaitEvent,
    Walk,
};

struct RouteStatement
{
    RouteOp op = RouteOp::Press;
    std::uint16_t mask = 0;
    std::int64_t amount = 0;
    std::int64_t period = 0;
    std::int64_t timeout = 0;
    std::size_t event = 0;
    std::size_t line = 0;
    std::size_t step = 0;
};

struct WalkNavState
{
    std::size_t active_line = 0;
    std::int64_t last_check_vblank = -1;
    std::int64_t nudge_until_vblank = -1;
    std::int32_t last_x = 0;
    std::int32_t last_y = 0;
    int probe_index = 0;
};

struct InputScript
{
    std::vector<RouteStatement> statements;
    std::vector<RoutePress> recording;
    std::string replay_rules;
    std::vector<std::int64_t> card_saves;
    std::vector<std::string> events;
    std::vector<std::string> steps{std::string()};
    mutable WalkNavState walk{};
    mutable bool failed = false;
};

inline constexpr std::int64_t kTapVBlanks = 8;

using EventVBlankFn = std::optional<std::int64_t> (*)(std::string_view event, const void* user);
using PartyPosFn = bool (*)(std::int32_t& x, std::int32_t& y);

[[nodiscard]] std::span<const ActionSpec> ActionRegistry();

[[nodiscard]] ActionMask ShellActionsForLayer(InputLayer layer) noexcept;

[[nodiscard]] std::span<const PadChipSpec> PadInputChips();

[[nodiscard]] std::span<const InputSettingSpec> InputSettingsRegistry();

[[nodiscard]] Keybindings DefaultKeybindings();
void ApplyKeyboardPreset(Keybindings& bindings, bool classic);

[[nodiscard]] std::string_view PadButtonName(PadButton button);

[[nodiscard]] std::string_view InputActionName(InputAction action);

[[nodiscard]] PadToken ParsePadToken(std::string_view name);

[[nodiscard]] std::string_view PadTokenName(PadToken token);

[[nodiscard]] bool ParsePadChord(std::string_view spec, PadChord& out);

bool ParseKeybindings(std::string_view toml_text, Keybindings& out, std::string& error);

bool LoadKeybindingsFile(const std::filesystem::path& file, Keybindings& out, std::string& error);

bool SaveKeybindingsFile(const std::filesystem::path& file, const Keybindings& bindings);

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error);

struct ReplayHeader
{
    std::string raw{};
    std::optional<bool> vanilla;
    std::optional<bool> fast_cd;
    std::optional<std::uint32_t> seed;
    std::optional<int> rng_mode;
    std::optional<bool> skip_logo;
    std::string assets{};
    std::string mods_token{};
    std::vector<std::string> mod_ids{};
    std::vector<std::pair<std::string, std::string>> entries{};
};

[[nodiscard]] bool ParseReplayHeader(std::string_view rules_line, ReplayHeader& out);
void ApplyReplayHeader(const ReplayHeader& header, Options& options, Settings& settings);

[[nodiscard]] std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                              EventVBlankFn event_vblank,
                                              const void* event_user = nullptr,
                                              PartyPosFn party_pos = nullptr);

}
