#include "console/memcard.h"

#include "base/endian.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kBlockStateInUseFirst = 0x51U;
constexpr std::uint32_t kBlockStateFree = 0xA0U;
constexpr std::uint32_t kBlockStateMask = 0xF0U;
constexpr std::uint32_t kBrokenSectorWord = 0xFFFFFFFFU;
constexpr std::uint16_t kNextBlockEnd = 0xFFFFU;
constexpr std::size_t kBrokenSectorFrameBegin = 16U;
constexpr std::size_t kBrokenSectorFrameEnd = 36U;
constexpr std::size_t kTestSectorFrame = 63U;
constexpr std::size_t kDirSizeOffset = 4U;
constexpr std::size_t kDirNextOffset = 8U;
constexpr std::size_t kDirNameOffset = 0x0AU;
constexpr std::size_t kSlotNameBytes = 20U;
constexpr std::size_t kFrameChecksumOffset = kMemCardFrameSize - 1U;

std::uint8_t ComputeFrameChecksum(const std::uint8_t* frame) noexcept
{
    std::uint8_t checksum = 0U;
    for (std::size_t i = 0; i < kFrameChecksumOffset; ++i)
    {
        checksum = static_cast<std::uint8_t>(checksum ^ frame[i]);
    }
    return checksum;
}

void UpdateFrameChecksum(std::uint8_t* frame) noexcept
{
    frame[kFrameChecksumOffset] = ComputeFrameChecksum(frame);
}

std::uint8_t* FrameAt(std::uint8_t* card, std::size_t frame) noexcept
{
    return card + (frame * kMemCardFrameSize);
}

const std::uint8_t* SlotFrame(std::span<const std::uint8_t> card, int slot) noexcept
{
    if (card.size() != kMemCardSize || slot < 1 || slot > static_cast<int>(kMemCardSlotCount))
    {
        return nullptr;
    }
    return card.data() + (static_cast<std::size_t>(slot) * kMemCardFrameSize);
}

std::uint8_t* SlotFrame(std::span<std::uint8_t> card, int slot) noexcept
{
    if (card.size() != kMemCardSize || slot < 1 || slot > static_cast<int>(kMemCardSlotCount))
    {
        return nullptr;
    }
    return card.data() + (static_cast<std::size_t>(slot) * kMemCardFrameSize);
}

void WriteDirFrame(std::uint8_t* frame, std::uint32_t state, std::uint32_t size, std::uint16_t next,
                   std::string_view name) noexcept
{
    std::memset(frame, 0, kMemCardFrameSize);
    core::WriteLe32(frame, state);
    core::WriteLe32(frame + kDirSizeOffset, size);
    core::WriteLe16(frame + kDirNextOffset, next);
    const std::size_t copy_size = std::min(name.size(), kSlotNameBytes);
    if (copy_size > 0U)
    {
        std::memcpy(frame + kDirNameOffset, name.data(), copy_size);
    }
    UpdateFrameChecksum(frame);
}
} // namespace

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame)
{
    return ComputeFrameChecksum(frame.data());
}

bool IsMemCardImage(std::span<const std::uint8_t> card) noexcept
{
    return card.size() == kMemCardSize && card[0] == 'M' && card[1] == 'C';
}

void FormatBlankMemCard(std::span<std::uint8_t> card) noexcept
{
    if (card.size() != kMemCardSize)
    {
        return;
    }
    std::memset(card.data(), 0, kMemCardSize);
    std::uint8_t* header = FrameAt(card.data(), 0U);
    header[0] = 'M';
    header[1] = 'C';
    UpdateFrameChecksum(header);
    for (std::size_t slot = 0; slot < kMemCardSlotCount; ++slot)
    {
        WriteDirFrame(FrameAt(card.data(), slot + 1U), kBlockStateFree, 0U, kNextBlockEnd, {});
    }
    for (std::size_t frame = kBrokenSectorFrameBegin; frame < kBrokenSectorFrameEnd; ++frame)
    {
        WriteDirFrame(FrameAt(card.data(), frame), kBrokenSectorWord, 0U, kNextBlockEnd, {});
    }
    std::memcpy(FrameAt(card.data(), kTestSectorFrame), header, kMemCardFrameSize);
}

void FormatBlankMemCard(std::vector<std::uint8_t>& card)
{
    card.resize(kMemCardSize);
    FormatBlankMemCard(std::span<std::uint8_t>(card));
}

bool IsMemCardSlotOccupied(std::span<const std::uint8_t> card, int slot) noexcept
{
    const std::uint8_t* frame = SlotFrame(card, slot);
    return frame != nullptr && core::ReadLe32(frame) == kBlockStateInUseFirst;
}

bool CanWriteSingleBlockSlot(std::span<const std::uint8_t> card, int slot) noexcept
{
    const std::uint8_t* frame = SlotFrame(card, slot);
    if (frame == nullptr)
    {
        return false;
    }
    const std::uint32_t state = core::ReadLe32(frame);
    const bool free_state = (state & kBlockStateMask) == kBlockStateFree;
    const bool single_block =
        state == kBlockStateInUseFirst && core::ReadLe16(frame + kDirNextOffset) == kNextBlockEnd;
    return free_state || single_block;
}

std::string ReadMemCardSlotFilename(std::span<const std::uint8_t> card, int slot)
{
    const std::uint8_t* frame = SlotFrame(card, slot);
    if (frame == nullptr)
    {
        return {};
    }
    const char* name = reinterpret_cast<const char*>(frame + kDirNameOffset);
    const void* end = std::memchr(name, '\0', kSlotNameBytes);
    const std::size_t length = end != nullptr
                                   ? static_cast<std::size_t>(static_cast<const char*>(end) - name)
                                   : kSlotNameBytes;
    return {name, length};
}

void WriteMemCardSlotEntry(std::span<std::uint8_t> card, int slot, std::string_view filename)
{
    std::uint8_t* frame = SlotFrame(card, slot);
    if (frame == nullptr)
    {
        return;
    }
    WriteDirFrame(frame, kBlockStateInUseFirst, static_cast<std::uint32_t>(kMemCardBlockSize),
                  kNextBlockEnd, filename);
}
} // namespace psx
