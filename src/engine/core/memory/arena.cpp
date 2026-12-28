#include "engine/core/memory/arena.h"

#include "engine/core/feature_flags.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <cstdlib>
#include <new>

namespace core::memory
{
namespace
{

[[nodiscard]] std::size_t AlignUp(std::size_t value, std::size_t align) noexcept
{
    if (align <= 1U)
    {
        return value;
    }
    const std::size_t rem = value % align;
    if (rem == 0U)
    {
        return value;
    }
    const std::size_t add = align - rem;
    return value > std::numeric_limits<std::size_t>::max() - add ? value : value + add;
}

} // namespace

VirtualArena::VirtualArena(std::size_t reserve_bytes, std::size_t commit_granularity) noexcept
{
    if (reserve_bytes == 0U)
    {
        return;
    }
    const std::size_t page_size = std::max<std::size_t>(platform::memory::VirtualPageSize(), 1U);
    const std::size_t gran =
        std::max<std::size_t>(platform::memory::VirtualAllocationGranularity(), page_size);
    m_commit_granularity = AlignUp(std::max<std::size_t>(commit_granularity, page_size), page_size);

    if constexpr (sizeof(void*) > 4U && !core::kPlatformWasm)
    {
        const std::size_t rounded_reserve = AlignUp(reserve_bytes, gran);
        if (void* base = platform::memory::VirtualReserve(rounded_reserve); base != nullptr)
        {
            m_virtual = true;
            BindReserved(static_cast<std::byte*>(base), rounded_reserve, 0U,
                         &VirtualArena::CommitCallback, this);
            return;
        }
    }

    std::unique_ptr<std::byte[]> heap(new (std::nothrow) std::byte[reserve_bytes]);
    if (!heap)
    {
        return;
    }
    m_heap_fallback = std::move(heap);
    m_virtual = false;
    Bind(m_heap_fallback.get(), reserve_bytes);
}

VirtualArena::VirtualArena(VirtualArena&& other) noexcept
    : Arena(), m_heap_fallback(std::move(other.m_heap_fallback)),
      m_commit_granularity(other.m_commit_granularity), m_virtual(other.m_virtual)
{
    std::byte* storage = m_virtual ? other.BasePtr() : m_heap_fallback.get();
    const CommitFn fn = m_virtual ? &VirtualArena::CommitCallback : nullptr;
    void* ctx = m_virtual ? this : nullptr;
    TransferStateFrom(other, storage, other.Capacity(), fn, ctx);
    other.m_virtual = false;
}

VirtualArena& VirtualArena::operator=(VirtualArena&& other) noexcept
{
    if (this != &other)
    {
        ReleaseStorage();
        m_heap_fallback = std::move(other.m_heap_fallback);
        m_commit_granularity = other.m_commit_granularity;
        m_virtual = other.m_virtual;
        std::byte* storage = m_virtual ? other.BasePtr() : m_heap_fallback.get();
        const CommitFn fn = m_virtual ? &VirtualArena::CommitCallback : nullptr;
        void* ctx = m_virtual ? this : nullptr;
        TransferStateFrom(other, storage, other.Capacity(), fn, ctx);
        other.m_virtual = false;
    }
    return *this;
}

void VirtualArena::Trim(std::size_t retain_bytes) noexcept
{
    if (!m_virtual || BasePtr() == nullptr)
    {
        return;
    }
    const std::size_t keep = std::max(Used(), retain_bytes);
    const std::size_t target = std::min(AlignUp(keep, m_commit_granularity), Capacity());
    const std::size_t current = Committed();
    if (target >= current)
    {
        return;
    }
    std::byte* region = BasePtr() + target;
    const std::size_t release_bytes = current - target;
    detail::UnpoisonRegion(region, release_bytes);
    if (platform::memory::VirtualDecommit(region, release_bytes))
    {
        SetCommittedBytes(target);
    }
    else
    {
        detail::PoisonRegion(region, release_bytes);
    }
}

bool VirtualArena::CommitCallback(void* ctx, std::size_t needed_bytes) noexcept
{
    return ctx != nullptr && static_cast<VirtualArena*>(ctx)->CommitUpTo(needed_bytes);
}

bool VirtualArena::CommitUpTo(std::size_t needed_bytes) noexcept
{
    if (!m_virtual || BasePtr() == nullptr || needed_bytes > Capacity())
    {
        return false;
    }
    const std::size_t current = Committed();
    if (needed_bytes <= current)
    {
        return true;
    }
    const std::size_t target = std::min(AlignUp(needed_bytes, m_commit_granularity), Capacity());
    std::byte* chunk = BasePtr() + current;
    const std::size_t chunk_bytes = target - current;
    if (!platform::memory::VirtualCommit(chunk, chunk_bytes))
    {
        return false;
    }
    detail::PoisonRegion(chunk, chunk_bytes);
    SetCommittedBytes(target);
    return true;
}

void VirtualArena::ReleaseStorage() noexcept
{
    std::byte* base = BasePtr();
    const std::size_t cap = Capacity();
    const bool is_virtual = m_virtual;
    DetachAndUnpoison();
    if (is_virtual && base != nullptr && cap > 0U)
    {
        platform::memory::VirtualRelease(base, cap);
    }
    m_heap_fallback.reset();
    m_virtual = false;
}

void* ArenaResource::do_allocate(std::size_t bytes, std::size_t alignment)
{
    const std::size_t alloc_bytes = bytes == 0U ? 1U : bytes;
    void* ptr = m_arena != nullptr ? m_arena->AllocBytesNoZero(alloc_bytes, alignment) : nullptr;
    if (ptr == nullptr)
    {
#if defined(__cpp_exceptions)
        throw std::bad_alloc();
#else
        std::abort();
#endif
    }
    return ptr;
}

void ArenaResource::do_deallocate(void* /*ptr*/, std::size_t /*bytes*/, std::size_t /*alignment*/)
{
}

bool ArenaResource::do_is_equal(const std::pmr::memory_resource& other) const noexcept
{
    return this == &other;
}

} // namespace core::memory
