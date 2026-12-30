#include "engine/rewind/snapshot_codec.h"

#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/scratch_arena.h"
#include <lz4.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kDeltaPageBytes = 256U;
constexpr unsigned kBitsPerByte = 8U;
constexpr std::size_t kCodecHeaderBytes = sizeof(std::uint32_t);
constexpr std::array<std::uint8_t, 4> kDeltaMagic = {'B', 'D', 'L', '2'};
constexpr std::size_t kDeltaSizeOffset = kDeltaMagic.size();
constexpr std::size_t kDeltaPageSizeOffset = kDeltaSizeOffset + sizeof(std::uint32_t);
constexpr std::size_t kDeltaHeaderBytes = kDeltaPageSizeOffset + sizeof(std::uint16_t);

void WriteDeltaHeader(std::uint8_t* dst, std::uint32_t raw_size) noexcept
{
    std::memcpy(dst, kDeltaMagic.data(), kDeltaMagic.size());
    core::endian::WriteInt<std::uint32_t, false>(dst + kDeltaSizeOffset, raw_size);
    core::endian::WriteInt<std::uint16_t, false>(dst + kDeltaPageSizeOffset,
                                                 static_cast<std::uint16_t>(kDeltaPageBytes));
}

std::span<std::uint8_t> AllocCodecScratch(core::memory::Arena& arena, std::size_t bytes,
                                          std::vector<std::uint8_t>& fallback)
{
    if (bytes == 0U)
    {
        return {};
    }
    if (const std::span<std::uint8_t> view = arena.AllocSpanNoZero<std::uint8_t>(bytes);
        !view.empty())
    {
        return view;
    }
    fallback.resize(bytes);
    return fallback;
}

void XorBuffers(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                std::span<std::uint8_t> out) noexcept
{
    std::size_t i = 0;
    for (; i + sizeof(std::uint64_t) <= out.size(); i += sizeof(std::uint64_t))
    {
        std::uint64_t a = 0;
        std::uint64_t b = 0;
        std::memcpy(&a, base.data() + i, sizeof(a));
        std::memcpy(&b, target.data() + i, sizeof(b));
        const std::uint64_t diff = a ^ b;
        std::memcpy(out.data() + i, &diff, sizeof(diff));
    }
    for (; i < out.size(); ++i)
    {
        out[i] = static_cast<std::uint8_t>(base[i] ^ target[i]);
    }
}

} // namespace

void Lz4DeltaCodec::EnsureState()
{
    if (m_lz4_state.empty())
    {
        const auto state_bytes = static_cast<std::size_t>(LZ4_sizeofState());
        m_lz4_state.resize(core::math::CeilDiv(state_bytes, sizeof(std::uint64_t)), 0U);
    }
}

void Lz4DeltaCodec::ReleaseState()
{
    std::vector<std::uint64_t>().swap(m_lz4_state);
}

std::size_t Lz4DeltaCodec::StateBytes() const noexcept
{
    return m_lz4_state.capacity() * sizeof(std::uint64_t);
}

namespace
{
std::size_t DeltaPageCount(std::size_t raw_bytes) noexcept
{
    return core::math::CeilDiv(raw_bytes, kDeltaPageBytes);
}

std::size_t DeltaBitmapBytes(std::size_t page_count) noexcept
{
    return core::math::CeilDiv(page_count, kBitsPerByte);
}

bool CompressWithLz4(std::vector<std::uint64_t>& lz4_state, std::span<const std::uint8_t> raw,
                     std::vector<std::uint8_t>& out_compressed, core::memory::Arena& scratch)
{
    const int max_dst = LZ4_compressBound(static_cast<int>(raw.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch = AllocCodecScratch(
        scratch, kCodecHeaderBytes + static_cast<std::size_t>(max_dst), compress_fallback);
    core::endian::WriteInt<std::uint32_t, false>(compress_scratch.data(),
                                                 static_cast<std::uint32_t>(raw.size()));
    const int written = LZ4_compress_fast_extState(
        lz4_state.data(), reinterpret_cast<const char*>(raw.data()),
        reinterpret_cast<char*>(compress_scratch.data() + kCodecHeaderBytes),
        static_cast<int>(raw.size()), max_dst, 1);
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = kCodecHeaderBytes + static_cast<std::size_t>(written);
    out_compressed.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

std::size_t MarkAndXorDirtyPages(std::span<const std::uint8_t> base,
                                 std::span<const std::uint8_t> target,
                                 std::span<std::uint8_t> bitmap,
                                 std::span<std::uint8_t> dirty_xor) noexcept
{
    const std::size_t raw_size = base.size();
    const std::size_t page_count = DeltaPageCount(raw_size);
    std::memset(bitmap.data(), 0, bitmap.size());
    std::size_t dirty_bytes = 0U;
    for (std::size_t page = 0U; page < page_count; ++page)
    {
        const std::size_t off = page * kDeltaPageBytes;
        const std::size_t len = std::min(kDeltaPageBytes, raw_size - off);
        const std::uint8_t* const a_ptr = base.data() + off;
        const std::uint8_t* const b_ptr = target.data() + off;
        std::uint8_t* const out_ptr = dirty_xor.data() + dirty_bytes;
        std::uint64_t diff_or = 0U;
        std::size_t i = 0U;
        for (; i + sizeof(std::uint64_t) <= len; i += sizeof(std::uint64_t))
        {
            std::uint64_t a = 0U;
            std::uint64_t b = 0U;
            std::memcpy(&a, a_ptr + i, sizeof(a));
            std::memcpy(&b, b_ptr + i, sizeof(b));
            const std::uint64_t diff = a ^ b;
            diff_or |= diff;
            std::memcpy(out_ptr + i, &diff, sizeof(diff));
        }
        for (; i < len; ++i)
        {
            const auto diff = static_cast<std::uint8_t>(a_ptr[i] ^ b_ptr[i]);
            diff_or |= diff;
            out_ptr[i] = diff;
        }
        if (diff_or != 0U)
        {
            bitmap[page / kBitsPerByte] =
                static_cast<std::uint8_t>(bitmap[page / kBitsPerByte] |
                                          static_cast<std::uint8_t>(1U << (page % kBitsPerByte)));
            dirty_bytes += len;
        }
    }
    return dirty_bytes;
}

template <typename Fn>
bool ForEachDirtyPage(const std::uint8_t* bitmap, std::size_t bitmap_bytes, Fn&& fn) noexcept
{
    for (std::size_t b = 0U; b < bitmap_bytes; ++b)
    {
        unsigned mask = bitmap[b];
        while (mask != 0U)
        {
            const auto bit = static_cast<std::size_t>(std::countr_zero(mask));
            mask &= (mask - 1U);
            if (!fn((b * kBitsPerByte) + bit))
            {
                return false;
            }
        }
    }
    return true;
}

bool CountBitmapDirtyBytes(const std::uint8_t* bitmap, std::size_t bitmap_bytes,
                           std::size_t page_count, std::size_t last_page_len,
                           std::size_t& out_dirty_bytes) noexcept
{
    const std::size_t last_page = page_count - 1U;
    const std::size_t full_bytes = last_page / kBitsPerByte;
    std::size_t dirty_bytes = 0U;
    for (std::size_t b = 0U; b < full_bytes; ++b)
    {
        dirty_bytes += static_cast<std::size_t>(std::popcount(bitmap[b])) * kDeltaPageBytes;
    }
    for (std::size_t b = full_bytes; b < bitmap_bytes; ++b)
    {
        unsigned mask = bitmap[b];
        while (mask != 0U)
        {
            const auto bit = static_cast<std::size_t>(std::countr_zero(mask));
            mask &= (mask - 1U);
            const std::size_t page = (b * kBitsPerByte) + bit;
            if (page >= page_count)
            {
                return false;
            }
            dirty_bytes += (page == last_page) ? last_page_len : kDeltaPageBytes;
        }
    }
    out_dirty_bytes = dirty_bytes;
    return true;
}

void ApplyDirtyXorPages(std::span<std::uint8_t> state, const std::uint8_t* bitmap,
                        std::size_t bitmap_bytes, std::size_t last_page, std::size_t last_page_len,
                        const std::uint8_t* dirty_xor) noexcept
{
    std::size_t src_off = 0U;
    (void)ForEachDirtyPage(
        bitmap, bitmap_bytes,
        [&](std::size_t page) noexcept
        {
            const std::size_t dst_off = page * kDeltaPageBytes;
            const std::size_t len = (page == last_page) ? last_page_len : kDeltaPageBytes;
            const std::span<std::uint8_t> dst_slice = state.subspan(dst_off, len);
            XorBuffers(dst_slice, std::span<const std::uint8_t>(dirty_xor + src_off, len),
                       dst_slice);
            src_off += len;
            return true;
        });
}

bool CompressDirtyDelta(std::vector<std::uint64_t>& lz4_state, std::size_t raw_size,
                        std::span<const std::uint8_t> bitmap,
                        std::span<const std::uint8_t> dirty_xor,
                        std::vector<std::uint8_t>& out_delta, core::memory::Arena& scratch)
{
    const std::size_t prefix_bytes = kDeltaHeaderBytes + bitmap.size();
    const int max_dst = LZ4_compressBound(static_cast<int>(dirty_xor.size()));
    if (max_dst <= 0)
    {
        return false;
    }
    std::vector<std::uint8_t> compress_fallback;
    const std::span<std::uint8_t> compress_scratch = AllocCodecScratch(
        scratch, prefix_bytes + static_cast<std::size_t>(max_dst), compress_fallback);
    WriteDeltaHeader(compress_scratch.data(), static_cast<std::uint32_t>(raw_size));
    std::memcpy(compress_scratch.data() + kDeltaHeaderBytes, bitmap.data(), bitmap.size());
    const int written = LZ4_compress_fast_extState(
        lz4_state.data(), reinterpret_cast<const char*>(dirty_xor.data()),
        reinterpret_cast<char*>(compress_scratch.data() + prefix_bytes),
        static_cast<int>(dirty_xor.size()), max_dst, 1);
    if (written <= 0)
    {
        return false;
    }
    const std::size_t final_size = prefix_bytes + static_cast<std::size_t>(written);
    out_delta.assign(compress_scratch.data(), compress_scratch.data() + final_size);
    return true;
}

bool DecompressAndApply(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta,
                        std::size_t prefix_bytes, const std::uint8_t* bitmap,
                        std::size_t bitmap_bytes, std::size_t last_page, std::size_t last_page_len,
                        std::span<std::uint8_t> dirty_xor) noexcept
{
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(delta.data() + prefix_bytes),
        reinterpret_cast<char*>(dirty_xor.data()), static_cast<int>(delta.size() - prefix_bytes),
        static_cast<int>(dirty_xor.size()));
    if (decoded < 0 || std::cmp_not_equal(decoded, dirty_xor.size()))
    {
        return false;
    }
    ApplyDirtyXorPages(state, bitmap, bitmap_bytes, last_page, last_page_len, dirty_xor.data());
    return true;
}

bool DecodeAndApplyDirtyPages(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta,
                              std::size_t prefix_bytes, const std::uint8_t* bitmap,
                              std::size_t bitmap_bytes, std::size_t last_page,
                              std::size_t last_page_len, std::size_t dirty_bytes)
{
    if (core::memory::SharedScratchUserCount() > 0U)
    {
        core::memory::Arena& arena = core::memory::SharedScratchArena();
        const core::memory::ArenaScope scope(arena);
        std::vector<std::uint8_t> xor_fallback;
        const std::span<std::uint8_t> dirty_xor =
            AllocCodecScratch(arena, dirty_bytes, xor_fallback);
        return DecompressAndApply(state, delta, prefix_bytes, bitmap, bitmap_bytes, last_page,
                                  last_page_len, dirty_xor);
    }
    const auto dirty_xor_buf = std::make_unique_for_overwrite<std::uint8_t[]>(dirty_bytes);
    return DecompressAndApply(state, delta, prefix_bytes, bitmap, bitmap_bytes, last_page,
                              last_page_len, {dirty_xor_buf.get(), dirty_bytes});
}
} // namespace

bool Lz4DeltaCodec::Encode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                           std::vector<std::uint8_t>& out_delta)
{
    core::memory::ScratchLease lease;
    lease.Acquire();
    return Encode(base, target, out_delta, core::memory::SharedScratchArena());
}

bool Lz4DeltaCodec::Encode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> target,
                           std::vector<std::uint8_t>& out_delta, core::memory::Arena& scratch)
{
    out_delta.clear();
    if (base.size() != target.size() || base.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    const std::size_t raw_size = base.size();
    if (raw_size == 0U)
    {
        out_delta.resize(kDeltaHeaderBytes, 0U);
        WriteDeltaHeader(out_delta.data(), 0U);
        return true;
    }
    const std::size_t bitmap_bytes = DeltaBitmapBytes(DeltaPageCount(raw_size));
    const std::size_t prefix_bytes = kDeltaHeaderBytes + bitmap_bytes;

    const core::memory::ArenaScope scope(scratch);
    std::vector<std::uint8_t> bitmap_fallback;
    const std::span<std::uint8_t> bitmap =
        AllocCodecScratch(scratch, bitmap_bytes, bitmap_fallback);
    std::vector<std::uint8_t> xor_fallback;
    const std::span<std::uint8_t> dirty_xor_buf =
        AllocCodecScratch(scratch, raw_size, xor_fallback);
    const std::size_t dirty_bytes = MarkAndXorDirtyPages(base, target, bitmap, dirty_xor_buf);
    if (dirty_bytes == 0U)
    {
        out_delta.resize(prefix_bytes, 0U);
        WriteDeltaHeader(out_delta.data(), static_cast<std::uint32_t>(raw_size));
        return true;
    }
    EnsureState();
    return CompressDirtyDelta(m_lz4_state, raw_size, bitmap, dirty_xor_buf.first(dirty_bytes),
                              out_delta, scratch);
}

bool Lz4DeltaCodec::Compress(std::span<const std::uint8_t> raw,
                             std::vector<std::uint8_t>& out_compressed)
{
    core::memory::ScratchLease lease;
    lease.Acquire();
    return Compress(raw, out_compressed, core::memory::SharedScratchArena());
}

bool Lz4DeltaCodec::Compress(std::span<const std::uint8_t> raw,
                             std::vector<std::uint8_t>& out_compressed,
                             core::memory::Arena& scratch)
{
    out_compressed.clear();
    if (raw.empty())
    {
        out_compressed.assign(kCodecHeaderBytes, 0U);
        return true;
    }
    if (raw.size() > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    const core::memory::ArenaScope scope(scratch);
    EnsureState();
    return CompressWithLz4(m_lz4_state, raw, out_compressed, scratch);
}

bool Lz4DeltaCodec::Decompress(std::span<const std::uint8_t> compressed,
                               std::vector<std::uint8_t>& out_raw, std::size_t max_output_bytes)
{
    out_raw.clear();
    if (compressed.size() < kCodecHeaderBytes)
    {
        return false;
    }
    const auto expected = core::endian::ReadInt<std::uint32_t, false>(compressed.data());
    if (expected == 0U)
    {
        return compressed.size() == kCodecHeaderBytes;
    }
    const std::size_t cap =
        std::min(max_output_bytes, static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE));
    if (static_cast<std::size_t>(expected) > cap ||
        compressed.size() - kCodecHeaderBytes > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    out_raw.resize(expected);
    const int decoded = LZ4_decompress_safe(
        reinterpret_cast<const char*>(compressed.data() + kCodecHeaderBytes),
        reinterpret_cast<char*>(out_raw.data()),
        static_cast<int>(compressed.size() - kCodecHeaderBytes), static_cast<int>(expected));
    if (decoded < 0 || std::cmp_not_equal(decoded, expected))
    {
        out_raw.clear();
        return false;
    }
    return true;
}

bool Lz4DeltaCodec::ApplyInPlace(std::span<std::uint8_t> state, std::span<const std::uint8_t> delta)
{
    if (delta.size() < kDeltaHeaderBytes ||
        std::memcmp(delta.data(), kDeltaMagic.data(), kDeltaMagic.size()) != 0)
    {
        return false;
    }
    const auto expected =
        core::endian::ReadInt<std::uint32_t, false>(delta.data() + kDeltaSizeOffset);
    const auto page_bytes =
        core::endian::ReadInt<std::uint16_t, false>(delta.data() + kDeltaPageSizeOffset);
    if (expected != state.size() || page_bytes != kDeltaPageBytes)
    {
        return false;
    }
    if (expected == 0U)
    {
        return delta.size() == kDeltaHeaderBytes;
    }
    if (expected > static_cast<std::uint32_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }
    const std::size_t page_count = DeltaPageCount(expected);
    const std::size_t bitmap_bytes = DeltaBitmapBytes(page_count);
    const std::size_t prefix_bytes = kDeltaHeaderBytes + bitmap_bytes;
    if (delta.size() < prefix_bytes ||
        delta.size() - prefix_bytes > static_cast<std::size_t>(LZ4_MAX_INPUT_SIZE))
    {
        return false;
    }

    const std::uint8_t* const bitmap = delta.data() + kDeltaHeaderBytes;
    const std::size_t last_page = page_count - 1U;
    const std::size_t last_page_len = expected - (last_page * kDeltaPageBytes);
    std::size_t dirty_bytes = 0U;
    if (!CountBitmapDirtyBytes(bitmap, bitmap_bytes, page_count, last_page_len, dirty_bytes) ||
        dirty_bytes > expected)
    {
        return false;
    }
    if (dirty_bytes == 0U)
    {
        return delta.size() == prefix_bytes;
    }

    return DecodeAndApplyDirtyPages(state, delta, prefix_bytes, bitmap, bitmap_bytes, last_page,
                                    last_page_len, dirty_bytes);
}

bool Lz4DeltaCodec::Decode(std::span<const std::uint8_t> base, std::span<const std::uint8_t> delta,
                           std::vector<std::uint8_t>& out_target)
{
    out_target.assign(base.begin(), base.end());
    if (!ApplyInPlace(out_target, delta))
    {
        out_target.clear();
        return false;
    }
    return true;
}

} // namespace runtime
