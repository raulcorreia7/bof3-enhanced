#pragma once

#include "compat/psx/pad/pad_bits.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/input/null_input.h"
#include "engine/platform/input/touch_pad.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace platform
{
class IEventListener;
} // namespace platform

namespace platform::input
{

void ConfigureGamepadHints();
void MergeGamepadState(GamepadHandle pad, psx::PadDeviceState& out);

class IGamepadPool : public IPadInputSource
{
public:
    static constexpr std::size_t kMaxGamepads = 32U;
    virtual void SetEventDriven(bool enabled) noexcept = 0;
    virtual bool OpenConnected(bool log_events = false) = 0;
    virtual void Close() = 0;
    [[nodiscard]] virtual bool HasID(std::uint32_t id) const noexcept = 0;
    virtual GamepadHandle Add(std::uint32_t id, bool log_events = false) = 0;
    virtual bool Remove(std::uint32_t id, bool log_events = false) = 0;
    virtual void OnButtonEvent(std::uint32_t id, std::uint8_t button, bool down) noexcept = 0;
    virtual void OnAxisEvent(std::uint32_t id, std::uint8_t axis, std::int16_t value) noexcept = 0;
    virtual void MarkDirty(std::uint32_t id = 0U) noexcept = 0;
    virtual void ResetCachedStates() noexcept = 0;
    virtual void NoteActivity(std::uint32_t id) noexcept = 0;
    [[nodiscard]] virtual std::size_t Size() const noexcept = 0;
    [[nodiscard]] virtual psx::PadKind ActiveKind() const noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IGamepadPool> CreateGamepadPool();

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
                core::math::Vec2 normalized);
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
    core::math::Vec2 m_size{};
    float m_scale = 1.0F;
    int m_layout_preset = 1;
    bool m_shortcuts = false;
    bool m_active = false;
    bool m_suppressed = false;
    bool m_back = false;
};

} // namespace platform::input
