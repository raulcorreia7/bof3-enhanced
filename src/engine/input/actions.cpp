#include "engine/input/actions.h"

#include "engine/core/log/log.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "engine/io/worker.h"
#include "engine/platform/api/events.h"
#include "engine/platform/input/input_sdl.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/input/touch_pad.h"
#include "engine/platform/window/host.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr float kNsPerUs = 1000.0F;
constexpr std::uint64_t kNsPerMs = 1'000'000U;

using KeyChord = Chord<int>;

constexpr ActionMask kMenuActionBit = ActionBit(InputAction::Menu);
constexpr std::size_t kOverlayBackToken = static_cast<std::size_t>(PadToken::East);

void ApplyFixedBack(InputLayer layer, ActionMask& keys, PadDeviceState& pad)
{
    if (layer == InputLayer::Game)
    {
        keys |= kMenuActionBit;
    }
    else
    {
        pad.buttons[kOverlayBackToken] = true;
    }
}

bool KeyChordPressed(const KeyChord& chord, std::span<const bool> state)
{
    if (chord.tokens.empty())
    {
        return false;
    }
    if (chord.tokens.size() == 1U)
    {
        static const std::array modifiers{ResolveKeyName("LCtrl"), ResolveKeyName("RCtrl"),
                                          ResolveKeyName("LAlt"), ResolveKeyName("RAlt")};
        if (std::ranges::any_of(modifiers, [state](int code)
                                { return platform::input::IsKeyScancodeDown(code, state); }))
        {
            return false;
        }
    }
    return std::ranges::all_of(chord.tokens, [state](int code)
                               { return platform::input::IsKeyScancodeDown(code, state); });
}

void AppendHiddenTokens(const KeyChord& chord, std::vector<int>& codes)
{
    codes.insert(codes.end(), chord.tokens.begin(), chord.tokens.end());
}

bool KeyChordBlocked(const KeyChord& chord, std::span<const int> hidden)
{
    return std::ranges::any_of(chord.tokens, [hidden](int code)
                               { return std::ranges::find(hidden, code) != hidden.end(); });
}

bool MatchesShellKeyPass(const KeyChord& chord, std::span<const bool> state, bool multi_key,
                         std::span<const int> hidden)
{
    const bool is_multi = chord.tokens.size() >= 2U;
    if (is_multi != multi_key || !KeyChordPressed(chord, state))
    {
        return false;
    }
    return is_multi || !KeyChordBlocked(chord, hidden);
}

void MatchShellActionChords(const std::vector<KeyChord>& chords, std::span<const bool> state,
                            bool multi_key, ActionMask action_bit, ActionMask& mask,
                            std::vector<int>& hidden)
{
    for (const KeyChord& chord : chords)
    {
        if (MatchesShellKeyPass(chord, state, multi_key, hidden))
        {
            mask |= action_bit;
            AppendHiddenTokens(chord, hidden);
        }
    }
}

class SdlInputController final : public IHostInput, private platform::input::IInputEventSink
{
public:
    explicit SdlInputController(DiskWorker* worker = nullptr)
        : m_worker(worker),
          m_event_listener(platform::input::CreateSdlInputEventListener(*this, m_touch))
    {
    }

    ~SdlInputController() override { Close(); }

    SdlInputController(const SdlInputController&) = delete;
    SdlInputController& operator=(const SdlInputController&) = delete;

    void SetWorker(DiskWorker* worker) noexcept override { m_worker = worker; }

    void Install(std::filesystem::path file) override
    {
        Close();
        m_file = std::move(file);
        m_active = true;
        CompileBindings(DefaultKeybindings());

        if (!m_pads->OpenConnected(true))
        {
            core::Log::Warn("input", "cannot start gamepad support; keyboard input stays active");
        }
        m_pads->SetEventDriven(true);
        PadDeviceState initial{};
        m_connected_pad_count = m_pads->Sample(initial);
        m_router.SuppressCurrentHeld(0U, initial);
        m_registered_listener = true;
        platform::SetHostEventListener(platform::HostEventPriority::Input, m_event_listener.get());

        if (!m_file.empty())
        {
            LoadOrReload(false);
            if (m_worker != nullptr)
            {
                m_worker->WatchFile(m_file);
                m_watching_file = true;
            }
        }
    }

    void Close() override
    {
        if (m_registered_listener)
        {
            platform::RemoveHostEventListener(platform::HostEventPriority::Input,
                                              m_event_listener.get());
            m_registered_listener = false;
        }
        if (m_watching_file && m_worker != nullptr)
        {
            m_worker->WatchFile({});
            m_watching_file = false;
        }
        m_pads->Close();
        m_connected_pad_count = 0;
        m_pending_hotplug.clear();
        m_last_pad_state = PadDeviceState{};
        m_last_pad_poll_us = 0.0F;
        m_touch.Release();
        m_suppress_on_focus = false;
        m_active = false;
    }

    void SetLayer(InputLayer layer) override
    {
        if (m_layer != layer)
        {
            m_touch.Release();
        }
        m_layer = layer;
        m_touch.SetSuppressed(layer != InputLayer::Game);
        m_router.SetLayer(layer);
    }

    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept override
    {
        return m_current_bindings;
    }

    void ApplyBindings(const Keybindings& bindings) override
    {
        CompileBindings(bindings);
        if (m_watching_file && m_worker != nullptr)
        {
            m_worker->SyncWatchedFile();
        }
    }

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override
    {
        return m_active ? m_last_pad_state : PadDeviceState{};
    }

    [[nodiscard]] int ConnectedGamepadCount() const noexcept override
    {
        return m_active ? m_connected_pad_count : 0;
    }

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return m_last_pad_poll_us; }

    [[nodiscard]] PadKind ActivePadKind() const noexcept override
    {
        return m_active ? m_pads->ActiveKind() : PadKind::Other;
    }

    [[nodiscard]] const platform::input::TouchPadController* TouchPad() const noexcept override
    {
        return m_active && m_touch.Active() ? &m_touch.Pad() : nullptr;
    }

    void ApplyTouchSettings(float scale, int layout_preset, float opacity, int stick_mode,
                            bool haptics, bool auto_dim = true) noexcept override
    {
        m_touch_haptics = haptics;
        const auto mode = stick_mode == 1 ? platform::input::TouchStickMode::Analog
                                          : platform::input::TouchStickMode::DPad;
        m_touch.ApplyPreferences(scale, layout_preset, opacity, mode, auto_dim);
    }

    void TickTouchFade(float dt_sec) noexcept override
    {
        if (m_active && m_touch.Active())
        {
            m_touch.Pad().TickFade(dt_sec);
        }
    }

    RouterOutput PollRouter() override
    {
        if (!m_active)
        {
            return RouterOutput{};
        }
        DrainHotplug();
        MaybeReloadFile();
        if (!platform::IsWindowFocused() || platform::IsHostInBackground())
        {
            m_suppress_on_focus = true;
            m_touch.Release();
            m_last_pad_state = PadDeviceState{};
            return m_router.Update(0U, m_last_pad_state);
        }
        m_last_pad_state = ReadGamepadState();
        if (m_current_bindings.EastConfirms(m_last_pad_state.east_confirm))
        {
            std::swap(m_last_pad_state.buttons[static_cast<std::size_t>(PadToken::South)],
                      m_last_pad_state.buttons[static_cast<std::size_t>(PadToken::East)]);
        }
        ActionMask keys = ReadKeyboardActions();
        const PadDeviceState physical = m_last_pad_state;
        if (m_suppress_on_focus)
        {
            m_router.SuppressCurrentHeld(keys, physical);
            m_suppress_on_focus = false;
        }
        if (m_touch.Active() && m_layer == InputLayer::Game)
        {
            m_touch.ConfigureFromHostWindow();
            MergeTouch(keys, m_last_pad_state);
            if (m_touch.Pad().TakeTactilePulse() && m_touch_haptics &&
                !m_touch.Pad().ExternalInputHidden())
            {
                constexpr std::uint16_t kTapHighFreq = 14000U;
                constexpr std::uint32_t kTapMs = 14U;
                (void)platform::VibrateHostDevice(0U, kTapHighFreq, kTapMs);
            }
        }
        if (m_touch.TakeBack())
        {
            ApplyFixedBack(m_layer, keys, m_last_pad_state);
        }
        const RouterOutput out =
            m_router.Update(keys, m_last_pad_state, m_last_pad_poll_ns / kNsPerMs, &physical);
        m_touch.Pad().Latch();
        return out;
    }

    [[nodiscard]] bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                              std::uint32_t duration_ms) noexcept override
    {
        if (!m_active || !platform::IsWindowFocused() || platform::IsHostInBackground())
        {
            return false;
        }
        if (m_pads->Rumble(low_frequency, high_frequency, duration_ms))
        {
            return true;
        }
        return platform::VibrateHostDevice(low_frequency, high_frequency, duration_ms);
    }

    [[nodiscard]] bool RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                      std::uint32_t duration_ms) noexcept override
    {
        return m_active && platform::IsWindowFocused() && !platform::IsHostInBackground() &&
               m_pads->RumbleTriggers(left, right, duration_ms);
    }

    void StopRumble() noexcept override
    {
        m_pads->StopRumble();
        platform::StopHostVibration();
    }

    [[nodiscard]] platform::IEventListener* EventListener() noexcept override
    {
        return m_event_listener.get();
    }

private:
    struct PendingHotplug
    {
        std::uint32_t id = 0;
        bool added = false;
    };

    void OnGamepadHotplug(std::uint32_t id, bool added) override
    {
        if (m_active)
        {
            EnqueueHotplug(id, added);
        }
    }

    void OnGamepadActivity(std::uint32_t id) override
    {
        if (m_active)
        {
            m_pads->NoteActivity(id);
            if (m_touch.Active())
            {
                m_touch.Pad().SetGamepadActive(true);
            }
        }
    }

    void OnGamepadButton(std::uint32_t id, std::uint8_t button, bool down) override
    {
        if (m_active)
        {
            m_pads->OnButtonEvent(id, button, down);
        }
    }

    void OnGamepadAxis(std::uint32_t id, std::uint8_t axis, std::int16_t value) override
    {
        if (m_active)
        {
            m_pads->OnAxisEvent(id, axis, value);
        }
    }

    void OnGamepadRemapped(std::uint32_t id) override
    {
        if (m_active)
        {
            m_pads->MarkDirty(id);
        }
    }

    void OnInputFocusLost() override
    {
        if (m_active)
        {
            StopRumble();
            m_pads->ResetCachedStates();
            m_last_pad_state = {};
            m_suppress_on_focus = true;
        }
    }

    void OnInputFocusGained() override
    {
        if (m_active)
        {
            m_pads->MarkDirty();
            m_suppress_on_focus = true;
        }
    }

    void CompileBindings(const Keybindings& bindings)
    {
        m_current_bindings = bindings;
        CompileChords(
            bindings.keys, 0, ResolveKeyName,
            [](const std::string& name)
            {
                core::Log::Warn("input",
                                "\"{}\" in [input.keys] is not a key name; that binding is ignored",
                                name);
            },
            m_key_chords);
        m_escape_code = ResolveKeyName("esc");
        m_escape_unbound = std::ranges::none_of(
            m_key_chords,
            [this](const auto& chords)
            {
                return std::ranges::any_of(
                    chords, [this](const Chord<int>& chord)
                    { return std::ranges::contains(chord.tokens, m_escape_code); });
            });
        m_router.Configure(bindings);
    }

    void LoadOrReload(bool log_reload)
    {
        Keybindings parsed;
        std::string error;
        if (!LoadKeybindingsFile(m_file, parsed, error))
        {
            core::Log::Warn("input", "cannot read \"{}\": {}; keeping the previous key bindings",
                            m_file.string(), error);
            return;
        }
        if (parsed == m_current_bindings)
        {
            return;
        }
        CompileBindings(parsed);
        if (log_reload)
        {
            core::Log::Info("input", "reloaded the input bindings from \"{}\"", m_file.string());
        }
    }

    void MaybeReloadFile()
    {
        if (!m_watching_file || m_worker == nullptr || !m_worker->ConsumeWatchedFileChanged())
        {
            return;
        }
        LoadOrReload(true);
    }

    [[nodiscard]] bool HasPendingHotplug(std::uint32_t id, bool added) const noexcept
    {
        return std::ranges::any_of(m_pending_hotplug, [id, added](const PendingHotplug& p)
                                   { return p.id == id && p.added == added; });
    }

    [[nodiscard]] bool CancelPendingAdd(std::uint32_t id) noexcept
    {
        return std::erase_if(m_pending_hotplug,
                             [id](const PendingHotplug& p) { return p.id == id && p.added; }) > 0U;
    }

    void EnqueueHotplug(std::uint32_t id, bool added)
    {
        if (!added)
        {
            const bool cancelled = CancelPendingAdd(id);
            if ((cancelled && !m_pads->HasID(id)) || HasPendingHotplug(id, false))
            {
                return;
            }
        }
        // A queued removal retires the old handle before a same-ID reconnect opens.
        else if (HasPendingHotplug(id, true) ||
                 (m_pads->HasID(id) && !HasPendingHotplug(id, false)))
        {
            return;
        }
        m_pending_hotplug.push_back(PendingHotplug{.id = id, .added = added});
    }

    void DrainHotplug()
    {
        for (std::size_t i = 0; i < m_pending_hotplug.size();)
        {
            if (m_pending_hotplug[i].added)
            {
                ++i;
                continue;
            }
            const std::uint32_t id = m_pending_hotplug[i].id;
            m_pending_hotplug.erase(m_pending_hotplug.begin() + static_cast<std::ptrdiff_t>(i));
            RemoveGamepad(id);
        }
        // A failed device probe can be just as slow as a successful open.
        if (!m_pending_hotplug.empty())
        {
            const std::uint32_t id = m_pending_hotplug.front().id;
            m_pending_hotplug.erase(m_pending_hotplug.begin());
            AddGamepad(id);
        }
    }

    void AddGamepad(std::uint32_t id)
    {
        PadDeviceState initial{};
        if (platform::input::AddGamepadAndMerge(*m_pads, id, true, initial))
        {
            m_router.SuppressCurrentHeld(0U, initial);
            m_connected_pad_count = m_pads->ConnectedCount();
        }
    }

    void RemoveGamepad(std::uint32_t id)
    {
        if (m_pads->Remove(id, true))
        {
            m_connected_pad_count = m_pads->ConnectedCount();
        }
    }

    ActionMask ReadShellKeyboardActions(std::span<const bool> state, std::vector<int>& hidden) const
    {
        ActionMask mask = 0U;
        const ActionMask allowed = ShellActionsForLayer(m_router.Layer());
        for (const bool multi_key : {true, false})
        {
            for (std::size_t i = kPadButtonCount; i < kInputActionCount; ++i)
            {
                if ((allowed & (ActionMask{1U} << i)) == 0U)
                {
                    continue;
                }
                MatchShellActionChords(m_key_chords[i], state, multi_key, ActionMask{1U} << i, mask,
                                       hidden);
            }
        }
        return mask;
    }

    ActionMask ReadKeyboardActions() const
    {
        const std::span<const bool> state = platform::input::KeyboardState();
        if (state.empty())
        {
            return 0U;
        }
        m_hidden_keys_scratch.clear();
        ActionMask mask = ReadShellKeyboardActions(state, m_hidden_keys_scratch);
        const std::span<const int> hidden(m_hidden_keys_scratch);
        const bool has_hidden = !hidden.empty();
        for (std::size_t i = 0; i < kPadButtonCount; ++i)
        {
            const bool pressed =
                std::ranges::any_of(m_key_chords[i],
                                    [state, hidden, has_hidden](const KeyChord& chord)
                                    {
                                        return KeyChordPressed(chord, state) &&
                                               (!has_hidden || !KeyChordBlocked(chord, hidden));
                                    });
            if (pressed)
            {
                mask |= (ActionMask{1U} << i);
            }
        }
        if (m_escape_unbound && m_router.Layer() == InputLayer::Game &&
            platform::input::IsKeyScancodeDown(m_escape_code, state))
        {
            mask |= kMenuActionBit;
        }
        return mask;
    }

    PadDeviceState ReadGamepadState()
    {
        const std::uint64_t t0 = platform::input::InputTicksNs();
        PadDeviceState out{};
        m_connected_pad_count = m_pads->Sample(out);
        const std::uint64_t t1 = platform::input::InputTicksNs();
        m_last_pad_poll_us = static_cast<float>(t1 - t0) / kNsPerUs;
        m_last_pad_poll_ns = t1;
        return out;
    }

    void MergeTouch(ActionMask& keys, PadDeviceState& pad)
    {
        if (m_layer != InputLayer::Game)
        {
            return;
        }
        platform::input::TouchPadController& touch_pad = m_touch.Pad();
        // Android may enumerate a keyboard with a D-pad as an idle gamepad.
        if (m_connected_pad_count == 0)
        {
            touch_pad.SetGamepadActive(false);
        }
        const PadDeviceState& touch = touch_pad.State();
        for (std::size_t i = 0U; i < pad.buttons.size(); ++i)
        {
            pad.buttons[i] = pad.buttons[i] || touch.buttons[i];
        }
        pad.left_trigger = std::max(pad.left_trigger, touch.left_trigger);
        pad.right_trigger = std::max(pad.right_trigger, touch.right_trigger);
        const float touch_mag2 = (touch.left_x * touch.left_x) + (touch.left_y * touch.left_y);
        const float pad_mag2 = (pad.left_x * pad.left_x) + (pad.left_y * pad.left_y);
        if (touch_mag2 >= pad_mag2 && touch_mag2 > 0.0F)
        {
            pad.left_x = touch.left_x;
            pad.left_y = touch.left_y;
        }
        if (touch_pad.MenuHeld())
        {
            keys |= kMenuActionBit;
        }
    }

    DiskWorker* m_worker = nullptr;
    std::filesystem::path m_file;
    bool m_active = false;
    bool m_suppress_on_focus = false;
    bool m_registered_listener = false;
    bool m_watching_file = false;
    Keybindings m_current_bindings = DefaultKeybindings();
    std::array<std::vector<Chord<int>>, kInputActionCount> m_key_chords{};
    bool m_escape_unbound = false;
    int m_escape_code = 0;
    std::uint64_t m_last_pad_poll_ns = 0U;
    std::unique_ptr<platform::input::IGamepadPool> m_pads = platform::input::CreateGamepadPool();
    int m_connected_pad_count = 0;
    std::vector<PendingHotplug> m_pending_hotplug;
    mutable std::vector<int> m_hidden_keys_scratch;
    PadDeviceState m_last_pad_state{};
    float m_last_pad_poll_us = 0.0F;
    InputRouter m_router;
    InputLayer m_layer = InputLayer::Game;
    platform::input::TouchInput m_touch{true};
    bool m_touch_haptics = true;
    std::unique_ptr<platform::IEventListener> m_event_listener;
};

} // namespace

int ResolveKeyName(std::string_view name)
{
    return platform::input::ResolveKeyScancode(name);
}

std::unique_ptr<IHostInput> CreateHostInput(DiskWorker* worker)
{
    return std::make_unique<SdlInputController>(worker);
}

} // namespace runtime
