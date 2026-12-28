#pragma once

#include "engine/input/actions.h"

#include <cstdint>
#include <memory>

namespace platform
{
class IEventListener;
} // namespace platform

namespace runtime
{
class DiskWorker;

class IHostInput : public IInput
{
public:
    virtual void SetWorker(DiskWorker* worker) noexcept = 0;
    [[nodiscard]] virtual bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                                      std::uint32_t duration_ms) noexcept = 0;
    [[nodiscard]] virtual bool RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                              std::uint32_t duration_ms) noexcept = 0;
    virtual void StopRumble() noexcept = 0;
    [[nodiscard]] virtual platform::IEventListener* EventListener() noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IHostInput> CreateHostInput(DiskWorker* worker = nullptr);
} // namespace runtime
