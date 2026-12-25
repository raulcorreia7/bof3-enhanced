#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
  #define CORE_ARENA_HAS_ASAN 1
#elif defined(__has_feature)
  #if __has_feature(address_sanitizer)
    #define CORE_ARENA_HAS_ASAN 1
  #else
    #define CORE_ARENA_HAS_ASAN 0
  #endif
#else
  #define CORE_ARENA_HAS_ASAN 0
#endif

#if CORE_ARENA_HAS_ASAN
  #include <sanitizer/asan_interface.h>
#endif

namespace core::memory
{

inline constexpr bool kArenaAsanEnabled = CORE_ARENA_HAS_ASAN != 0;

namespace detail
{

inline void PoisonRegion(void* addr, std::size_t size) noexcept
{
#if CORE_ARENA_HAS_ASAN
    if (addr != nullptr && size > 0U)
    {
        ASAN_POISON_MEMORY_REGION(addr, size);
    }
#else
    (void)addr;
    (void)size;
#endif
}

inline void UnpoisonRegion(void* addr, std::size_t size) noexcept
{
#if CORE_ARENA_HAS_ASAN
    if (addr != nullptr && size > 0U)
    {
        ASAN_UNPOISON_MEMORY_REGION(addr, size);
    }
#else
    (void)addr;
    (void)size;
#endif
}

[[nodiscard]] inline bool IsAddressPoisoned(const void* addr) noexcept
{
#if CORE_ARENA_HAS_ASAN
    return addr != nullptr && __asan_address_is_poisoned(addr) != 0;
#else
    (void)addr;
    return false;
#endif
}

[[nodiscard]] constexpr bool IsValidAlignment(std::size_t align) noexcept
{
    return align > 0U && std::has_single_bit(align);
}

} // namespace detail

struct ArenaMark
{
    std::size_t offset = 0U;
    std::uint64_t generation = 0U;
    const std::byte* base = nullptr;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return base != nullptr && generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const ArenaMark&) const noexcept = default;
};

// Non-owning linear bump allocator with Mark/Rewind, Reset, and optional ASan poisoning.
class Arena
{
public:
    Arena() noexcept = default;

    Arena(std::byte* storage, std::size_t capacity) noexcept { Bind(storage, capacity); }

    explicit Arena(std::span<std::byte> storage) noexcept : Arena(storage.data(), storage.size()) {}

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    Arena(Arena&& other) noexcept { TransferStateFrom(other, other.m_base, other.m_capacity); }

    Arena& operator=(Arena&& other) noexcept
    {
        if (this != &other)
        {
            DetachAndUnpoison();
            TransferStateFrom(other, other.m_base, other.m_capacity);
        }
        return *this;
    }

    ~Arena() noexcept { DetachAndUnpoison(); }

    [[nodiscard]] void* AllocBytesNoZero(std::size_t size,
                                         std::size_t align = alignof(std::max_align_t)) noexcept
    {
        if (m_base == nullptr || !detail::IsValidAlignment(align))
        {
            return nullptr;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const std::size_t misalign =
            static_cast<std::size_t>((base_addr + m_offset) & (align - 1U));
        const std::size_t pad = misalign == 0U ? 0U : (align - misalign);
        if (pad > m_capacity - m_offset)
        {
            return nullptr;
        }
        const std::size_t start = m_offset + pad;
        if (size > m_capacity - start)
        {
            return nullptr;
        }
        std::byte* ptr = m_base + start;
        detail::UnpoisonRegion(ptr, size);
        m_offset = start + size;
        m_peak = std::max(m_peak, m_offset);
        return ptr;
    }

    [[nodiscard]] void* AllocBytes(std::size_t size,
                                   std::size_t align = alignof(std::max_align_t)) noexcept
    {
        if (size > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()))
        {
            return nullptr;
        }
        void* ptr = AllocBytesNoZero(size, align);
        if (ptr != nullptr && size > 0U)
        {
            std::memset(ptr, 0, size);
        }
        return ptr;
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* AllocNoZero(std::size_t count = 1U) noexcept
    {
        if (count == 0U || count > std::numeric_limits<std::size_t>::max() / sizeof(T))
        {
            return nullptr;
        }
        return static_cast<T*>(AllocBytesNoZero(count * sizeof(T), alignof(T)));
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* Alloc(std::size_t count = 1U) noexcept
    {
        if (count == 0U || count > std::numeric_limits<std::size_t>::max() / sizeof(T))
        {
            return nullptr;
        }
        return static_cast<T*>(AllocBytes(count * sizeof(T), alignof(T)));
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] std::span<T> AllocSpanNoZero(std::size_t count) noexcept
    {
        T* ptr = AllocNoZero<T>(count);
        return ptr != nullptr ? std::span<T>(ptr, count) : std::span<T>{};
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] std::span<T> AllocSpan(std::size_t count) noexcept
    {
        T* ptr = Alloc<T>(count);
        return ptr != nullptr ? std::span<T>(ptr, count) : std::span<T>{};
    }

    template <typename T, typename... Args>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* New(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>)
    {
        void* mem = AllocBytesNoZero(sizeof(T), alignof(T));
        return mem != nullptr ? std::construct_at(static_cast<T*>(mem), std::forward<Args>(args)...)
                              : nullptr;
    }

    [[nodiscard]] ArenaMark Mark() const noexcept
    {
        return ArenaMark{.offset = m_offset, .generation = m_generation, .base = m_base};
    }

    bool Rewind(ArenaMark mark, std::size_t keep_bytes = 0U) noexcept
    {
        if (!mark.IsValid() || mark.base != m_base || mark.generation != m_generation ||
            mark.offset > m_offset || keep_bytes > m_offset - mark.offset)
        {
            return false;
        }
        const std::size_t target = mark.offset + keep_bytes;
        detail::PoisonRegion(m_base + target, m_offset - target);
        m_offset = target;
        return true;
    }

    void Reset() noexcept
    {
        if (m_base != nullptr && m_capacity > 0U)
        {
            detail::PoisonRegion(m_base, m_capacity);
        }
        m_offset = 0U;
        ++m_generation;
    }

    [[nodiscard]] bool Owns(const void* ptr) const noexcept
    {
        if (m_base == nullptr || ptr == nullptr)
        {
            return false;
        }
        const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
        const auto start = reinterpret_cast<std::uintptr_t>(m_base);
        return addr >= start && (addr - start) < m_capacity;
    }

    [[nodiscard]] std::size_t Used() const noexcept { return m_offset; }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_capacity; }

    [[nodiscard]] std::size_t Remaining() const noexcept { return m_capacity - m_offset; }

    [[nodiscard]] std::size_t Peak() const noexcept { return m_peak; }

protected:
    void Bind(std::byte* storage, std::size_t capacity) noexcept
    {
        m_base = capacity > 0U ? storage : nullptr;
        m_capacity = m_base != nullptr ? capacity : 0U;
        m_offset = 0U;
        m_peak = 0U;
        m_generation = 1U;
        detail::PoisonRegion(m_base, m_capacity);
    }

    void DetachAndUnpoison() noexcept
    {
        if (m_base != nullptr && m_capacity > 0U)
        {
            detail::UnpoisonRegion(m_base, m_capacity);
        }
        m_base = nullptr;
        m_capacity = 0U;
        m_offset = 0U;
        m_peak = 0U;
        ++m_generation;
    }

    void TransferStateFrom(Arena& other, std::byte* storage, std::size_t capacity) noexcept
    {
        m_base = capacity > 0U ? storage : nullptr;
        m_capacity = m_base != nullptr ? capacity : 0U;
        m_offset = other.m_offset;
        m_peak = other.m_peak;
        m_generation = other.m_generation;
        other.m_base = nullptr;
        other.m_capacity = 0U;
        other.m_offset = 0U;
        other.m_peak = 0U;
        ++other.m_generation;
    }

private:
    std::byte* m_base = nullptr;
    std::size_t m_capacity = 0U;
    std::size_t m_offset = 0U;
    std::size_t m_peak = 0U;
    std::uint64_t m_generation = 1U;
};

static_assert(!std::is_polymorphic_v<Arena>);

template <std::size_t kBytes> class StackArena final : public Arena
{
public:
    StackArena() noexcept { Bind(m_storage.data(), kBytes); }

    ~StackArena() noexcept { DetachAndUnpoison(); }

    StackArena(const StackArena&) = delete;
    StackArena& operator=(const StackArena&) = delete;
    StackArena(StackArena&&) = delete;
    StackArena& operator=(StackArena&&) = delete;

    [[nodiscard]] Arena& Get() noexcept { return *this; }

    [[nodiscard]] const Arena& Get() const noexcept { return *this; }

private:
    alignas(std::max_align_t) std::array<std::byte, kBytes> m_storage{};
};

class HeapArena final : public Arena
{
public:
    HeapArena() noexcept = default;

    explicit HeapArena(std::size_t capacity)
        : m_storage(capacity > 0U ? std::make_unique<std::byte[]>(capacity) : nullptr)
    {
        Bind(m_storage.get(), capacity);
    }

    ~HeapArena() noexcept { DetachAndUnpoison(); }

    HeapArena(const HeapArena&) = delete;
    HeapArena& operator=(const HeapArena&) = delete;

    HeapArena(HeapArena&& other) noexcept : Arena(), m_storage(std::move(other.m_storage))
    {
        TransferStateFrom(other, m_storage.get(), other.Capacity());
    }

    HeapArena& operator=(HeapArena&& other) noexcept
    {
        if (this != &other)
        {
            DetachAndUnpoison();
            m_storage = std::move(other.m_storage);
            TransferStateFrom(other, m_storage.get(), other.Capacity());
        }
        return *this;
    }

    [[nodiscard]] Arena& Get() noexcept { return *this; }

    [[nodiscard]] const Arena& Get() const noexcept { return *this; }

private:
    std::unique_ptr<std::byte[]> m_storage;
};

class ArenaScope
{
public:
    explicit ArenaScope(Arena& arena) noexcept : m_arena(arena), m_mark(arena.Mark()) {}

    ~ArenaScope() noexcept { (void)m_arena.Rewind(m_mark); }

    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;
    ArenaScope(ArenaScope&&) = delete;
    ArenaScope& operator=(ArenaScope&&) = delete;

private:
    Arena& m_arena;
    ArenaMark m_mark;
};

} // namespace core::memory
