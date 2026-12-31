#include "games/bof3/native_runtime.h"

#include "engine/core/log/log.h"
#include "native_slots.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Port_RunAreaSetupRecords(std::uint8_t* script);
    int SetupPartEndsStream(const std::uint8_t* bytes, std::size_t size, std::size_t* offset);
    void Area_RunSetupRecords(std::uint8_t* script);
    int NativeIsGPUTag(const void* base, unsigned long offset);
    std::uint32_t* NativeEmiStepPointer(void);
    std::uint32_t NativeActiveBattleMagicModuleID(void);
    std::uint16_t NativeActiveBattleMagicAbilityID(void);
    void* NativeSeqStateA(void);
    void* NativeSeqStateB(void);
    unsigned long NativeSeqStride(void);
    unsigned long NativeSeqCount(void);
    extern std::uint8_t g_GfxNativePrimArena[2][256U * 1024U];
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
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
    std::vector<runtime::ProgramImage> images;
    std::vector<runtime::StateRegion> regions;
    std::vector<runtime::StatePointerSpan> pointers;
};

void AppendImageRegions(const NativeImage& img, std::vector<runtime::StateRegion>& regions,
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
            regions.push_back(runtime::StateRegion{.ptr = reg.ptr, .size = size});
            const auto begin = reinterpret_cast<std::uintptr_t>(reg.ptr);
            index.push_back({.begin = begin, .end = begin + size, .region_index = reg_idx});
        }
    }
}

void AppendPointerSpan(const NativePointerSpan& span, std::span<const RegionIndexEntry> index,
                       std::vector<runtime::StatePointerSpan>& out)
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
    const int tag_kind = NativeIsGPUTag(span.base, span.field_offset);
    out.push_back(runtime::StatePointerSpan{
        .region_index = entry.region_index,
        .base_offset = static_cast<std::uint32_t>(base_offset),
        .stride = static_cast<std::uint32_t>(stride),
        .count = static_cast<std::uint32_t>(count),
        .gpu_tag = tag_kind != 0,
        .ptr_sized_tag = (tag_kind == 2 && sizeof(std::uintptr_t) < sizeof(std::uint64_t)),
    });
}

void AppendSeqPointerSpans(std::span<const RegionIndexEntry> index,
                           std::vector<runtime::StatePointerSpan>& out)
{
    constexpr std::size_t kSeqPointerSlots = 4U;
    const unsigned long stride = NativeSeqStride();
    const unsigned long count = NativeSeqCount();
    const std::array<void*, 2> bases = {NativeSeqStateA(), NativeSeqStateB()};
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
                         std::vector<runtime::StatePointerSpan>& out)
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
        tables.images.push_back(runtime::ProgramImage{
            .name = img.id,
            .disc_id = img.disc_id,
            .destination = static_cast<std::uint32_t>(img.lo),
            .first_word = static_cast<std::uint32_t>(img.module_id),
            .code_begin = static_cast<std::uint32_t>(img.lo),
            .code_end = static_cast<std::uint32_t>(img.hi),
            .is_resident = img.is_resident != 0,
            .emi_key = {.emi_slot = img.emi_slot, .emi_entry = img.emi_entry},
        });
        AppendImageRegions(img, tables.regions, index);
    }

    const auto prim_reg_idx = static_cast<std::uint32_t>(tables.regions.size());
    constexpr std::size_t kPrimArenaBytes = sizeof(g_GfxNativePrimArena);
    tables.regions.push_back(
        runtime::StateRegion{.ptr = g_GfxNativePrimArena, .size = kPrimArenaBytes});
    const auto prim_begin = reinterpret_cast<std::uintptr_t>(g_GfxNativePrimArena);
    index.push_back(
        {.begin = prim_begin, .end = prim_begin + kPrimArenaBytes, .region_index = prim_reg_idx});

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

std::uint32_t s_active_bmagic_module_id = 0U;
std::uint16_t s_active_bmagic_ability_id = 0U;

std::uint16_t ParseBattleMagicAbilityID(const char* id) noexcept
{
    constexpr std::string_view kPrefix = "emi/bmagic/magic";
    constexpr std::uint32_t kMaxAbilityCount = 228U;
    if (id == nullptr)
    {
        return 0U;
    }
    std::string_view sv(id);
    if (!sv.starts_with(kPrefix))
    {
        return 0U;
    }
    sv.remove_prefix(kPrefix.size());
    std::uint32_t val = 0U;
    std::size_t digits = 0U;
    for (char ch : sv)
    {
        if (ch < '0' || ch > '9')
        {
            break;
        }
        constexpr std::uint32_t kDecimalBase = 10U;
        val = (val * kDecimalBase) + static_cast<std::uint32_t>(ch - '0');
        ++digits;
    }
    if (digits == 0U || val >= kMaxAbilityCount)
    {
        return 0U;
    }
    return static_cast<std::uint16_t>(val);
}

bool IsBattleMagicImage(const NativeImage& img) noexcept
{
    return img.id != nullptr && std::string_view(img.id).starts_with("emi/bmagic/");
}

void OnSlotActivate(std::uint32_t index, bool reset_mutable)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    if (reset_mutable)
    {
        native_slot_load(image);
    }
    else
    {
        // A checkpoint already restored the overlay's data and rebased its pointers.
        // The normal load hook would reset them to their boot values.
        native_slot_current[native_images[image].slot] = image;
    }
    if (IsBattleMagicImage(native_images[image]))
    {
        s_active_bmagic_module_id = static_cast<std::uint32_t>(native_images[image].module_id);
        s_active_bmagic_ability_id = ParseBattleMagicAbilityID(native_images[image].id);
    }
}

void OnSlotForget(std::uint32_t index)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    if (IsBattleMagicImage(native_images[image]) &&
        s_active_bmagic_module_id == static_cast<std::uint32_t>(native_images[image].module_id))
    {
        s_active_bmagic_module_id = 0U;
        s_active_bmagic_ability_id = 0U;
    }
    native_slot_unload(image);
}

void OnSlotForgetAll()
{
    s_active_bmagic_module_id = 0U;
    s_active_bmagic_ability_id = 0U;
    native_slot_reset();
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" std::uint32_t NativeActiveBattleMagicModuleID(void)
{
    return bof3::s_active_bmagic_module_id;
}

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" std::uint16_t NativeActiveBattleMagicAbilityID(void)
{
    return bof3::s_active_bmagic_ability_id;
}

namespace
{

// Runs a stream that starts with `size` bytes at `script` and may continue into `rest`.
// Returns false without running it when no end opcode is found.
bool RunSetupParts(std::uint8_t* script, std::size_t size, std::span<const NativeStateRegion> rest)
{
    const std::uint8_t* bytes = script;
    std::size_t offset = 0;
    std::vector<std::span<const std::uint8_t>> parts;
    while (SetupPartEndsStream(bytes, size, &offset) == 0)
    {
        if (rest.empty())
        {
            return false;
        }
        parts.emplace_back(bytes, size);
        bytes = static_cast<const std::uint8_t*>(rest.front().ptr);
        size = rest.front().size;
        rest = rest.subspan(1U);
    }
    std::size_t prior = 0;
    for (const auto& part : parts)
    {
        prior += part.size();
    }
    std::vector<std::uint8_t> joined;
    if (prior != 0)
    {
        joined.resize(prior + size);
        std::size_t at = 0;
        for (const auto& part : parts)
        {
            if (!part.empty())
            {
                std::memcpy(joined.data() + at, part.data(), part.size());
                at += part.size();
            }
        }
        if (size != 0)
        {
            std::memcpy(joined.data() + at, bytes, size);
        }
        script = joined.data();
    }
    Area_RunSetupRecords(script);
    return true;
}

} // namespace

// Some area setup streams continue into the following arrays of their state chunk.
// Keep those regions intact for snapshots and give the interpreter a contiguous copy.
extern "C" void Port_RunAreaSetupRecords(std::uint8_t* script)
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
    Area_RunSetupRecords(script);
}

std::span<const runtime::ProgramImage> NativeProgramImages()
{
    return Tables().images;
}

std::span<const runtime::StateRegion> NativeStateRegions()
{
    return Tables().regions;
}

std::span<const runtime::StatePointerSpan> NativePointerSpans()
{
    return Tables().pointers;
}

runtime::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {
        .on_activate = &OnSlotActivate,
        .on_forget = &OnSlotForget,
        .on_forget_all = &OnSlotForgetAll,
    };
}

std::uint32_t* NativeEmiStepPtr()
{
    return NativeEmiStepPointer();
}

void NativeResetAll()
{
    native_state_reset_all();
}

} // namespace bof3
