#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace core::memory
{

// Read-only view of guest memory so upper layers never include console bus internals.
class IMemoryView
{
public:
    virtual ~IMemoryView() = default;

    [[nodiscard]] virtual std::size_t Read(std::uint32_t address,
                                           std::span<std::uint8_t> out) const noexcept = 0;
};

} // namespace core::memory
