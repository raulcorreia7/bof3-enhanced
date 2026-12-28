#pragma once

#include "engine/core/memory/arena.h"

#include <cstddef>
#include <span>
#include <utility>

namespace core::memory
{

inline constexpr std::size_t kSharedScratchArenaBytes = std::size_t{16U} * 1024U * 1024U;
inline constexpr std::size_t kScratchRetainBytes = std::size_t{256U} * 1024U;

class ScratchLease
{
public:
    ScratchLease() noexcept = default;

    explicit ScratchLease(bool acquire) noexcept
    {
        if (acquire)
        {
            Acquire();
        }
    }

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

class ScopedScratch
{
public:
    explicit ScopedScratch(const Arena* conflict = nullptr) noexcept;
    explicit ScopedScratch(std::span<const Arena* const> conflicts) noexcept;

    ~ScopedScratch() noexcept;

    ScopedScratch(const ScopedScratch&) = delete;
    ScopedScratch& operator=(const ScopedScratch&) = delete;
    ScopedScratch(ScopedScratch&&) = delete;
    ScopedScratch& operator=(ScopedScratch&&) = delete;

    [[nodiscard]] Arena& Get() const noexcept { return *m_arena; }

private:
    std::size_t m_slot = 0U;
    Arena* m_arena = nullptr;
    ArenaMark m_mark{};
};

} // namespace core::memory
