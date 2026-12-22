#pragma once

#include <cstdint>

union SDL_Event;

namespace platform
{

using HostEvent = SDL_Event;

enum class HostEventPriority : std::uint8_t
{
    Window = 0,
    Input = 1,
    Overlay = 2,
    Count = 3,
};

class IEventListener
{
public:
    virtual ~IEventListener() = default;

    virtual void OnEvent(const HostEvent& event) = 0;
};

struct PointerButtonEvent
{
    bool is_down = false;
    bool is_up = false;
    bool is_left = false;
    bool is_right = false;
    float x = 0.0F;
    float y = 0.0F;
};

[[nodiscard]] bool ReadPointerButtonEvent(const HostEvent& event, PointerButtonEvent& out) noexcept;

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept;
void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept;

} // namespace platform
