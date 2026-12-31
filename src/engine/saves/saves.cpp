#include "engine/saves/saves.h"

#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/sha256.h"
#include "engine/io/worker.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kRgbBytesPerPixel = 3U;
constexpr std::size_t kSlotChunkHeaderBytes = 20U;
constexpr std::size_t kSlotTimestampOffset = 4U;
constexpr std::size_t kSlotThumbWidthOffset = 12U;
constexpr std::size_t kSlotThumbHeightOffset = 16U;
constexpr std::uint32_t kMaxThumbWidth = 640U;
constexpr std::uint32_t kMaxThumbHeight = 480U;
constexpr int kTmYearBase = 1900;
constexpr int kMaxDisplayYear = 9999;
constexpr std::string_view kModBindingPrefix = "# bof3-save-mods-v2 ";
constexpr std::size_t kModBindingSize = kModBindingPrefix.size() + 16U + 1U;

bool ExtractSlotChunkIntoSummary(std::span<const std::uint8_t> data, SaveSlotSummary& out)
{
    if (data.size() < kSlotChunkHeaderBytes)
    {
        return false;
    }
    out.frame = core::endian::ReadLe32(data.data());
    out.timestamp_sec =
        static_cast<std::int64_t>(core::endian::ReadLe64(data.data() + kSlotTimestampOffset));
    const std::uint32_t tw = core::endian::ReadLe32(data.data() + kSlotThumbWidthOffset);
    const std::uint32_t th = core::endian::ReadLe32(data.data() + kSlotThumbHeightOffset);
    if (tw > kMaxThumbWidth || th > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected =
        kSlotChunkHeaderBytes + (static_cast<std::size_t>(tw) * th * kRgbBytesPerPixel);
    if (data.size() != expected)
    {
        return false;
    }
    out.thumb_w = tw;
    out.thumb_h = th;
    const auto pixels = data.subspan(kSlotChunkHeaderBytes);
    out.thumb_rgb.assign(pixels.begin(), pixels.end());
    return true;
}

bool EncodeSlotChunk(const SnapshotSlotMeta& meta, std::vector<std::uint8_t>& out)
{
    if (meta.thumb_w > kMaxThumbWidth || meta.thumb_h > kMaxThumbHeight)
    {
        return false;
    }
    const std::size_t expected_rgb =
        static_cast<std::size_t>(meta.thumb_w) * meta.thumb_h * kRgbBytesPerPixel;
    if (meta.thumb_rgb.size() != expected_rgb)
    {
        return false;
    }
    out.clear();
    out.reserve(kSlotChunkHeaderBytes + expected_rgb);
    core::endian::AppendLe<std::uint32_t>(out, meta.frame);
    core::endian::AppendLe<std::uint64_t>(out, static_cast<std::uint64_t>(meta.timestamp_sec));
    core::endian::AppendLe<std::uint32_t>(out, meta.thumb_w);
    core::endian::AppendLe<std::uint32_t>(out, meta.thumb_h);
    out.insert(out.end(), meta.thumb_rgb.begin(), meta.thumb_rgb.end());
    return true;
}

bool ExtractSummaryFromReader(const psx::SnapshotReader& reader, SaveSlotSummary& out)
{
    if (const auto slot_chunk = reader.FindChunk(kChunkSlot))
    {
        return ExtractSlotChunkIntoSummary(slot_chunk->data, out);
    }
    psx::SnapshotMeta decoded{};
    if (const auto meta = reader.FindChunk(psx::kChunkMeta);
        meta && psx::DecodeSnapshotMeta(meta->data, decoded))
    {
        out.frame = decoded.frame;
        return true;
    }
    return false;
}

struct SnapshotBytes
{
    core::fs::MappedFile mapped;
    std::optional<std::vector<std::uint8_t>> fallback;
    std::span<const std::uint8_t> data;
};

bool LoadSnapshotBytes(const std::filesystem::path& path, bool sequential, SnapshotBytes& out,
                       std::string& error_out)
{
    out.mapped = core::fs::MappedFile::Open(path, sequential);
    if (out.mapped.IsOpen())
    {
        out.data = out.mapped.Bytes();
        return true;
    }
    out.fallback = core::fs::ReadFileBytes(path, &error_out);
    if (!out.fallback)
    {
        return false;
    }
    out.data = *out.fallback;
    return true;
}

std::filesystem::path SaveSlotModManifestPath(const std::filesystem::path& path)
{
    auto manifest_path = path;
    manifest_path += ".mods";
    return manifest_path;
}

std::string ModBindingHeader(std::span<const std::uint8_t> snapshot)
{
    return std::format("{}{:016x}\n", kModBindingPrefix, core::hash::FastHash64(snapshot));
}

bool WriteModSidecar(const std::filesystem::path& path, std::string_view contents,
                     std::string& error_out)
{
    const auto manifest_path = SaveSlotModManifestPath(path);
    if (contents.empty())
    {
        std::error_code ec;
        std::filesystem::remove(manifest_path, ec);
        if (ec)
        {
            error_out = ec.message();
        }
        return !ec;
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(contents.data());
    return core::fs::WriteFileAtomic(manifest_path, {data, contents.size()}, &error_out);
}

SaveSlotModManifestStatus CompareManifestBytes(std::FILE* file, std::string_view manifest)
{
    using Status = SaveSlotModManifestStatus;
    constexpr std::size_t kChunkBytes = 8192U;
    std::array<char, kChunkBytes> buf{};
    std::size_t offset = 0U;
    while (offset < manifest.size())
    {
        const std::size_t want = std::min(kChunkBytes, manifest.size() - offset);
        const std::size_t got = std::fread(buf.data(), 1U, want, file);
        if (std::ferror(file))
        {
            return Status::Unreadable;
        }
        if (got != want || std::memcmp(buf.data(), manifest.data() + offset, got) != 0)
        {
            return Status::Mismatch;
        }
        offset += got;
    }
    const std::size_t extra = std::fread(buf.data(), 1U, 1U, file);
    if (std::ferror(file))
    {
        return Status::Unreadable;
    }
    return extra == 0U ? Status::Match : Status::Mismatch;
}

SaveSlotModManifestStatus CompareModSidecar(std::FILE* file, std::span<const std::uint8_t> snapshot,
                                            std::string_view manifest)
{
    using Status = SaveSlotModManifestStatus;
    std::array<char, kModBindingSize> header{};
    const auto size = std::fread(header.data(), 1U, header.size(), file);
    if (std::ferror(file))
    {
        return Status::Unreadable;
    }
    const std::string_view binding(header.data(), size);
    if (binding.starts_with(kModBindingPrefix))
    {
        if (binding != ModBindingHeader(snapshot))
        {
            return Status::Unverified;
        }
        return CompareManifestBytes(file, manifest);
    }

    // Legacy manifests can show a selection difference, but cannot prove they belong to this save.
    if (!core::fs::SeekFile(file, 0))
    {
        return Status::Unreadable;
    }
    const auto status = CompareManifestBytes(file, manifest);
    return status == Status::Match ? Status::Unverified : status;
}

} // namespace

std::filesystem::path SaveStatePath(const std::filesystem::path& save_dir, int slot)
{
    if (save_dir.empty() || slot < 1 || slot > kSaveStateSlotCount)
    {
        return {};
    }
    return save_dir / "states" / std::format("slot_{}.b3s", slot);
}

std::filesystem::path SuspendStatePath(const std::filesystem::path& save_dir)
{
    if (save_dir.empty())
    {
        return {};
    }
    return save_dir / "states" / "suspend.b3s";
}

SuspendStateStatus InspectSuspendState(const std::filesystem::path& path)
{
    std::error_code ec;
    const bool present = std::filesystem::exists(path, ec);
    if (ec)
    {
        core::Log::Error("state", "could not inspect suspend state \"{}\": {}", path.string(),
                         ec.message());
        return SuspendStateStatus::Failed;
    }
    return present ? SuspendStateStatus::Present : SuspendStateStatus::Missing;
}

std::filesystem::path AutoSaveStatePath(const std::filesystem::path& save_dir)
{
    if (save_dir.empty())
    {
        return {};
    }
    return save_dir / "states" / "autosave.b3s";
}

std::vector<std::uint8_t> DownscaleRgb24(std::span<const std::uint8_t> src_rgb, int src_w,
                                         int src_h, std::uint32_t dst_w, std::uint32_t dst_h)
{
    if (src_w <= 0 || src_h <= 0 || dst_w == 0U || dst_h == 0U)
    {
        return {};
    }
    const auto sw = static_cast<std::size_t>(src_w);
    const auto sh = static_cast<std::size_t>(src_h);
    if (src_rgb.size() < sw * sh * kRgbBytesPerPixel)
    {
        return {};
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dst_w) * dst_h * kRgbBytesPerPixel, 0U);
    for (std::uint32_t y = 0U; y < dst_h; ++y)
    {
        const std::size_t sy = std::min(((static_cast<std::size_t>(y) * 2U) + 1U) * sh /
                                            (static_cast<std::size_t>(dst_h) * 2U),
                                        sh - 1U);
        for (std::uint32_t x = 0U; x < dst_w; ++x)
        {
            const std::size_t sx = std::min(((static_cast<std::size_t>(x) * 2U) + 1U) * sw /
                                                (static_cast<std::size_t>(dst_w) * 2U),
                                            sw - 1U);
            const std::size_t src_off = ((sy * sw) + sx) * kRgbBytesPerPixel;
            const std::size_t dst_off =
                ((static_cast<std::size_t>(y) * dst_w) + x) * kRgbBytesPerPixel;
            out[dst_off] = src_rgb[src_off];
            out[dst_off + 1U] = src_rgb[src_off + 1U];
            out[dst_off + 2U] = src_rgb[src_off + 2U];
        }
    }
    return out;
}

SaveSlotSummary InspectSaveSlotFile(const std::filesystem::path& path, int slot)
{
    SaveSlotSummary out{.slot = slot};
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec))
    {
        return out;
    }
    SnapshotBytes loaded;
    std::string io_err;
    if (!LoadSnapshotBytes(path, /*sequential=*/false, loaded, io_err))
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = io_err.empty() ? "cannot read save state" : io_err;
        return out;
    }
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(loaded.data, reader);
        err != psx::SnapshotError::Ok)
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = std::string(SnapshotErrorString(err));
        return out;
    }
    if (!ExtractSummaryFromReader(reader, out))
    {
        out.occupied = true;
        out.corrupted = true;
        out.error = "missing or invalid metadata chunk";
        return out;
    }
    out.occupied = true;
    return out;
}

namespace
{
psx::SnapshotError ReplaceSnapshotChunk(std::span<const std::uint8_t> snapshot_bytes,
                                        psx::ChunkID chunk_id,
                                        std::span<const std::uint8_t> payload,
                                        std::vector<std::uint8_t>& out_bytes)
{
    psx::SnapshotReader reader;
    if (const psx::SnapshotError err = psx::SnapshotReader::Open(snapshot_bytes, reader);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    psx::SnapshotWriter writer(reader.Header().vsync_count, reader.Header().flags);
    for (const psx::SnapshotChunkView& chunk : reader.Chunks())
    {
        if (chunk.id == chunk_id)
        {
            continue;
        }
        if (const psx::SnapshotError err = writer.AddChunk(chunk.id, chunk.data, chunk.version);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    if (const psx::SnapshotError err = writer.AddChunk(chunk_id, payload);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    writer.FinishInto(out_bytes);
    return psx::SnapshotError::Ok;
}
} // namespace

psx::SnapshotError AttachSlotMeta(std::span<const std::uint8_t> snapshot_bytes,
                                  const SnapshotSlotMeta& meta,
                                  std::vector<std::uint8_t>& out_bytes)
{
    std::vector<std::uint8_t> slot_bytes;
    if (!EncodeSlotChunk(meta, slot_bytes))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return ReplaceSnapshotChunk(snapshot_bytes, kChunkSlot, slot_bytes, out_bytes);
}

bool PreviewSnapshotVisuals(std::span<const std::uint8_t> snapshot_bytes, psx::IVideo& video)
{
    psx::SnapshotReader reader;
    if (psx::SnapshotReader::Open(snapshot_bytes, reader) != psx::SnapshotError::Ok)
    {
        return false;
    }
    const auto vram = reader.FindChunk(psx::kChunkVRAM);
    const auto gpu = reader.FindChunk(psx::kChunkGPU);
    if (!vram || !gpu)
    {
        return false;
    }
    return video.RestoreSnapshot(vram->data, gpu->data);
}

bool WriteSnapshotBytes(const std::filesystem::path& path, std::vector<std::uint8_t> bytes,
                        DiskWorker* worker, std::string* error_out)
{
    if (path.empty() || bytes.empty())
    {
        if (error_out != nullptr)
        {
            *error_out = "empty snapshot path or payload";
        }
        return false;
    }
    if (worker != nullptr)
    {
        if (!worker->EnqueueAtomicWrite(path, std::move(bytes)))
        {
            if (error_out != nullptr)
            {
                *error_out = "disk queue full";
            }
            return false;
        }
        return true;
    }
    return core::fs::WriteFileAtomic(path, bytes, error_out);
}

SaveSlotWriteStatus WriteSaveSlotWithModManifest(const std::filesystem::path& path,
                                                 std::vector<std::uint8_t> snapshot,
                                                 std::string_view manifest, std::string& error_out)
{
    error_out.clear();
    std::string contents;
    if (!manifest.empty())
    {
        contents = ModBindingHeader(snapshot);
        contents += manifest;
    }
    if (!WriteSnapshotBytes(path, std::move(snapshot), nullptr, &error_out))
    {
        return SaveSlotWriteStatus::SnapshotFailed;
    }
    if (!WriteModSidecar(path, contents, error_out))
    {
        return SaveSlotWriteStatus::ManifestFailed;
    }
    return SaveSlotWriteStatus::Saved;
}

SaveSlotModManifestStatus CheckSaveSlotModManifest(const std::filesystem::path& path,
                                                   std::span<const std::uint8_t> snapshot,
                                                   std::string_view manifest)
{
    using Status = SaveSlotModManifestStatus;
    if (path.empty())
    {
        return Status::Unreadable;
    }
    const auto manifest_path = SaveSlotModManifestPath(path);
    std::error_code ec;
    const auto status = std::filesystem::status(manifest_path, ec);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return manifest.empty() ? Status::Match : Status::Mismatch;
    }
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return Status::Unreadable;
    }
    const auto file = core::fs::OpenFile(manifest_path, "rb");
    if (!file)
    {
        return Status::Unreadable;
    }
    return CompareModSidecar(file.get(), snapshot, manifest);
}

psx::SnapshotError WriteSaveSlotArchive(const std::filesystem::path& path,
                                        const psx::SnapshotArchive& archive, std::string& error_out)
{
    error_out.clear();
    if (path.empty())
    {
        error_out = "save directory is unavailable";
        return psx::SnapshotError::InvalidPayload;
    }
    std::vector<std::uint8_t> bytes;
    if (const psx::SnapshotError err = archive.Serialize(bytes); err != psx::SnapshotError::Ok)
    {
        error_out = std::string(SnapshotErrorString(err));
        return err;
    }
    if (!WriteSnapshotBytes(path, std::move(bytes), nullptr, &error_out))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return psx::SnapshotError::Ok;
}

psx::SnapshotError ReadSaveSlotArchive(const std::filesystem::path& path,
                                       psx::SnapshotArchive& archive_out, std::string& error_out)
{
    error_out.clear();
    SnapshotBytes loaded;
    if (!LoadSnapshotBytes(path, /*sequential=*/true, loaded, error_out))
    {
        if (error_out.empty())
        {
            error_out = "save state file not found";
        }
        return psx::SnapshotError::TruncatedHeader;
    }
    const psx::SnapshotError err = psx::SnapshotArchive::Parse(loaded.data, archive_out);
    if (err != psx::SnapshotError::Ok)
    {
        error_out = std::string(SnapshotErrorString(err));
    }
    return err;
}

bool DeleteSaveSlotFile(const std::filesystem::path& path)
{
    std::error_code ec;
    if (path.empty() || !std::filesystem::remove(path, ec))
    {
        return false;
    }
    std::string error;
    if (!WriteModSidecar(path, {}, error))
    {
        core::Log::Warn("state", "could not remove mod manifest for \"{}\": {}", path.string(),
                        error);
    }
    return true;
}

std::string FormatSlotTimestamp(std::int64_t timestamp_sec)
{
    if (timestamp_sec <= 0)
    {
        return "Saved";
    }
    std::tm tm_val{};
    if (!core::os::LocalTimePlatform(static_cast<std::time_t>(timestamp_sec), tm_val))
    {
        return "Saved";
    }
    if (tm_val.tm_year < -kTmYearBase || tm_val.tm_year > kMaxDisplayYear - kTmYearBase)
    {
        return "Saved";
    }
    return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}", tm_val.tm_year + kTmYearBase,
                       tm_val.tm_mon + 1, tm_val.tm_mday, tm_val.tm_hour, tm_val.tm_min);
}

namespace
{
constexpr std::uint32_t kIsoPvdLba = 16U;
constexpr std::uint32_t kDiscHashMaxSectors = 4U;

std::string StripLineBreaks(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        if (ch != '\n' && ch != '\r' && ch != '\0')
        {
            out.push_back(ch);
        }
    }
    return out;
}

void HashDiscFileHead(psx::IDiscSource& disc, std::string_view path, core::hash::Sha256& hasher,
                      std::size_t& hashed_items)
{
    const auto file = disc.Find(path);
    if (!file)
    {
        return;
    }
    const std::uint32_t total = (file->size + psx::kSectorSize - 1U) / psx::kSectorSize;
    const std::uint32_t count = std::min(total, kDiscHashMaxSectors);
    std::array<std::uint8_t, psx::kRawSectorSize> sector{};
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        if (const auto view = disc.SectorView(file->lba + i, sector); !view.empty())
        {
            hasher.Update(view);
            ++hashed_items;
        }
    }
}

std::string EncodeHex(std::span<const std::uint8_t> bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (const std::uint8_t b : bytes)
    {
        out.push_back(kHex[(b >> 4U) & 0xFU]);
        out.push_back(kHex[b & 0xFU]);
    }
    return out;
}

bool DecodeHex(std::string_view text, std::vector<std::uint8_t>& out)
{
    if ((text.size() & 1U) != 0U)
    {
        return false;
    }
    const auto nibble = [](char c) noexcept -> int
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f')
        {
            return 10 + (c - 'a');
        }
        if (c >= 'A' && c <= 'F')
        {
            return 10 + (c - 'A');
        }
        return -1;
    };
    out.clear();
    out.reserve(text.size() / 2U);
    for (std::size_t i = 0U; i < text.size(); i += 2U)
    {
        const int hi = nibble(text[i]);
        const int lo = nibble(text[i + 1U]);
        if (hi < 0 || lo < 0)
        {
            out.clear();
            return false;
        }
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return true;
}

std::string EncodeEnvelope(const SaveStateEnvelope& envelope)
{
    std::string out = "version=1\n";
    out += "disc=" + StripLineBreaks(envelope.disc_sha256) + "\n";
    out += "toggles=" + StripLineBreaks(envelope.toggles_digest) + "\n";
    std::vector<std::string> mods = envelope.enabled_mods;
    for (std::string& entry : mods)
    {
        entry = StripLineBreaks(entry);
    }
    std::ranges::sort(mods);
    for (const std::string& entry : mods)
    {
        if (!entry.empty())
        {
            out += "mod=" + entry + "\n";
        }
    }
    if (!envelope.prototype_digest_sha256.empty())
    {
        out += "prototype_sha256=" + StripLineBreaks(envelope.prototype_digest_sha256) + "\n";
    }
    if (!envelope.prototype_live_diff.empty())
    {
        out += "prototype_diff=" + EncodeHex(envelope.prototype_live_diff) + "\n";
    }
    if (!envelope.mod_storage.empty())
    {
        out += "mod_storage=" + EncodeHex(envelope.mod_storage) + "\n";
    }
    return out;
}

bool ApplyEnvelopeLine(std::string_view line, SaveStateEnvelope& out, bool& saw_version)
{
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos)
    {
        return false;
    }
    const std::string_view key = line.substr(0U, eq);
    const std::string_view val = line.substr(eq + 1U);
    if (key == "version")
    {
        saw_version = val == "1";
        return saw_version;
    }
    if (key == "disc")
    {
        out.disc_sha256 = std::string(val);
    }
    else if (key == "toggles")
    {
        out.toggles_digest = std::string(val);
    }
    else if (key == "mod")
    {
        out.enabled_mods.emplace_back(val);
    }
    else if (key == "prototype_sha256")
    {
        out.prototype_digest_sha256 = std::string(val);
    }
    else if (key == "prototype_diff")
    {
        return DecodeHex(val, out.prototype_live_diff);
    }
    else if (key == "mod_storage")
    {
        return DecodeHex(val, out.mod_storage);
    }
    return true;
}

bool ParseEnvelopeText(std::string_view text, SaveStateEnvelope& out)
{
    if (text.empty() || text.contains('\0'))
    {
        return false;
    }
    out = {};
    bool saw_version = false;
    while (!text.empty())
    {
        const std::size_t nl = text.find('\n');
        const std::string_view line = text.substr(0U, nl);
        text.remove_prefix(std::min(line.size() + 1U, text.size()));
        if (!line.empty() && !ApplyEnvelopeLine(line, out, saw_version))
        {
            return false;
        }
    }
    std::ranges::sort(out.enabled_mods);
    return saw_version;
}
} // namespace

std::string ComputeDiscIdentitySHA256(psx::IDiscSource& disc, std::string_view boot_exe)
{
    core::hash::Sha256 hasher;
    std::size_t hashed_items = 0U;
    if (const std::string_view serial = disc.DataSerial(); !serial.empty())
    {
        hasher.Update(serial);
        ++hashed_items;
    }
    std::array<std::uint8_t, psx::kRawSectorSize> pvd{};
    if (const auto view = disc.SectorView(kIsoPvdLba, pvd); !view.empty())
    {
        hasher.Update(view);
        ++hashed_items;
    }
    HashDiscFileHead(disc, "SYSTEM.CNF", hasher, hashed_items);
    if (!boot_exe.empty())
    {
        HashDiscFileHead(disc, boot_exe, hasher, hashed_items);
    }
    if (hashed_items == 0U)
    {
        const std::uint32_t sectors = disc.TotalSectors();
        if (sectors == 0U)
        {
            return {};
        }
        const auto* raw = reinterpret_cast<const std::uint8_t*>(&sectors);
        hasher.Update(std::span<const std::uint8_t>(raw, sizeof(sectors)));
    }
    return hasher.FinalizeHex();
}

std::string ComputeTogglesDigest(std::string_view rules_text)
{
    return core::hash::Sha256::Hex(rules_text);
}

psx::SnapshotError AttachSaveEnvelope(std::span<const std::uint8_t> snapshot_bytes,
                                      const SaveStateEnvelope& envelope,
                                      std::vector<std::uint8_t>& out_bytes)
{
    const std::string encoded = EncodeEnvelope(envelope);
    const std::span<const std::uint8_t> payload(
        reinterpret_cast<const std::uint8_t*>(encoded.data()), encoded.size());
    return ReplaceSnapshotChunk(snapshot_bytes, kChunkEnvelope, payload, out_bytes);
}

SaveEnvelopeStatus ReadSaveEnvelope(std::span<const std::uint8_t> snapshot_bytes,
                                    SaveStateEnvelope& out)
{
    psx::SnapshotReader reader;
    if (psx::SnapshotReader::Open(snapshot_bytes, reader) != psx::SnapshotError::Ok)
    {
        return SaveEnvelopeStatus::Invalid;
    }
    const auto chunk = reader.FindChunk(kChunkEnvelope);
    if (!chunk)
    {
        return SaveEnvelopeStatus::Missing;
    }
    const std::string_view text(reinterpret_cast<const char*>(chunk->data.data()),
                                chunk->data.size());
    return ParseEnvelopeText(text, out) ? SaveEnvelopeStatus::Match : SaveEnvelopeStatus::Invalid;
}

SaveEnvelopeCheck CompareSaveEnvelope(const SaveStateEnvelope& saved,
                                      const SaveStateEnvelope& current)
{
    SaveEnvelopeCheck out{.status = SaveEnvelopeStatus::Match};
    std::vector<std::string> saved_mods = saved.enabled_mods;
    std::vector<std::string> current_mods = current.enabled_mods;
    std::ranges::sort(saved_mods);
    std::ranges::sort(current_mods);
    out.disc_differs = !saved.disc_sha256.empty() && !current.disc_sha256.empty() &&
                       saved.disc_sha256 != current.disc_sha256;
    out.toggles_differ = !saved.toggles_digest.empty() && !current.toggles_digest.empty() &&
                         saved.toggles_digest != current.toggles_digest;
    out.mods_differ = saved_mods != current_mods;
    out.prototype_digest_differs = !saved.prototype_digest_sha256.empty() &&
                                   !current.prototype_digest_sha256.empty() &&
                                   saved.prototype_digest_sha256 != current.prototype_digest_sha256;
    std::vector<std::string_view> parts;
    if (out.disc_differs)
    {
        parts.emplace_back("disc image");
    }
    if (out.toggles_differ)
    {
        parts.emplace_back("gameplay toggles");
    }
    if (out.mods_differ)
    {
        parts.emplace_back("enabled mods");
    }
    if (out.prototype_digest_differs)
    {
        parts.emplace_back("prototype state");
    }
    if (!parts.empty())
    {
        out.status = SaveEnvelopeStatus::Mismatch;
        out.warning = "Save-state mismatch: ";
        for (std::size_t i = 0U; i < parts.size(); ++i)
        {
            if (i > 0U)
            {
                out.warning += ", ";
            }
            out.warning.append(parts[i]);
        }
        out.warning += " differ from this session";
    }
    return out;
}

bool WriteSaveSlotAtomic(const std::filesystem::path& path,
                         std::span<const std::uint8_t> snapshot_bytes,
                         const SaveStateEnvelope& envelope, std::string& error_out)
{
    error_out.clear();
    std::vector<std::uint8_t> wrapped;
    if (const psx::SnapshotError err = AttachSaveEnvelope(snapshot_bytes, envelope, wrapped);
        err != psx::SnapshotError::Ok)
    {
        error_out = std::string(SnapshotErrorString(err));
        return false;
    }
    return WriteSnapshotBytes(path, std::move(wrapped), nullptr, &error_out);
}

bool ReadSaveSlotWithEnvelope(const std::filesystem::path& path, const SaveStateEnvelope& current,
                              std::vector<std::uint8_t>& bytes_out, SaveEnvelopeCheck& check_out,
                              std::string& error_out)
{
    error_out.clear();
    check_out = {};
    auto loaded = core::fs::ReadFileBytes(path, &error_out);
    if (!loaded)
    {
        return false;
    }
    SaveStateEnvelope saved;
    const SaveEnvelopeStatus read_status = ReadSaveEnvelope(*loaded, saved);
    if (read_status == SaveEnvelopeStatus::Match)
    {
        check_out = CompareSaveEnvelope(saved, current);
    }
    else
    {
        check_out.status = read_status;
        if (read_status == SaveEnvelopeStatus::Invalid)
        {
            check_out.warning = "Save-state metadata envelope is invalid";
        }
    }
    bytes_out = std::move(*loaded);
    return true;
}

}
