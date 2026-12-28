#pragma once

#include "compat/psx/memcard/memcard.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/memory.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace psx::detail
{

inline constexpr std::uint32_t kBlockStateInUseFirst = 0x51U;
inline constexpr std::uint32_t kBlockStateInUseMid = 0x52U;
inline constexpr std::uint32_t kBlockStateInUseLast = 0x53U;
inline constexpr std::uint32_t kBlockStateFree = 0xA0U;
inline constexpr std::uint32_t kBlockStateMask = 0xF0U;
inline constexpr std::uint16_t kNextBlockEnd = 0xFFFFU;

inline constexpr std::size_t kDirSizeOffset = 4U;
inline constexpr std::size_t kDirNextOffset = 8U;
inline constexpr std::size_t kDirNameOffset = 0x0AU;
inline constexpr std::size_t kDirNameCapacity = 20U;
inline constexpr std::size_t kFrameChecksumOffset = kMemCardFrameSize - 1U;

inline void UpdateFrameChecksum(std::uint8_t* frame) noexcept
{
    std::uint8_t x = 0U;
    for (std::size_t i = 0U; i < kFrameChecksumOffset; ++i)
    {
        x ^= frame[i];
    }
    frame[kFrameChecksumOffset] = x;
}

inline void WriteDirFrame(std::uint8_t* frame, std::uint32_t state, std::uint32_t size,
                          std::uint16_t next, std::string_view name = {}) noexcept
{
    if (frame == nullptr)
    {
        return;
    }
    core::memory::MemorySet(frame, 0, kMemCardFrameSize);
    core::endian::WriteLe32(frame, state);
    core::endian::WriteLe32(frame + kDirSizeOffset, size);
    core::endian::WriteLe16(frame + kDirNextOffset, next);
    const std::size_t len = core::math::Min(name.size(), kDirNameCapacity);
    if (len > 0U)
    {
        core::memory::MemoryCopy(frame + kDirNameOffset, name.data(), len);
    }
    UpdateFrameChecksum(frame);
}

} // namespace psx::detail
