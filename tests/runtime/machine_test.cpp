#include "../suite.h"
#include "compat/psx/bus/address_space.h"
#include "compat/psx/bus/arena.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/gpu_tag.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/psyq/_abi.h"
#include "compat/psx/psyq/libgpu.h"
#include "compat/psx/psyq/libgte.h"
#include "compat/psx/spu/audio.h"
#include "compat/psx/spu/snd_snapshot.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/emi.h"
#include "games/bof3/native_runtime.h"
#include "replay_test.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <native_slots.h>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#if CORE_PLATFORM_WINDOWS
  #include <malloc.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  #define SANITIZER_ALLOCATOR 1
#elif defined(__has_feature)
  #define SANITIZER_ALLOCATOR (__has_feature(address_sanitizer) || __has_feature(thread_sanitizer))
#else
  #define SANITIZER_ALLOCATOR 0
#endif

namespace
{
std::atomic<bool> s_count_allocs{false};
std::atomic<std::size_t> s_alloc_count{0U};

void CountAllocation()
{
    if (s_count_allocs.load(std::memory_order_relaxed))
    {
        s_alloc_count.fetch_add(1U, std::memory_order_relaxed);
    }
}
} // namespace

#if SANITIZER_ALLOCATOR
// ASan and TSan own the global allocation operators. Their hook also observes aligned new.
extern "C" CORE_EXPORT void __sanitizer_malloc_hook(const volatile void*, std::size_t)
{
    CountAllocation();
}
#else
void* operator new(std::size_t size)
{
    CountAllocation();
    void* const ptr = std::malloc(size == 0U ? 1U : size);
    if (ptr == nullptr)
    {
        std::abort();
    }
    return ptr;
}

void* operator new[](std::size_t size)
{
    return ::operator new(size);
}

void* operator new(std::size_t size, std::align_val_t align)
{
    CountAllocation();
    const std::size_t a = std::max(static_cast<std::size_t>(align), alignof(std::max_align_t));
    const std::size_t bytes = size == 0U ? 1U : size;
  #if CORE_PLATFORM_WINDOWS
    void* const ptr = _aligned_malloc(bytes, a);
  #else
    const std::size_t rounded = (bytes + a - 1U) & ~(a - 1U);
    void* const ptr = rounded < bytes ? nullptr : std::aligned_alloc(a, rounded);
  #endif
    if (ptr == nullptr)
    {
        std::abort();
    }
    return ptr;
}

void* operator new[](std::size_t size, std::align_val_t align)
{
    return ::operator new(size, align);
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept
{
    ::operator delete(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept
{
    ::operator delete[](ptr);
}

void operator delete(void* ptr, std::align_val_t) noexcept
{
  #if CORE_PLATFORM_WINDOWS
    _aligned_free(ptr);
  #else
    std::free(ptr);
  #endif
}

void operator delete[](void* ptr, std::align_val_t align) noexcept
{
    ::operator delete(ptr, align);
}

void operator delete(void* ptr, std::size_t, std::align_val_t align) noexcept
{
    ::operator delete(ptr, align);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t align) noexcept
{
    ::operator delete[](ptr, align);
}
#endif

#include <doctest.h>

namespace runtime::test
{
namespace
{
constexpr int kSkipExitCode = 77;
constexpr int kTotalVBlanks = 600;
constexpr int kSnapshotAfterVBlanks = 300;
constexpr int kBoundarySearchLimit = 60;

std::string_view s_active_mode;

struct RunResult
{
    std::uint64_t ram_hash = 0;
    std::uint64_t audio_hash = core::kFnv1a64OffsetBasis;
    std::uint64_t snapshot_vsync = 0;
    std::uint64_t snapshot_audio_hash = core::kFnv1a64OffsetBasis;
    std::vector<std::uint8_t> mid_snapshot;
    std::vector<std::uint8_t> final_vram;
    std::vector<std::uint8_t> final_gpu;
};

std::uint64_t HashRam()
{
    std::vector<std::uint8_t> ram;
    (void)psx::ActiveArenas()->CaptureSnapshot(ram);
    return core::Fnv1a64(ram);
}

std::uint64_t UpdateAudioHash(std::uint64_t state, std::span<const std::int16_t> pcm)
{
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(pcm.data()),
                                              pcm.size_bytes());
    return core::Fnv1a64Update(state, bytes);
}

void VerifyHostPointerFallbackRejected(const runtime::Machine& machine)
{
    const auto heap_word = std::make_unique<std::uint64_t>(0U);
    CHECK(psx::PackableGuestAddress(heap_word.get()) == 0U);
    // platform/psx/gpu_types.h redefines OT_TYPE to psx_uptr, which differs from uint64_t on Darwin
    // arm64.
    auto* head =
        reinterpret_cast<psyq_ot_tag_t*>(psx::ActiveArenas()->Region(psx::ArenaID::GfxPrim).data());
    const psyq_ot_tag_t saved = *head;
    ClearOTagR(head, 1);
    AddPrim(head, heap_word.get());
    CHECK(psx::HasGPUTagHostFallback());
    std::vector<std::uint8_t> rejected;
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    CHECK(rejected.empty());
    psx::ClearGPUTagHostFallback();

    // A copied packet can reach the decoder without passing through the encoder again.
    DrawOTag(head);
    CHECK(psx::HasGPUTagHostFallback());
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    CHECK(rejected.empty());
    *head = saved;
    psx::ClearGPUTagHostFallback();
    CHECK(!psx::HasGPUTagHostFallback());
}

bool StepToSnapshotBoundary(runtime::Machine& machine, int limit = kBoundarySearchLimit)
{
    for (int i = 0; i < limit && !machine.CanSnapshot(); ++i)
    {
        if (!machine.RunVBlank(runtime::Pads{}).running)
        {
            return false;
        }
    }
    return machine.CanSnapshot();
}

bool RunFreshMachine(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video,
                     bool capture_mid, RunResult& out)
{
    auto machine = runtime::Machine::Create(disc, game, video);
    CHECK(machine != nullptr);
    if (!machine)
    {
        return false;
    }
    CHECK(runtime::Machine::Create(disc, game, video) == nullptr);

    out = RunResult{};
    for (int i = 0; i < kTotalVBlanks; ++i)
    {
        const runtime::VBlankStep step = machine->RunVBlank(runtime::Pads{});
        if (!step.running)
        {
            CHECK(step.running);
            return false;
        }
        out.audio_hash = UpdateAudioHash(out.audio_hash, machine->Audio());
        if (capture_mid && out.mid_snapshot.empty() && i + 1 >= kSnapshotAfterVBlanks &&
            machine->CanSnapshot())
        {
            CHECK(machine->Snapshot(out.mid_snapshot) == psx::SnapshotError::Ok);
            CHECK(!out.mid_snapshot.empty());
            out.snapshot_vsync = machine->VSync();
            out.snapshot_audio_hash = out.audio_hash;
            VerifyHostPointerFallbackRejected(*machine);
        }
    }
    CHECK(video.CaptureSnapshot(out.final_vram, out.final_gpu));
    out.ram_hash = HashRam();
    return true;
}

void VerifyNoSteadyAllocs(runtime::Machine& machine);

void VerifySnapshotRules(runtime::Machine& machine)
{
    runtime::PluginEvents events{.area = 24, .round = 2, .commands_pending = 1};
    machine.BindPluginEvents(&events);
    machine.SetSnapshotRules("text=1 scripts=abc");
    std::vector<std::uint8_t> snapshot;
    CHECK(machine.Snapshot(snapshot) == psx::SnapshotError::Ok);
    const auto vsync = machine.VSync();
    const auto hash = HashRam();
    events = {};
    machine.SetSnapshotRules("text=1 scripts=def");
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::RulesMismatch);
    CHECK((machine.VSync() == vsync && HashRam() == hash));
    machine.SetSnapshotRules("text=1 scripts=abc");
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::Ok);
    CHECK((events.area == 24U && events.round == 2U && events.commands_pending == 1U));
    machine.BindPluginEvents(nullptr);
    machine.SetSnapshotRules("mods=bounty@1.0#0123456789abcdef");
    std::vector<std::uint8_t> modded_snapshot;
    CHECK(machine.Snapshot(modded_snapshot) == psx::SnapshotError::Ok);
    machine.SetSnapshotRules({});
    CHECK(machine.Restore(modded_snapshot) == psx::SnapshotError::RulesMismatch);
    std::vector<std::uint8_t> unmodded_snapshot;
    CHECK(machine.Snapshot(unmodded_snapshot) == psx::SnapshotError::Ok);
    machine.SetSnapshotRules("mods=bounty@1.0#0123456789abcdef");
    CHECK(machine.Restore(unmodded_snapshot) == psx::SnapshotError::RulesMismatch);
    CHECK(machine.Restore(modded_snapshot) == psx::SnapshotError::Ok);
    machine.SetSnapshotRules({});
}

void VerifyPendingTransfer(runtime::Machine& machine, std::span<const std::uint8_t> snapshot)
{
    auto& arenas = *psx::ActiveArenas();
    const auto ref = arenas.Reference(psx::ArenaID::Scratchpad, psx::kArenaScratchpadBase, 1U);
    const auto before = machine.VSync();
    {
        const auto pending = arenas.Borrow(ref);
        CHECK(!pending.Bytes().empty());
        CHECK(!machine.CanSnapshot());
        CHECK(machine.Restore(snapshot) == psx::SnapshotError::NotAtBoundary);
        CHECK(machine.VSync() == before);
    }
    CHECK(machine.CanSnapshot());
}

void VerifyPendingReadback(runtime::Machine& machine, psx::IVideo& video,
                           std::span<const std::uint8_t> snapshot)
{
    DR_TPAGE page{};
    setDrawTPage(&page, 0, 0, 0);
    DrawPrim(&page);
    RECT area{0, 0, 2, 1};
    std::uint32_t pixels = 0;
    CHECK(StoreImage(&area, &pixels) == 0);
    CHECK(!machine.CanSnapshot());
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::NotAtBoundary);
    CHECK(DrawSync(1) == 0);
    CHECK(machine.CanSnapshot());
    // Only the SDL_GPU backend defers host readbacks.
    if (platform::gfx::SoftwareRendering())
    {
        return;
    }

    // Exercise backend refusal after validation, without a pending guest transfer.
    std::vector<std::uint8_t> before;
    std::vector<std::uint8_t> after;
    CHECK(machine.Snapshot(before) == psx::SnapshotError::Ok);
    const auto vsync = machine.VSync();
    std::uint32_t pending = ~pixels;
    video.StoreImage({0, 0, 2, 1}, &pending);
    CHECK(machine.Snapshot(after) == psx::SnapshotError::InvalidPayload);
    CHECK(after.empty());
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::InvalidPayload);
    CHECK(pending == ~pixels);
    CHECK(video.ExequeSync() == 0);
    CHECK(pending == pixels);
    CHECK(machine.VSync() == vsync);
    CHECK(machine.Snapshot(after) == psx::SnapshotError::Ok);
    CHECK(after == before);
}

void RegisterDefaultSndHooks()
{
    Psx_SndRegisterEventCallbacks();
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndValidateSnapshot, &Psx_SndRestoreSnapshot);
}

void VerifyFailedCapture(runtime::Machine& machine)
{
    std::vector<std::uint8_t> rejected;
    psx::SetSndSnapshotHooks(
        &Psx_SndSnapshotSize, +[](void*, std::size_t) -> int { return 0; },
        &Psx_SndValidateSnapshot, &Psx_SndRestoreSnapshot);
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    CHECK(rejected.empty());
    RegisterDefaultSndHooks();
    CHECK(machine.CanSnapshot());
}

void CheckRejectedChunk(runtime::Machine& machine, const psx::SnapshotReader& reader,
                        const psx::ChunkID& id, const psx::SnapshotChunkView* replacement)
{
    // Each malformed snapshot has a valid CRC and header.
    const std::uint64_t before_vsync = machine.VSync();
    std::vector<std::uint8_t> before;
    std::vector<std::uint8_t> after;
    CHECK(machine.Snapshot(before) == psx::SnapshotError::Ok);
    psx::SnapshotWriter writer(reader.Header().vsync_count);
    for (const auto& chunk : reader.Chunks())
    {
        const auto* part = chunk.id == id ? replacement : &chunk;
        if (part != nullptr)
        {
            CHECK(writer.AddChunk(part->id, part->data, part->version) == psx::SnapshotError::Ok);
        }
    }
    const auto invalid = writer.Finish();
    CHECK(machine.Restore(invalid) == psx::SnapshotError::InvalidPayload);
    CHECK(machine.VSync() == before_vsync);
    CHECK(machine.CanSnapshot());
    CHECK(machine.Snapshot(after) == psx::SnapshotError::Ok);
    CHECK(after == before);
}

void UnregisteredSndCallback() {}

void VerifyNonGPUResidentPointers(psx::IDiscSource& disc, runtime::Game game, psx::IVideo& video)
{
    constexpr std::uint32_t kInitialValue = 0x12345678U;
    std::uint32_t target_value = kInitialValue;
    std::array<void*, 2> ptrs{&target_value, nullptr};
    std::vector regions(game.resident_state.begin(), game.resident_state.end());
    std::vector spans(game.resident_pointers.begin(), game.resident_pointers.end());
    regions.push_back({.ptr = &target_value, .size = sizeof(target_value)});
    const auto ptr_region = static_cast<std::uint32_t>(regions.size());
    spans.push_back({.region_index = ptr_region,
                     .stride = sizeof(ptrs[0]),
                     .count = static_cast<std::uint32_t>(ptrs.size()),
                     .gpu_tag = false});
    regions.push_back({.ptr = static_cast<void*>(ptrs.data()), .size = sizeof(ptrs)});
    game.resident_state = regions;
    game.resident_pointers = spans;

    auto machine = runtime::Machine::Create(disc, game, video);
    if (!machine || !StepToSnapshotBoundary(*machine, kTotalVBlanks))
    {
        CHECK((machine && machine->CanSnapshot()));
        return;
    }
    const auto clear_resident = core::memory::MakeScopeExit(psx::ClearResidentRegions);
    psx::RegisterResidentRegion(reinterpret_cast<std::uint8_t*>(&target_value),
                                sizeof(target_value));
    psx::RegisterResidentRegion(reinterpret_cast<std::uint8_t*>(ptrs.data()), sizeof(ptrs));
    std::vector<std::uint8_t> snapshot;
    CHECK(machine->Snapshot(snapshot) == psx::SnapshotError::Ok);

    psx::SnapshotReader reader;
    CHECK(psx::SnapshotReader::Open(snapshot, reader) == psx::SnapshotError::Ok);
    auto resident = reader.FindChunk(psx::kChunkResident);
    if (!resident || resident->data.size() < sizeof(ptrs))
    {
        CHECK(false);
        return;
    }
    constexpr std::array<std::uint64_t, 2> kForgedSlots{0x00007FFF12345678ULL,
                                                        0xB0F30000DEADBEEFULL};
    for (const std::uint64_t forged : kForgedSlots)
    {
        std::vector<std::uint8_t> corrupt(resident->data.begin(), resident->data.end());
        const auto narrowed = static_cast<std::uintptr_t>(forged);
        std::memcpy(corrupt.data() + corrupt.size() - sizeof(ptrs), &narrowed, sizeof(narrowed));
        auto bad = *resident;
        bad.data = corrupt;
        CheckRejectedChunk(*machine, reader, psx::kChunkResident, &bad);
    }
    // Mutating ResidentStateGuard.build_id (first 8 bytes of kChunkResident) must also reject.
    if (resident->data.size() >= sizeof(std::uint64_t))
    {
        std::vector<std::uint8_t> corrupt_build(resident->data.begin(), resident->data.end());
        corrupt_build[0] ^= 0xFFU;
        auto bad_build = *resident;
        bad_build.data = corrupt_build;
        CheckRejectedChunk(*machine, reader, psx::kChunkResident, &bad_build);
    }
    CHECK((ptrs[0] == &target_value && ptrs[1] == nullptr));
}

void VerifySndSnapshotGuards(runtime::Machine& machine, const psx::SnapshotReader& reader)
{
    auto snd = reader.FindChunk(psx::kChunkSnd);
    constexpr std::size_t kAutovolTailOffset = 296U;
    if (!snd || snd->data.size() <= kAutovolTailOffset)
    {
        CHECK(false);
        return;
    }
    const std::uint32_t bad_fn = psx::PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(&UnregisteredSndCallback)));
    CHECK(bad_fn != 0U);
    constexpr std::size_t kPodBase = sizeof(std::uint64_t);
    constexpr std::size_t kSeqSMaxOff = kPodBase + 8U;
    constexpr std::size_t kScore0Off = kPodBase + 16U;
    constexpr std::uint32_t kBadScorePtr = 0xDEADBEEFU;
    constexpr std::int16_t kOobSeqMax = 33;

    auto bad_seq = std::vector<std::uint8_t>(snd->data.begin(), snd->data.end());
    std::memcpy(bad_seq.data() + kSeqSMaxOff, &kOobSeqMax, sizeof(kOobSeqMax));
    auto chunk = *snd;
    chunk.data = bad_seq;
    CheckRejectedChunk(machine, reader, psx::kChunkSnd, &chunk);

    auto bad_ptr = std::vector<std::uint8_t>(snd->data.begin(), snd->data.end());
    std::memcpy(bad_ptr.data() + kScore0Off, &kBadScorePtr, sizeof(kBadScorePtr));
    chunk.data = bad_ptr;
    CheckRejectedChunk(machine, reader, psx::kChunkSnd, &chunk);

    const std::size_t autovol_off = snd->data.size() - kAutovolTailOffset;
    auto bad_cb = std::vector<std::uint8_t>(snd->data.begin(), snd->data.end());
    std::memcpy(bad_cb.data() + autovol_off, &bad_fn, sizeof(bad_fn));
    chunk.data = bad_cb;
    CheckRejectedChunk(machine, reader, psx::kChunkSnd, &chunk);

    if (auto gext = reader.FindChunk(psx::kChunkGPUExt); gext && gext->data.size() >= 12U)
    {
        constexpr std::size_t kGPUCbTailOffset = 12U;
        for (const std::uint32_t forged : {bad_fn, psx::kRamBase + 0x100U})
        {
            auto bad_gext = std::vector<std::uint8_t>(gext->data.begin(), gext->data.end());
            std::memcpy(bad_gext.data() + bad_gext.size() - kGPUCbTailOffset, &forged,
                        sizeof(forged));
            auto gchunk = *gext;
            gchunk.data = bad_gext;
            CheckRejectedChunk(machine, reader, psx::kChunkGPUExt, &gchunk);
        }
    }
}

// A stationary field redraws its sorted cells from the saved draw banks. It
// does not issue another area load to initialize the color and light matrices.
void VerifyFieldPacketSnapshot()
{
    std::vector<std::uint8_t> original;
    CHECK(psx::CaptureGPUGlobalsSnapshot(original));
    static std::array<std::uint32_t, 3> cells{};
    static std::array<POLY_FT4, 4> quads{};
    static std::uint16_t size = 0;
    static std::size_t active = 0;
    psx::SetPrimitiveOwner(nullptr, {.packets = []() noexcept
                                     {
                                         return psx::ScenePackets{
                                             .cell_keys = cells,
                                             .cell_count = &size,
                                             .extended = std::as_writable_bytes(std::span(quads)),
                                             .active_bytes = active};
                                     }});

    cells = {9, 14, 33};
    size = 2;
    active = sizeof(POLY_FT4) * 2;
    quads.fill({});
    psx::GPUStoreTag(quads.data(), psx::kGPUTermAddr);
    psx::GPUSetLen(quads.data(), 9);
    quads[1].x0 = 112;
    MATRIX color{};
    color.m[1][2] = 672;
    SetColorMatrix(&color);
    SetBackColor(120, 115, 103);
    SetFarColor(1, 4, 9);
    SetGeomOffset(160, 120);
    SetGeomScreen(256);

    std::vector<std::uint8_t> saved;
    CHECK(psx::CaptureGPUGlobalsSnapshot(saved));
    CHECK(psx::ValidateGPUGlobalsSnapshot(saved));
    CHECK(saved.size() == original.size() + active + size * sizeof(cells[0]));
    cells.fill(0);
    quads.fill({});
    quads.back().x0 = 46;
    size = 0;
    active = 0;
    color = {};
    SetColorMatrix(&color);
    SetBackColor(0, 0, 0);
    SetFarColor(0, 0, 0);
    SetGeomOffset(0, 0);
    SetGeomScreen(0);
    CHECK(!psx::RestoreGPUGlobalsSnapshot(std::span(saved).subspan(1)));
    CHECK((size == 0 && cells[0] == 0 && quads[1].x0 == 0));
    CHECK(psx::RestoreGPUGlobalsSnapshot(saved));
    CHECK((size == 2 && cells[0] == 9 && cells[1] == 14 && cells[2] == 0));
    CHECK((psx::GPULoadTag(quads.data()) != 0 && quads[1].x0 == 112 && quads.back().x0 == 46));
    MATRIX light{};
    ReadLightMatrix(&light);
    ReadColorMatrix(&color);
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    ReadGeomOffset(&cx, &cy);
    CHECK((cx == 160 && cy == 120 && ReadGeomScreen() == 256));
    CHECK((light.t[1] == 115 * 16 && color.t[2] == 9 * 16 && color.m[1][2] == 672));

    std::vector<std::uint8_t> rejected;
    size = 4;
    CHECK(!psx::CaptureGPUGlobalsSnapshot(rejected));
    size = 2;
    active = sizeof(POLY_FT4);
    CHECK(!psx::CaptureGPUGlobalsSnapshot(rejected));
    active *= 2;
    psx::GPUSetLen(quads.data(), 1);
    CHECK(!psx::CaptureGPUGlobalsSnapshot(rejected));
    psx::SetPrimitiveOwner(nullptr);
    CHECK(!psx::ValidateGPUGlobalsSnapshot(saved));
    CHECK(psx::RestoreGPUGlobalsSnapshot(original));
}

void VerifyResidentGPUTags(psx::IDiscSource& disc, runtime::Game game, psx::IVideo& video)
{
    // A resident packet's length shares the slot with a null, mapped or terminal link.
    constexpr std::array<std::uint64_t, 3> kTags{0x0900000000000000ULL, 0x0900000080020020ULL,
                                                 0x09FFFFFFFFFFFFFFULL};
    auto tags = kTags;
    std::vector regions(game.resident_state.begin(), game.resident_state.end());
    std::vector spans(game.resident_pointers.begin(), game.resident_pointers.end());
    spans.push_back({.region_index = static_cast<std::uint32_t>(regions.size()),
                     .stride = sizeof(tags[0]),
                     .count = static_cast<std::uint32_t>(tags.size()),
                     .gpu_tag = true});
    regions.push_back({.ptr = tags.data(), .size = sizeof(tags)});
    game.resident_state = regions;
    game.resident_pointers = spans;

    auto machine = runtime::Machine::Create(disc, game, video);
    if (!machine || !StepToSnapshotBoundary(*machine, kTotalVBlanks))
    {
        CHECK((machine && machine->CanSnapshot()));
        return;
    }
    std::vector<std::uint8_t> snapshot;
    std::vector<std::uint8_t> rejected;
    spans.back().gpu_tag = false;
    CHECK(machine->Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    spans.back().gpu_tag = true;
    CHECK(machine->Snapshot(snapshot) == psx::SnapshotError::Ok);
    tags[1] = 0x09000000DEADBEEFULL;
    CHECK(machine->Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    tags[1] = 0x0900000180020020ULL;
    CHECK(machine->Snapshot(rejected) == psx::SnapshotError::InvalidPayload);
    CHECK(rejected.empty());
    CHECK(machine->Restore(snapshot) == psx::SnapshotError::Ok);
    CHECK(tags == kTags);

    psx::SnapshotReader reader;
    CHECK(psx::SnapshotReader::Open(snapshot, reader) == psx::SnapshotError::Ok);
    auto resident = reader.FindChunk(psx::kChunkResident);
    if (!resident || resident->data.size() < sizeof(tags))
    {
        CHECK(false);
        return;
    }
    std::vector<std::uint8_t> corrupt(resident->data.begin(), resident->data.end());
    std::fill_n(corrupt.end() - sizeof(tags), sizeof(tags[0]), 0xAAU);
    resident->data = corrupt;
    CheckRejectedChunk(*machine, reader, psx::kChunkResident, &*resident);
    CHECK(tags == kTags);
}

void VerifyDuplicateOwner(runtime::Machine& machine)
{
    // Change the second ID before the writer computes the CRC. AddChunk rejects duplicates.
    std::array<std::uint8_t, psx::kSnapshotHeaderSize + (2 * psx::kSnapshotChunkHeaderSize)>
        bytes{};
    psx::SnapshotWriter writer(machine.VSync());
    writer.AttachBuffer(bytes);
    CHECK(writer.AddChunk(psx::kChunkMeta, {}) == psx::SnapshotError::Ok);
    CHECK(writer.AddChunk(psx::kChunkRam, {}) == psx::SnapshotError::Ok);
    std::ranges::copy(psx::kChunkMeta.bytes, bytes.end() - psx::kSnapshotChunkHeaderSize);
    CHECK(machine.Restore(writer.FinishInPlace()) == psx::SnapshotError::DuplicateChunk);
}

void VerifyInvalidChunks(runtime::Machine& machine, const psx::SnapshotReader& reader)
{
    VerifyDuplicateOwner(machine);
    constexpr std::array kTested{
        psx::kChunkSceneOwners, psx::kChunkMeta,     psx::kChunkImages,  psx::kChunkRam,
        psx::kChunkLowRam,      psx::kChunkResident, psx::kChunkCoros,   psx::kChunkVRAM,
        psx::kChunkGPU,         psx::kChunkGPUExt,   psx::kChunkSPU,     psx::kChunkSnd,
        psx::kChunkCd,          psx::kChunkXa,       psx::kChunkMemCard, psx::kChunkKernel};
    for (const auto& id : kTested)
    {
        auto changed = reader.FindChunk(id);
        if (!changed || changed->data.empty())
        {
            CHECK((changed && !changed->data.empty()));
            return;
        }
        // Legacy snapshots predate the optional field clock and owner chunk.
        if (id != psx::kChunkSceneOwners)
        {
            CheckRejectedChunk(machine, reader, id, nullptr);
        }
        auto malformed = *changed;
        ++malformed.version;
        CheckRejectedChunk(machine, reader, id, &malformed);
        malformed = *changed;
        malformed.data = malformed.data.first(malformed.data.size() - 1U);
        CheckRejectedChunk(machine, reader, id, &malformed);

        // These owners also reject same-size payloads with invalid internal fields.
        if (id != psx::kChunkXa && id != psx::kChunkMemCard && id != psx::kChunkSceneOwners)
        {
            continue;
        }
        std::vector<std::uint8_t> invalid(changed->data.begin(), changed->data.end());
        if (id == psx::kChunkMemCard)
        {
            invalid.at(psx::kMemCardSize) ^= 1U;
        }
        else
        {
            std::ranges::fill(invalid, 0xFFU);
        }
        changed->data = invalid;
        CheckRejectedChunk(machine, reader, id, &*changed);
    }
}

void VerifyFailedRestore(runtime::Machine& machine, const psx::SnapshotReader& reader,
                         std::span<const std::uint8_t> snapshot)
{
    // Reject a backend restore after the snapshot has passed structural validation.
    // The machine must not continue from partially restored state.
    CHECK(StepToSnapshotBoundary(machine));
    CHECK(reader.FindChunk(psx::kChunkSnd).has_value());
    psx::SetSndSnapshotHooks(
        &Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot, &Psx_SndValidateSnapshot,
        +[](const void*, std::size_t) -> int { return 0; });
    CHECK(machine.Restore(snapshot) == psx::SnapshotError::InvalidPayload);
    Psx_SndRegisterEventCallbacks();
    psx::SetSndSnapshotHooks(&Psx_SndSnapshotSize, &Psx_SndCaptureSnapshot,
                             &Psx_SndValidateSnapshot, &Psx_SndRestoreSnapshot);
    CHECK(!machine.CanSnapshot());
    CHECK(!machine.RunVBlank(runtime::Pads{}).running);
    CHECK(machine.Audio().empty());
}

void VerifyRestoreDeterminism(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video,
                              const RunResult& ref)
{
    auto machine = runtime::Machine::Create(disc, game, video);
    CHECK(machine != nullptr);
    if (!machine)
    {
        return;
    }
    psx::SnapshotReader reader;
    CHECK(psx::SnapshotReader::Open(ref.mid_snapshot, reader) == psx::SnapshotError::Ok);

    std::uint64_t second_audio = core::kFnv1a64OffsetBasis;
    for (int i = 0; i < kTotalVBlanks; ++i)
    {
        const runtime::VBlankStep step = machine->RunVBlank(runtime::Pads{});
        CHECK(step.running);
        second_audio = UpdateAudioHash(second_audio, machine->Audio());
    }
    CHECK(HashRam() == ref.ram_hash);
    CHECK(second_audio == ref.audio_hash);

    CHECK(StepToSnapshotBoundary(*machine));
    VerifySnapshotRules(*machine);
    VerifyPendingTransfer(*machine, ref.mid_snapshot);
    VerifyPendingReadback(*machine, video, ref.mid_snapshot);
    VerifyFailedCapture(*machine);
    VerifyInvalidChunks(*machine, reader);
    VerifySndSnapshotGuards(*machine, reader);
    psx::SnapshotWriter legacy(reader.Header().vsync_count);
    for (const auto& chunk : reader.Chunks())
    {
        if (chunk.id != psx::kChunkSceneOwners)
        {
            CHECK(legacy.AddChunk(chunk.id, chunk.data, chunk.version) == psx::SnapshotError::Ok);
        }
    }
    CHECK(machine->Restore(legacy.Finish()) == psx::SnapshotError::Ok);
    CHECK(machine->Restore(ref.mid_snapshot) == psx::SnapshotError::Ok);
    CHECK(machine->VSync() == ref.snapshot_vsync);
    if (const auto owners = reader.FindChunk(psx::kChunkSceneOwners))
    {
        std::vector<std::uint8_t> restored;
        psx::AppendSceneOwners(restored);
        CHECK(std::ranges::equal(owners->data, restored));
    }

    std::uint64_t restored_audio = ref.snapshot_audio_hash;
    const int remaining = kTotalVBlanks - static_cast<int>(ref.snapshot_vsync);
    for (int i = 0; i < remaining; ++i)
    {
        const runtime::VBlankStep step = machine->RunVBlank(runtime::Pads{});
        CHECK(step.running);
        restored_audio = UpdateAudioHash(restored_audio, machine->Audio());
    }
    CHECK(HashRam() == ref.ram_hash);
    CHECK(restored_audio == ref.audio_hash);
    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    CHECK(video.CaptureSnapshot(vram, gpu));
    CHECK((vram == ref.final_vram && gpu == ref.final_gpu));
    VerifyNoSteadyAllocs(*machine);

    VerifyFailedRestore(*machine, reader, ref.mid_snapshot);
}

void VerifyNoSteadyAllocs(runtime::Machine& machine)
{
    constexpr int kSteadyWindow = 120;
    s_alloc_count.store(0U, std::memory_order_relaxed);
    s_count_allocs.store(true, std::memory_order_release);
    // Prove the allocator is hooked before trusting a zero count in the replay.
    void* volatile probe = ::operator new(1U);
    ::operator delete(probe);
    const auto probe_allocs = s_alloc_count.exchange(0U, std::memory_order_relaxed);
    for (int i = 0; i < kSteadyWindow; ++i)
    {
        const runtime::VBlankStep step = machine.RunVBlank(runtime::Pads{});
        CHECK(step.running);
    }
    s_count_allocs.store(false, std::memory_order_release);
    CHECK(probe_allocs > 0U);
    const std::size_t steady_allocs = s_alloc_count.load(std::memory_order_relaxed);
    if (steady_allocs != 0U)
    {
        std::fprintf(stderr, "machine_test: %zu steady-state allocations over %d VBlanks\n",
                     steady_allocs, kSteadyWindow);
    }
    CHECK(steady_allocs == 0U);
}

void VerifyVideoExchange(psx::IVideo& cpu, psx::IVideo& display)
{
    cpu.DisplayEnable(true);
    cpu.DisplayArea(4, 8);
    cpu.SetDisplayMode({.horizontal_resolution = 2});
    cpu.DisplayHorizontalRange(600, 3160);
    cpu.SetAreaStart(1, 2);
    cpu.SetAreaEnd(255, 239);
    cpu.SetOffset(-1, 3);
    cpu.SetMask(1, 0);
    cpu.SetTextureWindow(7, 3, 5, 1);
    cpu.SetTexpageMode({.tex_x = 3, .bpp = 1, .dither = 1, .tex_flip_y = 1});
    constexpr std::uint32_t kPixels = 0x81237FFFU;
    cpu.LoadImage({4, 8, 2, 1}, &kPixels);

    std::vector<std::uint8_t> vram;
    std::vector<std::uint8_t> gpu;
    CHECK(cpu.CaptureSnapshot(vram, gpu));
    std::vector<std::uint8_t> restored_vram;
    std::vector<std::uint8_t> restored_gpu;
    for (auto* target : {&display, &cpu})
    {
        target->HardReset();
        CHECK(target->ValidateSnapshot(vram, gpu));
        CHECK(target->RestoreSnapshot(vram, gpu));
        CHECK(target->GetFrameInfo().display_w == 512);
        CHECK(target->CaptureSnapshot(restored_vram, restored_gpu));
        CHECK((restored_vram == vram && restored_gpu == gpu));
        vram.swap(restored_vram);
        gpu.swap(restored_gpu);
    }
    const auto registers = psx::GPURegisters::Decode(vram, gpu);
    CHECK((registers && registers->cur_tpage == 0x83U && registers->cur_twin == 0x0828E7C7U &&
           registers->tex_flip_y && registers->dither_flag && registers->set_mask));

    CHECK(!cpu.RestoreSnapshot(vram, {}));
    CHECK(cpu.CaptureSnapshot(restored_vram, restored_gpu));
    CHECK((restored_vram == vram && restored_gpu == gpu));
}

bool CheckBoundary(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video)
{
    VerifyFieldPacketSnapshot();
    VerifyResidentGPUTags(disc, game, video);
    VerifyNonGPUResidentPointers(disc, game, video);
    const auto cpu = psx::MakeHeadlessVideo();
    VerifyVideoExchange(*cpu, video);
    CHECK(runtime::test::CheckContinuation(disc, game, *cpu));
    CHECK(runtime::test::CheckContinuation(disc, game, video));
    RunResult run1;
    if (RunFreshMachine(disc, game, video, /*capture_mid=*/true, run1))
    {
        CHECK(!run1.mid_snapshot.empty());
        VerifyRestoreDeterminism(disc, game, video, run1);
    }

    std::printf("machine_test: passed (ram=%016llx audio=%016llx)\n",
                static_cast<unsigned long long>(run1.ram_hash),
                static_cast<unsigned long long>(run1.audio_hash));
    return true;
}

void VerifySoftwareRaster(psx::IVideo& video)
{
    video.HardReset();
    const auto pixel = [&video](std::int16_t x, std::int16_t y)
    {
        std::uint32_t pair{};
        video.StoreImage({x, y, 1, 1}, &pair);
        return core::ReadLe16(reinterpret_cast<const std::uint8_t*>(&pair));
    };

    // The translucent quad's shared diagonal must be blended exactly once.
    constexpr std::uint32_t kQuad[] = {0x2A0000F8, 0, 4, 0x40000, 0x40004};
    CHECK(video.PushPrim(kQuad, 5) == 5);
    CHECK((pixel(0, 0) == 15 && pixel(2, 2) == 15 && pixel(3, 3) == 15));
    CHECK(pixel(4, 4) == 0);

    // Texture index 1 in the first 4-bit texel samples the second entry in CLUT row 8.
    video.ClearImage({64, 0, 1, 1}, 8, 0, 0);
    video.ClearImage({1, 8, 1, 1}, 0, 248, 0);
    video.SetTexpageMode({.tex_x = 1});
    video.SetMask(1, 0);
    constexpr std::uint32_t kSprite[] = {0x6D000000, 0x100010, 0x02000000};
    CHECK(video.PushPrim(kSprite, 3) == 3);
    CHECK(pixel(16, 16) == 0x83E0);
    video.SetMask(0, 1);
    constexpr std::uint32_t kPoint[] = {0x68FF0000, 0x100010};
    CHECK(video.PushPrim(kPoint, 2) == 2);
    CHECK(pixel(16, 16) == 0x83E0);

    video.Reset();
    video.MoveImage({16, 16, 1, 1}, 17, 16);
    CHECK(pixel(17, 16) == 0x83E0);
    video.SetAreaEnd(3, 3);
    video.SetOffset(16, 16);
    CHECK(video.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(16, 16) == 0x83E0);
    CHECK(video.PushPrim(kQuad, 3) == 3);
}

// The software renderer must draw like Classic and carry a running game through snapshot and
// restore.
bool CheckSoftwareRenderer(psx::IDiscSource& disc, const runtime::Game& game,
                           psx::IVideo& /*gpu_video*/)
{
    CHECK(platform::InitHostPlatform());
    CHECK(platform::gfx::SoftwareRendering());
    psx::IVideo& video = platform::gfx::HostVideo();
    VerifySoftwareRaster(video);
    CHECK(runtime::test::CheckContinuation(disc, game, video));
    RunResult run;
    if (RunFreshMachine(disc, game, video, /*capture_mid=*/true, run))
    {
        CHECK(!run.mid_snapshot.empty());
        VerifyRestoreDeterminism(disc, game, video, run);
    }
    return true;
}

constexpr std::size_t kTitleEntry = 1U;
constexpr unsigned long kTitleExportAddress = 0x801D0C04UL;
constexpr int kTitleBootBudget = 658;

struct TitleTransfer
{
    const runtime::ProgramImage& image;
    std::uint32_t image_index;
    int native_slot;
};

std::optional<TitleTransfer> FindTitleTransfer(const runtime::OverlayRegistry& registry,
                                               const bof3::EmiTocEntry& entry)
{
    const auto* image = registry.Find(entry.load_arg, entry.first_word);
    if (image == nullptr || std::string_view(image->name) != "emi/etc/game/01")
    {
        return std::nullopt;
    }
    const auto index = registry.ImageIndex(*image);
    if (!index || std::cmp_greater_equal(*index, native_image_count))
    {
        return std::nullopt;
    }
    const int slot = native_images[*index].slot;
    if (slot < 0 || slot >= native_slot_count)
    {
        return std::nullopt;
    }
    return TitleTransfer{*image, *index, slot};
}

void CheckTitlePending(const runtime::Machine& machine, const TitleTransfer& title,
                       std::span<const std::uint8_t> payload)
{
    CHECK(!machine.Images().IsInstalled(title.image));
    CHECK(native_slot_current[title.native_slot] == -1);
    std::vector<std::uint8_t> rejected;
    CHECK(!machine.Images().CanSnapshot());
    CHECK(machine.Snapshot(rejected) == psx::SnapshotError::NotAtBoundary);
    CHECK(rejected.empty());
    const auto* guest = static_cast<const std::uint8_t*>(psx::HostPointer(title.image.destination));
    CHECK(guest != nullptr);
    if (guest != nullptr)
    {
        const auto copied = std::span(guest, payload.size());
        CHECK(std::ranges::equal(copied.first(psx::kSectorSize), payload.first(psx::kSectorSize)));
        CHECK(!std::ranges::equal(copied, payload));
    }
}

void CheckCancelledTitleTransfer(runtime::Machine& machine, const TitleTransfer& title,
                                 const bof3::EmiTocEntry& entry)
{
    auto* loader = bof3::EmiLoader::Active();
    CHECK((loader != nullptr && *bof3::NativeEmiStepPtr() != 0U));
    if (loader == nullptr)
    {
        return;
    }
    loader->ResetPending();
    CHECK(!machine.Images().PendingTransferImage());

    // Exercise the port hook with the final callback's arguments. The interrupted
    // game coroutine is not resumed here, so no additional CD data is delivered.
    constexpr auto kSectorBytes = static_cast<std::uint32_t>(psx::kSectorSize);
    const std::uint32_t tail_offset = ((entry.size - 1U) / kSectorBytes) * kSectorBytes;
    CHECK(loader->OnLoadEntry(entry.load_arg + tail_offset, entry.first_word,
                              entry.size - tail_offset) == 0);
    CHECK(!machine.Images().IsInstalled(title.image));
    CHECK(!machine.Images().PendingTransferImage());
    CHECK(native_slot_current[title.native_slot] == -1);
}

void CheckLoadedTitle(const runtime::Machine& machine, const TitleTransfer& title,
                      const bof3::EmiTocEntry& entry, std::span<const std::uint8_t> payload)
{
    CHECK(!machine.Images().PendingTransferImage());
    const bool native_slot_owns_title =
        std::cmp_equal(native_slot_current[title.native_slot], title.image_index);
    CHECK(native_slot_owns_title);
    if (native_slot_owns_title)
    {
        CHECK(native_slot_find(kTitleExportAddress, "GAME/01 entry", "machine_emi_test") !=
              nullptr);
    }
    const auto* copied = static_cast<const std::uint8_t*>(psx::HostPointer(entry.load_arg));
    CHECK((copied != nullptr && std::ranges::equal(payload, std::span(copied, payload.size()))));
}

enum class TitleRun : std::uint8_t
{
    Cancel,
    Complete,
};

bool RunTitleTransfer(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video,
                      const bof3::EmiTocEntry& entry, std::span<const std::uint8_t> payload,
                      TitleRun run)
{
    const auto machine = runtime::Machine::Create(disc, game, video);
    if (!machine)
    {
        return false;
    }
    const auto title = FindTitleTransfer(machine->Images(), entry);
    if (!title)
    {
        return false;
    }
    CHECK(native_slot_current[title->native_slot] == -1);
    bool saw_pending = false;
    bool saw_loading = false;
    for (int tick = 0; tick < kTitleBootBudget && machine->RunVBlank({}).running; ++tick)
    {
        saw_loading |= game.loading_title();
        if (machine->Images().PendingTransferImage() == title->image_index)
        {
            CheckTitlePending(*machine, *title, payload);
            saw_pending = true;
            if (run == TitleRun::Cancel)
            {
                CheckCancelledTitleTransfer(*machine, *title, entry);
                std::printf("machine_emi_test: reset pending GAME/01 at VBlank %llu\n",
                            static_cast<unsigned long long>(machine->VSync()));
                return true;
            }
        }
        if (machine->Images().IsInstalled(title->image))
        {
            CheckLoadedTitle(*machine, *title, entry, payload);
            std::printf("machine_emi_test: GAME/01 installed at VBlank %llu (%zu bytes)\n",
                        static_cast<unsigned long long>(machine->VSync()), payload.size());
            return saw_pending && saw_loading;
        }
    }
    std::fprintf(stderr, "machine_emi_test: GAME/01 did not reach the expected boundary\n");
    return false;
}

bool CheckRetailEmi(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video)
{
    if (game.loading_title == nullptr || !psx::VerifyDisc(disc, game.serial, game.boot_exe).ok)
    {
        return false;
    }
    const auto archive = disc.ReadFile("BIN/ETC/GAME.EMI");
    std::vector<bof3::EmiTocEntry> entries;
    if (!archive || !bof3::ParseEmiToc(*archive, entries) || entries.size() <= kTitleEntry)
    {
        return false;
    }
    const auto& entry = entries[kTitleEntry];
    if (entry.type != 0U || entry.size <= psx::kSectorSize || entry.size % psx::kSectorSize == 0U)
    {
        return false;
    }
    const auto payload = std::span(*archive).subspan(entry.data_offset, entry.size);
    CHECK(RunTitleTransfer(disc, game, video, entry, payload, TitleRun::Complete));
    CHECK(RunTitleTransfer(disc, game, video, entry, payload, TitleRun::Cancel));
    CHECK(RunTitleTransfer(disc, game, video, entry, payload, TitleRun::Complete));
    return true;
}

int RunMachineBoundaryTest(std::string_view mode)
{
    const char* env_disc = std::getenv("BOF3_DISC");
    if (env_disc == nullptr || env_disc[0] == '\0')
    {
        std::printf("machine_test: skipped (BOF3_DISC not set)\n");
        return kSkipExitCode;
    }
    const std::filesystem::path disc_path(env_disc);
    if (!std::filesystem::exists(disc_path))
    {
        std::printf("machine_test: skipped (disc not found: %s)\n", env_disc);
        return kSkipExitCode;
    }

    RegisterDefaultSndHooks();
    platform::SetHeadlessMode(true);
    psx::SetFastCdLoad(mode != "--emi");

    const runtime::Game& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{disc_path};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc)
    {
        std::fprintf(stderr, "machine_test: failed to locate boot exe '%s' in %s\n",
                     game.boot_exe != nullptr ? game.boot_exe : "", env_disc);
        return 1;
    }
    if (mode == "--emi" && disc->Cue().empty())
    {
        std::puts("machine_emi_test: skipped (BOF3_DISC must select a retail CUE or BIN)");
        return kSkipExitCode;
    }

    s_active_mode = mode;
    doctest::Context ctx;
    ctx.addFilter("test-case", "machine_test");
    const int rc = ctx.run();
    platform::ShutdownPlatform();
    return rc;
}

} // namespace
} // namespace runtime::test

TEST_CASE("machine_test")
{
    const char* env_disc = std::getenv("BOF3_DISC");
    CHECK(env_disc != nullptr);
    if (env_disc == nullptr)
    {
        return;
    }
    const runtime::Game& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{std::filesystem::path(env_disc)};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    CHECK(disc != nullptr);
    if (!disc)
    {
        return;
    }
    psx::IVideo& video = platform::gfx::DefaultVideo();
    const std::string_view mode = runtime::test::s_active_mode;
    if (mode == "--emi")
    {
        CHECK(runtime::test::CheckRetailEmi(*disc, game, video));
    }
    else if (mode == "--software")
    {
        CHECK(runtime::test::CheckSoftwareRenderer(*disc, game, video));
    }
    else if (mode == "--replay")
    {
        CHECK(runtime::test::CheckSchedules(*disc, game, video));
    }
    else
    {
        CHECK(runtime::test::CheckBoundary(*disc, game, video));
    }
}

namespace
{
int RunTest(int argc, char** argv)
{
    return runtime::test::RunMachineBoundaryTest(argc == 2 ? std::string_view(argv[1])
                                                           : std::string_view{});
}

const test_suite::Entry kEntry{"machine_test", RunTest};

} // namespace
