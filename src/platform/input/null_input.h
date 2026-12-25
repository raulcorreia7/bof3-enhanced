#pragma once

#include "console/pad_bits.h"

#include <cstdint>

namespace platform::input
{

// Minimal gamepad/input source contract for swappable host/headless input backends.
class IPadInputSource
{
public:
    virtual ~IPadInputSource() = default;

    [[nodiscard]] virtual int ConnectedCount() const noexcept = 0;
    virtual int Sample(psx::PadDeviceState& out) const = 0;
    [[nodiscard]] virtual bool Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                                      std::uint32_t duration_ms) noexcept = 0;
    [[nodiscard]] virtual bool RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                              std::uint32_t duration_ms) noexcept = 0;
    virtual void StopRumble() noexcept = 0;
};

// Zero-SDL3 neutral pad input backend for headless CI and backend swappability tests.
class NullPadInputSource final : public IPadInputSource
{
public:
    [[nodiscard]] int ConnectedCount() const noexcept override { return 0; }

    int Sample(psx::PadDeviceState& out) const override
    {
        out = {};
        return 0;
    }

    [[nodiscard]] bool Rumble(std::uint16_t /*low_frequency*/, std::uint16_t /*high_frequency*/,
                              std::uint32_t /*duration_ms*/) noexcept override
    {
        return false;
    }

    [[nodiscard]] bool RumbleTriggers(std::uint16_t /*left*/, std::uint16_t /*right*/,
                                      std::uint32_t /*duration_ms*/) noexcept override
    {
        return false;
    }

    void StopRumble() noexcept override {}
};

} // namespace platform::input
