#pragma once

#include "console/pad_bits.h"

#include "base/raii.h"
#include "platform/input/touch_pad.h"
#include "platform/window/host.h"
#include "platform/window/host_events.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

struct SDL_Gamepad;

namespace frontend
{

[[nodiscard]] std::uint16_t PollDefaultKeyboard();
void ConfigureGamepadHints();
void MergeGamepadState(SDL_Gamepad* pad, psx::PadDeviceState& out);
[[nodiscard]] std::uint16_t PadStateToDigital(const psx::PadDeviceState& state) noexcept;

class GamepadPool
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    GamepadPool() = default;

    ~GamepadPool() { Close(); }

    GamepadPool(const GamepadPool&) = delete;
    GamepadPool& operator=(const GamepadPool&) = delete;

    bool OpenConnected(bool log_events = false);
    void Close();
    [[nodiscard]] bool HasId(std::uint32_t id) const noexcept;
    SDL_Gamepad* Add(std::uint32_t id, bool log_events = false);
    bool Remove(std::uint32_t id, bool log_events = false);
    void NoteActivity(std::uint32_t id) noexcept;
    [[nodiscard]] bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                              std::uint32_t duration_ms) noexcept;
    void StopRumble() noexcept;

    [[nodiscard]] std::size_t Size() const noexcept { return m_count; }

    [[nodiscard]] int ConnectedCount() const noexcept;
    [[nodiscard]] psx::PadKind ActiveKind() const noexcept;
    int Sample(psx::PadDeviceState& out) const;

private:
    struct Deleter
    {
        void operator()(SDL_Gamepad* pad) const noexcept;
    };

    struct Slot
    {
        std::uint32_t id = 0U;
        core::UniqueHandle<SDL_Gamepad, Deleter> pad;
    };

    [[nodiscard]] SDL_Gamepad* FindConnectedPad(std::uint32_t id) const noexcept;

    std::array<Slot, kMaxGamepads> m_pads{};
    std::size_t m_count = 0U;
    std::uint32_t m_last_active_id = 0U;
    bool m_rumbling = false;
};

enum class FingerPhase : std::uint8_t
{
    Down,
    Move,
    Up,
};

class TouchInput
{
public:
    explicit TouchInput(bool shortcuts);
    ~TouchInput();
    TouchInput(const TouchInput&) = delete;
    TouchInput& operator=(const TouchInput&) = delete;
    TouchInput(TouchInput&&) = delete;
    TouchInput& operator=(TouchInput&&) = delete;

    [[nodiscard]] IEventListener& Events() noexcept { return *m_events; }

    void Finger(FingerPhase phase, std::uint64_t id, std::uint32_t window_id,
                core::Vec2 normalized);
    void WindowChanged(std::uint32_t window_id);
    void ConfigureFromHostWindow();

    void Back() noexcept { m_back = true; }

    void Release() noexcept;

    [[nodiscard]] bool TakeBack() noexcept { return std::exchange(m_back, false); }

    [[nodiscard]] bool Active() const noexcept { return m_active; }

    [[nodiscard]] TouchPadController& Pad() noexcept { return m_pad; }

    [[nodiscard]] const TouchPadController& Pad() const noexcept { return m_pad; }

private:
    void Configure(std::uint32_t window_id);

    TouchPadController m_pad;
    std::unique_ptr<IEventListener> m_events;
    std::uint32_t m_window = 0U;
    core::Vec2 m_size{};
    bool m_shortcuts = false;
    bool m_active = false;
    bool m_back = false;
};

class IOverlayHooks;

class DefaultPadHost final : public IEventListener
{
public:
    DefaultPadHost();
    ~DefaultPadHost() override;

    DefaultPadHost(const DefaultPadHost&) = delete;
    DefaultPadHost& operator=(const DefaultPadHost&) = delete;

    void OnEvent(const SDL_Event& event) override;
    [[nodiscard]] std::uint16_t PollPort1();

private:
    void ShowTouchOverlay();

    GamepadPool m_pads;
    TouchInput m_touch{false};
    std::unique_ptr<IOverlayHooks> m_overlay;
};

} // namespace frontend
