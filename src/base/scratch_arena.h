#pragma once

#include "base/arena.h"

#include <cstddef>
#include <utility>

namespace core
{

inline constexpr std::size_t kSharedScratchArenaBytes = std::size_t{12U} * 1024U * 1024U;

class ScratchLease
{
public:
    ScratchLease() noexcept = default;

    ~ScratchLease() noexcept { Release(); }

    ScratchLease(const ScratchLease&) = delete;
    ScratchLease& operator=(const ScratchLease&) = delete;

    ScratchLease(ScratchLease&& other) noexcept : m_held(std::exchange(other.m_held, false)) {}

    ScratchLease& operator=(ScratchLease&& other) noexcept
    {
        if (this != &other)
        {
            Release();
            m_held = std::exchange(other.m_held, false);
        }
        return *this;
    }

    void Acquire() noexcept;
    void Release() noexcept;

    [[nodiscard]] bool IsHeld() const noexcept { return m_held; }

private:
    bool m_held = false;
};

[[nodiscard]] Arena& SharedScratchArena() noexcept;
[[nodiscard]] std::size_t SharedScratchUserCount() noexcept;
[[nodiscard]] std::size_t SharedScratchCapacity() noexcept;

} // namespace core
