#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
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

namespace core
{

inline constexpr bool kArenaAsanEnabled = (CORE_ARENA_HAS_ASAN != 0);

namespace detail
{

[[nodiscard]] std::uint64_t NextArenaOwnerID() noexcept;

inline void PoisonRegion(const void* addr, std::size_t size) noexcept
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

inline void UnpoisonRegion(const void* addr, std::size_t size) noexcept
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

} // namespace detail

struct ArenaMark
{
    std::size_t offset = 0U;
    std::uint64_t generation = 0U;
    std::uint64_t owner_id = 0U;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return owner_id != 0U && generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const ArenaMark&) const noexcept = default;
};

template <typename Storage>
concept ArenaStorage = requires(Storage& storage, const Storage& cstorage) {
    { storage.Data() } noexcept -> std::same_as<std::byte*>;
    { cstorage.Data() } noexcept -> std::same_as<const std::byte*>;
    { cstorage.Capacity() } noexcept -> std::same_as<std::size_t>;
};

class BorrowedStorage
{
public:
    constexpr BorrowedStorage() noexcept = default;

    constexpr explicit BorrowedStorage(std::span<std::byte> bytes) noexcept : m_bytes(bytes) {}

    constexpr BorrowedStorage(std::byte* data, std::size_t capacity) noexcept
        : m_bytes(data != nullptr ? std::span<std::byte>(data, capacity) : std::span<std::byte>{})
    {
    }

    [[nodiscard]] constexpr std::byte* Data() noexcept { return m_bytes.data(); }

    [[nodiscard]] constexpr const std::byte* Data() const noexcept { return m_bytes.data(); }

    [[nodiscard]] constexpr std::size_t Capacity() const noexcept { return m_bytes.size(); }

private:
    std::span<std::byte> m_bytes{};
};

template <std::size_t kBytes> class InlineStorage
{
public:
    InlineStorage() noexcept = default;

    InlineStorage(const InlineStorage&) = delete;
    InlineStorage& operator=(const InlineStorage&) = delete;
    InlineStorage(InlineStorage&&) = delete;
    InlineStorage& operator=(InlineStorage&&) = delete;
    ~InlineStorage() = default;

    [[nodiscard]] std::byte* Data() noexcept { return m_bytes.data(); }

    [[nodiscard]] const std::byte* Data() const noexcept { return m_bytes.data(); }

    [[nodiscard]] constexpr std::size_t Capacity() const noexcept { return kBytes; }

private:
    alignas(std::max_align_t) std::array<std::byte, kBytes> m_bytes{};
};

class HeapStorage
{
public:
    HeapStorage() noexcept = default;

    explicit HeapStorage(std::size_t capacity)
        : m_data(capacity > 0U ? std::make_unique_for_overwrite<std::byte[]>(capacity) : nullptr),
          m_capacity(capacity)
    {
    }

    HeapStorage(const HeapStorage&) = delete;
    HeapStorage& operator=(const HeapStorage&) = delete;

    HeapStorage(HeapStorage&& other) noexcept
        : m_data(std::move(other.m_data)), m_capacity(std::exchange(other.m_capacity, 0U))
    {
    }

    HeapStorage& operator=(HeapStorage&& other) noexcept
    {
        if (this != &other)
        {
            m_data = std::move(other.m_data);
            m_capacity = std::exchange(other.m_capacity, 0U);
        }
        return *this;
    }

    ~HeapStorage() = default;

    [[nodiscard]] std::byte* Data() noexcept { return m_data.get(); }

    [[nodiscard]] const std::byte* Data() const noexcept { return m_data.get(); }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_capacity; }

private:
    std::unique_ptr<std::byte[]> m_data;
    std::size_t m_capacity = 0U;
};

// Zero-vtable bump allocator base holding the single implementation of aligned
// allocation, overflow checks, high-water tracking, ASan poisoning, and
// generation-and-owner-checked marks.
class Arena
{
public:
    Arena() noexcept : m_owner_id(detail::NextArenaOwnerID()) {}

    Arena(std::byte* storage, std::size_t capacity) noexcept
        : m_owner_id(detail::NextArenaOwnerID())
    {
        BindStorage(storage, capacity);
    }

    explicit Arena(std::span<std::byte> storage) noexcept : Arena(storage.data(), storage.size()) {}

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;

    ~Arena() noexcept { DetachAndUnpoison(); }

    [[nodiscard]] void* AllocBytesNoZero(std::size_t size,
                                         std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        constexpr std::size_t kMaxAllocSize =
            static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
        if (m_base == nullptr || !std::has_single_bit(alignment) || size > kMaxAllocSize ||
            size > Remaining())
        {
            return nullptr;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const std::uintptr_t cur_addr = base_addr + m_offset;
        const std::uintptr_t rem = cur_addr & static_cast<std::uintptr_t>(alignment - 1U);
        const std::size_t padding = rem == 0U ? 0U : static_cast<std::size_t>(alignment - rem);
        const std::size_t remaining = m_capacity - m_offset;
        if (padding > remaining || size > remaining - padding)
        {
            return nullptr;
        }
        const std::size_t aligned_offset = m_offset + padding;
        std::byte* const ptr = m_base + aligned_offset;
        detail::UnpoisonRegion(ptr, size);
        m_offset = aligned_offset + size;
        m_last_alloc = ptr;
        if (m_offset > m_peak)
        {
            m_peak = m_offset;
        }
        return ptr;
    }

    [[nodiscard]] void* AllocBytes(std::size_t size,
                                   std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        constexpr std::size_t kMaxAllocSize =
            static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
        if (size > kMaxAllocSize || size > Remaining())
        {
            return nullptr;
        }
        void* const ptr = AllocBytesNoZero(size, alignment);
        if (ptr != nullptr && size > 0U && size <= m_capacity)
        {
            std::memset(ptr, 0, size);
        }
        return ptr;
    }

    [[nodiscard]] void* Calloc(std::size_t count, std::size_t elem_size,
                               std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        if (elem_size != 0U && count > (Remaining() / elem_size))
        {
            return nullptr;
        }
        return AllocBytes(count * elem_size, alignment);
    }

    // Rewinds in O(1) when `ptr` is the latest live allocation; safe no-op otherwise.
    bool FreeLast(const void* ptr) noexcept
    {
        if (m_base == nullptr || ptr == nullptr || ptr != m_last_alloc)
        {
            return false;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const auto ptr_addr = reinterpret_cast<std::uintptr_t>(ptr);
        if (ptr_addr < base_addr)
        {
            return false;
        }
        const auto start = static_cast<std::size_t>(ptr_addr - base_addr);
        if (start > m_offset)
        {
            return false;
        }
        detail::PoisonRegion(m_base + start, m_offset - start);
        m_offset = start;
        m_last_alloc = nullptr;
        return true;
    }

    void Free(const void* ptr) noexcept { (void)FreeLast(ptr); }

    // Grows or shrinks `ptr` in place in O(1) when it is the latest allocation;
    // otherwise allocates a fresh block and copies `min(old_size, new_size)` bytes.
    // `ptr == nullptr` allocates zeroed storage; `new_size == 0` calls `FreeLast`.
    [[nodiscard]] void* ReallocBytes(void* ptr, std::size_t old_size, std::size_t new_size,
                                     std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        if (ptr == nullptr)
        {
            return AllocBytes(new_size, alignment);
        }
        if (new_size == 0U)
        {
            (void)FreeLast(ptr);
            return nullptr;
        }
        if (!std::has_single_bit(alignment))
        {
            return nullptr;
        }
        if (IsTailAllocation(ptr, old_size, alignment))
        {
            return ReallocTailInPlace(static_cast<std::byte*>(ptr), old_size, new_size);
        }
        void* const fresh = AllocBytesNoZero(new_size, alignment);
        if (fresh == nullptr)
        {
            return nullptr;
        }
        const std::size_t copy_bytes = old_size < new_size ? old_size : new_size;
        if (copy_bytes > 0U)
        {
            std::memcpy(fresh, ptr, copy_bytes);
        }
        if (new_size > copy_bytes)
        {
            std::memset(static_cast<std::byte*>(fresh) + copy_bytes, 0, new_size - copy_bytes);
        }
        return fresh;
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* AllocNoZero(std::size_t count = 1U) noexcept
    {
        if (count > (Remaining() / sizeof(T)))
        {
            return nullptr;
        }
        return static_cast<T*>(AllocBytesNoZero(count * sizeof(T), alignof(T)));
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* Alloc(std::size_t count = 1U) noexcept
    {
        if (count > (Remaining() / sizeof(T)))
        {
            return nullptr;
        }
        return static_cast<T*>(AllocBytes(count * sizeof(T), alignof(T)));
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] std::span<T> AllocSpanNoZero(std::size_t count) noexcept
    {
        if (count == 0U)
        {
            return {};
        }
        T* ptr = AllocNoZero<T>(count);
        return ptr != nullptr ? std::span<T>(ptr, count) : std::span<T>{};
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] std::span<T> AllocSpan(std::size_t count) noexcept
    {
        if (count == 0U)
        {
            return {};
        }
        T* ptr = Alloc<T>(count);
        return ptr != nullptr ? std::span<T>(ptr, count) : std::span<T>{};
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T> && std::is_trivially_copyable_v<T>
    [[nodiscard]] T* Realloc(T* ptr, std::size_t old_count, std::size_t new_count) noexcept
    {
        constexpr std::size_t kMaxCount = std::numeric_limits<std::size_t>::max() / sizeof(T);
        if (old_count > kMaxCount || new_count > kMaxCount)
        {
            return nullptr;
        }
        return static_cast<T*>(
            ReallocBytes(ptr, old_count * sizeof(T), new_count * sizeof(T), alignof(T)));
    }

    template <typename T, typename... Args>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* New(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>)
    {
        T* slot = AllocNoZero<T>(1U);
        if (slot == nullptr)
        {
            return nullptr;
        }
        return std::construct_at(slot, std::forward<Args>(args)...);
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T> && std::is_trivially_copyable_v<T>
    [[nodiscard]] std::span<T> Clone(std::span<const T> src) noexcept
    {
        if (src.empty())
        {
            return {};
        }
        const std::span<T> dst = AllocSpanNoZero<T>(src.size());
        if (!dst.empty())
        {
            std::memcpy(dst.data(), src.data(), src.size_bytes());
        }
        return dst;
    }

    [[nodiscard]] std::string_view DupString(std::string_view text) noexcept
    {
        if (text.size() >= Remaining())
        {
            return {};
        }
        char* dst = AllocNoZero<char>(text.size() + 1U);
        if (dst == nullptr)
        {
            return {};
        }
        if (!text.empty())
        {
            std::memcpy(dst, text.data(), text.size());
        }
        dst[text.size()] = '\0';
        return {dst, text.size()};
    }

    [[nodiscard]] ArenaMark Mark() const noexcept
    {
        return ArenaMark{.offset = m_offset, .generation = m_generation, .owner_id = m_owner_id};
    }

    // Rewinds to `mark.offset + keep_bytes` when owner and generation still match
    // and the target lies within `[mark.offset, m_offset]`.
    bool Rewind(ArenaMark mark, std::size_t keep_bytes = 0U) noexcept
    {
        if (mark.owner_id != m_owner_id || mark.generation != m_generation ||
            mark.offset > m_offset || keep_bytes > (m_offset - mark.offset))
        {
            return false;
        }
        const std::size_t target = mark.offset + keep_bytes;
        if (target < m_offset)
        {
            detail::PoisonRegion(m_base + target, m_offset - target);
            m_offset = target;
            m_last_alloc = nullptr;
        }
        return true;
    }

    void Reset() noexcept
    {
        detail::PoisonRegion(m_base, m_offset);
        m_offset = 0U;
        m_last_alloc = nullptr;
        BumpGeneration();
    }

    void ResetPeak() noexcept { m_peak = m_offset; }

    // Returns true when `ptr` lies within the arena's backing range `[base, base + capacity)`.
    [[nodiscard]] bool Owns(const void* ptr) const noexcept
    {
        if (m_base == nullptr || ptr == nullptr)
        {
            return false;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const auto target = reinterpret_cast<std::uintptr_t>(ptr);
        return target >= base_addr && (target - base_addr) < m_capacity;
    }

    [[nodiscard]] std::size_t Used() const noexcept { return m_offset; }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_capacity; }

    [[nodiscard]] std::size_t Remaining() const noexcept { return m_capacity - m_offset; }

    [[nodiscard]] std::size_t Peak() const noexcept { return m_peak; }

protected:
    Arena(Arena&& other) noexcept
        : m_base(std::exchange(other.m_base, nullptr)),
          m_capacity(std::exchange(other.m_capacity, 0U)),
          m_offset(std::exchange(other.m_offset, 0U)), m_peak(std::exchange(other.m_peak, 0U)),
          m_last_alloc(std::exchange(other.m_last_alloc, nullptr)),
          m_generation(other.m_generation),
          m_owner_id(std::exchange(other.m_owner_id, detail::NextArenaOwnerID()))
    {
        other.BumpGeneration();
    }

    Arena& operator=(Arena&& other) noexcept
    {
        if (this != &other)
        {
            DetachAndUnpoison();
            m_base = std::exchange(other.m_base, nullptr);
            m_capacity = std::exchange(other.m_capacity, 0U);
            m_offset = std::exchange(other.m_offset, 0U);
            m_peak = std::exchange(other.m_peak, 0U);
            m_last_alloc = std::exchange(other.m_last_alloc, nullptr);
            m_generation = other.m_generation;
            m_owner_id = std::exchange(other.m_owner_id, detail::NextArenaOwnerID());
            other.BumpGeneration();
        }
        return *this;
    }

    void BindStorage(std::byte* storage, std::size_t capacity) noexcept
    {
        m_base = storage;
        m_capacity = storage != nullptr ? capacity : 0U;
        m_offset = 0U;
        m_peak = 0U;
        m_last_alloc = nullptr;
        detail::PoisonRegion(m_base, m_capacity);
    }

    void TransferStateFrom(Arena& other, std::byte* storage, std::size_t capacity) noexcept
    {
        m_base = storage;
        m_capacity = storage != nullptr ? capacity : 0U;
        m_offset = std::exchange(other.m_offset, 0U);
        m_peak = std::exchange(other.m_peak, 0U);
        m_last_alloc = std::exchange(other.m_last_alloc, nullptr);
        m_generation = other.m_generation;
        m_owner_id = std::exchange(other.m_owner_id, detail::NextArenaOwnerID());
        other.m_base = nullptr;
        other.m_capacity = 0U;
        other.BumpGeneration();
    }

    void DetachAndUnpoison() noexcept
    {
        detail::UnpoisonRegion(m_base, m_capacity);
        m_base = nullptr;
        m_capacity = 0U;
        m_offset = 0U;
        m_peak = 0U;
        m_last_alloc = nullptr;
        BumpGeneration();
    }

private:
    [[nodiscard]] bool IsTailAllocation(const void* ptr, std::size_t old_size,
                                        std::size_t alignment) const noexcept
    {
        if (m_base == nullptr || ptr != m_last_alloc)
        {
            return false;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const auto ptr_addr = reinterpret_cast<std::uintptr_t>(ptr);
        if (ptr_addr < base_addr || (ptr_addr & static_cast<std::uintptr_t>(alignment - 1U)) != 0U)
        {
            return false;
        }
        const auto start = static_cast<std::size_t>(ptr_addr - base_addr);
        return start <= m_offset && old_size == (m_offset - start);
    }

    [[nodiscard]] void* ReallocTailInPlace(std::byte* ptr, std::size_t old_size,
                                           std::size_t new_size) noexcept
    {
        if (new_size <= old_size)
        {
            const std::size_t shrink = old_size - new_size;
            detail::PoisonRegion(ptr + new_size, shrink);
            m_offset -= shrink;
            return ptr;
        }
        const std::size_t grow = new_size - old_size;
        if (grow > Remaining())
        {
            return nullptr;
        }
        std::byte* const tail = m_base + m_offset;
        detail::UnpoisonRegion(tail, grow);
        std::memset(tail, 0, grow);
        m_offset += grow;
        if (m_offset > m_peak)
        {
            m_peak = m_offset;
        }
        return ptr;
    }

    void BumpGeneration() noexcept
    {
        ++m_generation;
        if (m_generation == 0U)
        {
            m_generation = 1U;
        }
    }

    std::byte* m_base = nullptr;
    std::size_t m_capacity = 0U;
    std::size_t m_offset = 0U;
    std::size_t m_peak = 0U;
    std::byte* m_last_alloc = nullptr;
    std::uint64_t m_generation = 1U;
    std::uint64_t m_owner_id = 0U;
};

static_assert(!std::is_polymorphic_v<Arena>);

// Generic zero-vtable arena composing a pluggable storage policy over Arena.
template <ArenaStorage Storage> class BasicArena : public Arena
{
public:
    BasicArena() noexcept(std::is_nothrow_default_constructible_v<Storage>)
        requires std::default_initializable<Storage>
        : Arena(), m_storage()
    {
        BindStorage(m_storage.Data(), m_storage.Capacity());
    }

    explicit BasicArena(Storage storage) noexcept(std::is_nothrow_move_constructible_v<Storage>)
        requires std::move_constructible<Storage>
        : Arena(), m_storage(std::move(storage))
    {
        BindStorage(m_storage.Data(), m_storage.Capacity());
    }

    explicit BasicArena(std::size_t capacity)
        requires std::constructible_from<Storage, std::size_t>
        : Arena(), m_storage(capacity)
    {
        BindStorage(m_storage.Data(), m_storage.Capacity());
    }

    explicit BasicArena(std::span<std::byte> storage) noexcept(
        std::is_nothrow_constructible_v<Storage, std::span<std::byte>>)
        requires std::constructible_from<Storage, std::span<std::byte>>
        : Arena(), m_storage(storage)
    {
        BindStorage(m_storage.Data(), m_storage.Capacity());
    }

    BasicArena(std::byte* storage, std::size_t capacity) noexcept(
        std::is_nothrow_constructible_v<Storage, std::byte*, std::size_t>)
        requires std::constructible_from<Storage, std::byte*, std::size_t>
        : Arena(), m_storage(storage, capacity)
    {
        BindStorage(m_storage.Data(), m_storage.Capacity());
    }

    BasicArena(const BasicArena&) = delete;
    BasicArena& operator=(const BasicArena&) = delete;

    BasicArena(BasicArena&& other) noexcept
        requires std::move_constructible<Storage>
        : Arena(), m_storage(std::move(other.m_storage))
    {
        TransferStateFrom(other, m_storage.Data(), m_storage.Capacity());
    }

    BasicArena& operator=(BasicArena&& other) noexcept
        requires std::is_move_assignable_v<Storage>
    {
        if (this != &other)
        {
            DetachAndUnpoison();
            m_storage = std::move(other.m_storage);
            TransferStateFrom(other, m_storage.Data(), m_storage.Capacity());
        }
        return *this;
    }

    ~BasicArena() noexcept { DetachAndUnpoison(); }

    [[nodiscard]] Arena& Get() noexcept { return *this; }

    [[nodiscard]] const Arena& Get() const noexcept { return *this; }

private:
    Storage m_storage;
};

template <std::size_t kBytes> using StackArena = BasicArena<InlineStorage<kBytes>>;
using HeapArena = BasicArena<HeapStorage>;

template <typename ArenaT> class ArenaScope
{
public:
    explicit ArenaScope(ArenaT& arena) noexcept : m_arena(arena), m_mark(arena.Mark()) {}

    ~ArenaScope() noexcept { (void)m_arena.Rewind(m_mark); }

    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;
    ArenaScope(ArenaScope&&) = delete;
    ArenaScope& operator=(ArenaScope&&) = delete;

private:
    ArenaT& m_arena;
    ArenaMark m_mark;
};

template <typename ArenaT> ArenaScope(ArenaT&) -> ArenaScope<ArenaT>;

} // namespace core

#undef CORE_ARENA_HAS_ASAN
