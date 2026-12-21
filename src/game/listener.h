#pragma once

#include <cstdarg>
#include <cstdint>

namespace game
{

// Reusable listener interface for game-side hook observers. Callbacks default
// to pass-through/no-op behavior so implementations only override what they use.
class IListener
{
public:
    virtual ~IListener() = default;

    virtual std::int64_t OnHookValue(int /*id*/, std::int64_t value,
                                     std::va_list /*context*/) noexcept
    {
        return value;
    }

    virtual int OnHookEvent(int /*id*/, std::va_list /*context*/) noexcept { return 0; }
};

} // namespace game
