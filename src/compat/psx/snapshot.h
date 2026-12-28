#pragma once

#include "engine/core/memory/memory.h"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace psx
{

inline constexpr std::size_t kSnapshotMagicSize = 8;
inline constexpr std::size_t kChunkIDSize = 4;
inline constexpr std::array<char, kSnapshotMagicSize> kSnapshotMagic = {'B', 'O', 'F', '3',
                                                                        'S', 'N', 'A', 'P'};
inline constexpr std::uint32_t kSnapshotFormatVersion = 1;
inline constexpr std::size_t kSnapshotHeaderSize = 32;
inline constexpr std::size_t kSnapshotChunkHeaderSize = 12;
inline constexpr std::size_t kMaxSnapshotChunkBytes = 64U * 1024U * 1024U;
inline constexpr std::uint32_t kMaxSnapshotChunkCount = 1024U;
inline constexpr std::uint32_t kSnapshotMetaVersion = 1U;
inline constexpr std::size_t kSnapshotMetaBytes = 16U;

struct SnapshotMeta
{
    std::uint32_t abi_version = kSnapshotMetaVersion;
    std::uint32_t pointer_width = static_cast<std::uint32_t>(sizeof(void*));
    std::uint32_t image_count = 0U;
    std::uint32_t frame = 0U;
};

[[nodiscard]] std::array<std::uint8_t, kSnapshotMetaBytes>
EncodeSnapshotMeta(const SnapshotMeta& meta) noexcept;
[[nodiscard]] bool DecodeSnapshotMeta(std::span<const std::uint8_t> data,
                                      SnapshotMeta& out) noexcept;

struct ChunkID
{
    std::array<char, kChunkIDSize> bytes{};

    [[nodiscard]] constexpr std::string_view View() const { return {bytes.data(), bytes.size()}; }

    [[nodiscard]] constexpr bool operator==(const ChunkID&) const = default;
    [[nodiscard]] constexpr auto operator<=>(const ChunkID&) const = default;
};

[[nodiscard]] constexpr ChunkID MakeChunkID(char a, char b, char c, char d)
{
    return ChunkID{{a, b, c, d}};
}

inline constexpr ChunkID kChunkRam = MakeChunkID('M', 'R', 'A', 'M');
inline constexpr ChunkID kChunkScratch = MakeChunkID('S', 'C', 'R', 'P');
inline constexpr ChunkID kChunkVRAM = MakeChunkID('V', 'R', 'A', 'M');
inline constexpr ChunkID kChunkGPU = MakeChunkID('G', 'P', 'U', 'S');
inline constexpr ChunkID kChunkSPU = MakeChunkID('S', 'P', 'U', 'S');
inline constexpr ChunkID kChunkCd = MakeChunkID('C', 'D', 'R', 'V');
inline constexpr ChunkID kChunkKernel = MakeChunkID('K', 'R', 'N', 'L');
inline constexpr ChunkID kChunkCoros = MakeChunkID('C', 'O', 'R', 'O');
inline constexpr ChunkID kChunkImages = MakeChunkID('I', 'M', 'G', 'S');
inline constexpr ChunkID kChunkMeta = MakeChunkID('M', 'E', 'T', 'A');
inline constexpr ChunkID kChunkResident = MakeChunkID('R', 'B', 'S', 'S');
inline constexpr ChunkID kChunkMemCard = MakeChunkID('M', 'C', 'R', 'D');
inline constexpr ChunkID kChunkSnd = MakeChunkID('S', 'N', 'D', 'S');
inline constexpr ChunkID kChunkPluginEvents = MakeChunkID('P', 'E', 'V', 'T');
inline constexpr ChunkID kChunkRules = MakeChunkID('R', 'U', 'L', 'E');
inline constexpr ChunkID kChunkLowRam = MakeChunkID('L', 'R', 'A', 'M');
inline constexpr ChunkID kChunkXa = MakeChunkID('X', 'A', 'D', 'E');
inline constexpr ChunkID kChunkGPUExt = MakeChunkID('G', 'E', 'X', 'T');
inline constexpr ChunkID kChunkSceneOwners = MakeChunkID('O', 'W', 'N', 'R');

enum class SnapshotError : std::uint8_t
{
    Ok = 0,
    TruncatedHeader,
    BadMagic,
    UnsupportedVersion,
    TooManyChunks,
    OversizedChunk,
    TruncatedChunk,
    TrailingData,
    DuplicateChunk,
    NotAtBoundary,
    InvalidPayload,
    RulesMismatch,
};

[[nodiscard]] std::string_view SnapshotErrorString(SnapshotError error);

template <typename T>
    requires std::is_trivially_copyable_v<T>
[[nodiscard]] std::array<std::uint8_t, sizeof(T)> PodToBytes(const T& value) noexcept
{
    std::array<std::uint8_t, sizeof(T)> bytes{};
    core::memory::MemoryCopy(bytes.data(), &value, sizeof(T));
    return bytes;
}

struct SnapshotHeader
{
    std::uint32_t format_version = kSnapshotFormatVersion;
    std::uint32_t flags = 0;
    std::uint64_t vsync_count = 0;
    std::uint32_t chunk_count = 0;
    std::uint32_t payload_crc32 = 0;
};

struct SnapshotChunkView
{
    ChunkID id{};
    std::uint32_t version = 0;
    std::span<const std::uint8_t> data;
};

struct SnapshotChunk
{
    ChunkID id{};
    std::uint32_t version = 1;
    std::vector<std::uint8_t> data;
};

class SnapshotWriter
{
public:
    explicit SnapshotWriter(std::uint64_t vsync_count = 0, std::uint32_t flags = 0);

    void AttachBuffer(std::span<std::uint8_t> storage) noexcept;
    void Reset(std::uint64_t vsync_count = 0, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(const ChunkID& id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(const ChunkID& id, const T& value,
                                       std::uint32_t chunk_version = 1)
    {
        return AddChunk(id, PodToBytes(value), chunk_version);
    }

    [[nodiscard]] std::uint32_t ChunkCount() const
    {
        return static_cast<std::uint32_t>(m_chunk_ids.size());
    }

    [[nodiscard]] std::vector<std::uint8_t> Finish(bool skip_crc = false) const;
    void FinishInto(std::vector<std::uint8_t>& out, bool skip_crc = false) const;
    [[nodiscard]] std::span<const std::uint8_t> FinishInPlace(bool skip_crc = false);

private:
    std::uint64_t m_vsync_count = 0;
    std::uint32_t m_flags = 0;
    std::vector<ChunkID> m_chunk_ids;
    std::vector<std::uint8_t> m_payload;
    std::span<std::uint8_t> m_ext_storage;
    std::size_t m_ext_used = 0U;
};

class SnapshotReader
{
public:
    [[nodiscard]] static SnapshotError Open(std::span<const std::uint8_t> bytes,
                                            SnapshotReader& out);

    [[nodiscard]] const SnapshotHeader& Header() const { return m_header; }

    [[nodiscard]] std::span<const SnapshotChunkView> Chunks() const { return m_chunks; }

    [[nodiscard]] std::optional<SnapshotChunkView> FindChunk(const ChunkID& id) const;

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] bool ReadPod(const ChunkID& id, T& out,
                               std::uint32_t* out_version = nullptr) const
    {
        const auto chunk = FindChunk(id);
        if (!chunk.has_value() || chunk->data.size() != sizeof(T))
        {
            return false;
        }
        core::memory::MemoryCopy(&out, chunk->data.data(), sizeof(T));
        if (out_version != nullptr)
        {
            *out_version = chunk->version;
        }
        return true;
    }

private:
    SnapshotHeader m_header{};
    std::vector<SnapshotChunkView> m_chunks;
};

class SnapshotArchive
{
public:
    SnapshotArchive() = default;
    explicit SnapshotArchive(std::uint64_t vsync_count, std::uint32_t flags = 0);

    [[nodiscard]] SnapshotError AddChunk(const ChunkID& id, std::span<const std::uint8_t> data,
                                         std::uint32_t chunk_version = 1);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] SnapshotError AddPod(const ChunkID& id, const T& value,
                                       std::uint32_t chunk_version = 1)
    {
        return AddChunk(id, PodToBytes(value), chunk_version);
    }

    [[nodiscard]] const SnapshotHeader& Header() const { return m_header; }

    [[nodiscard]] std::span<const SnapshotChunk> Chunks() const { return m_chunks; }

    [[nodiscard]] const SnapshotChunk* FindChunk(const ChunkID& id) const;

    [[nodiscard]] SnapshotError Serialize(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] static SnapshotError Parse(std::span<const std::uint8_t> bytes,
                                             SnapshotArchive& out);

private:
    SnapshotHeader m_header{};
    std::vector<SnapshotChunk> m_chunks;
};

}
