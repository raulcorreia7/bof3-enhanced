#include "base/arena.h"

#include <atomic>
#include <cstdint>

namespace core::detail
{

std::uint64_t NextArenaOwnerId() noexcept
{
    static std::atomic<std::uint64_t> s_next_owner_id{1U};
    std::uint64_t id = s_next_owner_id.fetch_add(1U, std::memory_order_relaxed);
    if (id == 0U)
    {
        id = s_next_owner_id.fetch_add(1U, std::memory_order_relaxed);
    }
    return id;
}

} // namespace core::detail
