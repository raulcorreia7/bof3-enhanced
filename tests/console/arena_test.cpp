#include "compat/psx/bus/address_space.h"
#include "compat/psx/bus/arena.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/psyq/_backend.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <limits>
#include <memory>
#include <span>
#include <vector>

extern "C" void PsxBackend_SpuDmaWrite(unsigned int offset, const void* src, unsigned int size);

namespace psx::test
{
namespace
{

void TestSixteenArenas()
{
    MemoryArenas arenas;

    // Verify all 16 regions are non-overlapping, sorted, 16-byte aligned, writable, and zeroed.
    std::uint32_t expected_base = kArenaRangeBase;
    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const ArenaDesc& desc = kArenaTable[i];
        CHECK(static_cast<std::size_t>(desc.id) == i);
        CHECK(desc.ps1_base == expected_base);
        CHECK((desc.size > 0U && (desc.ps1_base % kArenaAlign) == 0U));
        CHECK((desc.size % kArenaAlign) == 0U);

        const std::span<std::uint8_t> region = arenas.Region(desc.id);
        CHECK(region.size() == desc.size);
        CHECK((reinterpret_cast<std::uintptr_t>(region.data()) % kArenaAlign) == 0U);
        CHECK(std::ranges::all_of(region, [](std::uint8_t b) { return b == 0U; }));

        CHECK(arenas.Resolve(desc.ps1_base) == region.data());
        CHECK(arenas.Resolve(desc.ps1_base + desc.size - 1U) == region.data() + desc.size - 1U);
        CHECK(arenas.GuestAddress(region.data()) == desc.ps1_base);
        CHECK(arenas.GuestAddress(region.data() + desc.size - 1U) ==
              desc.ps1_base + desc.size - 1U);

        const auto marker = static_cast<std::uint8_t>(0xA0U + i);
        region.front() = marker;
        region.back() = static_cast<std::uint8_t>(~marker);
        expected_base += desc.size;
    }
    CHECK(expected_base == kArenaRangeEnd);

    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const auto marker = static_cast<std::uint8_t>(0xA0U + i);
        const std::span<const std::uint8_t> region = arenas.Region(static_cast<ArenaID>(i));
        CHECK((region.front() == marker && region.back() == static_cast<std::uint8_t>(~marker)));
    }
}

void TestScratchpadAndSnapshot()
{
    MemoryArenas arenas;
    arenas.Region(ArenaID::Text).front() = 0xA0U;
    arenas.Region(ArenaID::SndHeap).back() = 0x50U;

    const std::span<std::uint8_t> sp = arenas.Scratchpad();
    CHECK(sp.size() == kArenaScratchpadBytes);
    CHECK((reinterpret_cast<std::uintptr_t>(sp.data()) % kArenaAlign) == 0U);
    CHECK(arenas.Resolve(kArenaScratchpadBase) == sp.data());
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes - 1U) ==
          sp.data() + kArenaScratchpadBytes - 1U);
    CHECK(arenas.GuestAddress(sp.data()) == kArenaScratchpadBase);
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes) ==
          sp.data() + kArenaScratchpadBytes);
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes + 1U) == nullptr);
    sp[0x44U] = 0x5AU;

    std::vector<std::uint8_t> snap;
    CHECK(arenas.CaptureSnapshot(snap));
    CHECK(snap.size() == MemoryArenas::SnapshotSize());

    arenas.Reset();
    CHECK(arenas.Region(ArenaID::Text).front() == 0U);
    CHECK(arenas.Region(ArenaID::SndHeap).back() == 0U);
    CHECK(arenas.Scratchpad()[0x44U] == 0U);

    CHECK(arenas.RestoreSnapshot(snap));
    CHECK(arenas.Region(ArenaID::Text).front() == 0xA0U);
    CHECK(arenas.Region(ArenaID::SndHeap).back() == 0x50U);
    CHECK(arenas.Scratchpad()[0x44U] == 0x5AU);
    CHECK(!arenas.RestoreSnapshot(std::span<const std::uint8_t>(snap.data(), 16U)));
}

void CheckExternalScratchpadShifts(MemoryArenas& def, std::uint8_t* sp_base, std::size_t delta1,
                                   std::size_t delta2)
{
    CHECK(def.Resolve(kArenaScratchpadBase + 0x10U) == sp_base + 0x10U);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x14U) == sp_base + 0x14U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x34U) == sp_base + 0x34U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x44U) == sp_base + 0x44U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x48U) == sp_base + 0x48U + delta2);
    CHECK(def.GuestAddress(sp_base + 0x10U) == kArenaScratchpadBase + 0x10U);
    CHECK(def.GuestAddress(sp_base + 0x14U + delta1) == kArenaScratchpadBase + 0x14U);
    CHECK(def.GuestAddress(sp_base + 0x44U + delta1) == kArenaScratchpadBase + 0x44U);
    CHECK(def.GuestAddress(sp_base + 0x48U + delta2) == kArenaScratchpadBase + 0x48U);
    CHECK(def.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes) ==
          sp_base + kArenaScratchpadBytes);
    CHECK(def.ExternalScratchpad().data() == sp_base);
    CHECK(def.ExternalScratchpad().size() == kArenaScratchpadBytes + kArenaAlign);
}

struct ExternalArenaBuffers
{
    struct alignas(kArenaAlign) Slab
    {
        std::array<std::uint8_t, kArenaTotalBytes> bytes{};
    };

    struct alignas(kArenaAlign) Scratchpad
    {
        std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> bytes{};
    };

    // Heap-allocate the 1.2 MiB arena slab so test frames stay well under the Windows stack limit.
    std::unique_ptr<Slab> slab = std::make_unique<Slab>();
    std::unique_ptr<Scratchpad> scratchpad = std::make_unique<Scratchpad>();
};

#if CORE_PTR32
constexpr std::size_t kScratchpadDelta1 = 0U;
constexpr std::size_t kScratchpadDelta2 = 0U;
#else
constexpr std::size_t kScratchpadDelta1 = 4U;
constexpr std::size_t kScratchpadDelta2 = 8U;
#endif

void TestReusedScratchpad()
{
    MemoryArenas arenas;
    const auto full = arenas.Reference(ArenaID::Scratchpad, kArenaScratchpadBase,
                                       kArenaScratchpadBytes, kArenaAlign);
    auto* const original = arenas.Scratchpad().data();
    std::vector<std::uint8_t> snapshot;
    CHECK(arenas.CaptureSnapshot(snapshot));
    {
        const auto transfer = arenas.Borrow(full);
        CHECK(transfer.Bytes().size() == kArenaScratchpadBytes);
        CHECK(transfer.Bytes().data() == original);
        original[0] = 0xA5U;
        CHECK(!arenas.Borrow(full).Bytes().empty());
        CHECK(!arenas.TryReset());
        arenas.Reset();
        CHECK(!arenas.TryBindExternal({}, {}));
        CHECK(!arenas.RestoreSnapshot(snapshot));
        CHECK(!arenas.RestoreCanonicalScratchpad(arenas.Scratchpad()));
        CHECK(original[0] == 0xA5U);
        CHECK(!arenas.Borrow(full).Bytes().empty());
    }
    CHECK(arenas.TryReset());
    CHECK(original[0] == 0U);
    CHECK(arenas.Borrow(full).Bytes().empty());
    const auto reused = arenas.Reference(full.owner, full.address, full.size);
    CHECK(arenas.Borrow(reused).Bytes().data() == original);
    CHECK(arenas.RestoreSnapshot(snapshot));
    CHECK(arenas.Borrow(reused).Bytes().empty());
    const auto& stats = arenas.Diagnostics();
    CHECK(stats.high_water_bytes[static_cast<std::size_t>(full.owner)] == kArenaScratchpadBytes);
    CHECK(stats.stale_references == 2U);
}

void TestPendingConsoleTransfer()
{
    auto console = std::make_unique<Console>();
    console->events.ConsumeOneVBlank();
    const auto ref = console->arenas.Reference(ArenaID::Scratchpad, kArenaScratchpadBase, 1U);
    {
        const auto transfer = console->arenas.Borrow(ref);
        CHECK(!transfer.Bytes().empty());
        console->SoftReset();
        CHECK(console->events.VSyncCount() == 1U);
        console->Init();
        CHECK(console->events.VSyncCount() == 1U);
    }
    console->SoftReset();
    CHECK(console->events.VSyncCount() == 0U);
    CHECK(console->arenas.Borrow(ref).Bytes().empty());
}

void TestTransferPadding()
{
    auto console = std::make_unique<Console>();
    Console* prev = SetActiveConsole(console.get());
    auto ring = console->arenas.Region(ArenaID::AreaWork);
    auto next = console->arenas.Region(ArenaID::BattleScripts);
    const auto last = ring.last(kSectorSize);
    last[1] = 0xA5U;
    next[1] = 0x55U;
    PsxBackend_SpuDmaWrite(0U, last.data(), 1U);
    std::uint8_t padding = 0U;
    console->spu.MemRead(1U, &padding, 1U);
    CHECK(padding == 0xA5U);
    PsxBackend_SpuDmaWrite(0U, next.data(), 1U);
    console->spu.MemRead(1U, &padding, 1U);
    CHECK(padding == 0xA5U);
    const auto first = ring.first(kSectorSize);
    first[1] = 0x5AU;
    PsxBackend_SpuDmaWrite(0U, first.data(), 1U);
    console->spu.MemRead(1U, &padding, 1U);
    CHECK(padding == 0xA5U);
    std::array<std::uint8_t, kSectorSize> host{};
    host[1] = 0x3CU;
    PsxBackend_SpuDmaWrite(0U, host.data(), 1U);
    console->spu.MemRead(1U, &padding, 1U);
    CHECK(padding == 0xA5U);
    CHECK(!console->arenas.HasBorrows());
    SetActiveConsole(prev);
}

void TestCheckedReferences()
{
    MemoryArenas arenas;
    MemoryArenas other;
    constexpr auto kBase = kArenaScratchpadBase;
    constexpr auto kOwner = ArenaID::Scratchpad;
    CHECK(other.Borrow(arenas.Reference(kOwner, kBase, 1U)).Bytes().empty());
    const std::array invalid{
        arenas.Reference(kOwner, kBase, 0U),
        arenas.Reference(kOwner, kBase, kArenaScratchpadBytes + 1U),
        arenas.Reference(kOwner, kBase, std::numeric_limits<std::size_t>::max()),
        arenas.Reference(kOwner, kBase + kArenaScratchpadBytes, 1U),
        arenas.Reference(ArenaID::Text, kBase, 1U),
        arenas.Reference(static_cast<ArenaID>(0xFFU), kBase, 1U),
        arenas.Reference(kOwner, kBase, 1U, 0U),
        arenas.Reference(kOwner, kBase, 1U, 3U),
    };
    for (const auto& ref : invalid)
    {
        CHECK(arenas.Borrow(ref).Bytes().empty());
    }
    for (const auto& desc : kArenaTable)
    {
        auto ref = arenas.Reference(desc.id, desc.ps1_base, desc.size, kArenaAlign);
        CHECK(arenas.Borrow(ref).Bytes().data() == arenas.Region(desc.id).data());
        ++ref.size;
        CHECK(arenas.Borrow(ref).Bytes().empty());
        ref.size = 1U;
        ++ref.address;
        CHECK(arenas.Borrow(ref).Bytes().empty());
    }
}

void CheckAliasLifetime(MemoryArenas& source, MemoryArenas& alias)
{
    const auto ref = source.Reference(ArenaID::Scratchpad, kArenaScratchpadBase, 1U);
    const auto peer = alias.Reference(ArenaID::Text, kArenaRangeBase, 1U);
    std::vector<std::uint8_t> snapshot;
    CHECK(source.CaptureSnapshot(snapshot));
    {
        const auto transfer = source.Borrow(ref);
        CHECK(!transfer.Bytes().empty());
        source.Scratchpad().front() = 0xA5U;
        CHECK(alias.HasBorrows());
        MemoryArenas independent;
        CHECK(independent.TryReset());
        CHECK(!TryBindDefaultArenas({}, {}));
        CHECK(!alias.TryReset());
        CHECK(!alias.RestoreSnapshot(snapshot));
        CHECK(!alias.RestoreCanonicalScratchpad(std::span(snapshot).last(kArenaScratchpadBytes)));
        CHECK(!alias.TryBindExternal({}, {}));
        CHECK(source.Scratchpad().front() == 0xA5U);
    }
    CHECK(alias.TryReset());
    CHECK(source.Scratchpad().front() == 0U);
    CHECK(source.Borrow(ref).Bytes().empty());
    CHECK(alias.Borrow(peer).Bytes().empty());

    const auto after_reset = source.Reference(ArenaID::Text, kArenaRangeBase, 1U);
    CHECK(!source.Borrow(after_reset).Bytes().empty());
    CHECK(alias.RestoreSnapshot(snapshot));
    CHECK(source.Borrow(after_reset).Bytes().empty());
}

void TestDefaultAliasLifetime()
{
    ExternalArenaBuffers external;
    MemoryArenas console;
    auto* previous = SetActiveArenas(nullptr);
    auto& defaults = *ActiveArenas();
    SetActiveArenas(&console);
    const auto owned = console.Region(ArenaID::Text);
    CHECK(!defaults.TryBindExternal({}, owned));
    CHECK(!TryBindDefaultArenas({}, owned));
    CHECK(console.Region(ArenaID::Text).data() == owned.data());
    BindDefaultArenas(external.slab->bytes.data(), external.scratchpad->bytes.data());
    CheckAliasLifetime(console, defaults);
    CheckAliasLifetime(defaults, console);
    BindDefaultArenas(nullptr, nullptr);
    SetActiveArenas(previous);
}

void TestCheckedBindings()
{
    ExternalArenaBuffers external;
    MemoryArenas arenas;
    auto& slab = external.slab->bytes;
    auto& scratch = external.scratchpad->bytes;
    const auto ref = arenas.Reference(ArenaID::Text, kArenaRangeBase, 1U);
    auto* const old = arenas.Resolve(kArenaRangeBase);
    CHECK(!arenas.TryBindExternal(std::span(slab).subspan(1), scratch));
    CHECK(!arenas.TryBindExternal(slab, std::span(scratch).first(kArenaScratchpadBytes)));
    CHECK(!arenas.TryBindExternal(slab, slab));
    CHECK(!arenas.TryBindExternal({}, std::span(slab).subspan(1)));
    CHECK(arenas.Borrow(ref).Bytes().data() == old);
    CHECK(arenas.ExternalScratchpad().empty());
    CHECK(arenas.TryBindExternal(slab, scratch));
    CHECK(arenas.Borrow(ref).Bytes().empty());
    CHECK(arenas.Resolve(kArenaRangeBase) == slab.data());
    const auto tail = arenas.Reference(ArenaID::Scratchpad,
                                       kArenaScratchpadBase + kArenaScratchpadBytes - 1U, 1U);
    CHECK(arenas.Borrow(tail).Bytes().data() ==
          scratch.data() + kArenaScratchpadBytes + kScratchpadDelta2 - 1U);
    const auto split = arenas.Reference(ArenaID::Scratchpad, kArenaScratchpadBase + 0x13U, 2U);
    CHECK(arenas.Borrow(split).Bytes().empty() == (kScratchpadDelta1 != 0U));
}

void SeedExternalScratchpad(MemoryArenas& def, std::uint8_t* sp_base,
                            std::span<std::uint8_t> res_region)
{
    ClearResidentRegions();
    RegisterResidentRegion(res_region.data(), res_region.size());
    const auto area_ptr = reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U));
    const auto self_ptr = reinterpret_cast<std::uintptr_t>(res_region.data() + 0x20U);
    std::memcpy(sp_base + 0x10U, &area_ptr, sizeof(area_ptr));
    std::memcpy(sp_base + 0x44U + kScratchpadDelta1, &self_ptr, sizeof(self_ptr));
    sp_base[0x3FFU + kScratchpadDelta2] = 0xE7U;
}

void VerifyRestoredScratchpad(MemoryArenas& def, const std::uint8_t* sp_base,
                              std::span<const std::uint8_t> res_region)
{
    std::uintptr_t restored_area = 0U;
    std::uintptr_t restored_self = 0U;
    std::memcpy(&restored_area, sp_base + 0x10U, sizeof(restored_area));
    std::memcpy(&restored_self, sp_base + 0x44U + kScratchpadDelta1, sizeof(restored_self));
    CHECK(restored_area == reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U)));
    CHECK(restored_self == reinterpret_cast<std::uintptr_t>(res_region.data() + 0x20U));
    CHECK(sp_base[0x3FFU + kScratchpadDelta2] == 0xE7U);
}

void VerifyExternalScratchpadCase(bool check_shifts, bool check_unbind_empty)
{
    ExternalArenaBuffers src;
    BindDefaultArenas(src.slab->bytes.data(), src.scratchpad->bytes.data());
    MemoryArenas* prev_active = SetActiveArenas(nullptr);
    MemoryArenas& def = *ActiveArenas();
    CHECK(!def.HasOwnSlab());
    if (check_shifts)
    {
        CheckExternalScratchpadShifts(def, src.scratchpad->bytes.data(), kScratchpadDelta1,
                                      kScratchpadDelta2);
    }

    std::array<std::uint8_t, 128> res_a{};
    std::array<std::uint8_t, 128> res_b{};
    SeedExternalScratchpad(def, src.scratchpad->bytes.data(), res_a);

    std::vector<std::uint8_t> snap;
    CHECK(def.CaptureSnapshot(snap));

    ExternalArenaBuffers dst;
    BindDefaultArenas(dst.slab->bytes.data(), dst.scratchpad->bytes.data());
    ClearResidentRegions();
    RegisterResidentRegion(res_b.data(), res_b.size());
    CHECK(def.RestoreSnapshot(snap));
    VerifyRestoredScratchpad(def, dst.scratchpad->bytes.data(), res_b);

    ClearResidentRegions();
    BindDefaultArenas(nullptr, nullptr);
    if (check_unbind_empty)
    {
        CHECK(def.ExternalScratchpad().empty());
    }
    SetActiveArenas(prev_active);
}

void TestExternalScratchpadBinding()
{
    VerifyExternalScratchpadCase(/*check_shifts=*/true, /*check_unbind_empty=*/true);
}

void TestCAbiAndAddressSpace()
{
    auto console = std::make_unique<Console>();
    Console* prev = SetActiveConsole(console.get());

    for (std::uint32_t i = 0; i < kArenaCount; ++i)
    {
        CHECK(Psx_ArenaBase(i) == console->arenas.Region(static_cast<ArenaID>(i)).data());
        CHECK(Psx_ArenaSize(i) == kArenaTable[i].size);
    }
    CHECK(Psx_ArenaBase(static_cast<std::uint32_t>(kArenaCount)) == nullptr);
    CHECK(Psx_ArenaSize(static_cast<std::uint32_t>(kArenaCount)) == 0U);
    CHECK(Psx_ScratchpadBase() == console->arenas.Scratchpad().data());

#if !CORE_PTR32
    // On 64-bit, HostPointer/GuestAddress route all 16 arenas and scratchpad through Console.
    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const ArenaDesc& desc = kArenaTable[i];
        std::uint8_t* ptr = HostPointer(desc.ps1_base);
        CHECK(ptr == console->arenas.Region(desc.id).data());
        CHECK(GuestAddress(ptr) == desc.ps1_base);
    }
    std::uint8_t* sp = HostPointer(kScratchpadBase + 0x44U);
    CHECK(sp == console->arenas.Scratchpad().data() + 0x44U);
    CHECK(GuestAddress(sp) == kScratchpadBase + 0x44U);

    static const std::uint8_t s_static_data[4] = {1, 2, 3, 4};
    const std::uint32_t guest = PackableGuestAddress(&s_static_data[2]);
    CHECK(guest >= 0x20000000U);
    CHECK(guest < 0x40000000U);
    CHECK(HostPointer(guest) == &s_static_data[2]);

    static std::uint8_t s_static_bss[4]{};
    const std::uint32_t bss_guest = PackableGuestAddress(&s_static_bss[1]);
    CHECK(bss_guest >= 0x20000000U);
    CHECK(bss_guest < 0x40000000U);
    CHECK(HostPointer(bss_guest) == &s_static_bss[1]);

    const auto* const text_fn = reinterpret_cast<const void*>(&TestCAbiAndAddressSpace);
    const std::uint32_t text_guest = PackableGuestAddress(text_fn);
    CHECK(text_guest >= 0x20000000U);
    CHECK(text_guest < 0x40000000U);
    CHECK(HostPointer(text_guest) == text_fn);

    CHECK(PackableGuestAddress(nullptr) == 0U);

    std::array<std::uint8_t, 64> res_region{};
    ClearResidentRegions();
    RegisterResidentRegion(res_region.data(), res_region.size());
    const std::uint32_t res_guest = PackableGuestAddress(&res_region[24]);
    CHECK(res_guest == 0x40000018U);
    CHECK(HostPointer(res_guest) == &res_region[24]);
    CHECK(EncodeGPUTagAddress(&res_region[24]) == 0x40000018ULL);
    CHECK(DecodeGPUTagAddress(0x40000018ULL) == &res_region[24]);
    CHECK(EncodeGPUTagAddress(HostPointer(kArenaRangeBase + 0x10020U)) == 0x80020020ULL);
    CHECK(DecodeGPUTagAddress(0x80020020ULL) == HostPointer(kArenaRangeBase + 0x10020U));
    ClearResidentRegions();
#endif

    SetActiveConsole(prev);
}

void TestGPUTagHostFallback()
{
#if !CORE_PTR32
    auto console = std::make_unique<Console>();
    Console* prev = SetActiveConsole(console.get());
    static const std::uint8_t s_static_tag[8]{};
    ClearGPUTagHostFallback();
    CHECK(!HasGPUTagHostFallback());
    CHECK(EncodeGPUTagAddress(HostPointer(kArenaRangeBase + 0x10020U)) == 0x80020020ULL);
    CHECK(EncodeGPUTagAddress(&s_static_tag[0]) != 0ULL);
    CHECK(!HasGPUTagHostFallback());

    std::array<std::uint8_t, 64> packets{};
    RegisterResidentRegion(packets.data(), packets.size());
    const auto head = EncodeGPUTagAddress(&packets[24]);
    CHECK(head == 0x40000018ULL);
    const auto link = EncodeGPUTagAddress(reinterpret_cast<const void*>(head));
    CHECK(link == head);
    CHECK(DecodeGPUTagAddress(link) == &packets[24]);
    CHECK(!HasGPUTagHostFallback());
    ClearResidentRegions();

    (void)EncodeGPUTagAddress(reinterpret_cast<const void*>(head));
    CHECK(HasGPUTagHostFallback());
    ClearGPUTagHostFallback();

    const auto heap_word = std::make_unique<std::uint64_t>(0U);
    CHECK(PackableGuestAddress(heap_word.get()) == 0U);
    (void)EncodeGPUTagAddress(heap_word.get());
    CHECK(HasGPUTagHostFallback());
    ClearGPUTagHostFallback();
    CHECK(!HasGPUTagHostFallback());

    std::uint64_t stack_word = 0U;
    CHECK(PackableGuestAddress(&stack_word) == 0U);
    (void)EncodeGPUTagAddress(&stack_word);
    CHECK(HasGPUTagHostFallback());
    ClearGPUTagHostFallback();
    CHECK(!HasGPUTagHostFallback());

    // CanonicalizeScratchpad must not truncate a 64-bit non-guest host pointer into a 32-bit slot.
    ExternalArenaBuffers ext;
    MemoryArenas ext_arenas;
    CHECK(ext_arenas.TryBindExternal(ext.slab->bytes, ext.scratchpad->bytes));
    const auto non_guest_ptr = reinterpret_cast<std::uintptr_t>(&stack_word);
    std::memcpy(ext.scratchpad->bytes.data() + 0x10U, &non_guest_ptr, sizeof(non_guest_ptr));
    std::array<std::uint8_t, kArenaScratchpadBytes> canonical{};
    CHECK(ext_arenas.CanonicalizeScratchpad(canonical));
    std::uint32_t packed_slot = 0xDEADBEEFU;
    std::memcpy(&packed_slot, canonical.data() + 0x10U, sizeof(packed_slot));
    CHECK(packed_slot == 0U);
    SetActiveConsole(prev);
#endif
}

} // namespace

int RunArenaTest()
{
    TestSixteenArenas();
    TestScratchpadAndSnapshot();
    TestReusedScratchpad();
    TestPendingConsoleTransfer();
    TestTransferPadding();
    TestCheckedReferences();
    TestCheckedBindings();
    TestDefaultAliasLifetime();
    TestExternalScratchpadBinding();
    TestCAbiAndAddressSpace();
    TestGPUTagHostFallback();
    return 0;
}

} // namespace psx::test
