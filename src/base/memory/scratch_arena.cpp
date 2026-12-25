#include "base/memory/scratch_arena.h"

#include "base/memory/arena.h"

#include <cstddef>

namespace core::memory
{
namespace
{

struct SharedScratchPool
{
    HeapArena heap;
    std::size_t users = 0U;
};

SharedScratchPool& Pool() noexcept
{
    thread_local SharedScratchPool s_pool;
    return s_pool;
}

} // namespace

void ScratchLease::Acquire() noexcept
{
    if (m_held)
    {
        return;
    }
    SharedScratchPool& pool = Pool();
    if (pool.users == 0U)
    {
        pool.heap = HeapArena(kSharedScratchArenaBytes);
    }
    ++pool.users;
    m_held = true;
}

void ScratchLease::Release() noexcept
{
    if (!m_held)
    {
        return;
    }
    m_held = false;
    SharedScratchPool& pool = Pool();
    if (pool.users == 0U)
    {
        return;
    }
    --pool.users;
    if (pool.users == 0U)
    {
        pool.heap = HeapArena{};
    }
}

Arena& SharedScratchArena() noexcept
{
    return Pool().heap.Get();
}

std::size_t SharedScratchUserCount() noexcept
{
    return Pool().users;
}

std::size_t SharedScratchCapacity() noexcept
{
    return Pool().heap.Capacity();
}

} // namespace core::memory
