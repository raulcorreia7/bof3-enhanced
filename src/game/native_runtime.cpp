#include "game/native_runtime.h"

#include "base/log.h"
#include "native_slots.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Area_RunSetupStream(std::uint8_t* script);
    int Bof3SetupPartEndsStream(const std::uint8_t* bytes, std::size_t size, std::size_t* offset);
    void Bof3RunContiguousSetup(std::uint8_t* script);
    int Bof3NativeIsGpuTag(const void* base, unsigned long offset);
    std::uint32_t* Bof3NativeEmiStepPtr(void);
    void* Bof3NativeSeqStateA(void);
    void* Bof3NativeSeqStateB(void);
    unsigned long Bof3NativeSeqStride(void);
    unsigned long Bof3NativeSeqCount(void);
}

// NOLINTEND(readability-identifier-naming)

namespace game
{
namespace
{

struct RegionIndexEntry
{
    std::uintptr_t begin = 0U;
    std::uintptr_t end = 0U;
    std::uint32_t region_index = 0U;
};

struct NativeTables
{
    std::vector<machine::ProgramImage> images;
    std::vector<machine::StateRegion> regions;
    std::vector<machine::StatePointerSpan> pointers;
};

void AppendImageRegions(const NativeImage& img, std::vector<machine::StateRegion>& regions,
                        std::vector<RegionIndexEntry>& index)
{
    for (int c = 0; c < img.state_chunk_count; ++c)
    {
        const NativeStateChunk& chunk = img.state_chunks[c];
        for (int r = 0; r < chunk.count; ++r)
        {
            const NativeStateRegion& reg = chunk.regions[r];
            if (reg.ptr == nullptr || reg.size == 0UL)
            {
                continue;
            }
            const auto reg_idx = static_cast<std::uint32_t>(regions.size());
            const auto size = static_cast<std::size_t>(reg.size);
            regions.push_back(machine::StateRegion{.ptr = reg.ptr, .size = size});
            const auto begin = reinterpret_cast<std::uintptr_t>(reg.ptr);
            index.push_back({.begin = begin, .end = begin + size, .region_index = reg_idx});
        }
    }
}

void AppendPointerSpan(const NativePointerSpan& span, std::span<const RegionIndexEntry> index,
                       std::vector<machine::StatePointerSpan>& out)
{
    if (span.base == nullptr || span.count == 0UL)
    {
        return;
    }
    const auto base_addr = reinterpret_cast<std::uintptr_t>(span.base);
    const auto it = std::ranges::upper_bound(index, base_addr, {}, &RegionIndexEntry::begin);
    if (it == index.begin())
    {
        return;
    }
    const RegionIndexEntry& entry = *(it - 1);
    if (base_addr < entry.begin || base_addr >= entry.end)
    {
        return;
    }
    const auto region_size = static_cast<std::size_t>(entry.end - entry.begin);
    const auto rel_base = static_cast<std::size_t>(base_addr - entry.begin);
    const auto field_offset = static_cast<std::size_t>(span.field_offset);
    const auto stride = static_cast<std::size_t>(span.stride);
    const auto count = static_cast<std::size_t>(span.count);
    if (field_offset > region_size - rel_base)
    {
        return;
    }
    const std::size_t base_offset = rel_base + field_offset;
    if (base_offset > region_size || sizeof(std::uintptr_t) > region_size - base_offset)
    {
        return;
    }
    if (count > 1U &&
        (stride == 0U ||
         (count - 1U) > (region_size - base_offset - sizeof(std::uintptr_t)) / stride))
    {
        return;
    }
    out.push_back(machine::StatePointerSpan{
        .region_index = entry.region_index,
        .base_offset = static_cast<std::uint32_t>(base_offset),
        .stride = static_cast<std::uint32_t>(stride),
        .count = static_cast<std::uint32_t>(count),
        .gpu_tag = Bof3NativeIsGpuTag(span.base, span.field_offset) != 0,
    });
}

void AppendSeqPointerSpans(std::span<const RegionIndexEntry> index,
                           std::vector<machine::StatePointerSpan>& out)
{
    constexpr std::size_t kSeqPointerSlots = 4U;
    const unsigned long stride = Bof3NativeSeqStride();
    const unsigned long count = Bof3NativeSeqCount();
    const std::array<void*, 2> bases = {Bof3NativeSeqStateA(), Bof3NativeSeqStateB()};
    for (void* base : bases)
    {
        for (std::size_t slot = 0U; slot < kSeqPointerSlots; ++slot)
        {
            const NativePointerSpan span{
                .base = base,
                .count = count,
                .stride = stride,
                .field_offset = static_cast<unsigned long>(slot * sizeof(std::uintptr_t)),
            };
            AppendPointerSpan(span, index, out);
        }
    }
}

void AppendImagePointers(const NativeImage& img, std::span<const RegionIndexEntry> index,
                         std::vector<machine::StatePointerSpan>& out)
{
    for (int c = 0; c < img.pointer_chunk_count; ++c)
    {
        const NativePointerChunk& chunk = img.pointer_chunks[c];
        for (int s = 0; s < chunk.count; ++s)
        {
            AppendPointerSpan(chunk.spans[s], index, out);
        }
    }
}

NativeTables BuildNativeTables()
{
    native_state_capture_init();

    NativeTables tables;
    tables.images.reserve(static_cast<std::size_t>(native_image_count));
    std::vector<RegionIndexEntry> index;
    for (int i = 0; i < native_image_count; ++i)
    {
        const NativeImage& img = native_images[i];
        tables.images.push_back(machine::ProgramImage{
            .name = img.id,
            .disc_id = img.disc_id,
            .destination = static_cast<std::uint32_t>(img.lo),
            .first_word = static_cast<std::uint32_t>(img.module_id),
            .code_begin = static_cast<std::uint32_t>(img.lo),
            .code_end = static_cast<std::uint32_t>(img.hi),
            .emi_slot = img.emi_slot,
            .emi_entry = img.emi_entry,
            .is_resident = img.is_resident != 0,
        });
        AppendImageRegions(img, tables.regions, index);
    }

    std::ranges::sort(index, {}, &RegionIndexEntry::begin);
    for (int i = 0; i < native_image_count; ++i)
    {
        AppendImagePointers(native_images[i], index, tables.pointers);
    }
    AppendSeqPointerSpans(index, tables.pointers);
    return tables;
}

const NativeTables& Tables()
{
    static const NativeTables s_tables = BuildNativeTables();
    return s_tables;
}

void OnSlotActivate(std::uint32_t index, bool reset_mutable)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    if (reset_mutable && native_images[image].is_resident == 0)
    {
        native_image_reset(image);
    }
    native_slot_load(image);
}

void OnSlotForget(std::uint32_t index)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    native_slot_unload(image);
}

void OnSlotForgetAll()
{
    native_slot_reset();
}

} // namespace

namespace
{

// Runs a stream that starts with `size` bytes at `script` and may continue into `rest`.
// Returns false without running it when no end opcode is found.
bool RunSetupParts(std::uint8_t* script, std::size_t size, std::span<const NativeStateRegion> rest)
{
    const std::uint8_t* bytes = script;
    std::size_t offset = 0;
    std::vector<std::uint8_t> joined;
    while (Bof3SetupPartEndsStream(bytes, size, &offset) == 0)
    {
        if (rest.empty())
        {
            return false;
        }
        joined.insert(joined.end(), bytes, bytes + size);
        bytes = static_cast<const std::uint8_t*>(rest.front().ptr);
        size = rest.front().size;
        rest = rest.subspan(1U);
    }
    if (!joined.empty())
    {
        joined.insert(joined.end(), bytes, bytes + size);
        script = joined.data();
    }
    Bof3RunContiguousSetup(script);
    return true;
}

} // namespace

// Some area setup streams continue into the following arrays of their state chunk.
// Keep those regions intact for snapshots and give the interpreter a contiguous copy.
extern "C" void Area_RunSetupStream(std::uint8_t* script)
{
    const auto address = reinterpret_cast<std::uintptr_t>(script);
    const auto holds_script = [address](const NativeStateRegion& region)
    { return address - reinterpret_cast<std::uintptr_t>(region.ptr) < region.size; };
    for (const NativeImage& image :
         std::span(native_images, static_cast<std::size_t>(native_image_count)))
    {
        for (const NativeStateChunk& chunk :
             std::span(image.state_chunks, static_cast<std::size_t>(image.state_chunk_count)))
        {
            const std::span records(chunk.regions, static_cast<std::size_t>(chunk.count));
            const auto part = std::ranges::find_if(records, holds_script);
            if (part == records.end())
            {
                continue;
            }
            const std::size_t size =
                part->size - (address - reinterpret_cast<std::uintptr_t>(part->ptr));
            const auto next = static_cast<std::size_t>(part - records.begin()) + 1U;
            if (!RunSetupParts(script, size, records.subspan(next)))
            {
                core::Log::Error("game", "area setup stream has no end: {}", image.id);
            }
            return;
        }
    }
    Bof3RunContiguousSetup(script);
}

std::span<const machine::ProgramImage> NativeProgramImages()
{
    return Tables().images;
}

std::span<const machine::StateRegion> NativeStateRegions()
{
    return Tables().regions;
}

std::span<const machine::StatePointerSpan> NativePointerSpans()
{
    return Tables().pointers;
}

machine::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {
        .on_activate = &OnSlotActivate,
        .on_forget = &OnSlotForget,
        .on_forget_all = &OnSlotForgetAll,
    };
}

int NativeEmiImageIndex(int slot, int entry)
{
    return native_find_image_by_emi(slot, entry);
}

std::uint32_t* NativeEmiStepPtr()
{
    return Bof3NativeEmiStepPtr();
}

void NativeResetAll()
{
    native_state_reset_all();
}

int NativeRegisterSymbolOverride(std::uint32_t guest_addr, void (*fn)()) noexcept
{
    return native_register_override(guest_addr, fn, nullptr, 0UL);
}

void NativeUnregisterSymbolOverride(std::uint32_t guest_addr) noexcept
{
    native_unregister_override(guest_addr);
}

void NativeClearSymbolOverrides() noexcept
{
    native_clear_overrides();
}

} // namespace game
