#include "console/memcard.h"

#include "base/math/bits.h"
#include "base/math/endian.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kLeafBlockStateInUseFirst = 0x51U;
constexpr std::uint32_t kLeafBlockStateInUseMid = 0x52U;
constexpr std::uint32_t kLeafBlockStateInUseLast = 0x53U;
constexpr std::uint32_t kLeafBlockStateFree = 0xA0U;
constexpr std::uint32_t kLeafBlockStateMask = 0xF0U;
constexpr std::uint32_t kBrokenSectorWord = 0xFFFFFFFFU;
constexpr std::uint16_t kLeafNextBlockEnd = 0xFFFFU;
constexpr std::size_t kBrokenSectorFrameBegin = 16U;
constexpr std::size_t kBrokenSectorFrameEnd = 36U;
constexpr std::size_t kTestSectorFrame = 63U;
constexpr std::size_t kLeafDirSizeOffset = 4U;
constexpr std::size_t kLeafDirNextOffset = 8U;
constexpr std::size_t kLeafDirNameOffset = 0x0AU;
constexpr std::size_t kSlotNameBytes = 20U;
constexpr std::size_t kFrameChecksumOffset = kMemCardFrameSize - 1U;

void LeafUpdateFrameChecksum(std::uint8_t* frame) noexcept
{
    frame[kFrameChecksumOffset] = core::XorChecksum({frame, kFrameChecksumOffset});
}

std::uint8_t* FrameAt(std::uint8_t* card, std::size_t frame) noexcept
{
    return card + (frame * kMemCardFrameSize);
}

const std::uint8_t* LeafSlotFrame(std::span<const std::uint8_t> card, int slot) noexcept
{
    if (card.size() != kMemCardSize || slot < 1 || std::cmp_greater(slot, kMemCardSlotCount))
    {
        return nullptr;
    }
    return card.data() + (static_cast<std::size_t>(slot) * kMemCardFrameSize);
}

std::uint8_t* LeafSlotFrame(std::span<std::uint8_t> card, int slot) noexcept
{
    if (card.size() != kMemCardSize || slot < 1 || std::cmp_greater(slot, kMemCardSlotCount))
    {
        return nullptr;
    }
    return card.data() + (static_cast<std::size_t>(slot) * kMemCardFrameSize);
}

void LeafWriteDirFrame(std::uint8_t* frame, std::uint32_t state, std::uint32_t size,
                       std::uint16_t next, std::string_view name) noexcept
{
    if (frame == nullptr)
    {
        return;
    }
    std::memset(frame, 0, kMemCardFrameSize);
    core::WriteLe32(frame, state);
    core::WriteLe32(frame + kLeafDirSizeOffset, size);
    core::WriteLe16(frame + kLeafDirNextOffset, next);
    const std::size_t copy_size = std::min(name.size(), kSlotNameBytes);
    if (copy_size > 0U)
    {
        std::memcpy(frame + kLeafDirNameOffset, name.data(), copy_size);
    }
    LeafUpdateFrameChecksum(frame);
}

bool ValidFrameChecksum(const std::uint8_t* frame) noexcept
{
    return frame[kFrameChecksumOffset] == core::XorChecksum({frame, kFrameChecksumOffset});
}

char LowerAsciiChar(char ch) noexcept
{
    constexpr char kDelta = 'a' - 'A';
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + kDelta) : ch;
}

bool EqualsIgnoreCaseAscii(std::string_view lhs, std::string_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        if (LowerAsciiChar(lhs[i]) != LowerAsciiChar(rhs[i]))
        {
            return false;
        }
    }
    return true;
}

constexpr bool IsValidChainState(std::uint32_t state, bool is_first) noexcept
{
    return is_first ? (state == kLeafBlockStateInUseFirst)
                    : (state == kLeafBlockStateInUseMid || state == kLeafBlockStateInUseLast);
}

constexpr std::uint32_t ChainBlockState(std::size_t idx, std::size_t blocks) noexcept
{
    if (idx == 0U)
    {
        return kLeafBlockStateInUseFirst;
    }
    return idx + 1U == blocks ? kLeafBlockStateInUseLast : kLeafBlockStateInUseMid;
}

void FreeUnreusedSlots(std::span<std::uint8_t> card, std::span<const int> old_slots,
                       std::uint32_t new_mask) noexcept
{
    for (const int slot : old_slots)
    {
        if ((new_mask & (1U << static_cast<unsigned>(slot - 1))) == 0U)
        {
            LeafWriteDirFrame(LeafSlotFrame(card, slot), kLeafBlockStateFree, 0U, kLeafNextBlockEnd,
                              {});
        }
    }
}

void WriteChainBlock(std::span<std::uint8_t> card, std::span<const int> target, std::size_t idx,
                     std::string_view filename, std::span<const std::uint8_t> payload) noexcept
{
    const std::size_t blocks = target.size();
    const int slot = target[idx];
    const std::size_t dst_off = static_cast<std::size_t>(slot) * kMemCardBlockSize;
    std::memset(card.data() + dst_off, 0, kMemCardBlockSize);
    const std::size_t src_off = idx * kMemCardBlockSize;
    const std::size_t chunk = std::min(kMemCardBlockSize, payload.size() - src_off);
    std::memcpy(card.data() + dst_off, payload.data() + src_off, chunk);
    const bool is_first = idx == 0U;
    const bool is_last = idx + 1U == blocks;
    const std::uint16_t next =
        is_last ? kLeafNextBlockEnd : static_cast<std::uint16_t>(target[idx + 1U] - 1);
    const std::uint32_t size =
        is_first ? static_cast<std::uint32_t>(blocks * kMemCardBlockSize) : 0U;
    LeafWriteDirFrame(LeafSlotFrame(card, slot), ChainBlockState(idx, blocks), size, next,
                      is_first ? filename : std::string_view{});
}

std::size_t TraceSlotChain(std::span<const std::uint8_t> card, int first_slot,
                           std::array<int, kMemCardSlotCount>& out) noexcept
{
    if (!IsMemCardImage(card) || first_slot < 1 || std::cmp_greater(first_slot, kMemCardSlotCount))
    {
        return 0U;
    }
    std::size_t count = 0U;
    std::uint32_t visited = 0U;
    for (int slot = first_slot;
         slot >= 1 && std::cmp_less_equal(slot, kMemCardSlotCount) && count < kMemCardSlotCount;)
    {
        const std::uint32_t bit = 1U << static_cast<unsigned>(slot - 1);
        const std::uint8_t* frame = LeafSlotFrame(card, slot);
        if ((visited & bit) != 0U || frame == nullptr)
        {
            break;
        }
        const std::uint32_t state = core::ReadLe32(frame);
        if (!IsValidChainState(state, count == 0U))
        {
            break;
        }
        visited |= bit;
        out[count++] = slot;
        const std::uint16_t next = core::ReadLe16(frame + kLeafDirNextOffset);
        if (next == kLeafNextBlockEnd || state == kLeafBlockStateInUseLast)
        {
            break;
        }
        slot = static_cast<int>(next) + 1;
    }
    return count;
}

bool CanReuseSlot(std::span<const std::uint8_t> card, int slot, std::uint32_t owned_mask) noexcept
{
    const std::uint32_t bit = 1U << static_cast<unsigned>(slot - 1);
    if ((owned_mask & bit) != 0U)
    {
        return true;
    }
    const std::uint8_t* frame = LeafSlotFrame(card, slot);
    return frame != nullptr && (core::ReadLe32(frame) & kLeafBlockStateMask) == kLeafBlockStateFree;
}

std::size_t CollectWritableSlots(std::span<const std::uint8_t> card, int first_slot,
                                 std::size_t needed_blocks, std::uint32_t owned_mask,
                                 std::array<int, kMemCardSlotCount>& out) noexcept
{
    if (!CanReuseSlot(card, first_slot, owned_mask))
    {
        return 0U;
    }
    out[0] = first_slot;
    std::size_t count = 1U;
    for (int slot = 1; std::cmp_less_equal(slot, kMemCardSlotCount) && count < needed_blocks;
         ++slot)
    {
        if (slot != first_slot && CanReuseSlot(card, slot, owned_mask))
        {
            out[count++] = slot;
        }
    }
    return count == needed_blocks ? count : 0U;
}

std::uint32_t SlotMaskOf(std::span<const int> slots) noexcept
{
    std::uint32_t mask = 0U;
    for (const int slot : slots)
    {
        mask |= (1U << static_cast<unsigned>(slot - 1));
    }
    return mask;
}
} // namespace

bool IsMemCardExtension(std::string_view ext) noexcept
{
    return EqualsIgnoreCaseAscii(ext, ".mcr") || EqualsIgnoreCaseAscii(ext, ".mcd") ||
           EqualsIgnoreCaseAscii(ext, ".srm");
}

bool IsMemCardPath(const std::filesystem::path& path)
{
    return IsMemCardExtension(path.extension().string());
}

std::uint8_t MemCardFrameChecksum(std::span<const std::uint8_t, kMemCardFrameSize> frame)
{
    return core::XorChecksum(frame.first<kFrameChecksumOffset>());
}

bool IsMemCardImage(std::span<const std::uint8_t> card) noexcept
{
    return card.size() == kMemCardSize && card[0] == 'M' && card[1] == 'C';
}

bool ValidateMemCardImage(std::span<const std::uint8_t> card) noexcept
{
    if (!IsMemCardImage(card))
    {
        return false;
    }
    for (std::size_t frame_idx = 0U; frame_idx <= kMemCardSlotCount; ++frame_idx)
    {
        if (!ValidFrameChecksum(card.data() + (frame_idx * kMemCardFrameSize)))
        {
            return false;
        }
    }
    return true;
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
    LeafUpdateFrameChecksum(header);
    for (std::size_t slot = 0; slot < kMemCardSlotCount; ++slot)
    {
        LeafWriteDirFrame(FrameAt(card.data(), slot + 1U), kLeafBlockStateFree, 0U,
                          kLeafNextBlockEnd, {});
    }
    for (std::size_t frame = kBrokenSectorFrameBegin; frame < kBrokenSectorFrameEnd; ++frame)
    {
        LeafWriteDirFrame(FrameAt(card.data(), frame), kBrokenSectorWord, 0U, kLeafNextBlockEnd,
                          {});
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
    const std::uint8_t* frame = LeafSlotFrame(card, slot);
    return frame != nullptr && core::ReadLe32(frame) == kLeafBlockStateInUseFirst;
}

bool CanWriteSingleBlockSlot(std::span<const std::uint8_t> card, int slot) noexcept
{
    const std::uint8_t* frame = LeafSlotFrame(card, slot);
    if (frame == nullptr)
    {
        return false;
    }
    const std::uint32_t state = core::ReadLe32(frame);
    const bool free_state = (state & kLeafBlockStateMask) == kLeafBlockStateFree;
    const bool single_block = state == kLeafBlockStateInUseFirst &&
                              core::ReadLe16(frame + kLeafDirNextOffset) == kLeafNextBlockEnd;
    return free_state || single_block;
}

std::string ReadMemCardSlotFilename(std::span<const std::uint8_t> card, int slot)
{
    const std::uint8_t* frame = LeafSlotFrame(card, slot);
    if (frame == nullptr)
    {
        return {};
    }
    const char* name = reinterpret_cast<const char*>(frame + kLeafDirNameOffset);
    const void* end = std::memchr(name, '\0', kSlotNameBytes);
    const std::size_t length = end != nullptr
                                   ? static_cast<std::size_t>(static_cast<const char*>(end) - name)
                                   : kSlotNameBytes;
    return {name, length};
}

void WriteMemCardSlotEntry(std::span<std::uint8_t> card, int slot, std::string_view filename)
{
    std::uint8_t* frame = LeafSlotFrame(card, slot);
    if (frame == nullptr)
    {
        return;
    }
    LeafWriteDirFrame(frame, kLeafBlockStateInUseFirst,
                      static_cast<std::uint32_t>(kMemCardBlockSize), kLeafNextBlockEnd, filename);
}

std::vector<MemCardSlotInfo> ListMemCardSlots(std::span<const std::uint8_t> card)
{
    std::vector<MemCardSlotInfo> out;
    if (!IsMemCardImage(card))
    {
        return out;
    }
    for (int slot = 1; std::cmp_less_equal(slot, kMemCardSlotCount); ++slot)
    {
        if (!IsMemCardSlotOccupied(card, slot))
        {
            continue;
        }
        std::array<int, kMemCardSlotCount> chain{};
        const std::size_t count = TraceSlotChain(card, slot, chain);
        if (count == 0U)
        {
            continue;
        }
        out.push_back(MemCardSlotInfo{
            .first_slot = slot,
            .block_count = static_cast<std::uint32_t>(count),
            .byte_size = static_cast<std::uint32_t>(count * kMemCardBlockSize),
            .filename = ReadMemCardSlotFilename(card, slot),
        });
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> ReadMemCardSlotPayload(std::span<const std::uint8_t> card,
                                                                int first_slot)
{
    std::array<int, kMemCardSlotCount> chain{};
    const std::size_t count = TraceSlotChain(card, first_slot, chain);
    if (count == 0U)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> payload;
    payload.reserve(count * kMemCardBlockSize);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const std::size_t offset = static_cast<std::size_t>(chain[i]) * kMemCardBlockSize;
        payload.insert(payload.end(), card.begin() + static_cast<std::ptrdiff_t>(offset),
                       card.begin() + static_cast<std::ptrdiff_t>(offset + kMemCardBlockSize));
    }
    return payload;
}

bool WriteMemCardSlotPayload(std::span<std::uint8_t> card, int first_slot,
                             std::string_view filename, std::span<const std::uint8_t> payload)
{
    if (!IsMemCardImage(card) || first_slot < 1 ||
        std::cmp_greater(first_slot, kMemCardSlotCount) || filename.empty() || payload.empty())
    {
        return false;
    }
    const std::size_t blocks = (payload.size() + kMemCardBlockSize - 1U) / kMemCardBlockSize;
    if (blocks == 0U || blocks > kMemCardSlotCount)
    {
        return false;
    }
    std::array<int, kMemCardSlotCount> old_chain{};
    const std::size_t old_count = TraceSlotChain(card, first_slot, old_chain);
    const std::uint32_t owned_mask = SlotMaskOf(std::span(old_chain).first(old_count));
    std::array<int, kMemCardSlotCount> target{};
    if (CollectWritableSlots(card, first_slot, blocks, owned_mask, target) == 0U)
    {
        return false;
    }
    const std::uint32_t new_mask = SlotMaskOf(std::span(target).first(blocks));
    FreeUnreusedSlots(card, std::span(old_chain).first(old_count), new_mask);
    for (std::size_t i = 0U; i < blocks; ++i)
    {
        WriteChainBlock(card, std::span(target).first(blocks), i, filename, payload);
    }
    return true;
}

bool EraseMemCardSlot(std::span<std::uint8_t> card, int first_slot) noexcept
{
    std::array<int, kMemCardSlotCount> chain{};
    const std::size_t count = TraceSlotChain(card, first_slot, chain);
    if (count == 0U)
    {
        return false;
    }
    for (std::size_t i = 0U; i < count; ++i)
    {
        LeafWriteDirFrame(LeafSlotFrame(card, chain[i]), kLeafBlockStateFree, 0U, kLeafNextBlockEnd,
                          {});
    }
    return true;
}
} // namespace psx
