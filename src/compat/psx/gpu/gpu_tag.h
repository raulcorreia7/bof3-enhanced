#pragma once

#include "compat/psx/bus/address_space.h"
#include "engine/core/memory/memory.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace psx
{

inline constexpr std::uint64_t kGPUTermAddr = 0x00FFFFFFFFFFFFFFULL;
inline constexpr std::uint64_t kGPULenMask = 0xFF00000000000000ULL;
inline constexpr unsigned kGPULenShift = 56U;
inline constexpr std::size_t kGPUTagWords = sizeof(std::uint64_t) / sizeof(std::uint32_t);
inline constexpr std::size_t kGPUCodeByteOffset = sizeof(std::uint64_t) + 3U;
inline constexpr std::uint32_t kGPULineTerminator = 0x55555555U;

inline std::uint64_t GPULoadTag(const void* p) noexcept
{
    std::uint64_t tag = 0U;
    core::memory::MemoryCopy(&tag, p, sizeof(tag));
    return tag;
}

inline void GPUStoreTag(void* p, std::uint64_t tag) noexcept
{
    core::memory::MemoryCopy(p, &tag, sizeof(tag));
}

inline std::uint32_t* GPUPayloadWords(void* p) noexcept
{
    return static_cast<std::uint32_t*>(p) + kGPUTagWords;
}

inline const std::uint32_t* GPUPayloadWords(const void* p) noexcept
{
    return static_cast<const std::uint32_t*>(p) + kGPUTagWords;
}

inline std::uint64_t GPUEncodePtr(const void* p) noexcept
{
    if (p == nullptr)
    {
        return kGPUTermAddr;
    }
    return EncodeGPUTagAddress(p);
}

inline void* GPUDecodePtr(std::uint64_t addr) noexcept
{
    return DecodeGPUTagAddress(addr);
}

inline void GPUSetLen(void* p, std::uint32_t len) noexcept
{
    GPUStoreTag(p,
                (GPULoadTag(p) & kGPUTermAddr) | (static_cast<std::uint64_t>(len) << kGPULenShift));
}

inline void GPUSetAddr(void* p, std::uint64_t addr) noexcept
{
    GPUStoreTag(p, (GPULoadTag(p) & kGPULenMask) | (addr & kGPUTermAddr));
}

inline void GPUSetCode(void* p, std::uint8_t code) noexcept
{
    static_cast<std::uint8_t*>(p)[kGPUCodeByteOffset] = code;
}

inline std::uint8_t GPUGetCode(const void* p) noexcept
{
    return static_cast<const std::uint8_t*>(p)[kGPUCodeByteOffset];
}

inline void GPUSetPrim(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GPUSetLen(p, len);
    GPUSetCode(p, code);
}

inline void GPUSetLine(void* p, std::uint32_t len, std::uint8_t code) noexcept
{
    GPUSetPrim(p, len, code);
    GPUPayloadWords(p)[len - 1U] = kGPULineTerminator;
}

}
