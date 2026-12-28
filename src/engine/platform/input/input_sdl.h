#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace psx
{
struct PadDeviceState;
} // namespace psx

namespace platform
{
class IEventListener;
} // namespace platform

namespace platform::input
{

class IGamepadPool;
class TouchInput;

class IInputEventSink
{
public:
    IInputEventSink() = default;
    IInputEventSink(const IInputEventSink&) = delete;
    IInputEventSink& operator=(const IInputEventSink&) = delete;
    virtual ~IInputEventSink() = default;

    virtual void OnGamepadHotplug(std::uint32_t id, bool added) = 0;
    virtual void OnGamepadActivity(std::uint32_t id) = 0;
    virtual void OnGamepadButton(std::uint32_t id, std::uint8_t button, bool down) = 0;
    virtual void OnGamepadAxis(std::uint32_t id, std::uint8_t axis, std::int16_t value) = 0;
    virtual void OnGamepadRemapped(std::uint32_t id) = 0;
    virtual void OnInputFocusLost() = 0;
    virtual void OnInputFocusGained() = 0;
};

[[nodiscard]] int ResolveKeyScancode(std::string_view name);
[[nodiscard]] std::span<const bool> KeyboardState() noexcept;
[[nodiscard]] bool IsKeyScancodeDown(int scancode, std::span<const bool> state) noexcept;
[[nodiscard]] std::uint64_t InputTicksNs() noexcept;

[[nodiscard]] bool AddGamepadAndMerge(IGamepadPool& pool, std::uint32_t id, bool log_events,
                                      psx::PadDeviceState& out);

[[nodiscard]] std::unique_ptr<IEventListener> CreateSdlInputEventListener(IInputEventSink& sink,
                                                                          TouchInput& touch);

} // namespace platform::input
