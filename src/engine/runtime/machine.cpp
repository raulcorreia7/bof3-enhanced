#include "engine/runtime/machine.h"

#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/memory.h"
#include "engine/core/memory/memory_view.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/platform/os/os.h"
#include "psx/bus/arena.h"
#include "psx/bus/console.h"
#include "psx/cdrom/cd.h"
#include "psx/cdrom/disc.h"
#include "psx/cdrom/movie.h"
#include "psx/gpu/video.h"
#include "psx/kernel/kernel.h"
#include "psx/kernel/psyq_ext.h"
#include "psx/kernel/vsync.h"
#include "psx/memcard/memcard.h"
#include "psx/spu/audio.h"
#include "psx/spu/spu.h"
#include "psx/state/snapshot.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/gameplay.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kPort1HighButtonsByte = 3;
constexpr int kMainLoopYieldMode = 2;

Machine* s_active_machine = nullptr;

class ScopedExecGuard
{
public:
    ScopedExecGuard(OverlayRegistry& registry, std::uint32_t image_index) : m_registry(registry)
    {
        m_registry.SetActiveExecImage(image_index);
    }

    ~ScopedExecGuard() { m_registry.SetActiveExecImage(std::nullopt); }

    ScopedExecGuard(const ScopedExecGuard&) = delete;
    ScopedExecGuard& operator=(const ScopedExecGuard&) = delete;

private:
    OverlayRegistry& m_registry;
};

std::int32_t RunProgram(const psx::ExecHeader& header)
{
    if (s_active_machine == nullptr || psx::AttachedDisc() == nullptr)
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    if (!Machine::PlayLogoMovie())
    {
        std::fprintf(stderr, "engine: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return 1;
}

bool ValidateSnapshotMeta(std::span<const std::uint8_t> data, std::uint32_t expected_images,
                          std::uint32_t& out_frame)
{
    psx::SnapshotMeta meta{};
    if (!psx::DecodeSnapshotMeta(data, meta) || meta.abi_version != psx::kSnapshotMetaVersion ||
        meta.pointer_width != static_cast<std::uint32_t>(sizeof(void*)) ||
        meta.image_count != expected_images)
    {
        return false;
    }
    out_frame = meta.frame;
    return true;
}

struct ResidentStateGuard
{
    std::uint64_t build_id = 0U;
    std::uint64_t reloc_version = 0U;
};

constexpr std::size_t kResidentGuardBytes = sizeof(ResidentStateGuard);
constexpr std::uint64_t kResidentRelocVersion = 3U;
constexpr std::uint64_t kRelocPtrMagic = 0xB0F30000ULL;
constexpr unsigned kRelocPtrShift = 32U;
constexpr std::uint64_t kRelocGuestMask = 0xFFFFFFFFULL;
constexpr std::uint64_t kGPUTagTermMask = 0x00FFFFFFFFFFFFFFULL;
constexpr unsigned kGuestAddrShift = 32U;

std::size_t ResidentStateTotalBytes(std::span<const StateRegion> regions) noexcept
{
    std::size_t total = 0U;
    for (const StateRegion& region : regions)
    {
        total += region.ResolvedSize();
    }
    return total;
}

std::filesystem::path& ResidentImagePathStorage()
{
    static std::filesystem::path s_path;
    return s_path;
}

std::uint64_t& ResidentImageIDCache() noexcept
{
    static std::uint64_t s_id = 0U;
    return s_id;
}

std::uint64_t HashBuildID(std::string_view build_id) noexcept
{
    constexpr std::string_view kBuildIdTag = "build-id:";
    std::uint64_t hash = core::Fnv1a64Update(core::kFnv1a64OffsetBasis, kBuildIdTag);
    hash = core::Fnv1a64Update(hash, build_id);
    return hash != 0U ? hash : 1U;
}

bool HashBinaryIdentity(const std::filesystem::path& path, std::uint64_t& out) noexcept
{
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec) || ec)
    {
        return false;
    }
    const std::string build_id = core::ReadBinaryBuildID(path);
    if (!build_id.empty())
    {
        out = HashBuildID(build_id);
        return true;
    }
    // Fall back to metadata plus leading header bytes to avoid mapping large debug sections.
    const std::uint64_t file_size = std::filesystem::file_size(path, ec);
    if (ec)
    {
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec)
    {
        return false;
    }
    const auto mtime_ticks = static_cast<std::uint64_t>(mtime.time_since_epoch().count());
    const core::memory::UniqueFile in = core::OpenFile(path, "rb");
    if (!in)
    {
        return false;
    }
    constexpr std::uint64_t kHeaderSampleBytes = std::uint64_t{64U} * 1024U;
    const auto sample_bytes = static_cast<std::size_t>(std::min(file_size, kHeaderSampleBytes));
    std::vector<std::uint8_t> header(sample_bytes);
    std::size_t read_count = 0U;
    if (sample_bytes > 0U)
    {
        read_count = std::fread(header.data(), 1U, sample_bytes, in.get());
    }
    constexpr std::string_view kMetaTag = "meta-hdr:";
    std::uint64_t hash = core::Fnv1a64Update(core::kFnv1a64OffsetBasis, kMetaTag);
    hash = core::Fnv1a64Update(hash, core::AsBytes(file_size));
    hash = core::Fnv1a64Update(hash, core::AsBytes(mtime_ticks));
    hash = core::Fnv1a64Update(hash, {header.data(), read_count});
    out = hash != 0U ? hash : 1U;
    return true;
}

std::uint64_t ResidentImageID() noexcept
{
    std::uint64_t& cached = ResidentImageIDCache();
    if (cached != 0U)
    {
        return cached;
    }
    std::uint64_t id = 0U;
    const core::ProcessBinaryInfo bin_info = core::ReadProcessBinaryInfo();
    if (!bin_info.build_id.empty())
    {
        id = HashBuildID(bin_info.build_id);
    }
    else if (!HashBinaryIdentity(core::MainExecutablePath(), id))
    {
        return 0U;
    }
    const std::filesystem::path& module_path = ResidentImagePathStorage();
    if (!module_path.empty())
    {
        std::uint64_t mod_hash = 0U;
        if (!HashBinaryIdentity(module_path, mod_hash))
        {
            return 0U;
        }
        id = core::Fnv1a64Update(id, core::AsBytes(mod_hash));
        if (id == 0U)
        {
            id = 1U;
        }
    }
    cached = id;
    return cached;
}

ResidentStateGuard ComputeResidentGuard(std::span<const StateRegion> regions,
                                        std::span<const StatePointerSpan> pointers) noexcept
{
    std::uint64_t layout_hash = ResidentImageID();
    if (layout_hash == 0U)
    {
        return {};
    }
    const auto ptr_width = static_cast<std::uint64_t>(sizeof(void*));
    layout_hash = core::Fnv1a64Update(layout_hash, core::AsBytes(ptr_width));
    const auto count = static_cast<std::uint64_t>(regions.size());
    layout_hash = core::Fnv1a64Update(layout_hash, core::AsBytes(count));
    for (const StateRegion& region : regions)
    {
        const auto sz = static_cast<std::uint64_t>(region.ResolvedSize());
        layout_hash = core::Fnv1a64Update(layout_hash, core::AsBytes(sz));
    }
    const auto span_count = static_cast<std::uint64_t>(pointers.size());
    layout_hash = core::Fnv1a64Update(layout_hash, core::AsBytes(span_count));
    for (const StatePointerSpan& span : pointers)
    {
        const std::array<std::uint32_t, 5> fields = {span.region_index, span.base_offset,
                                                     span.stride, span.count, span.gpu_tag};
        layout_hash =
            core::Fnv1a64Update(layout_hash, core::AsBytes(std::span<const std::uint32_t>(fields)));
    }
    return ResidentStateGuard{.build_id = layout_hash, .reloc_version = kResidentRelocVersion};
}

void ZeroBindingInRegions(std::span<const StateRegion> regions,
                          std::span<const std::size_t> region_offsets,
                          const OverlayDataBinding& binding, std::vector<std::uint8_t>& out)
{
    const std::size_t bsize = binding.ResolvedSize();
    if (binding.dest == nullptr || bsize == 0U)
    {
        return;
    }
    const auto dest_addr = reinterpret_cast<std::uintptr_t>(binding.dest);
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        const StateRegion& region = regions[i];
        const void* const rptr = region.ResolvedPtr();
        const std::size_t rsize = region.ResolvedSize();
        if (rptr == nullptr || rsize == 0U)
        {
            continue;
        }
        const auto base = reinterpret_cast<std::uintptr_t>(rptr);
        if (dest_addr >= base && dest_addr - base <= rsize && bsize <= rsize - (dest_addr - base))
        {
            const auto rel = static_cast<std::size_t>(dest_addr - base);
            core::memory::MemorySet(out.data() + region_offsets[i] + rel, 0, bsize);
            return;
        }
    }
}

void ZeroInstalledDataBindings(std::span<const StateRegion> regions,
                               std::span<const std::size_t> region_offsets,
                               const OverlayRegistry& overlays, std::vector<std::uint8_t>& out)
{
    for (const ProgramImage* image : overlays.Installed())
    {
        if (image == nullptr)
        {
            continue;
        }
        for (const OverlayDataBinding& binding : image->data_bindings)
        {
            ZeroBindingInRegions(regions, region_offsets, binding, out);
        }
    }
}

[[nodiscard]] std::uint8_t* ResolveHostByte(std::uint32_t address) noexcept
{
    return psx::ResolveGuestByte(address);
}

bool IsPassThroughResidentSlotValue(std::uintptr_t raw) noexcept
{
    if (raw == 0U || raw == std::numeric_limits<std::uintptr_t>::max())
    {
        return true;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        if (raw == kGPUTagTermMask)
        {
            return true;
        }
        return (static_cast<std::uint64_t>(raw) >> kGuestAddrShift) == 0U &&
               ResolveHostByte(static_cast<std::uint32_t>(raw)) != nullptr;
    }
    else
    {
        return false;
    }
}

bool PackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    std::uintptr_t raw = 0U;
    core::memory::MemoryCopy(&raw, slot, sizeof(raw));
    if (IsPassThroughResidentSlotValue(raw))
    {
        return true;
    }
    const std::uint32_t guest = psx::TryPackGuestAddress(reinterpret_cast<const void*>(raw));
    if (guest == 0U)
    {
        if constexpr (sizeof(std::uintptr_t) != sizeof(std::uint64_t))
        {
            if (ResolveHostByte(static_cast<std::uint32_t>(raw)) != nullptr)
            {
                return true;
            }
        }
        return false;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        const std::uint64_t tagged =
            (kRelocPtrMagic << kRelocPtrShift) | static_cast<std::uint64_t>(guest);
        core::memory::MemoryCopy(slot, &tagged, sizeof(tagged));
    }
    else
    {
        const auto narrowed = static_cast<std::uintptr_t>(guest);
        core::memory::MemoryCopy(slot, &narrowed, sizeof(narrowed));
    }
    return true;
}

void UnpackResidentPointerSlot(std::uint8_t* slot) noexcept
{
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        std::uint64_t val = 0U;
        core::memory::MemoryCopy(&val, slot, sizeof(val));
        if ((val >> kRelocPtrShift) != kRelocPtrMagic)
        {
            return;
        }
        const auto guest = static_cast<std::uint32_t>(val & kRelocGuestMask);
        std::uint8_t* const host = ResolveHostByte(guest);
        const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
        core::memory::MemoryCopy(slot, &ptr_val, sizeof(ptr_val));
    }
    else
    {
        std::uintptr_t raw = 0U;
        core::memory::MemoryCopy(&raw, slot, sizeof(raw));
        if (raw == 0U)
        {
            return;
        }
        if (std::uint8_t* const host = ResolveHostByte(static_cast<std::uint32_t>(raw));
            host != nullptr)
        {
            const auto ptr_val = reinterpret_cast<std::uintptr_t>(host);
            core::memory::MemoryCopy(slot, &ptr_val, sizeof(ptr_val));
        }
    }
}

bool ValidResidentPointerSlot(std::uintptr_t raw) noexcept
{
    if (raw == 0U || raw == std::numeric_limits<std::uintptr_t>::max())
    {
        return true;
    }
    if constexpr (sizeof(std::uintptr_t) == sizeof(std::uint64_t))
    {
        if (raw == kGPUTagTermMask)
        {
            return true;
        }
        if ((raw >> kRelocPtrShift) == kRelocPtrMagic)
        {
            const auto guest = static_cast<std::uint32_t>(raw & kRelocGuestMask);
            return guest != 0U && psx::IsValidConsoleGuestAddress(guest);
        }
        return (static_cast<std::uint64_t>(raw) >> kGuestAddrShift) == 0U &&
               psx::FitsConsoleSnapshotRegion(static_cast<std::uint32_t>(raw), 1U);
    }
    else
    {
        return psx::IsValidConsoleGuestAddress(static_cast<std::uint32_t>(raw));
    }
}

bool ValidResidentPointers(const StatePointerSpan& span,
                           std::span<const std::uint8_t> region) noexcept
{
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t offset = span.base_offset + (static_cast<std::size_t>(k) * span.stride);
        std::uintptr_t raw = 0U;
        if (offset > region.size() || region.size() - offset < sizeof(raw))
        {
            return false;
        }
        core::memory::MemoryCopy(&raw, region.data() + offset, sizeof(raw));
        if (!ValidResidentPointerSlot(raw))
        {
            return false;
        }
    }
    return true;
}

bool ValidResidentTags(const StatePointerSpan& span, std::span<const std::uint8_t> region)
{
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t offset = span.base_offset + (static_cast<std::size_t>(k) * span.stride);
        if (span.ptr_sized_tag)
        {
            std::uint32_t tag32 = 0U;
            if (offset > region.size() || region.size() - offset < sizeof(tag32))
            {
                return false;
            }
            core::memory::MemoryCopy(&tag32, region.data() + offset, sizeof(tag32));
            if (tag32 != 0U && tag32 != 0x00FFFFFFU && ResolveHostByte(tag32) == nullptr)
            {
                return false;
            }
            continue;
        }
        std::uint64_t tag = 0U;
        if (offset > region.size() || region.size() - offset < sizeof(tag))
        {
            return false;
        }
        core::memory::MemoryCopy(&tag, region.data() + offset, sizeof(tag));
        // The high byte holds the packet length. The link must already be portable.
        const auto address = tag & kGPUTagTermMask;
        if (address != 0U && address != kGPUTagTermMask &&
            ((address >> kGuestAddrShift) != 0U ||
             ResolveHostByte(static_cast<std::uint32_t>(address)) == nullptr))
        {
            return false;
        }
    }
    return true;
}

bool PackResidentPointerSpan(std::span<const StateRegion> regions,
                             std::span<const std::size_t> offsets, const StatePointerSpan& span,
                             std::vector<std::uint8_t>& out) noexcept
{
    if (span.region_index >= regions.size())
    {
        return false;
    }
    const std::size_t region_size = regions[span.region_index].ResolvedSize();
    const std::size_t region_off = offsets[span.region_index];
    if (span.gpu_tag)
    {
        return ValidResidentTags(span, std::span(out).subspan(region_off, region_size));
    }
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                (static_cast<std::size_t>(k) * span.stride);
        if (rel + sizeof(std::uintptr_t) <= region_size)
        {
            if (!PackResidentPointerSlot(out.data() + region_off + rel))
            {
                return false;
            }
        }
    }
    return true;
}

bool CaptureResidentStateInto(std::span<const StateRegion> regions,
                              std::span<const StatePointerSpan> pointers,
                              const OverlayRegistry& overlays, std::vector<std::uint8_t>& out,
                              std::vector<std::size_t>& offsets)
{
    const ResidentStateGuard guard = ComputeResidentGuard(regions, pointers);
    if (guard.build_id == 0U)
    {
        core::Log::Warn("state", "cannot identify executable for snapshot");
        return false;
    }
    out.resize(kResidentGuardBytes + ResidentStateTotalBytes(regions));
    core::memory::MemoryCopy(out.data(), &guard, kResidentGuardBytes);
    offsets.resize(regions.size());
    std::size_t offset = kResidentGuardBytes;
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        offsets[i] = offset;
        const void* const rptr = regions[i].ResolvedPtr();
        const std::size_t rsize = regions[i].ResolvedSize();
        if (rptr != nullptr && rsize > 0U)
        {
            core::memory::MemoryCopy(out.data() + offset, rptr, rsize);
        }
        offset += rsize;
    }
    ZeroInstalledDataBindings(regions, offsets, overlays, out);
    for (const StatePointerSpan& span : pointers)
    {
        if (!PackResidentPointerSpan(regions, offsets, span, out))
        {
            core::Log::Warn("state",
                            "rejecting snapshot: failed to pack resident pointer span "
                            "(region={}, offset={}, gpu_tag={})",
                            span.region_index, span.base_offset, span.gpu_tag);
            return false;
        }
    }
    return true;
}

bool ValidateResidentStateFrom(std::span<const StateRegion> regions,
                               std::span<const StatePointerSpan> pointers,
                               std::span<const std::uint8_t> in) noexcept
{
    if (in.size() != kResidentGuardBytes + ResidentStateTotalBytes(regions))
    {
        return false;
    }
    ResidentStateGuard stored{};
    core::memory::MemoryCopy(&stored, in.data(), kResidentGuardBytes);
    const ResidentStateGuard expected = ComputeResidentGuard(regions, pointers);
    if (expected.build_id == 0U || stored.build_id != expected.build_id ||
        stored.reloc_version != expected.reloc_version)
    {
        core::Log::Warn("state",
                        "rejecting snapshot: resident build or relocation layout mismatch");
        return false;
    }
    return std::ranges::all_of(
        pointers,
        [&](const StatePointerSpan& span)
        {
            if (span.region_index >= regions.size())
            {
                return false;
            }
            const auto offset =
                kResidentGuardBytes + ResidentStateTotalBytes(regions.first(span.region_index));
            const auto region = in.subspan(offset, regions[span.region_index].ResolvedSize());
            return span.gpu_tag ? ValidResidentTags(span, region)
                                : ValidResidentPointers(span, region);
        });
}

void UnpackResidentPointerSpan(std::span<const StateRegion> regions,
                               const StatePointerSpan& span) noexcept
{
    if (span.gpu_tag || span.region_index >= regions.size())
    {
        return;
    }
    const StateRegion& region = regions[span.region_index];
    void* const rptr = region.ResolvedPtr();
    const std::size_t rsize = region.ResolvedSize();
    if (rptr == nullptr)
    {
        return;
    }
    auto* const base = static_cast<std::uint8_t*>(rptr);
    for (std::uint32_t k = 0; k < span.count; ++k)
    {
        const std::size_t rel = static_cast<std::size_t>(span.base_offset) +
                                (static_cast<std::size_t>(k) * span.stride);
        if (rel + sizeof(std::uintptr_t) <= rsize)
        {
            UnpackResidentPointerSlot(base + rel);
        }
    }
}

bool RestoreResidentStateFrom(std::span<const StateRegion> regions,
                              std::span<const StatePointerSpan> pointers,
                              std::span<const std::uint8_t> in) noexcept
{
    if (!ValidateResidentStateFrom(regions, pointers, in))
    {
        return false;
    }
    std::size_t offset = kResidentGuardBytes;
    for (const StateRegion& region : regions)
    {
        void* const rptr = region.ResolvedPtr();
        const std::size_t rsize = region.ResolvedSize();
        if (rptr != nullptr && rsize > 0U)
        {
            core::memory::MemoryCopy(rptr, in.data() + offset, rsize);
        }
        offset += rsize;
    }
    for (const StatePointerSpan& span : pointers)
    {
        UnpackResidentPointerSpan(regions, span);
    }
    return true;
}

constexpr std::uint32_t kSndChunkVersion = 2U;

psx::SnapshotError AddCapturedChunk(psx::SnapshotWriter& sink, bool captured,
                                    const psx::ChunkID& id, const std::vector<std::uint8_t>& buf,
                                    std::uint32_t version = 1U)
{
    return captured ? sink.AddChunk(id, buf, version) : psx::SnapshotError::InvalidPayload;
}

psx::SnapshotError AppendAudioCdChunksTo(psx::SnapshotWriter& sink, psx::Console& console,
                                         std::vector<std::uint8_t>& scratch)
{
    if (const auto err =
            AddCapturedChunk(sink, psx::CaptureSPUSnapshot(scratch), psx::kChunkSPU, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = AddCapturedChunk(sink, psx::CaptureSndSnapshot(scratch), psx::kChunkSnd,
                                          scratch, kSndChunkVersion);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err =
            AddCapturedChunk(sink, psx::CaptureCdSnapshot(scratch), psx::kChunkCd, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err =
            AddCapturedChunk(sink, console.xa.CaptureSnapshot(scratch), psx::kChunkXa, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    return AddCapturedChunk(sink, console.memcards.CaptureSnapshot(scratch), psx::kChunkMemCard,
                            scratch);
}

constexpr auto kSceneChunk = psx::MakeChunkID('L', 'I', 'T', 'E');

psx::SnapshotError AppendScene(psx::SnapshotWriter& sink, psx::IVideo& video,
                               std::vector<std::uint8_t>& scratch)
{
    // Field owners and the weather clock do not depend on GPU lighting or mask size.
    scratch.clear();
    psx::AppendSceneOwners(scratch);
    if (!scratch.empty())
    {
        if (const auto err = AddCapturedChunk(sink, psx::ValidateSceneOwners(scratch),
                                              psx::kChunkSceneOwners, scratch);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    video.CaptureScene(scratch);
    return scratch.empty() ? psx::SnapshotError::Ok : sink.AddChunk(kSceneChunk, scratch);
}

psx::SnapshotError AppendHardwareChunksTo(psx::SnapshotWriter& sink, psx::Console& console,
                                          psx::IVideo& video, std::vector<std::uint8_t>& scratch,
                                          std::vector<std::uint8_t>& gpu_tmp)
{
    if (!video.CaptureSnapshot(scratch, gpu_tmp))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    if (const auto err = sink.AddChunk(psx::kChunkVRAM, scratch); err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = sink.AddChunk(psx::kChunkGPU, gpu_tmp); err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (!psx::CaptureGPUGlobalsSnapshot(scratch))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    if (const auto err = sink.AddChunk(psx::kChunkGPUExt, scratch); err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = AppendAudioCdChunksTo(sink, console, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (!psx::CaptureVSyncSnapshot(scratch))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    return sink.AddChunk(psx::kChunkKernel, scratch);
}

bool ValidateHardwareChunks(const psx::SnapshotReader& reader, const psx::IVideo& video) noexcept
{
    const auto vram = reader.FindChunk(psx::kChunkVRAM);
    const auto gpu = reader.FindChunk(psx::kChunkGPU);
    if (!vram || !gpu || vram->version != 1U || gpu->version != 1U ||
        !video.ValidateSnapshot(vram->data, gpu->data))
    {
        return false;
    }
    const auto valid = [&reader](const psx::ChunkID& id, auto check, std::uint32_t version = 1U)
    {
        const auto chunk = reader.FindChunk(id);
        return chunk && chunk->version == version && check(chunk->data);
    };
    if (const auto owners = reader.FindChunk(psx::kChunkSceneOwners);
        owners && (owners->version != 1U || !psx::ValidateSceneOwners(owners->data)))
    {
        return false;
    }
    const auto sized = [](std::size_t size)
    { return [size](auto data) { return data.size() == size; }; };
    return valid(psx::kChunkLowRam, sized(psx::ConsoleLowGuestRam().size())) &&
           valid(psx::kChunkSPU, sized(psx::SPU::SnapshotSize())) &&
           valid(psx::kChunkCd, psx::CdDrive::ValidateSnapshot) &&
           valid(psx::kChunkMemCard, psx::MemoryCards::ValidateSnapshot) &&
           valid(psx::kChunkXa, psx::XaDecoder::ValidateSnapshot) &&
           valid(psx::kChunkGPUExt, psx::ValidateGPUGlobalsSnapshot) &&
           valid(psx::kChunkSnd, psx::ValidateSndSnapshot, kSndChunkVersion) &&
           valid(psx::kChunkKernel, [&reader](auto data)
                 { return psx::ValidateVSyncSnapshot(data, reader.Header().vsync_count); });
}

template <typename RestoreFn>
bool RestoreChunk(const psx::SnapshotReader& reader, const psx::ChunkID& id, RestoreFn restore)
{
    const auto chunk = reader.FindChunk(id);
    return chunk && restore(chunk->data);
}

void RestoreSceneChunk(const psx::SnapshotReader& reader, psx::IVideo& video)
{
    const auto owners = reader.FindChunk(psx::kChunkSceneOwners);
    if (!owners)
    {
        // Old snapshots can provide owners through the video mask's legacy tail.
        psx::RestoreSceneOwners({});
    }
    if (const auto scene = reader.FindChunk(kSceneChunk); scene && scene->version == 1)
    {
        video.RestoreScene(scene->data);
    }
    if (owners)
    {
        psx::RestoreSceneOwners(owners->data);
    }
}

bool RestoreVideo(const psx::SnapshotReader& reader, psx::IVideo& video)
{
    // A backend may reject a valid snapshot while a readback is still in flight.
    const auto vram = reader.FindChunk(psx::kChunkVRAM);
    const auto gpu = reader.FindChunk(psx::kChunkGPU);
    return vram && gpu && video.RestoreSnapshot(vram->data, gpu->data);
}

bool RestoreHardwareChunks(const psx::SnapshotReader& reader, psx::Console& console,
                           bool preserve_memcards)
{
    const bool memcard_ok = preserve_memcards
                                ? [&console]()
                                {
                                    console.memcards.CloseOpenHandles();
                                    return console.memcards.FlushDirty();
                                }()
                                : RestoreChunk(reader, psx::kChunkMemCard,
                                               [&console](auto bytes)
                                               { return console.memcards.RestoreSnapshot(bytes); });
    return RestoreChunk(reader, psx::kChunkLowRam, psx::RestoreConsoleLowGuestRam) &&
           RestoreChunk(reader, psx::kChunkGPUExt, psx::RestoreGPUGlobalsSnapshot) &&
           RestoreChunk(reader, psx::kChunkSPU, psx::RestoreSPUSnapshot) &&
           RestoreChunk(reader, psx::kChunkSnd, psx::RestoreSndSnapshot) &&
           RestoreChunk(reader, psx::kChunkCd, psx::RestoreCdSnapshot) &&
           RestoreChunk(reader, psx::kChunkXa,
                        [&console](auto bytes) { return console.xa.RestoreSnapshot(bytes); }) &&
           memcard_ok && RestoreChunk(reader, psx::kChunkKernel, psx::RestoreVSyncSnapshot);
}

struct RestorePlan
{
    std::uint32_t frame = 0;
    std::vector<OverlayRegistry::InstalledImageRecord> records;
    std::optional<psx::SnapshotChunkView> resident;
    std::optional<psx::SnapshotChunkView> arenas;
    std::optional<psx::ResumeSites> sites;
    std::optional<PluginEvents> events;
};

bool ReadResumeSites(const psx::SnapshotReader& reader, const Game& game, RestorePlan& plan)
{
    if (!game.has_resume_sites)
    {
        return !reader.FindChunk(psx::kChunkCoros);
    }
    std::uint32_t version = 0;
    auto& sites = plan.sites.emplace();
    return reader.ReadPod(psx::kChunkCoros, sites, &version) && version == 1U &&
           psx::ValidResumeSites(sites);
}

bool ReadPluginEvents(const psx::SnapshotReader& reader, RestorePlan& plan)
{
    if (!reader.FindChunk(psx::kChunkPluginEvents))
    {
        return true;
    }
    auto& events = plan.events.emplace();
    std::uint32_t version = 0;
    return reader.ReadPod(psx::kChunkPluginEvents, events, &version) && version == 1U &&
           events.area_pending <= 1U && events.started <= 1U && events.battle_entering <= 1U &&
           events.commands_pending <= 1U;
}

bool PrepareRestore(const psx::SnapshotReader& reader, const Game& game,
                    const OverlayRegistry& overlays, const psx::IVideo& video, RestorePlan& plan)
{
    const auto meta = reader.FindChunk(psx::kChunkMeta);
    const auto images = reader.FindChunk(psx::kChunkImages);
    plan.arenas = reader.FindChunk(psx::kChunkRam);
    if (!ReadResumeSites(reader, game, plan) || !ReadPluginEvents(reader, plan))
    {
        return false;
    }
    if (!meta || !images || !plan.arenas)
    {
        return false;
    }
    if (meta->version != 1U || images->version != 1U || plan.arenas->version != 1U)
    {
        return false;
    }
    if (plan.arenas->data.size() != psx::MemoryArenas::SnapshotSize() ||
        !ValidateSnapshotMeta(meta->data, static_cast<std::uint32_t>(overlays.All().size()),
                              plan.frame) ||
        !overlays.ValidateImagesChunk(images->data, plan.records) ||
        !ValidateHardwareChunks(reader, video))
    {
        return false;
    }
    if (game.resident_state.empty())
    {
        return true;
    }
    plan.resident = reader.FindChunk(psx::kChunkResident);
    return plan.resident && plan.resident->version == 1U &&
           ValidateResidentStateFrom(game.resident_state, game.resident_pointers,
                                     plan.resident->data);
}

bool HasModsRule(std::span<const std::uint8_t> data) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    return text.find("mods=") != std::string_view::npos;
}

bool RulesIncompatible(const std::optional<psx::SnapshotChunkView>& rules,
                       std::span<const std::uint8_t> expected_rules)
{
    if (rules)
    {
        const bool check = !expected_rules.empty() || HasModsRule(rules->data);
        if (check && (rules->version != 1U || !std::ranges::equal(rules->data, expected_rules)))
        {
            core::Log::Error("state", "snapshot needs [{}], current session has [{}]",
                             std::string_view(reinterpret_cast<const char*>(rules->data.data()),
                                              rules->data.size()),
                             std::string_view(reinterpret_cast<const char*>(expected_rules.data()),
                                              expected_rules.size()));
            return true;
        }
        return false;
    }
    if (HasModsRule(expected_rules))
    {
        core::Log::Error("state", "snapshot has no mod set, current session has [{}]",
                         std::string_view(reinterpret_cast<const char*>(expected_rules.data()),
                                          expected_rules.size()));
        return true;
    }
    return false;
}

psx::SnapshotError OpenRestore(std::span<const std::uint8_t> bytes, const Game& game,
                               const OverlayRegistry& overlays, const psx::IVideo& video,
                               psx::SnapshotReader& reader, RestorePlan& plan,
                               std::span<const std::uint8_t> expected_rules)
{
    const auto err = psx::SnapshotReader::Open(bytes, reader);
    if (err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (RulesIncompatible(reader.FindChunk(psx::kChunkRules), expected_rules))
    {
        return psx::SnapshotError::RulesMismatch;
    }

    return PrepareRestore(reader, game, overlays, video, plan) ? psx::SnapshotError::Ok
                                                               : psx::SnapshotError::InvalidPayload;
}

void ResetMachineSubsystems(psx::Console& console, psx::IVideo& video, const Game& game)
{
    console.arenas.Reset();
    console.events.Reset();
    console.xa.Reset();
    psx::ResetConsoleGuestRam();
    video.Pages().Invalidate();
    video.HardReset();
    psx::ResetGPUGlobals();
    psx::ClearConsoleGPUTagHostFallback();
    psx::ResetStubs();
    psx::SetPalVideoMode(game.is_pal);
    psx::InitSPU();
    psx::ResetAudioClock();
}

void SetPads(const Pads& pads)
{
    constexpr char kDigitalPad = 0x41;
    constexpr int kButtonShift = 8;
    constexpr unsigned kByteMask = 0xFFU;
    std::array<char, psx::kPadBufferSize> port1{};
    port1[1] = kDigitalPad;
    const unsigned mask = pads.port1;
    port1[2] = static_cast<char>((~mask) & kByteMask);
    port1[kPort1HighButtonsByte] = static_cast<char>((~(mask >> kButtonShift)) & kByteMask);
    psx::SetPadBuffer(0, port1);
    std::array<char, psx::kPadBufferSize> disconnected{};
    disconnected.fill(static_cast<char>(kByteMask));
    psx::SetPadBuffer(1, disconnected);
}

} // namespace

struct Machine::Impl
{
    Impl(const Game& g, psx::IVideo& v)
        : prev_console(psx::SetActiveConsole(&console)), game(g), video(v),
          prev_video(psx::SetActiveVideo(&video)), overlays{g.overlays}
    {
    }

    PluginEvents* plugin_events = nullptr;
    std::vector<std::uint8_t> snapshot_rules;
    mutable psx::SnapshotWriter snapshot_writer;
    mutable std::vector<std::uint8_t> gpu_chunk;
    mutable std::vector<std::uint8_t> snapshot_chunk;
    mutable std::vector<std::size_t> region_offsets;
    mutable psx::Console console;
    psx::Console* prev_console = nullptr;
    const Game& game;
    psx::IVideo& video;
    psx::IVideo* prev_video = nullptr;
    OverlayRegistry overlays;
    std::vector<std::int16_t> audio;
    psx::SPUAudioReadyFn async_audio_fn = nullptr;
    void* async_audio_user = nullptr;
    double async_audio_factor = 1.0;
    std::uint64_t vsync = 0;
    std::int64_t frame = 0;
    bool running = true;
    bool skip_logo = false;
    RngMode rng_mode = RngMode::Original;
};

Machine::Machine(const Game& game, psx::IVideo& video) : m_impl(std::make_unique<Impl>(game, video))
{
    s_active_machine = this;
}

bool Machine::FlushMemoryCards()
{
    return m_impl->console.memcards.FlushDirty();
}

void Machine::ReloadMemoryCard(int port)
{
    m_impl->console.memcards.ReloadCard(port);
}

Machine::~Machine()
{
    psx::DrainSPUWorker();
    psx::ShutdownKernel();
    psx::SetProgramRunner(nullptr);
    m_impl->console.Shutdown();
    // The disc outlives the machine; drop the console's pointer so AttachedDisc()
    // never outlives its owner.
    psx::DetachDisc();
    if (s_active_machine == this)
    {
        s_active_machine = nullptr;
    }
    psx::SetActiveVideo(m_impl->prev_video);
    psx::SetActiveConsole(m_impl->prev_console);
}

void Machine::SetAsyncAudioReady(psx::SPUAudioReadyFn fn, void* user, double factor) noexcept
{
    m_impl->async_audio_fn = fn;
    m_impl->async_audio_user = user;
    m_impl->async_audio_factor = factor;
}

bool Machine::IsRunning() const noexcept
{
    return m_impl->running;
}

void Machine::BindPluginEvents(PluginEvents* events) noexcept
{
    m_impl->plugin_events = events;
}

void Machine::SetSnapshotRules(std::string_view rules)
{
    m_impl->snapshot_rules.assign(rules.begin(), rules.end());
}

void Machine::SetRngMode(RngMode mode) noexcept
{
    m_impl->rng_mode = mode;
    m_impl->console.events.SetRngBackend(mode == RngMode::Original ? psx::RngBackend::Original
                                                                   : psx::RngBackend::Modern);
}

void Machine::SeedRng(std::uint32_t seed) noexcept
{
    m_impl->console.events.SetRandSeed(seed);
}

RngMode Machine::GetRngMode() const noexcept
{
    if (m_impl->console.events.GetRngBackend() == psx::RngBackend::Original)
    {
        return RngMode::Original;
    }
    return m_impl->rng_mode == RngMode::Original ? RngMode::Modern : m_impl->rng_mode;
}

const OverlayRegistry& Machine::Images() const
{
    return m_impl->overlays;
}

void Machine::SetOnImagesChanged(OverlayRegistry::OnChangeFn fn, void* user)
{
    m_impl->overlays.SetOnChange(fn, user);
}

void Machine::SetSkipLogo(bool skip) noexcept
{
    m_impl->skip_logo = skip;
}

bool Machine::SkipLogo() const noexcept
{
    return m_impl->skip_logo;
}

std::int64_t Machine::FrameCount() const
{
    return m_impl->frame;
}

std::uint64_t Machine::VSync() const
{
    return m_impl->vsync;
}

void Machine::RunGameTrampoline()
{
    if (s_active_machine != nullptr)
    {
        psx::SeedConsoleKernelRam();
        s_active_machine->m_impl->game.main();
    }
}

std::unique_ptr<Machine> Machine::Create(psx::IDiscSource& disc, const Game& game,
                                         psx::IVideo& video)
{
    if (s_active_machine != nullptr)
    {
        core::Log::Error("game", "cannot create a second live Machine in the same process");
        return nullptr;
    }
    if (game.main == nullptr)
    {
        core::Log::Error("game", "game descriptor has no entry point");
        return nullptr;
    }
    std::unique_ptr<Machine> machine{new Machine(game, video)};
    ResetMachineSubsystems(machine->m_impl->console, machine->m_impl->video, game);
    psx::SetConsoleStaticImageAnchor(
        game.resident_state.empty() ? nullptr : game.resident_state.front().ResolvedPtr());
    if (game.on_boot != nullptr && !game.on_boot(disc, machine->m_impl->overlays))
    {
        return nullptr;
    }
    psx::SetProgramRunner(&RunProgram);
    if (!psx::AttachDisc(disc))
    {
        return nullptr;
    }
    if (game.boot_exe != nullptr && game.boot_exe[0] != '\0')
    {
        if (const auto exe = disc.TimingExtent(game.boot_exe))
        {
            const std::uint32_t exe_sectors =
                (exe->size + static_cast<std::uint32_t>(psx::kSectorSize) - 1U) /
                static_cast<std::uint32_t>(psx::kSectorSize);
            machine->m_impl->console.cd.SetHeadLba(exe->lba + exe_sectors);
        }
    }
    if (!psx::StartGame(RunGameTrampoline))
    {
        core::Log::Error("game",
                         "cannot create the game's stack; free some memory and start again");
        return nullptr;
    }
    psx::ResetVSyncState();
    return machine;
}

std::span<const std::int16_t> Machine::Audio() const noexcept
{
    psx::DrainSPUWorker();
    return m_impl->audio;
}

VBlankStep Machine::RunVBlank(const Pads& pads)
{
    psx::DrainSPUWorker();
    if (!m_impl->running)
    {
        m_impl->audio.clear();
        return {
            .vsync = m_impl->vsync, .frame = m_impl->frame, .presented = false, .running = false};
    }
    SetPads(pads);
    psx::RefreshPadBuffers();

    bool presented = false;
    if (psx::PendingVBlanks() == 0)
    {
        m_impl->running = psx::ResumeGame();
        if (!m_impl->running)
        {
            m_impl->audio.clear();
            return {.vsync = m_impl->vsync,
                    .frame = m_impl->frame,
                    .presented = false,
                    .running = false};
        }
        presented = true;
        ++m_impl->frame;
    }

    psx::DeliverCdSectors();
    psx::RunKernelVBlank();
    if (m_impl->async_audio_fn != nullptr && m_impl->async_audio_factor <= 1.0)
    {
        psx::PumpAudioVBlankAsync(m_impl->audio, m_impl->async_audio_fn, m_impl->async_audio_user,
                                  m_impl->async_audio_factor);
    }
    else
    {
        psx::PumpAudioVBlank(m_impl->audio);
        if (m_impl->async_audio_fn != nullptr)
        {
            m_impl->async_audio_fn(m_impl->audio, m_impl->async_audio_factor,
                                   m_impl->async_audio_user);
        }
    }
    psx::ConsumeOneVBlank();
    m_impl->vsync = psx::VSyncCount();
    return {.vsync = m_impl->vsync,
            .frame = m_impl->frame,
            .presented = presented,
            .running = m_impl->running};
}

Machine::FrameInfo Machine::Frame() const
{
    FrameInfo info = m_impl->video.GetFrameInfo();
    info.vsync = m_impl->vsync;
    return info;
}

bool Machine::CanSnapshot() const
{
    return m_impl->running && !m_impl->console.arenas.HasBorrows() && !psx::HasPendingGPUStores() &&
           m_impl->overlays.CanSnapshot() && psx::ActiveThreadIndex() == 0 &&
           psx::LastYieldMode() == kMainLoopYieldMode &&
           (!m_impl->game.has_resume_sites || psx::CurrentResumeSites().has_value());
}

psx::SnapshotError FinishArenaSnapshot(core::memory::Arena& arena, core::memory::ArenaMark mark,
                                       std::span<std::uint8_t> storage, psx::SnapshotWriter& sink,
                                       std::vector<std::uint8_t>& scratch,
                                       std::span<const std::uint8_t>& out_view, bool skip_crc)
{
    if (!storage.empty())
    {
        out_view = sink.FinishInPlace(skip_crc);
        const auto* const end_ptr = out_view.data() + out_view.size();
        const auto used = static_cast<std::size_t>(end_ptr - storage.data());
        (void)arena.Rewind(mark, used);
        return psx::SnapshotError::Ok;
    }
    sink.FinishInto(scratch, skip_crc);
    const std::span<std::uint8_t> copied = arena.CopySpan<std::uint8_t>(scratch);
    if (copied.empty())
    {
        return psx::SnapshotError::OversizedChunk;
    }
    out_view = copied;
    return psx::SnapshotError::Ok;
}

psx::SnapshotError AddMemoryChunks(psx::SnapshotWriter& sink, const OverlayRegistry& overlays,
                                   psx::Console& console, const Game& game,
                                   std::vector<std::uint8_t>& scratch,
                                   std::vector<std::size_t>& offsets)
{
    if (!console.arenas.CaptureSnapshot(scratch))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    psx::SnapshotError err = sink.AddChunk(psx::kChunkRam, scratch);
    if (err == psx::SnapshotError::Ok)
    {
        err = sink.AddChunk(psx::kChunkLowRam, psx::ConsoleLowGuestRam());
    }
    if (err == psx::SnapshotError::Ok && !game.resident_state.empty())
    {
        if (!CaptureResidentStateInto(game.resident_state, game.resident_pointers, overlays,
                                      scratch, offsets))
        {
            return psx::SnapshotError::InvalidPayload;
        }
        err = sink.AddChunk(psx::kChunkResident, scratch);
    }
    return err;
}

static psx::SnapshotError AddSessionChunks(psx::SnapshotWriter& sink, const PluginEvents* events,
                                           std::span<const std::uint8_t> rules)
{
    if (events)
    {
        if (const auto err = sink.AddPod(psx::kChunkPluginEvents, *events);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
    }
    return rules.empty() ? psx::SnapshotError::Ok : sink.AddChunk(psx::kChunkRules, rules);
}

psx::SnapshotError Machine::AddSnapshotChunks() const
{
    auto& sink = m_impl->snapshot_writer;
    auto& scratch = m_impl->snapshot_chunk;
    const auto meta = psx::EncodeSnapshotMeta(
        {.image_count = static_cast<std::uint32_t>(m_impl->overlays.All().size()),
         .frame = static_cast<std::uint32_t>(m_impl->frame)});
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkMeta, meta);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    m_impl->overlays.SerializeImagesChunk(scratch);
    if (const psx::SnapshotError err = sink.AddChunk(psx::kChunkImages, scratch);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = AddSessionChunks(sink, m_impl->plugin_events, m_impl->snapshot_rules);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    auto err = AddMemoryChunks(sink, m_impl->overlays, m_impl->console, m_impl->game, scratch,
                               m_impl->region_offsets);
    if (m_impl->game.has_resume_sites && err == psx::SnapshotError::Ok)
    {
        const auto sites = psx::CurrentResumeSites();
        err = sites ? sink.AddChunk(psx::kChunkCoros, *sites) : psx::SnapshotError::NotAtBoundary;
    }
    if (err == psx::SnapshotError::Ok)
    {
        err = AppendHardwareChunksTo(sink, m_impl->console, m_impl->video, scratch,
                                     m_impl->gpu_chunk);
    }
    return err == psx::SnapshotError::Ok ? AppendScene(sink, m_impl->video, scratch) : err;
}

psx::SnapshotError Machine::SnapshotToArena(core::memory::Arena& arena,
                                            std::span<const std::uint8_t>& out_view,
                                            bool skip_crc) const
{
    psx::DrainSPUWorker();
    out_view = {};
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    if (psx::ConsoleHasGPUTagHostFallback())
    {
        core::Log::Warn("state",
                        "rejecting snapshot: ordering-table tag fell back to a raw host pointer");
        return psx::SnapshotError::InvalidPayload;
    }
    const core::memory::ArenaMark mark = arena.Mark();
    const std::span<std::uint8_t> storage =
        arena.AllocSpanNoZero<std::uint8_t>(std::min(kMaxSnapshotWriteBytes, arena.Remaining()));
    auto& sink = m_impl->snapshot_writer;
    sink.AttachBuffer(storage);
    sink.Reset(m_impl->vsync);
    auto err = AddSnapshotChunks();
    if (err == psx::SnapshotError::Ok)
    {
        err = FinishArenaSnapshot(arena, mark, storage, sink, m_impl->snapshot_chunk, out_view,
                                  skip_crc);
    }
    sink.AttachBuffer({});
    if (err != psx::SnapshotError::Ok)
    {
        (void)arena.Rewind(mark);
    }
    return err;
}

psx::SnapshotError Machine::Snapshot(std::vector<std::uint8_t>& out_bytes) const
{
    const core::memory::ScopedScratch scratch;
    std::span<const std::uint8_t> view;
    if (const psx::SnapshotError err = SnapshotToArena(scratch.Get(), view);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    out_bytes.assign(view.begin(), view.end());
    return psx::SnapshotError::Ok;
}

std::optional<StartSnapshot> Machine::PrepareStartSnapshot(std::vector<std::uint8_t> bytes) const
{
    psx::SnapshotReader reader;
    RestorePlan plan;
    if (OpenRestore(bytes, m_impl->game, m_impl->overlays, m_impl->video, reader, plan,
                    m_impl->snapshot_rules) != psx::SnapshotError::Ok)
    {
        return std::nullopt;
    }
    return StartSnapshot{std::move(bytes), plan.sites, reader.Header().vsync_count};
}

std::optional<psx::ResumeSites> Machine::CurrentResumeSites() const noexcept
{
    return m_impl->game.has_resume_sites ? psx::CurrentResumeSites() : std::nullopt;
}

bool Machine::CanResume(const psx::ResumeSites& sites) const noexcept
{
    return CanSnapshot() && psx::CanResume(sites, m_impl->game.resume_game_loop);
}

bool Machine::CanResume(const StartSnapshot& pending) const
{
    return CanSnapshot() &&
           (!pending.sites || psx::CanResume(*pending.sites, m_impl->game.resume_game_loop));
}

psx::SnapshotError Machine::StopAfterFailedRestore()
{
    m_impl->running = false;
    m_impl->audio.clear();
    core::Log::Error("state", "snapshot restore failed after mutation; restart required");
    return psx::SnapshotError::InvalidPayload;
}

void Machine::NotifyRestored(const std::optional<PluginEvents>& events)
{
    m_impl->overlays.NotifyChanged();
    // Image notification can queue an area entry. The saved events take precedence.
    if (m_impl->plugin_events && events)
    {
        *m_impl->plugin_events = *events;
    }
}

namespace
{

constexpr RngMode ResolveRestoredRngMode(psx::RngBackend backend, RngMode current) noexcept
{
    if (backend == psx::RngBackend::Original)
    {
        return RngMode::Original;
    }
    return current == RngMode::Original ? RngMode::Modern : current;
}

} // namespace

psx::SnapshotError Machine::Restore(std::span<const std::uint8_t> bytes, bool preserve_memcards)
{
    psx::DrainSPUWorker();
    if (!CanSnapshot())
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    psx::SnapshotReader reader;
    RestorePlan plan;
    if (const auto err = OpenRestore(bytes, m_impl->game, m_impl->overlays, m_impl->video, reader,
                                     plan, m_impl->snapshot_rules);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    // Recheck the live callers immediately before committing.
    if (plan.sites && !psx::CanResume(*plan.sites, m_impl->game.resume_game_loop))
    {
        return psx::SnapshotError::NotAtBoundary;
    }
    if (!RestoreVideo(reader, m_impl->video))
    {
        return psx::SnapshotError::InvalidPayload;
    }
    if (plan.resident &&
        !RestoreResidentStateFrom(m_impl->game.resident_state, m_impl->game.resident_pointers,
                                  plan.resident->data))
    {
        return StopAfterFailedRestore();
    }
    m_impl->overlays.ForgetAll();
    if (!plan.arenas || !m_impl->console.arenas.RestoreSnapshot(plan.arenas->data))
    {
        return StopAfterFailedRestore();
    }
    m_impl->overlays.RestoreInstalledImages(plan.records);
    if (!RestoreHardwareChunks(reader, m_impl->console, preserve_memcards))
    {
        return StopAfterFailedRestore();
    }
    m_impl->rng_mode =
        ResolveRestoredRngMode(m_impl->console.events.GetRngBackend(), m_impl->rng_mode);
    psx::ClearConsoleGPUTagHostFallback();
    if (plan.sites && !psx::RestoreWorkers(*plan.sites, m_impl->game.resume_game_loop))
    {
        return StopAfterFailedRestore();
    }
    m_impl->vsync = reader.Header().vsync_count;
    m_impl->frame = static_cast<std::int64_t>(plan.frame);
    m_impl->video.Pages().Invalidate();
    RestoreSceneChunk(reader, m_impl->video);
    NotifyRestored(plan.events);
    return psx::SnapshotError::Ok;
}

bool Machine::PlayLogoMovieImpl()
{
    if (m_impl->skip_logo)
    {
        return true;
    }
    auto* disc = psx::AttachedDisc();
    if (m_impl->game.logo_movie_path == nullptr || m_impl->game.logo_movie_path[0] == '\0' ||
        disc == nullptr)
    {
        return false;
    }
    // A folder can omit the startup movie. An unrecognized image cannot.
    if (!disc->Find(m_impl->game.logo_movie_path) &&
        disc->TimingExtent(m_impl->game.logo_movie_path))
    {
        return true;
    }
    const ScopedExecGuard exec_guard(m_impl->overlays, OverlayRegistry::kNoExecImage);
    const psx::LogoMovieSpec spec{
        .exe_path = m_impl->game.logo_exe_path,
        .path = m_impl->game.logo_movie_path,
        .sectors = m_impl->game.logo_movie_sectors,
        .is_pal = m_impl->game.is_pal,
    };
    return psx::PlayLogoMovie(*disc, spec);
}

bool Machine::PlayLogoMovie()
{
    return s_active_machine != nullptr && s_active_machine->PlayLogoMovieImpl();
}

void Machine::OnFrameBoundary()
{
    if (s_active_machine != nullptr && s_active_machine->m_impl->game.on_frame_boundary != nullptr)
    {
        s_active_machine->m_impl->game.on_frame_boundary();
    }
}

void Machine::SetResidentImagePath(const std::filesystem::path& path)
{
    ResidentImagePathStorage() = path;
    ResidentImageIDCache() = 0U;
}

std::uint64_t Machine::ResidentImageID() noexcept
{
    return ::runtime::ResidentImageID();
}

const core::memory::IMemoryView& LiveMemoryView() noexcept
{
    struct PsxLiveMemoryView final : public core::memory::IMemoryView
    {
        [[nodiscard]] std::size_t Read(std::uint32_t address,
                                       std::span<std::uint8_t> out) const noexcept override
        {
            std::size_t offset = 0U;
            while (offset < out.size())
            {
                const std::uint32_t cur = address + static_cast<std::uint32_t>(offset);
                const std::uint8_t* ptr = ResolveHostByte(cur);
                if (ptr == nullptr)
                {
                    return 0U;
                }
                std::size_t chunk = 1U;
                const std::size_t remaining = out.size() - offset;
                if (cur >= psx::kArenaRangeBase && cur < psx::kArenaRangeEnd)
                {
                    chunk =
                        std::min(remaining, static_cast<std::size_t>(psx::kArenaRangeEnd - cur));
                }
                else
                {
                    constexpr std::uint32_t kGuestRamBase = 0x80000000U;
                    const std::size_t low_size = psx::ConsoleLowGuestRam().size();
                    if (cur >= kGuestRamBase && cur - kGuestRamBase < low_size)
                    {
                        chunk = std::min(remaining,
                                         low_size - static_cast<std::size_t>(cur - kGuestRamBase));
                    }
                }
                std::memcpy(out.data() + offset, ptr, chunk);
                offset += chunk;
            }
            return out.size();
        }
    };

    static const PsxLiveMemoryView s_view;
    return s_view;
}

} // namespace runtime
