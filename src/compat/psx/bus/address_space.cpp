#include "compat/psx/bus/address_space.h"

#include "compat/psx/bus/arena.h"
#include "engine/core/memory/memory.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace psx
{
namespace
{
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;
constexpr std::size_t kGuestRamAlign = 16;
constexpr std::size_t kMaxResidentRegions = 16384U;
constexpr std::uint32_t kResidentWindowBase = 0x40000000U;
constexpr std::uint32_t kResidentWindowSize = 0x40000000U;
constexpr std::size_t kResidentAlign = 16U;
constexpr std::uint32_t kMainStaticBase = 0x28000000U;
constexpr std::uint32_t kModuleStaticBase = 0x38000000U;
constexpr std::uint32_t kStaticWindowHalf = 0x08000000U;
constexpr std::uint32_t kStaticWindowCount = 2U;
constexpr std::uint32_t kStaticCombinedSpan = kStaticWindowCount * 2U * kStaticWindowHalf;
constexpr std::uint64_t kGPUTagTermAddr = 0x00FFFFFFFFFFFFFFULL;
constexpr unsigned kHighWordShift = 32U;

alignas(kGuestRamAlign) std::uint8_t s_static_anchor = 0U;
const std::uint8_t* s_static_anchor_override = nullptr;
core::os::ProcessImageRange s_static_image_range{};

struct ResidentRegion
{
    std::uint8_t* host_base = nullptr;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

struct HostRegionEntry
{
    std::uintptr_t host_begin = 0U;
    std::size_t size = 0U;
    std::uint32_t guest_base = 0U;
};

alignas(kGuestRamAlign) std::array<std::uint8_t, kRamSize> s_guest_ram{};

std::array<ResidentRegion, kMaxResidentRegions> s_resident_regions{};
std::array<HostRegionEntry, kMaxResidentRegions> s_resident_host_index{};
std::size_t s_resident_region_count = 0U;
std::uint32_t s_resident_next_offset = 0U;
bool s_resident_host_index_dirty = false;
std::uintptr_t s_resident_min = std::numeric_limits<std::uintptr_t>::max();
std::uintptr_t s_resident_max = 0U;
bool s_gpu_tag_host_fallback = false;

void EnsureResidentHostIndex() noexcept
{
    if (!s_resident_host_index_dirty)
    {
        return;
    }
    for (std::size_t i = 0; i < s_resident_region_count; ++i)
    {
        const ResidentRegion& r = s_resident_regions[i];
        s_resident_host_index[i] = HostRegionEntry{
            .host_begin = reinterpret_cast<std::uintptr_t>(r.host_base),
            .size = r.size,
            .guest_base = r.guest_base,
        };
    }
    std::sort(s_resident_host_index.begin(),
              s_resident_host_index.begin() + static_cast<std::ptrdiff_t>(s_resident_region_count),
              [](const HostRegionEntry& a, const HostRegionEntry& b) noexcept
              { return a.host_begin < b.host_begin; });
    s_resident_host_index_dirty = false;
}

const ResidentRegion* FindResident(std::uint32_t address) noexcept
{
    const std::span regions(s_resident_regions.data(), s_resident_region_count);
    const auto it = std::ranges::upper_bound(regions, address, {}, &ResidentRegion::guest_base);
    if (it == regions.begin())
    {
        return nullptr;
    }
    const auto& region = *(it - 1);
    return address - region.guest_base < region.size ? &region : nullptr;
}

bool InImageRange(core::os::ProcessImageRange img, std::uintptr_t addr) noexcept
{
    return img.begin < img.end && addr >= img.begin && addr < img.end;
}

std::uint32_t PackWindowAddress(core::os::ProcessImageRange img, const std::uint8_t* anchor,
                                std::uint32_t base, std::uintptr_t addr) noexcept
{
    if (anchor == nullptr || !InImageRange(img, addr))
    {
        return 0U;
    }
    const auto delta = static_cast<std::int64_t>(addr) -
                       static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(anchor));
    constexpr auto kWindowHalfSigned = static_cast<std::int64_t>(kStaticWindowHalf);
    if (delta > -kWindowHalfSigned && delta < kWindowHalfSigned)
    {
        return base + static_cast<std::uint32_t>(delta);
    }
    return 0U;
}

std::uint8_t* UnpackWindowAddress(core::os::ProcessImageRange img, const std::uint8_t* anchor,
                                  std::uint32_t base, std::uint32_t address) noexcept
{
    if (anchor == nullptr || img.begin >= img.end)
    {
        return nullptr;
    }
    const auto anchor_addr = reinterpret_cast<std::uintptr_t>(anchor);
    const std::uint32_t min_addr = base - kStaticWindowHalf;
    const std::uint32_t rel = address - min_addr;
    if (rel >= 2U * kStaticWindowHalf)
    {
        return nullptr;
    }
    const std::uintptr_t target = (anchor_addr - kStaticWindowHalf) + rel;
    if (target < img.begin || target >= img.end)
    {
        return nullptr;
    }
    return const_cast<std::uint8_t*>(anchor) +
           (static_cast<std::ptrdiff_t>(rel) - static_cast<std::ptrdiff_t>(kStaticWindowHalf));
}

std::uint32_t PackStaticAddress(std::uintptr_t addr) noexcept
{
    if (const std::uint32_t packed = PackWindowAddress(core::os::MainExecutableImageRange(),
                                                       &s_static_anchor, kMainStaticBase, addr);
        packed != 0U)
    {
        return packed;
    }
    return PackWindowAddress(s_static_image_range, s_static_anchor_override, kModuleStaticBase,
                             addr);
}

std::uint8_t* UnpackStaticAddress(std::uint32_t address) noexcept
{
    if (address - (kMainStaticBase - kStaticWindowHalf) < 2U * kStaticWindowHalf)
    {
        return UnpackWindowAddress(core::os::MainExecutableImageRange(), &s_static_anchor,
                                   kMainStaticBase, address);
    }
    if (address - (kModuleStaticBase - kStaticWindowHalf) < 2U * kStaticWindowHalf)
    {
        return UnpackWindowAddress(s_static_image_range, s_static_anchor_override,
                                   kModuleStaticBase, address);
    }
    return nullptr;
}
}

void SetStaticImageAnchor(const void* anchor) noexcept
{
    s_static_anchor_override = static_cast<const std::uint8_t*>(anchor);
    s_static_image_range =
        anchor != nullptr ? core::os::ImageRangeForAddress(anchor) : core::os::ProcessImageRange{};
}

void ClearResidentRegions() noexcept
{
    s_resident_region_count = 0U;
    s_resident_next_offset = 0U;
    s_resident_host_index_dirty = false;
    s_resident_min = std::numeric_limits<std::uintptr_t>::max();
    s_resident_max = 0U;
}

void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept
{
    if (host_base == nullptr || size == 0U || s_resident_region_count >= kMaxResidentRegions ||
        size > std::numeric_limits<std::size_t>::max() - (kResidentAlign - 1U))
    {
        return;
    }
    const std::size_t aligned = (size + (kResidentAlign - 1U)) & ~(kResidentAlign - 1U);
    if (aligned > static_cast<std::size_t>(kResidentWindowSize - s_resident_next_offset))
    {
        return;
    }
    s_resident_regions[s_resident_region_count++] = ResidentRegion{
        .host_base = host_base,
        .size = size,
        .guest_base = kResidentWindowBase + s_resident_next_offset,
    };
    s_resident_next_offset += static_cast<std::uint32_t>(aligned);
    s_resident_host_index_dirty = true;
    const auto begin = reinterpret_cast<std::uintptr_t>(host_base);
    s_resident_min = std::min(s_resident_min, begin);
    s_resident_max = std::max(s_resident_max, begin + size);
}

bool FitsSnapshotRegion(std::uint32_t address, std::uint64_t size) noexcept
{
    const auto fits = [address, size](std::uint32_t base, std::size_t capacity)
    {
        const auto offset = address - base;
        return size != 0U && offset < capacity && size <= capacity - offset;
    };
    if (const auto* region = FindResident(address))
    {
        return fits(region->guest_base, region->size);
    }
    return fits(kRamBase, LowGuestRam().size()) || fits(kScratchpadBase, kScratchpadSize) ||
           std::ranges::any_of(kArenaTable, [&fits](const ArenaDesc& arena)
                               { return fits(arena.ps1_base, arena.size); });
}

bool IsValidGuestAddress(std::uint32_t address) noexcept
{
    return HostPointer(address) != nullptr;
}

std::uint8_t* HostPointer(std::uint32_t address) noexcept
{
    if (std::uint8_t* arena_ptr = ActiveArenas()->Resolve(address); arena_ptr != nullptr)
    {
        return arena_ptr;
    }
    if (InRam(address))
    {
        return s_guest_ram.data() + (address - kRamBase);
    }
    if (address - kResidentWindowBase < s_resident_next_offset)
    {
        const auto* region = FindResident(address);
        return region ? region->host_base + (address - region->guest_base) : nullptr;
    }
    if (address - (kMainStaticBase - kStaticWindowHalf) < kStaticCombinedSpan)
    {
        return UnpackStaticAddress(address);
    }
    return nullptr;
}

std::uint32_t GuestAddress(const void* host) noexcept
{
    if (const std::uint32_t arena_addr = ActiveArenas()->GuestAddress(host); arena_addr != 0U)
    {
        return arena_addr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    const auto ram_base = reinterpret_cast<std::uintptr_t>(s_guest_ram.data());
    if (addr >= ram_base && addr - ram_base < kRamSize)
    {
        return kRamBase + static_cast<std::uint32_t>(addr - ram_base);
    }
    return 0U;
}

std::uint32_t PackableGuestAddress(const void* host) noexcept
{
    if (host == nullptr)
    {
        return 0U;
    }
    if (const std::uint32_t guest = GuestAddress(host); guest != 0U)
    {
        return guest;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(host);
    if (s_resident_region_count > 0U && addr >= s_resident_min && addr < s_resident_max)
    {
        EnsureResidentHostIndex();
        const std::span index(s_resident_host_index.data(), s_resident_region_count);
        const auto it = std::ranges::upper_bound(index, addr, {}, &HostRegionEntry::host_begin);
        if (it != index.begin())
        {
            const HostRegionEntry& e = *(it - 1);
            if (addr >= e.host_begin && addr - e.host_begin < e.size)
            {
                return e.guest_base + static_cast<std::uint32_t>(addr - e.host_begin);
            }
        }
    }
    return PackStaticAddress(reinterpret_cast<std::uintptr_t>(host));
}

std::uint64_t EncodeGPUTagAddress(const void* host) noexcept
{
    const auto raw = reinterpret_cast<std::uintptr_t>(host);
    if (raw == 0U)
    {
        return 0ULL;
    }
    const auto masked = static_cast<std::uint64_t>(raw) & kGPUTagTermAddr;
    if (masked == kGPUTagTermAddr || raw == std::numeric_limits<std::uintptr_t>::max())
    {
        return kGPUTagTermAddr;
    }
    if (const std::uint32_t guest = PackableGuestAddress(host); guest != 0U)
    {
        return static_cast<std::uint64_t>(guest);
    }
    // Area packet lists use the head as the first tag, then link its encoded address again.
    if ((static_cast<std::uint64_t>(raw) >> kHighWordShift) == 0U &&
        HostPointer(static_cast<std::uint32_t>(raw)) != nullptr)
    {
        return static_cast<std::uint64_t>(raw);
    }
    s_gpu_tag_host_fallback = true;
    return masked;
}

bool HasGPUTagHostFallback() noexcept
{
    return s_gpu_tag_host_fallback;
}

void ClearGPUTagHostFallback() noexcept
{
    s_gpu_tag_host_fallback = false;
}

void* DecodeGPUTagAddress(std::uint64_t addr) noexcept
{
    const std::uint64_t masked = addr & kGPUTagTermAddr;
    if (masked == kGPUTagTermAddr || masked == 0ULL)
    {
        return nullptr;
    }
    if ((masked >> kHighWordShift) == 0ULL)
    {
        if (std::uint8_t* host = HostPointer(static_cast<std::uint32_t>(masked)); host != nullptr)
        {
            return host;
        }
    }
    // Copied links can bypass EncodeGpuTagAddress. Their raw host addresses are
    // usable for this draw only and cannot survive snapshot relocation.
    s_gpu_tag_host_fallback = true;
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(masked));
}

void ResetGuestRam() noexcept
{
    s_guest_ram.fill(0U);
}

std::span<const std::uint8_t> LowGuestRam() noexcept
{
    constexpr std::size_t kLowGuestRamBytes = 0x10000U;
    return {s_guest_ram.data(), kLowGuestRamBytes};
}

bool RestoreLowGuestRam(std::span<const std::uint8_t> bytes) noexcept
{
    constexpr std::size_t kLowGuestRamBytes = 0x10000U;
    if (bytes.size() != kLowGuestRamBytes)
    {
        return false;
    }
    std::memcpy(s_guest_ram.data(), bytes.data(), kLowGuestRamBytes);
    return true;
}

void SeedKernelRam()
{
    core::memory::MemoryCopy(HostPointer(kTcbTablePointer), &kTcbTable, sizeof(kTcbTable));
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* psx_host_ptr(std::uint32_t address)
    {
        return psx::HostPointer(address);
    }

    std::uint32_t psx_guest_addr(const void* host)
    {
        return psx::PackableGuestAddress(host);
    }

    int psx_fits_snapshot_region(std::uint32_t address, std::uint64_t size)
    {
        return psx::FitsSnapshotRegion(address, size) ? 1 : 0;
    }

    std::uint64_t psx_ot_encode_addr(std::uintptr_t addr)
    {
        return psx::EncodeGPUTagAddress(reinterpret_cast<const void*>(addr));
    }

    void* psx_ot_decode_addr(std::uint64_t addr)
    {
        return psx::DecodeGPUTagAddress(addr);
    }
}
// NOLINTEND(readability-identifier-naming)
