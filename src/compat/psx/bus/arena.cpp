#include "compat/psx/bus/arena.h"

#include "compat/psx/bus/address_space.h"
#include "engine/core/math/endian.h"
#include "engine/core/memory/memory.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace psx
{
namespace
{
MemoryArenas* s_active_arenas = nullptr;
// Binding is machine-thread only. Owned bytes must never outlive their owner via a peer.
std::vector<MemoryArenas*> s_live_arenas;
constexpr std::uint32_t kScratchPtrDelta1 =
    static_cast<std::uint32_t>(sizeof(std::uintptr_t) - sizeof(std::uint32_t));
constexpr std::uint32_t kScratchPtrDelta2 = kScratchPtrDelta1 * 2U;
constexpr std::size_t kScratchCellsBytes = 0x10U;
constexpr std::size_t kScratchVectorsBytes = 0x30U;
constexpr std::size_t kScratchTailBytes = 0x3B8U;
constexpr std::size_t kScratchPs1AreaLoadOff = 0x10U;
constexpr std::size_t kScratchPs1VecOff = 0x14U;
constexpr std::size_t kScratchPs1SelfOff = 0x44U;
constexpr std::size_t kScratchPs1TailOff = 0x48U;
constexpr std::size_t kScratchHostAreaLoadOff = 0x10U;
constexpr std::size_t kScratchHostVecOff = kScratchPs1VecOff + kScratchPtrDelta1;
constexpr std::size_t kScratchHostSelfOff = kScratchPs1SelfOff + kScratchPtrDelta1;
constexpr std::size_t kScratchHostTailOff = kScratchPs1TailOff + kScratchPtrDelta2;
static_assert(kScratchPs1TailOff + kScratchTailBytes == kArenaScratchpadBytes);

std::uint32_t PackScratchPointerSlot(const std::uint8_t* slot) noexcept
{
    std::uintptr_t val = 0U;
    core::memory::MemoryCopy(&val, slot, sizeof(val));
    if (val == 0U)
    {
        return 0U;
    }
    if (const std::uint32_t guest = PackableGuestAddress(reinterpret_cast<const void*>(val));
        guest != 0U)
    {
        return guest;
    }
    // Preserve raw 32-bit sentinel values; never truncate a 64-bit host pointer.
    if (val <= std::numeric_limits<std::uint32_t>::max())
    {
        return static_cast<std::uint32_t>(val);
    }
    return 0U;
}

void UnpackScratchPointerSlot(std::uint32_t token, std::uint8_t* slot) noexcept
{
    std::uintptr_t val = 0U;
    if (token != 0U)
    {
        if (std::uint8_t* host = HostPointer(token); host != nullptr)
        {
            val = reinterpret_cast<std::uintptr_t>(host);
        }
        else
        {
            val = static_cast<std::uintptr_t>(token);
        }
    }
    core::memory::MemoryCopy(slot, &val, sizeof(val));
}
}

MemoryArenas& DefaultArenas()
{
    static MemoryArenas s_default_arenas;
    return s_default_arenas;
}

namespace
{
constexpr std::size_t kScratchBackingBytes = kArenaScratchpadBytes + kArenaAlign;

std::uint64_t NextGeneration() noexcept
{
    static std::atomic<std::uint64_t> s_generation{0U};
    return s_generation.fetch_add(1U, std::memory_order_relaxed) + 1U;
}

constexpr bool ValidLayout() noexcept
{
    std::uint32_t base = kArenaRangeBase;
    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const auto& desc = kArenaTable[i];
        if (static_cast<std::size_t>(desc.id) != i || desc.ps1_base != base ||
            base % kArenaAlign != 0U || desc.size == 0U || desc.size > kArenaRangeEnd - base)
        {
            return false;
        }
        base += desc.size;
    }
    return base == kArenaRangeEnd;
}

static_assert(ValidLayout());
static_assert(kArenaTotalBytes % kArenaAlign == 0U);
static_assert(kArenaScratchpadBytes % kArenaAlign == 0U);

bool Overlaps(const void* a, std::size_t a_size, const void* b, std::size_t b_size) noexcept
{
    if (!a || !b)
    {
        return false;
    }
    const auto left = reinterpret_cast<std::uintptr_t>(a);
    const auto right = reinterpret_cast<std::uintptr_t>(b);
    return left <= right ? right - left < a_size : left - right < b_size;
}

bool BackingsOverlap(const void* slab, const void* scratch, const void* other_slab,
                     const void* other_scratch) noexcept
{
    return Overlaps(slab, kArenaTotalBytes, other_slab, kArenaTotalBytes) ||
           Overlaps(scratch, kScratchBackingBytes, other_scratch, kScratchBackingBytes) ||
           Overlaps(slab, kArenaTotalBytes, other_scratch, kScratchBackingBytes) ||
           Overlaps(scratch, kScratchBackingBytes, other_slab, kArenaTotalBytes);
}

bool ValidBacking(std::span<std::uint8_t> bytes, std::size_t required) noexcept
{
    return bytes.data() == nullptr ||
           (bytes.size() >= required &&
            reinterpret_cast<std::uintptr_t>(bytes.data()) % kArenaAlign == 0U);
}
}

MemoryArenas::MemoryArenas() noexcept : m_generation(NextGeneration())
{
    s_live_arenas.push_back(this);
}

MemoryArenas::~MemoryArenas()
{
    std::erase(s_live_arenas, this);
}

bool MemoryArenas::SharesBacking(const MemoryArenas& other) const noexcept
{
    return BackingsOverlap(m_external_slab, m_external_scratchpad, other.m_external_slab,
                           other.m_external_scratchpad);
}

bool MemoryArenas::HasBorrows() const noexcept
{
    return m_borrows != 0U ||
           std::ranges::any_of(s_live_arenas, [this](const MemoryArenas* peer)
                               { return peer->m_borrows != 0U && SharesBacking(*peer); });
}

void MemoryArenas::InvalidateReferences() noexcept
{
    m_generation = NextGeneration();
    for (auto* peer : s_live_arenas)
    {
        if (peer != this && SharesBacking(*peer))
        {
            peer->m_generation = NextGeneration();
        }
    }
}

bool MemoryArenas::CanBind(std::span<std::uint8_t> slab,
                           std::span<std::uint8_t> scratchpad) const noexcept
{
    if (HasBorrows() || !ValidBacking(slab, kArenaTotalBytes) ||
        !ValidBacking(scratchpad, kScratchBackingBytes) ||
        Overlaps(slab.data(), kArenaTotalBytes, scratchpad.data(), kScratchBackingBytes))
    {
        return false;
    }
    return std::ranges::none_of(s_live_arenas,
                                [slab, scratchpad](const MemoryArenas* owner)
                                {
                                    return BackingsOverlap(slab.data(), scratchpad.data(),
                                                           owner->m_slab.get(),
                                                           owner->m_scratchpad.data());
                                });
}

bool MemoryArenas::TryBindExternal(std::span<std::uint8_t> slab,
                                   std::span<std::uint8_t> scratchpad) noexcept
{
    if (!CanBind(slab, scratchpad))
    {
        return false;
    }
    m_external_slab = slab.data();
    m_external_scratchpad = scratchpad.data();
    if (m_external_slab != nullptr)
    {
        m_slab.reset();
    }
    m_generation = NextGeneration();
    return true;
}

void MemoryArenas::BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    (void)TryBindExternal({slab, slab ? kArenaTotalBytes : 0U},
                          {scratchpad, scratchpad ? kScratchBackingBytes : 0U});
}

bool TryBindDefaultArenas(std::span<std::uint8_t> slab, std::span<std::uint8_t> scratchpad) noexcept
{
    auto& defaults = DefaultArenas();
    if ((s_active_arenas && !s_active_arenas->CanBind(slab, scratchpad)) ||
        !defaults.TryBindExternal(slab, scratchpad))
    {
        return false;
    }
    return !s_active_arenas || s_active_arenas == &defaults ||
           s_active_arenas->TryBindExternal(slab, scratchpad);
}

void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept
{
    (void)TryBindDefaultArenas({slab, slab ? kArenaTotalBytes : 0U},
                               {scratchpad, scratchpad ? kScratchBackingBytes : 0U});
}

void MemoryArenas::EnsureOwnSlab() const
{
    if (m_external_slab == nullptr && !m_slab)
    {
        m_slab = std::make_unique<AlignedBlock[]>(kArenaBlockCount);
    }
}

std::uint8_t* MemoryArenas::SlabData() noexcept
{
    EnsureOwnSlab();
    return m_external_slab != nullptr ? m_external_slab : m_slab[0].bytes.data();
}

const std::uint8_t* MemoryArenas::SlabData() const noexcept
{
    EnsureOwnSlab();
    return m_external_slab != nullptr ? m_external_slab : m_slab[0].bytes.data();
}

std::uint8_t* MemoryArenas::ScratchpadData() noexcept
{
    return m_external_scratchpad != nullptr ? m_external_scratchpad : m_scratchpad.data();
}

const std::uint8_t* MemoryArenas::ScratchpadData() const noexcept
{
    return m_external_scratchpad != nullptr ? m_external_scratchpad : m_scratchpad.data();
}

void MemoryArenas::Reset() noexcept
{
    (void)TryReset();
}

bool MemoryArenas::TryReset() noexcept
{
    if (HasBorrows())
    {
        return false;
    }
    InvalidateReferences();
    if (m_external_slab != nullptr)
    {
        core::memory::MemorySet(m_external_slab, 0, kArenaTotalBytes);
    }
    else if (m_slab != nullptr)
    {
        core::memory::MemorySet(m_slab[0].bytes.data(), 0, kArenaTotalBytes);
    }
    core::memory::MemorySet(ScratchpadData(), 0, kScratchBackingBytes);
    return true;
}

std::span<std::uint8_t> MemoryArenas::Region(ArenaID id) noexcept
{
    const auto view = static_cast<const MemoryArenas*>(this)->Region(id);
    return {const_cast<std::uint8_t*>(view.data()), view.size()};
}

std::span<const std::uint8_t> MemoryArenas::Region(ArenaID id) const noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kArenaCount)
    {
        return {};
    }
    const ArenaDesc& desc = kArenaTable[idx];
    return {SlabData() + (desc.ps1_base - kArenaRangeBase), desc.size};
}

std::span<std::uint8_t> MemoryArenas::Scratchpad() noexcept
{
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::span<const std::uint8_t> MemoryArenas::Scratchpad() const noexcept
{
    return {ScratchpadData(), kArenaScratchpadBytes};
}

std::span<const std::uint8_t> MemoryArenas::ExternalScratchpad() const noexcept
{
    if (m_external_scratchpad == nullptr)
    {
        return {};
    }
    return {m_external_scratchpad, kArenaScratchpadBytes + kArenaAlign};
}

std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) noexcept
{
    return const_cast<std::uint8_t*>(static_cast<const MemoryArenas*>(this)->Resolve(ps1_addr));
}

namespace
{
std::uint32_t ScratchGuestToHostOffset(std::uint32_t off, bool external) noexcept
{
    if (!external || off == kArenaScratchpadBytes)
    {
        return off;
    }
    if (off >= kScratchPs1TailOff)
    {
        return off + kScratchPtrDelta2;
    }
    if (off >= kScratchPs1VecOff)
    {
        return off + kScratchPtrDelta1;
    }
    return off;
}
} // namespace

ArenaReference MemoryArenas::Reference(ArenaID owner, std::uint32_t address, std::size_t size,
                                       std::size_t alignment) const noexcept
{
    return {owner, address, size, alignment, m_generation};
}

ArenaBorrow::ArenaBorrow(MemoryArenas& arenas, std::span<std::uint8_t> bytes) noexcept
    : m_arenas(&arenas), m_bytes(bytes)
{
    ++m_arenas->m_borrows;
}

ArenaBorrow::~ArenaBorrow()
{
    if (m_arenas)
    {
        --m_arenas->m_borrows;
    }
}

ArenaBorrow MemoryArenas::Borrow(ArenaReference ref) noexcept
{
    if (ref.generation != m_generation)
    {
        ++m_diagnostics.stale_references;
        return {};
    }
    if (ref.size == 0U || !std::has_single_bit(ref.alignment) || ref.alignment > kArenaAlign ||
        ref.address % ref.alignment != 0U)
    {
        return {};
    }
    const auto idx = static_cast<std::size_t>(ref.owner);
    if (idx >= kArenaCount && ref.owner != ArenaID::Scratchpad)
    {
        return {};
    }
    constexpr ArenaDesc kScratch{ArenaID::Scratchpad, "scratchpad", kArenaScratchpadBase,
                                 kArenaScratchpadBytes};
    const auto& desc = ref.owner == ArenaID::Scratchpad ? kScratch : kArenaTable[idx];
    const auto offset = ref.address - desc.ps1_base;
    if (offset >= desc.size || ref.size > desc.size - offset)
    {
        return {};
    }
    auto* const start = Resolve(ref.address);
    const auto last = ref.address + static_cast<std::uint32_t>(ref.size - 1U);
    // Widened pointer slots can split a guest interval into discontiguous host ranges.
    if (Resolve(last) != start + (ref.size - 1U) ||
        reinterpret_cast<std::uintptr_t>(start) % ref.alignment != 0U)
    {
        return {};
    }
    auto& high_water = m_diagnostics.high_water_bytes[idx];
    high_water = std::max(high_water, offset + ref.size);
    return {*this, {start, ref.size}};
}

const std::uint8_t* MemoryArenas::Resolve(std::uint32_t ps1_addr) const noexcept
{
    if (ps1_addr >= kArenaRangeBase && ps1_addr < kArenaRangeEnd)
    {
        return SlabData() + (ps1_addr - kArenaRangeBase);
    }
    if (ps1_addr >= kArenaScratchpadBase &&
        ps1_addr - kArenaScratchpadBase <= kArenaScratchpadBytes)
    {
        const std::uint32_t off = ps1_addr - kArenaScratchpadBase;
        return ScratchpadData() + ScratchGuestToHostOffset(off, m_external_scratchpad != nullptr);
    }
    return nullptr;
}

namespace
{
std::uint32_t ScratchHostToGuestOffset(std::uint32_t host_off, bool external) noexcept
{
    if (!external)
    {
        return host_off;
    }
    if (host_off >= kScratchHostTailOff)
    {
        return host_off - kScratchPtrDelta2;
    }
    if (host_off >= kScratchHostVecOff)
    {
        return host_off - kScratchPtrDelta1;
    }
    return host_off;
}
} // namespace

std::uint32_t MemoryArenas::GuestAddress(const void* host) const noexcept
{
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (m_external_slab != nullptr || m_slab != nullptr)
    {
        const auto slab_base = reinterpret_cast<std::uintptr_t>(SlabData());
        if (addr >= slab_base && addr - slab_base < kArenaTotalBytes)
        {
            return kArenaRangeBase + static_cast<std::uint32_t>(addr - slab_base);
        }
    }
    const auto sp_base = reinterpret_cast<std::uintptr_t>(ScratchpadData());
    const bool external = m_external_scratchpad != nullptr;
    const std::size_t sp_limit =
        external ? (kArenaScratchpadBytes + kScratchPtrDelta2) : kArenaScratchpadBytes;
    if (addr >= sp_base && addr - sp_base <= sp_limit)
    {
        const auto host_off = static_cast<std::uint32_t>(addr - sp_base);
        return kArenaScratchpadBase + ScratchHostToGuestOffset(host_off, external);
    }
    return 0U;
}

bool MemoryArenas::CanonicalizeScratchpad(std::span<std::uint8_t> out) const noexcept
{
    if (out.size() < kArenaScratchpadBytes)
    {
        return false;
    }
    if (m_external_scratchpad == nullptr)
    {
        core::memory::MemoryCopy(out.data(), ScratchpadData(), kArenaScratchpadBytes);
        return true;
    }
    const std::uint8_t* const ext = m_external_scratchpad;
    core::memory::MemoryCopy(out.data(), ext, kScratchCellsBytes);
    core::endian::WriteInt<std::uint32_t, false>(
        out.data() + kScratchPs1AreaLoadOff, PackScratchPointerSlot(ext + kScratchHostAreaLoadOff));
    core::memory::MemoryCopy(out.data() + kScratchPs1VecOff, ext + kScratchHostVecOff,
                             kScratchVectorsBytes);
    core::endian::WriteInt<std::uint32_t, false>(out.data() + kScratchPs1SelfOff,
                                                 PackScratchPointerSlot(ext + kScratchHostSelfOff));
    core::memory::MemoryCopy(out.data() + kScratchPs1TailOff, ext + kScratchHostTailOff,
                             kScratchTailBytes);
    return true;
}

bool MemoryArenas::RestoreCanonicalScratchpad(std::span<const std::uint8_t> in) noexcept
{
    if (HasBorrows() || in.size() != kArenaScratchpadBytes)
    {
        return false;
    }
    InvalidateReferences();
    if (m_external_scratchpad == nullptr)
    {
        core::memory::MemoryCopy(ScratchpadData(), in.data(), kArenaScratchpadBytes);
        return true;
    }
    std::uint8_t* const ext = m_external_scratchpad;
    core::memory::MemoryCopy(ext, in.data(), kScratchCellsBytes);
    UnpackScratchPointerSlot(core::endian::ReadLe32(in.data() + kScratchPs1AreaLoadOff),
                             ext + kScratchHostAreaLoadOff);
    core::memory::MemoryCopy(ext + kScratchHostVecOff, in.data() + kScratchPs1VecOff,
                             kScratchVectorsBytes);
    UnpackScratchPointerSlot(core::endian::ReadLe32(in.data() + kScratchPs1SelfOff),
                             ext + kScratchHostSelfOff);
    core::memory::MemoryCopy(ext + kScratchHostTailOff, in.data() + kScratchPs1TailOff,
                             kScratchTailBytes);
    return true;
}

bool MemoryArenas::CaptureSnapshot(std::vector<std::uint8_t>& out) const
{
    out.resize(SnapshotSize());
    core::memory::MemoryCopy(out.data(), SlabData(), kArenaTotalBytes);
    return CanonicalizeScratchpad(
        std::span<std::uint8_t>(out.data() + kArenaTotalBytes, kArenaScratchpadBytes));
}

bool MemoryArenas::RestoreSnapshot(std::span<const std::uint8_t> in) noexcept
{
    if (HasBorrows() || in.size() != SnapshotSize())
    {
        return false;
    }
    core::memory::MemoryCopy(SlabData(), in.data(), kArenaTotalBytes);
    return RestoreCanonicalScratchpad(in.subspan(kArenaTotalBytes, kArenaScratchpadBytes));
}

MemoryArenas* ActiveArenas()
{
    if (s_active_arenas == nullptr)
    {
        s_active_arenas = &DefaultArenas();
    }
    return s_active_arenas;
}

MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept
{
    MemoryArenas* prev = s_active_arenas;
    s_active_arenas = arenas;
    return prev;
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Psx_ArenaBase(std::uint32_t arena_id)
    {
        if (arena_id >= psx::kArenaCount)
        {
            return nullptr;
        }
        return psx::ActiveArenas()->Region(static_cast<psx::ArenaID>(arena_id)).data();
    }

    std::uint32_t Psx_ArenaSize(std::uint32_t arena_id)
    {
        if (arena_id >= psx::kArenaCount)
        {
            return 0U;
        }
        return psx::kArenaTable[arena_id].size;
    }

    void* Psx_ScratchpadBase(void)
    {
        return psx::ActiveArenas()->Scratchpad().data();
    }
}
// NOLINTEND(readability-identifier-naming)
