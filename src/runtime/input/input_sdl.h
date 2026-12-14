#pragma once

#include "platform/input/pad_input.h"
#include "platform/window/host.h"
#include "platform/window/host_events.h"
#include "runtime/input/actions.h"
#include "runtime/input/keybindings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

union SDL_Event;

namespace engine
{
class DiskWorker;

class CSDLInput final : public IInput, public frontend::IEventListener
{
public:
    explicit CSDLInput(DiskWorker* worker = nullptr) noexcept : m_worker(worker) {}

    ~CSDLInput() override;

    CSDLInput(const CSDLInput&) = delete;
    CSDLInput& operator=(const CSDLInput&) = delete;

    void Install(std::filesystem::path file) override;
    void Close() override;

    void SetLayer(InputLayer layer) override;
    [[nodiscard]] const Keybindings& CurrentBindings() const noexcept override;
    void ApplyBindings(const Keybindings& bindings) override;

    [[nodiscard]] PadDeviceState GamepadState() const noexcept override;
    [[nodiscard]] int ConnectedGamepadCount() const noexcept override;

    [[nodiscard]] float LastGamepadPollUs() const noexcept override { return m_last_pad_poll_us; }

    [[nodiscard]] PadKind ActivePadKind() const noexcept override;
    [[nodiscard]] const frontend::TouchPadController* TouchPad() const noexcept override;
    RouterOutput PollRouter() override;

    [[nodiscard]] bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                              std::uint32_t duration_ms) noexcept;
    void StopRumble() noexcept;

    void OnEvent(const SDL_Event& event) override;

private:
    struct PendingHotplug
    {
        std::uint32_t id = 0;
        bool added = false;
    };

    static constexpr std::size_t kMaxHiddenKeys = 32U;
    static constexpr std::size_t kPendingHotplugCap = 32U;

    struct HiddenKeys
    {
        std::array<int, kMaxHiddenKeys> codes{};
        std::size_t count = 0U;
    };

    void CompileBindings(const Keybindings& bindings);
    void LoadOrReload(bool log_reload);
    void MaybeReloadFile();
    void EnqueueHotplug(std::uint32_t id, bool added);
    void ErasePendingAt(std::size_t index) noexcept;
    [[nodiscard]] bool CancelPendingAdd(std::uint32_t id) noexcept;
    [[nodiscard]] bool HasPendingHotplug(std::uint32_t id, bool added) const noexcept;
    void DrainHotplug();
    void AddGamepad(std::uint32_t id);
    void RemoveGamepad(std::uint32_t id);

    std::uint32_t ReadShellKeyboardActions(const bool* state, int key_count,
                                           HiddenKeys& hidden) const;
    std::uint32_t ReadKeyboardActions() const;
    PadDeviceState ReadGamepadState();
    void MergeTouch(std::uint32_t& keys, PadDeviceState& pad);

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
    frontend::GamepadPool m_pads;
    int m_connected_pad_count = 0;
    std::array<PendingHotplug, kPendingHotplugCap> m_pending_hotplug{};
    std::size_t m_pending_hotplug_count = 0U;
    PadDeviceState m_last_pad_state{};
    float m_last_pad_poll_us = 0.0F;
    InputRouter m_router;
    InputLayer m_layer = InputLayer::Game;
    frontend::TouchInput m_touch{true};
};

} // namespace engine
