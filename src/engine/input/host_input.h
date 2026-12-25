#pragma once

#include "engine/input/actions.h"
#include "engine/input/keybindings.h"
#include "platform/input/input_sdl.h"
#include "platform/input/pad_input.h"
#include "platform/window/host.h"
#include "platform/window/host_events.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace runtime
{
class DiskWorker;

class SdlInputController final : public IInput, private platform::input::IInputEventSink
{
public:
    explicit SdlInputController(DiskWorker* worker = nullptr);

    ~SdlInputController() override;

    SdlInputController(const SdlInputController&) = delete;
    SdlInputController& operator=(const SdlInputController&) = delete;

    void SetWorker(DiskWorker* worker) noexcept { m_worker = worker; }

    void Install(std::filesystem::path file) override;
    void Close() override;

    void SetLayer(InputLayer layer) override;
    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept override;
    void ApplyBindings(const Keybindings& bindings) override;

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override;
    [[nodiscard]] int ConnectedGamepadCount() const noexcept override;

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return m_last_pad_poll_us; }

    [[nodiscard]] PadKind ActivePadKind() const noexcept override;
    [[nodiscard]] const platform::input::TouchPadController* TouchPad() const noexcept override;
    void ApplyTouchSettings(float scale, int layout_preset, float opacity, int stick_mode,
                            bool haptics, bool auto_dim = true) noexcept override;
    void TickTouchFade(float dt_sec) noexcept override;
    RouterOutput PollRouter() override;

    [[nodiscard]] bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                              std::uint32_t duration_ms) noexcept;
    [[nodiscard]] bool RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                      std::uint32_t duration_ms) noexcept;
    void StopRumble() noexcept;

    [[nodiscard]] platform::IEventListener* EventListener() noexcept
    {
        return m_event_listener.get();
    }

private:
    struct PendingHotplug
    {
        std::uint32_t id = 0;
        bool added = false;
    };

    void OnGamepadHotplug(std::uint32_t id, bool added) override;
    void OnGamepadActivity(std::uint32_t id) override;
    void OnGamepadButton(std::uint32_t id, std::uint8_t button, bool down) override;
    void OnGamepadAxis(std::uint32_t id, std::uint8_t axis, std::int16_t value) override;
    void OnGamepadRemapped(std::uint32_t id) override;
    void OnInputFocusLost() override;
    void OnInputFocusGained() override;

    void CompileBindings(const Keybindings& bindings);
    void LoadOrReload(bool log_reload);
    void MaybeReloadFile();
    void EnqueueHotplug(std::uint32_t id, bool added);
    [[nodiscard]] bool CancelPendingAdd(std::uint32_t id) noexcept;
    [[nodiscard]] bool HasPendingHotplug(std::uint32_t id, bool added) const noexcept;
    void DrainHotplug();
    void AddGamepad(std::uint32_t id);
    void RemoveGamepad(std::uint32_t id);

    ActionMask ReadShellKeyboardActions(std::span<const bool> state,
                                        std::vector<int>& hidden) const;
    ActionMask ReadKeyboardActions() const;
    PadDeviceState ReadGamepadState();
    void MergeTouch(ActionMask& keys, PadDeviceState& pad);

    DiskWorker* m_worker = nullptr;
    std::filesystem::path m_file;
    bool m_active = false;
    bool m_registered_listener = false;
    bool m_watching_file = false;
    Keybindings m_current_bindings = DefaultKeybindings();
    std::array<std::vector<Chord<int>>, kInputActionCount> m_key_chords{};
    bool m_escape_unbound = false;
    int m_escape_code = 0;
    std::uint64_t m_last_pad_poll_ns = 0U;
    platform::input::GamepadPool m_pads;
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

} // namespace runtime
