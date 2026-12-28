#include "engine/core/memory/scratch_arena.h"

#include "engine/core/memory/arena.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace core::memory
{
namespace
{

constexpr std::size_t kScratchSlotCount = 2U;

struct ScratchSlot
{
    VirtualArena arena;
    std::size_t users = 0U;
};

struct ScratchPool
{
    std::array<ScratchSlot, kScratchSlotCount> slots;
};

ScratchPool& Pool() noexcept
{
    thread_local ScratchPool s_pool;
    return s_pool;
}

Arena& AcquireSlot(std::size_t index) noexcept
{
    ScratchSlot& slot = Pool().slots[index];
    if (slot.arena.Capacity() == 0U)
    {
        slot.arena = VirtualArena(kSharedScratchArenaBytes);
    }
    ++slot.users;
    return slot.arena.Get();
}

void ReleaseSlot(std::size_t index, bool reset_on_zero) noexcept
{
    ScratchSlot& slot = Pool().slots[index];
    if (slot.users == 0U)
    {
        return;
    }
    --slot.users;
    if (slot.users == 0U)
    {
        if (reset_on_zero)
        {
            slot.arena.Reset();
        }
        slot.arena.Trim(kScratchRetainBytes);
    }
}

std::size_t PickSlot(std::span<const Arena* const> conflicts) noexcept
{
    ScratchPool& pool = Pool();
    for (std::size_t i = 0U; i < kScratchSlotCount; ++i)
    {
        const Arena* candidate = &pool.slots[i].arena.Get();
        const bool collides =
            std::any_of(conflicts.begin(), conflicts.end(),
                        [candidate](const Arena* c) { return c != nullptr && c == candidate; });
        if (!collides)
        {
            return i;
        }
    }
    return 0U;
}

} // namespace

void ScratchLease::Acquire() noexcept
{
    if (m_held)
    {
        return;
    }
    (void)AcquireSlot(0U);
    m_held = true;
}

void ScratchLease::Release() noexcept
{
    if (!m_held)
    {
        return;
    }
    m_held = false;
    ReleaseSlot(0U, true);
}

Arena& SharedScratchArena() noexcept
{
    return Pool().slots[0].arena.Get();
}

std::size_t SharedScratchUserCount() noexcept
{
    return Pool().slots[0].users;
}

std::size_t SharedScratchCapacity() noexcept
{
    const ScratchSlot& slot = Pool().slots[0];
    return slot.users > 0U ? slot.arena.Capacity() : 0U;
}

ScopedScratch::ScopedScratch(const Arena* conflict) noexcept
{
    const std::array<const Arena*, 1U> conflicts = {conflict};
    m_slot = PickSlot(conflicts);
    m_arena = &AcquireSlot(m_slot);
    m_mark = m_arena->Mark();
}

ScopedScratch::ScopedScratch(std::span<const Arena* const> conflicts) noexcept
{
    m_slot = PickSlot(conflicts);
    m_arena = &AcquireSlot(m_slot);
    m_mark = m_arena->Mark();
}

ScopedScratch::~ScopedScratch() noexcept
{
    if (m_arena != nullptr)
    {
        (void)m_arena->Rewind(m_mark);
        ReleaseSlot(m_slot, false);
    }
}

} // namespace core::memory
