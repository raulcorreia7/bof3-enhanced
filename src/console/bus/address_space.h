#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{
inline constexpr std::uint32_t kRamBase = 0x80000000u;
inline constexpr std::uint32_t kRamSize = 0x00200000u;
inline constexpr std::uint32_t kScratchpadBase = 0x1F800000u;
inline constexpr std::uint32_t kScratchpadSize = 0x00000400u;

void ResetGuestRam() noexcept;
void SeedKernelRam();
[[nodiscard]] std::span<const std::uint8_t> LowGuestRam() noexcept;
bool RestoreLowGuestRam(std::span<const std::uint8_t> bytes) noexcept;
void ClearResidentRegions() noexcept;
void RegisterResidentRegion(std::uint8_t* host_base, std::size_t size) noexcept;
void SetStaticImageAnchor(const void* anchor) noexcept;

inline bool InRam(std::uint32_t address)
{
    return address - kRamBase < kRamSize;
}

inline bool InScratchpad(std::uint32_t address)
{
    return address - kScratchpadBase < kScratchpadSize;
}

// Transfers resumed after loading must fit in one serialized memory owner.
[[nodiscard]] bool FitsSnapshotRegion(std::uint32_t address, std::uint64_t size) noexcept;
[[nodiscard]] bool IsValidGuestAddress(std::uint32_t address) noexcept;
std::uint8_t* HostPointer(std::uint32_t address) noexcept;
std::uint32_t GuestAddress(const void* host) noexcept;
std::uint32_t PackableGuestAddress(const void* host) noexcept;
std::uint64_t EncodeGpuTagAddress(const void* host) noexcept;
void* DecodeGpuTagAddress(std::uint64_t addr) noexcept;
[[nodiscard]] bool HasGpuTagHostFallback() noexcept;
void ClearGpuTagHostFallback() noexcept;

inline constexpr std::size_t kDefaultCallbackAllowlistCap = 32U;

template <typename FnPtr, std::size_t Capacity = kDefaultCallbackAllowlistCap>
class CallbackAllowlist
{
public:
    void Register(FnPtr fn) noexcept
    {
        if (fn == nullptr)
        {
            return;
        }
        for (std::size_t i = 0; i < m_count; ++i)
        {
            if (m_entries[i] == fn)
            {
                return;
            }
        }
        if (m_count < Capacity)
        {
            m_entries[m_count++] = fn;
        }
    }

    [[nodiscard]] bool Resolve(std::uint32_t guest, FnPtr& out) const noexcept
    {
        if (guest == 0U)
        {
            out = nullptr;
            return true;
        }
        for (std::size_t i = 0; i < m_count; ++i)
        {
            const auto raw = reinterpret_cast<std::uintptr_t>(m_entries[i]);
            if (PackableGuestAddress(reinterpret_cast<const void*>(raw)) == guest)
            {
                out = m_entries[i];
                return true;
            }
        }
        return false;
    }

private:
    std::array<FnPtr, Capacity> m_entries{};
    std::size_t m_count = 0U;
};

} // namespace psx
