#pragma once

#include <cstdint>

union SDL_Event;

namespace classic_host
{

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

    virtual void OnEvent(const SDL_Event& event) = 0;
};

void SetHostEventListener(HostEventPriority slot, IEventListener* listener) noexcept;
void RemoveHostEventListener(HostEventPriority slot, const IEventListener* listener) noexcept;

}
