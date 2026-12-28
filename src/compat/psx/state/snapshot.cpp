#include "compat/psx/state/snapshot.h"

#include "compat/psx/gpu/video.h"
#include "engine/core/math/endian.h"
#include "engine/core/memory/memory.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
// Fixed little-endian v1 layout, including the reserved final byte.
using Reg = GPURegisters;
constexpr std::array kGPUWords{&Reg::disp_x,        &Reg::disp_y,       &Reg::disp_w,
                               &Reg::disp_h,        &Reg::disp_horiz,   &Reg::draw_offset_x,
                               &Reg::draw_offset_y, &Reg::area_start_x, &Reg::area_start_y,
                               &Reg::area_end_x,    &Reg::area_end_y};
constexpr std::array kGPUFlags{&Reg::disp_on,    &Reg::display_rgb24, &Reg::tex_flip_x,
                               &Reg::tex_flip_y, &Reg::dither_flag,   &Reg::set_mask,
                               &Reg::check_mask};
constexpr std::size_t kWindowOffset = kGPUWords.size() * sizeof(std::uint32_t);
constexpr std::size_t kPageOffset = kWindowOffset + sizeof(std::uint32_t);
constexpr std::size_t kFlagsOffset = kPageOffset + sizeof(std::uint16_t);
constexpr std::size_t kGPUBytes = kFlagsOffset + sizeof(std::uint16_t);

bool ValidRegisters(const GPURegisters& state) noexcept
{
    // Reversed drawing corners disable drawing and are valid register values.
    const auto valid_corner = [](int x, int y)
    {
        return static_cast<unsigned>(x) < kCanonicalVRAMWidth &&
               static_cast<unsigned>(y) < kCanonicalVRAMHeight;
    };
    constexpr int kOffsetLimit = 1024;
    return valid_corner(state.area_start_x, state.area_start_y) &&
           valid_corner(state.area_end_x, state.area_end_y) &&
           valid_corner(state.disp_x, state.disp_y) && state.draw_offset_x >= -kOffsetLimit &&
           state.draw_offset_x < kOffsetLimit && state.draw_offset_y >= -kOffsetLimit &&
           state.draw_offset_y < kOffsetLimit && state.disp_w > 0 &&
           std::cmp_less_equal(state.disp_w, kCanonicalVRAMWidth) && state.disp_h > 0 &&
           std::cmp_less_equal(state.disp_h, kCanonicalVRAMHeight);
}
}

bool GPURegisters::Encode(std::vector<std::uint8_t>& gpu) const
{
    if (!ValidRegisters(*this))
    {
        return false;
    }
    gpu.resize(kGPUBytes);
    for (std::size_t i = 0; i < kGPUWords.size(); ++i)
    {
        core::endian::WriteLe32(gpu.data() + (i * sizeof(std::uint32_t)),
                                static_cast<std::uint32_t>(this->*kGPUWords[i]));
    }
    core::endian::WriteLe32(gpu.data() + kWindowOffset, cur_twin);
    core::endian::WriteLe16(gpu.data() + kPageOffset, cur_tpage);
    std::uint16_t flags = 0U;
    for (std::size_t i = 0; i < kGPUFlags.size(); ++i)
    {
        flags |= static_cast<std::uint16_t>((this->*kGPUFlags[i] ? 1U : 0U) << i);
    }
    core::endian::WriteLe16(gpu.data() + kFlagsOffset, flags);
    return true;
}

std::optional<GPURegisters> GPURegisters::Decode(std::span<const std::uint8_t> vram,
                                                 std::span<const std::uint8_t> gpu) noexcept
{
    if (vram.size() != kCanonicalVRAMBytes || gpu.size() != kGPUBytes)
    {
        return std::nullopt;
    }
    GPURegisters state{};
    for (std::size_t i = 0; i < kGPUWords.size(); ++i)
    {
        state.*kGPUWords[i] = static_cast<std::int32_t>(
            core::endian::ReadLe32(gpu.data() + (i * sizeof(std::uint32_t))));
    }
    state.cur_twin = core::endian::ReadLe32(gpu.data() + kWindowOffset);
    state.cur_tpage = core::endian::ReadLe16(gpu.data() + kPageOffset);
    const auto flags = core::endian::ReadLe16(gpu.data() + kFlagsOffset);
    if ((flags >> kGPUFlags.size()) != 0U || !ValidRegisters(state))
    {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < kGPUFlags.size(); ++i)
    {
        state.*kGPUFlags[i] = (flags & (1U << i)) != 0U;
    }
    return state;
}

namespace
{
constexpr std::size_t kMaxSnapshotPayloadBytes = std::size_t{256U} * 1024U * 1024U;

constexpr std::size_t kHeaderVersionOffset = 8;
constexpr std::size_t kHeaderFlagsOffset = 12;
constexpr std::size_t kHeaderVsyncOffset = 16;
constexpr std::size_t kHeaderChunkCountOffset = 24;
constexpr std::size_t kHeaderCrcOffset = 28;
constexpr std::size_t kChunkSizeOffset = 4;
constexpr std::size_t kChunkVersionOffset = 8;
constexpr std::size_t kMetaPointerWidthOffset = 4U;
constexpr std::size_t kMetaImageCountOffset = 8U;
constexpr std::size_t kMetaFrameOffset = 12U;
constexpr std::uint32_t kCrc32Poly = 0xEDB88320U;
constexpr std::uint32_t kCrc32Init = 0xFFFFFFFFU;
constexpr std::size_t kBitsPerByte = 8U;

constexpr std::size_t kCrc32Entries = 1U << kBitsPerByte;

consteval std::array<std::uint32_t, kCrc32Entries> MakeCrc32Table()
{
    std::array<std::uint32_t, kCrc32Entries> table{};
    for (std::size_t index = 0U; index < table.size(); ++index)
    {
        auto entry = static_cast<std::uint32_t>(index);
        for (std::size_t b = 0U; b < kBitsPerByte; ++b)
        {
            const std::uint32_t mask = (entry & 1U) != 0U ? kCrc32Poly : 0U;
            entry = (entry >> 1U) ^ mask;
        }
        table[index] = entry;
    }
    return table;
}

// Slicing-by-eight lets each byte in a word use an independent lookup.
// Slice n advances a byte's CRC through n more zero bytes.
constexpr std::size_t kCrcSlices = sizeof(std::uint64_t);
constexpr auto kCrcTables = []
{
    std::array<std::array<std::uint32_t, kCrc32Entries>, kCrcSlices> tables{};
    tables[0] = MakeCrc32Table();
    for (std::size_t n = 1U; n < tables.size(); ++n)
    {
        for (std::size_t i = 0U; i < kCrc32Entries; ++i)
        {
            const auto prior = tables[n - 1U][i];
            tables[n][i] = (prior >> kBitsPerByte) ^ tables[0][static_cast<std::uint8_t>(prior)];
        }
    }
    return tables;
}();

std::uint32_t ComputePayloadCrc32(std::span<const std::uint8_t> payload) noexcept
{
    std::uint32_t crc = kCrc32Init;
    while (payload.size() >= kCrcSlices)
    {
        const auto word = core::endian::ReadLe64(payload.data()) ^ crc;
        crc = 0U;
        for (std::size_t i = 0U; i < kCrcSlices; ++i)
        {
            const auto byte = static_cast<std::uint8_t>(word >> (i * kBitsPerByte));
            crc ^= kCrcTables[kCrcSlices - 1U - i][byte];
        }
        payload = payload.subspan(kCrcSlices);
    }
    for (const std::uint8_t byte : payload)
    {
        const auto index = static_cast<std::uint8_t>(crc ^ byte);
        crc = (crc >> kBitsPerByte) ^ kCrcTables[0][index];
    }
    return ~crc;
}

bool HasChunkID(std::span<const ChunkID> ids, const ChunkID& target)
{
    return std::ranges::find(ids, target) != ids.end();
}

bool HasChunkViewID(std::span<const SnapshotChunkView> chunks, const ChunkID& target)
{
    return std::ranges::any_of(chunks, [&target](const SnapshotChunkView& chunk)
                               { return chunk.id == target; });
}

SnapshotError ParseHeader(std::span<const std::uint8_t> bytes, SnapshotHeader& out)
{
    if (bytes.size() < kSnapshotHeaderSize)
    {
        return SnapshotError::TruncatedHeader;
    }
    if (std::memcmp(bytes.data(), kSnapshotMagic.data(), kSnapshotMagic.size()) != 0)
    {
        return SnapshotError::BadMagic;
    }
    out.format_version = core::endian::ReadLe32(bytes.data() + kHeaderVersionOffset);
    if (out.format_version != kSnapshotFormatVersion)
    {
        return SnapshotError::UnsupportedVersion;
    }
    out.flags = core::endian::ReadLe32(bytes.data() + kHeaderFlagsOffset);
    out.vsync_count = core::endian::ReadLe64(bytes.data() + kHeaderVsyncOffset);
    out.chunk_count = core::endian::ReadLe32(bytes.data() + kHeaderChunkCountOffset);
    out.payload_crc32 = core::endian::ReadLe32(bytes.data() + kHeaderCrcOffset);
    if (out.chunk_count > kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    return SnapshotError::Ok;
}

SnapshotError ParseNextChunk(std::span<const std::uint8_t> payload, std::size_t& offset,
                             std::vector<SnapshotChunkView>& chunks)
{
    if (payload.size() - offset < kSnapshotChunkHeaderSize)
    {
        return SnapshotError::TruncatedChunk;
    }
    ChunkID id{};
    core::memory::MemoryCopy(id.bytes.data(), payload.data() + offset, id.bytes.size());
    const std::uint32_t byte_size =
        core::endian::ReadLe32(payload.data() + offset + kChunkSizeOffset);
    const std::uint32_t chunk_version =
        core::endian::ReadLe32(payload.data() + offset + kChunkVersionOffset);
    offset += kSnapshotChunkHeaderSize;

    if (byte_size > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    if (byte_size > payload.size() - offset)
    {
        return SnapshotError::TruncatedChunk;
    }
    if (HasChunkViewID(chunks, id))
    {
        return SnapshotError::DuplicateChunk;
    }
    chunks.push_back(SnapshotChunkView{
        .id = id,
        .version = chunk_version,
        .data = payload.subspan(offset, byte_size),
    });
    offset += byte_size;
    return SnapshotError::Ok;
}

}

std::array<std::uint8_t, kSnapshotMetaBytes> EncodeSnapshotMeta(const SnapshotMeta& meta) noexcept
{
    std::array<std::uint8_t, kSnapshotMetaBytes> bytes{};
    core::endian::WriteInt<std::uint32_t, false>(bytes.data(), meta.abi_version);
    core::endian::WriteInt<std::uint32_t, false>(bytes.data() + kMetaPointerWidthOffset,
                                                 meta.pointer_width);
    core::endian::WriteInt<std::uint32_t, false>(bytes.data() + kMetaImageCountOffset,
                                                 meta.image_count);
    core::endian::WriteInt<std::uint32_t, false>(bytes.data() + kMetaFrameOffset, meta.frame);
    return bytes;
}

bool DecodeSnapshotMeta(std::span<const std::uint8_t> data, SnapshotMeta& out) noexcept
{
    if (data.size() != kSnapshotMetaBytes)
    {
        return false;
    }
    out.abi_version = core::endian::ReadLe32(data.data());
    out.pointer_width = core::endian::ReadLe32(data.data() + kMetaPointerWidthOffset);
    out.image_count = core::endian::ReadLe32(data.data() + kMetaImageCountOffset);
    out.frame = core::endian::ReadLe32(data.data() + kMetaFrameOffset);
    return true;
}

std::string_view SnapshotErrorString(SnapshotError error)
{
    switch (error)
    {
    case SnapshotError::Ok:
        return "ok";
    case SnapshotError::TruncatedHeader:
        return "snapshot truncated before end of header";
    case SnapshotError::BadMagic:
        return "snapshot header magic mismatch";
    case SnapshotError::UnsupportedVersion:
        return "unsupported snapshot format version";
    case SnapshotError::TooManyChunks:
        return "snapshot chunk count exceeds maximum limit";
    case SnapshotError::OversizedChunk:
        return "snapshot chunk size exceeds maximum limit";
    case SnapshotError::TruncatedChunk:
        return "snapshot truncated inside chunk";
    case SnapshotError::TrailingData:
        return "unexpected trailing bytes after final chunk";
    case SnapshotError::DuplicateChunk:
        return "duplicate snapshot chunk id";
    case SnapshotError::NotAtBoundary:
        return "cannot capture or restore snapshot while an exec program, overlay transfer, or "
               "worker thread is active";
    case SnapshotError::RulesMismatch:
        return "match the saved gameplay settings, script mods and seed first";
    case SnapshotError::InvalidPayload:
        return "snapshot chunk payload is missing, malformed, or incompatible";
    }
    return "unknown snapshot error";
}

SnapshotWriter::SnapshotWriter(std::uint64_t vsync_count, std::uint32_t flags)
    : m_vsync_count(vsync_count), m_flags(flags)
{
}

void SnapshotWriter::AttachBuffer(std::span<std::uint8_t> storage) noexcept
{
    m_ext_storage = storage;
    m_ext_used = storage.size() >= kSnapshotHeaderSize ? kSnapshotHeaderSize : 0U;
}

void SnapshotWriter::Reset(std::uint64_t vsync_count, std::uint32_t flags)
{
    m_vsync_count = vsync_count;
    m_flags = flags;
    m_chunk_ids.clear();
    m_payload.clear();
    m_ext_used = m_ext_storage.size() >= kSnapshotHeaderSize ? kSnapshotHeaderSize : 0U;
}

SnapshotError SnapshotWriter::AddChunk(const ChunkID& id, std::span<const std::uint8_t> data,
                                       std::uint32_t chunk_version)
{
    if (m_chunk_ids.size() >= kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    if (HasChunkID(m_chunk_ids, id))
    {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    const std::size_t record_bytes = kSnapshotChunkHeaderSize + data.size();
    if (!m_ext_storage.empty())
    {
        if (m_ext_used < kSnapshotHeaderSize || record_bytes > m_ext_storage.size() - m_ext_used)
        {
            return SnapshotError::OversizedChunk;
        }
        m_chunk_ids.push_back(id);
        std::uint8_t* dst = m_ext_storage.data() + m_ext_used;
        core::memory::MemoryCopy(dst, id.bytes.data(), id.bytes.size());
        core::endian::WriteInt<std::uint32_t, false>(dst + kChunkSizeOffset,
                                                     static_cast<std::uint32_t>(data.size()));
        core::endian::WriteInt<std::uint32_t, false>(dst + kChunkVersionOffset, chunk_version);
        if (!data.empty())
        {
            core::memory::MemoryCopy(dst + kSnapshotChunkHeaderSize, data.data(), data.size());
        }
        m_ext_used += record_bytes;
        return SnapshotError::Ok;
    }
    if (record_bytes > kMaxSnapshotPayloadBytes - m_payload.size())
    {
        return SnapshotError::OversizedChunk;
    }

    m_chunk_ids.push_back(id);
    for (const char ch : id.bytes)
    {
        m_payload.push_back(static_cast<std::uint8_t>(ch));
    }
    core::endian::AppendLe<std::uint32_t>(m_payload, static_cast<std::uint32_t>(data.size()));
    core::endian::AppendLe<std::uint32_t>(m_payload, chunk_version);
    m_payload.insert(m_payload.end(), data.begin(), data.end());
    return SnapshotError::Ok;
}

void WriteSnapshotHeader(std::uint8_t* hdr, std::uint32_t flags, std::uint64_t vsync_count,
                         std::uint32_t chunk_count, std::uint32_t crc) noexcept
{
    core::memory::MemoryCopy(hdr, kSnapshotMagic.data(), kSnapshotMagic.size());
    core::endian::WriteInt<std::uint32_t, false>(hdr + kHeaderVersionOffset,
                                                 kSnapshotFormatVersion);
    core::endian::WriteInt<std::uint32_t, false>(hdr + kHeaderFlagsOffset, flags);
    core::endian::WriteInt<std::uint64_t, false>(hdr + kHeaderVsyncOffset, vsync_count);
    core::endian::WriteInt<std::uint32_t, false>(hdr + kHeaderChunkCountOffset, chunk_count);
    core::endian::WriteInt<std::uint32_t, false>(hdr + kHeaderCrcOffset, crc);
}

std::span<const std::uint8_t> SnapshotWriter::FinishInPlace(bool skip_crc)
{
    if (m_ext_storage.size() < kSnapshotHeaderSize || m_ext_used < kSnapshotHeaderSize)
    {
        return {};
    }
    const std::uint32_t crc = skip_crc
                                  ? 0U
                                  : ComputePayloadCrc32({m_ext_storage.data() + kSnapshotHeaderSize,
                                                         m_ext_used - kSnapshotHeaderSize});
    WriteSnapshotHeader(m_ext_storage.data(), m_flags, m_vsync_count,
                        static_cast<std::uint32_t>(m_chunk_ids.size()), crc);
    return {m_ext_storage.data(), m_ext_used};
}

void SnapshotWriter::FinishInto(std::vector<std::uint8_t>& out, bool skip_crc) const
{
    if (!m_ext_storage.empty() && m_ext_used >= kSnapshotHeaderSize)
    {
        out.resize(m_ext_used);
        core::memory::MemoryCopy(out.data(), m_ext_storage.data(), m_ext_used);
        const std::uint32_t crc = skip_crc
                                      ? 0U
                                      : ComputePayloadCrc32({out.data() + kSnapshotHeaderSize,
                                                             m_ext_used - kSnapshotHeaderSize});
        WriteSnapshotHeader(out.data(), m_flags, m_vsync_count,
                            static_cast<std::uint32_t>(m_chunk_ids.size()), crc);
        return;
    }
    const std::uint32_t crc = skip_crc ? 0U : ComputePayloadCrc32(m_payload);
    out.resize(kSnapshotHeaderSize + m_payload.size());
    WriteSnapshotHeader(out.data(), m_flags, m_vsync_count,
                        static_cast<std::uint32_t>(m_chunk_ids.size()), crc);
    if (!m_payload.empty())
    {
        core::memory::MemoryCopy(out.data() + kSnapshotHeaderSize, m_payload.data(),
                                 m_payload.size());
    }
}

std::vector<std::uint8_t> SnapshotWriter::Finish(bool skip_crc) const
{
    std::vector<std::uint8_t> out;
    FinishInto(out, skip_crc);
    return out;
}

SnapshotError SnapshotReader::Open(std::span<const std::uint8_t> bytes, SnapshotReader& out)
{
    out = SnapshotReader{};

    SnapshotHeader header{};
    if (const SnapshotError err = ParseHeader(bytes, header); err != SnapshotError::Ok)
    {
        return err;
    }

    const auto payload = bytes.subspan(kSnapshotHeaderSize);
    if (header.chunk_count > payload.size() / kSnapshotChunkHeaderSize)
    {
        return SnapshotError::TruncatedChunk;
    }

    std::vector<SnapshotChunkView> chunks;
    chunks.reserve(header.chunk_count);
    std::size_t offset = 0;
    for (std::uint32_t i = 0; i < header.chunk_count; ++i)
    {
        if (const SnapshotError err = ParseNextChunk(payload, offset, chunks);
            err != SnapshotError::Ok)
        {
            return err;
        }
    }
    if (offset != payload.size())
    {
        return SnapshotError::TrailingData;
    }
    if (header.payload_crc32 != 0U && header.payload_crc32 != ComputePayloadCrc32(payload))
    {
        return SnapshotError::InvalidPayload;
    }

    out.m_header = header;
    out.m_chunks = std::move(chunks);
    return SnapshotError::Ok;
}

std::optional<SnapshotChunkView> SnapshotReader::FindChunk(const ChunkID& id) const
{
    for (const SnapshotChunkView& chunk : m_chunks)
    {
        if (chunk.id == id)
        {
            return chunk;
        }
    }
    return std::nullopt;
}

SnapshotArchive::SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags)
{
    m_header.vsync_count = vsync_count;
    m_header.flags = flags;
}

SnapshotError SnapshotArchive::AddChunk(const ChunkID& id, std::span<const std::uint8_t> data,
                                        std::uint32_t chunk_version)
{
    if (m_chunks.size() >= kMaxSnapshotChunkCount)
    {
        return SnapshotError::TooManyChunks;
    }
    if (FindChunk(id) != nullptr)
    {
        return SnapshotError::DuplicateChunk;
    }
    if (data.size() > kMaxSnapshotChunkBytes)
    {
        return SnapshotError::OversizedChunk;
    }
    m_chunks.push_back(SnapshotChunk{
        .id = id,
        .version = chunk_version,
        .data = {data.begin(), data.end()},
    });
    m_header.chunk_count = static_cast<std::uint32_t>(m_chunks.size());
    return SnapshotError::Ok;
}

const SnapshotChunk* SnapshotArchive::FindChunk(const ChunkID& id) const
{
    for (const SnapshotChunk& chunk : m_chunks)
    {
        if (chunk.id == id)
        {
            return &chunk;
        }
    }
    return nullptr;
}

SnapshotError SnapshotArchive::Serialize(std::vector<std::uint8_t>& out) const
{
    out.clear();
    SnapshotWriter writer(m_header.vsync_count, m_header.flags);
    for (const SnapshotChunk& chunk : m_chunks)
    {
        if (const SnapshotError err = writer.AddChunk(chunk.id, chunk.data, chunk.version);
            err != SnapshotError::Ok)
        {
            return err;
        }
    }
    out = writer.Finish();
    return SnapshotError::Ok;
}

SnapshotError SnapshotArchive::Parse(std::span<const std::uint8_t> bytes, SnapshotArchive& out)
{
    out = SnapshotArchive{};
    SnapshotReader reader;
    if (const SnapshotError err = SnapshotReader::Open(bytes, reader); err != SnapshotError::Ok)
    {
        return err;
    }
    out.m_header = reader.Header();
    out.m_chunks.reserve(reader.Chunks().size());
    for (const SnapshotChunkView& view : reader.Chunks())
    {
        out.m_chunks.push_back(SnapshotChunk{
            .id = view.id,
            .version = view.version,
            .data = {view.data.begin(), view.data.end()},
        });
    }
    return SnapshotError::Ok;
}

}
