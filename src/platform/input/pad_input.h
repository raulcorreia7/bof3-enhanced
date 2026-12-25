#pragma once

#include "console/pad_bits.h"

#include "base/memory/raii.h"
#include "platform/api/handles.h"
#include "platform/input/null_input.h"
#include "platform/input/touch_pad.h"
#include "platform/window/host.h"
#include "platform/window/host_events.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace platform::gfx
{
class IOverlayHooks;
} // namespace platform::gfx

namespace platform::input
{

[[nodiscard]] std::uint16_t PollDefaultKeyboard();
void ConfigureGamepadHints();
void MergeGamepadState(GamepadHandle pad, psx::PadDeviceState& out);
[[nodiscard]] std::uint16_t PadStateToDigital(const psx::PadDeviceState& state) noexcept;

class GamepadPool final : public IPadInputSource
{
public:
    static constexpr std::size_t kMaxGamepads = 32U;

    GamepadPool() = default;

    ~GamepadPool() override { Close(); }

    GamepadPool(const GamepadPool&) = delete;
    GamepadPool& operator=(const GamepadPool&) = delete;

    void SetEventDriven(bool enabled) noexcept;
    bool OpenConnected(bool log_events = false);
    void Close();
    [[nodiscard]] bool HasID(std::uint32_t id) const noexcept;
    GamepadHandle Add(std::uint32_t id, bool log_events = false);
    bool Remove(std::uint32_t id, bool log_events = false);
    void OnButtonEvent(std::uint32_t id, std::uint8_t button, bool down) noexcept;
    void OnAxisEvent(std::uint32_t id, std::uint8_t axis, std::int16_t value) noexcept;
    void MarkDirty(std::uint32_t id = 0U) noexcept;
    void ResetCachedStates() noexcept;
    void NoteActivity(std::uint32_t id) noexcept;
    [[nodiscard]] bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                              std::uint32_t duration_ms) noexcept override;
    [[nodiscard]] bool RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                      std::uint32_t duration_ms) noexcept override;
    void StopRumble() noexcept override;

    [[nodiscard]] std::size_t Size() const noexcept { return m_pads.size(); }

    [[nodiscard]] int ConnectedCount() const noexcept override;
    [[nodiscard]] psx::PadKind ActiveKind() const noexcept;
    int Sample(psx::PadDeviceState& out) const override;

private:
    struct Deleter
    {
        void operator()(void* pad) const noexcept;
    };

    struct Slot
    {
        std::uint32_t id = 0U;
        core::memory::UniqueHandle<void, Deleter> pad;
        psx::PadKind kind = psx::PadKind::Other;
        mutable psx::PadDeviceState state{};
        mutable bool dirty = true;
    };

    [[nodiscard]] GamepadHandle FindConnectedPad(std::uint32_t id) const noexcept;
    [[nodiscard]] bool SampleSlot(const Slot& slot, psx::PadDeviceState& out) const;

    std::vector<Slot> m_pads;
    std::uint32_t m_last_active_id = 0U;
    bool m_rumbling = false;
    bool m_event_driven = false;
    bool m_triggers_rumbling = false;
};

enum class FingerPhase : std::uint8_t
{
    Down,
    Move,
    Up,
};

[[nodiscard]] bool IsTouchFirstPlatform() noexcept;
void SetActiveTouchPadForFallback(const TouchPadController* pad) noexcept;
[[nodiscard]] const TouchPadController* ActiveTouchPadForFallback() noexcept;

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
    void ApplyPreferences(float scale, int layout_preset, float opacity, TouchStickMode stick_mode,
                          bool auto_dim = true) noexcept;

    void SetSuppressed(bool suppressed) noexcept { m_suppressed = suppressed; }

    [[nodiscard]] bool Suppressed() const noexcept { return m_suppressed; }

    void Back() noexcept { m_back = true; }

    void SetExternalKeyboardMouseActive(bool active) noexcept
    {
        m_pad.SetExternalKeyboardMouseActive(active);
    }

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
    float m_scale = 1.0F;
    int m_layout_preset = 1;
    bool m_shortcuts = false;
    bool m_active = false;
    bool m_suppressed = false;
    bool m_back = false;
};

using TouchOverlayFactory = std::unique_ptr<gfx::IOverlayHooks> (*)(const TouchPadController&);
void SetTouchOverlayFactory(TouchOverlayFactory factory) noexcept;

class DefaultPadHost final : public IEventListener
{
public:
    DefaultPadHost();
    ~DefaultPadHost() override;

    DefaultPadHost(const DefaultPadHost&) = delete;
    DefaultPadHost& operator=(const DefaultPadHost&) = delete;

    void OnEvent(const HostEvent& event) override;
    [[nodiscard]] std::uint16_t PollPort1();

private:
    void ShowTouchOverlay();

    GamepadPool m_pads;
    TouchInput m_touch{false};
    std::unique_ptr<gfx::IOverlayHooks> m_overlay;
};

} // namespace platform::input
