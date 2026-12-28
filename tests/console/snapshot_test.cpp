#include "console/bus/address_space.h"
#include "console/cdrom/cd.h"
#include "console/gpu/video.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"
#include "console/snapshot.h"

#include "base/memory/scratch_arena.h"
#include "features/rewind/rewind.h"
#include "features/rewind/snapshot_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <span>
#include <utility>
#include <vector>

namespace psx::test
{
using runtime::Lz4DeltaCodec;
using runtime::RewindBuffer;
using runtime::RewindConfig;
using runtime::XorRleDecode;
using runtime::XorRleEncode;

namespace
{

std::vector<std::uint8_t> MakeBytes(std::size_t n, std::uint32_t s)
{
    std::vector<std::uint8_t> out(n);
    for (std::uint8_t& b : out)
    {
        s = (s * 1664525U) + 1013904223U;
        b = static_cast<std::uint8_t>(s >> 24U);
    }
    return out;
}

void TestGPURegisters()
{
    // GPUS v1 with a negative drawing offset, reversed corners and alternating flags.
    const std::vector<std::uint8_t> bytes{4, 0, 0,  0, 5, 0,   0,   0,   64,  1,   0,   0,    240,
                                          0, 0, 0,  0, 1, 0,   0,   255, 255, 255, 255, 7,    0,
                                          0, 0, 80, 0, 0, 0,   90,  0,   0,   0,   8,   0,    0,
                                          0, 9, 0,  0, 0, 255, 255, 0,   0,   24,  1,   0x55, 0};
    const std::vector<std::uint8_t> vram(kCanonicalVRAMBytes);
    const auto state = GPURegisters::Decode(vram, bytes);
    CHECK(state.has_value());
    if (!state)
    {
        return;
    }
    CHECK((state->disp_x == 4 && state->disp_w == 320 && state->disp_h == 240));
    CHECK((state->draw_offset_x == -1 && state->draw_offset_y == 7));
    CHECK((state->area_start_x == 80 && state->area_end_x == 8));
    CHECK((state->cur_twin == 0xFFFFU && state->cur_tpage == 0x118U));
    CHECK((state->disp_on && !state->display_rgb24 && state->tex_flip_x && !state->tex_flip_y));
    CHECK((state->dither_flag && !state->set_mask && state->check_mask));
    std::vector<std::uint8_t> encoded;
    CHECK(state->Encode(encoded));
    CHECK(encoded == bytes);
    if (!encoded.empty())
    {
        encoded.back() = 1U;
        CHECK(!GPURegisters::Decode(vram, encoded));
    }
}

void TestCorruption(const std::vector<std::uint8_t>& blob, SnapshotReader& r)
{
    auto bad_magic = blob;
    auto legacy_v1 = blob;
    auto bad_crc = blob;
    auto bad_payload = blob;
    auto trailing = blob;
    auto dup = blob;
    if (bad_magic.empty() || legacy_v1.size() < 32U || bad_crc.size() < 32U ||
        bad_payload.empty() || trailing.empty() || dup.size() < 112U)
    {
        CHECK(false);
        return;
    }
    bad_magic.front() ^= 1U;
    const std::uint32_t legacy_crc = 0U;
    std::memcpy(legacy_v1.data() + 28U, &legacy_crc, 4U);
    bad_crc[28U] ^= 1U;
    bad_payload.back() ^= 0xFFU;
    trailing.push_back(0xAAU);
    std::memcpy(dup.data() + 108U, kChunkRam.bytes.data(), 4U);
    CHECK((r.Header().payload_crc32 != 0U &&
           SnapshotReader::Open(legacy_v1, r) == SnapshotError::Ok &&
           SnapshotReader::Open(bad_crc, r) == SnapshotError::InvalidPayload &&
           SnapshotReader::Open(bad_payload, r) == SnapshotError::InvalidPayload &&
           SnapshotReader::Open(std::span<const std::uint8_t>(blob).first(31U), r) ==
               SnapshotError::TruncatedHeader &&
           SnapshotReader::Open(bad_magic, r) == SnapshotError::BadMagic &&
           SnapshotReader::Open(trailing, r) == SnapshotError::TrailingData &&
           SnapshotReader::Open(std::span<const std::uint8_t>(blob).first(blob.size() - 10U), r) ==
               SnapshotError::TruncatedChunk &&
           SnapshotReader::Open(dup, r) == SnapshotError::DuplicateChunk));
}

void TestSnapshotCrc32Compatibility()
{
    constexpr std::array<std::uint8_t, 9> kDigits{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    // zlib CRC-32 of each TEST header and digit prefix, covering every tail length.
    constexpr std::array<std::uint32_t, kDigits.size()> kExpected{
        0x44E17B5BU, 0x0D1F6C09U, 0xD58DF693U, 0xEEFDBDBFU, 0x0217A18BU,
        0x1BB112C6U, 0xA15847FDU, 0xB747E6CFU, 0x01CD3401U};
    for (std::size_t i = 0U; i < kDigits.size(); ++i)
    {
        SnapshotWriter writer;
        const auto prefix = std::span(kDigits).first(i + 1U);
        CHECK(writer.AddChunk(MakeChunkID('T', 'E', 'S', 'T'), prefix, 1U) == SnapshotError::Ok);
        const auto bytes = writer.Finish();
        SnapshotReader reader;
        CHECK((SnapshotReader::Open(bytes, reader) == SnapshotError::Ok &&
               reader.Header().payload_crc32 == kExpected[i]));
    }
}

void TestChunksAndCorruption()
{
    struct ImgsPod
    {
        std::uint32_t entry = 7U;
        std::uint32_t count = 3U;
    };

    const std::array<ChunkID, 9> ids = {kChunkRam, kChunkScratch, kChunkVRAM,  kChunkGPU, kChunkSPU,
                                        kChunkCd,  kChunkKernel,  kChunkCoros, kChunkMeta};
    SnapshotWriter w(123456789ULL, 5U);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto p = MakeBytes(64U + (i * 37U), static_cast<std::uint32_t>(100U + i));
        CHECK(w.AddChunk(ids[i], p, static_cast<std::uint32_t>(i + 1U)) == SnapshotError::Ok);
    }
    CHECK(w.AddPod(kChunkImages, ImgsPod{}, 2U) == SnapshotError::Ok);
    const auto blob = w.Finish();
    SnapshotReader r;
    ImgsPod pod{};
    std::uint32_t ver = 0;
    CHECK((SnapshotReader::Open(blob, r) == SnapshotError::Ok &&
           r.Header().vsync_count == 123456789ULL && r.Chunks().size() == 10U &&
           r.ReadPod(kChunkImages, pod, &ver) && ver == 2U && pod.entry == 7U && pod.count == 3U));
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const auto want = MakeBytes(64U + (i * 37U), static_cast<std::uint32_t>(100U + i));
        const auto v = r.FindChunk(ids[i]);
        CHECK((v && v->data.size() == want.size() &&
               std::memcmp(v->data.data(), want.data(), want.size()) == 0));
    }
    TestCorruption(blob, r);

    // Explicit skip_crc writes zero CRC header for in-memory rewind; default keeps CRC32.
    std::vector<std::uint8_t> storage(blob.size() + 64U);
    SnapshotWriter in_place(77ULL, 0U);
    in_place.AttachBuffer(storage);
    CHECK(in_place.AddChunk(kChunkRam, MakeBytes(128U, 99U)) == SnapshotError::Ok);
    const auto skip_view = in_place.FinishInPlace(true);
    SnapshotReader skip_reader;
    CHECK((SnapshotReader::Open(skip_view, skip_reader) == SnapshotError::Ok &&
           skip_reader.Header().payload_crc32 == 0U));
    const auto crc_view = in_place.FinishInPlace();
    SnapshotReader crc_reader;
    CHECK((SnapshotReader::Open(crc_view, crc_reader) == SnapshotError::Ok &&
           crc_reader.Header().payload_crc32 != 0U));
    std::vector<std::uint8_t> tampered(crc_view.begin(), crc_view.end());
    CHECK(!tampered.empty());
    if (!tampered.empty())
    {
        tampered.back() ^= 0xFFU;
        CHECK(SnapshotReader::Open(tampered, crc_reader) == SnapshotError::InvalidPayload);
    }
}

void TestXorRle()
{
    auto rt = [](std::span<const std::uint8_t> a, std::span<const std::uint8_t> b)
    {
        std::vector<std::uint8_t> d;
        std::vector<std::uint8_t> o;
        CHECK((XorRleEncode(a, b, d) && d.size() <= a.size() + 5U && XorRleDecode(a, d, o) &&
               std::memcmp(o.data(), b.data(), b.size()) == 0 && XorRleDecode(b, d, o) &&
               std::memcmp(o.data(), a.data(), a.size()) == 0));
        return d.size();
    };
    constexpr std::size_t kFrame = std::size_t{3} * 1024U * 1024U;
    const auto base = MakeBytes(kFrame, 1337U);
    auto sparse = base;
    for (std::size_t i = 0; i < 500U; ++i)
    {
        sparse[(i * 4093U) + 17U] ^= 0x5AU;
    }
    CHECK((rt(base, base) == 5U && rt(base, sparse) < kFrame / 20U));
    (void)rt(MakeBytes(8192U, 101U), MakeBytes(8192U, 202U));
    {
        const std::vector<std::uint8_t> word_base(128U, 0x11U);
        auto word_target = word_base;
        for (std::size_t i = 3U; i < 40U; ++i)
        {
            word_target[i] = static_cast<std::uint8_t>(0xA0U + i);
        }
        // Unaligned 7-byte interior match exercises FindNextZeroRun break after word scan.
        for (std::size_t i = 20U; i < 27U; ++i)
        {
            word_target[i] = word_base[i];
        }
        (void)rt(word_base, word_target);
    }
    const std::vector<std::uint8_t> s(4U, 0U);
    std::vector<std::uint8_t> o;
    CHECK((!XorRleEncode(s, std::vector<std::uint8_t>(5U, 0U), o) &&
           !XorRleDecode(s, std::array<std::uint8_t, 2>{0x7FU, 0x01U}, o) &&
           !XorRleDecode(s, std::array<std::uint8_t, 1>{0x07U}, o) &&
           !XorRleDecode(s, std::array<std::uint8_t, 3>{0x83U, 0xAAU, 0xBBU}, o)));
}

void RunRewind(std::size_t budget, std::size_t pushes, bool evict)
{
    RewindBuffer buf(RewindConfig{.max_memory_bytes = budget, .keyframe_interval = 4U});
    std::vector<std::vector<std::uint8_t>> hist;
    auto frame = MakeBytes(4096U, 55U);
    for (std::size_t i = 0; i < pushes; ++i)
    {
        frame[(i * 97U) % 4096U] ^= static_cast<std::uint8_t>((i + 1U) * 13U);
        hist.push_back(frame);
        CHECK((buf.Push(1000ULL + i, frame) && buf.MemoryBytes() <= budget));
    }
    const std::size_t kept = buf.Size();
    CHECK((evict ? (kept >= 5U && kept < pushes && buf.GopCount() >= 2U)
                 : (kept == pushes && buf.GopCount() == 4U && buf.MemoryBytes() < pushes * 2048U)));
    std::uint64_t vs = 0;
    for (std::size_t k = 0; k < kept; ++k)
    {
        const std::size_t idx = pushes - 1U - k;
        CHECK((buf.Pop(vs, frame) && vs == 1000ULL + idx && frame == hist[idx]));
    }
    CHECK((!buf.CanRewind() && buf.MemoryBytes() == 0U));
    buf.Clear();
    CHECK(buf.AllocatedBytes() == 0U);
    CHECK(core::memory::SharedScratchUserCount() == 0U);
}

void TestRewindBudgetEvictsOldestGops()
{
    RewindBuffer buf({.max_memory_bytes = 65536U, .keyframe_interval = 3U});
    std::vector<std::vector<std::uint8_t>> frames;
    auto frame = MakeBytes(4096U, 55U);
    for (std::size_t i = 0; i < 9U; ++i)
    {
        frame[i] ^= 0x5AU;
        frames.push_back(frame);
        CHECK(buf.Push(1000ULL + i, frame));
    }
    CHECK((buf.Size() == 9U && buf.GopCount() == 3U));
    const auto stored = buf.MemoryBytes();
    buf.SetMemoryBudget(131072U);
    CHECK((buf.Size() == frames.size() && buf.MemoryBytes() == stored));
    buf.SetMemoryBudget(stored / 2U);
    CHECK((buf.MemoryBudgetBytes() == stored / 2U && buf.MemoryBytes() <= stored / 2U));
    CHECK((buf.Size() == 3U && buf.GopCount() == 1U));
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> decoded;
    for (std::size_t i = 0; i < buf.Size(); ++i)
    {
        CHECK(buf.PeekAt(i, vsync, decoded));
        CHECK((vsync == 1006ULL + i && decoded == frames[i + 6U]));
    }
    CHECK(buf.Push(1009U, frame));
    CHECK((buf.PeekAt(buf.Size() - 1U, vsync, decoded) && vsync == 1009U && decoded == frame));
}

void TestRewindBudgetRekeysLatest()
{
    RewindBuffer buf({.max_memory_bytes = 65536U, .keyframe_interval = 16U});
    auto frame = MakeBytes(4096U, 55U);
    for (std::size_t i = 0; i < 9U; ++i)
    {
        frame[i] ^= 0x5AU;
        CHECK(buf.Push(1000ULL + i, frame));
    }
    CHECK((buf.GopCount() == 1U && buf.MemoryBytes() > frame.size()));
    buf.SetMemoryBudget(frame.size());
    CHECK((buf.Size() == 1U && buf.GopCount() == 1U && buf.MemoryBytes() <= frame.size()));
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> decoded;
    CHECK((buf.PeekAt(0U, vsync, decoded) && vsync == 1008U && decoded == frame));
    frame[0] ^= 0x5AU;
    CHECK(buf.Push(1009U, frame));
    CHECK((buf.Pop(vsync, decoded) && vsync == 1009U && decoded == frame));
    CHECK(buf.Push(1010U, frame));
    buf.SetMemoryBudget(1U);
    CHECK((buf.Size() == 0U && buf.MemoryBytes() == 0U && buf.MemoryBudgetBytes() == 1U));
}

void TestLz4DeltaCodec()
{
    Lz4DeltaCodec codec;
    constexpr std::size_t kFrame = std::size_t{256U} * 1024U;
    const auto base = MakeBytes(kFrame, 42U);
    auto sparse = base;
    for (std::size_t i = 0; i < 64U; ++i)
    {
        sparse[(i * 1021U) + 13U] ^= 0xA5U;
    }
    std::vector<std::uint8_t> encoded;
    std::vector<std::uint8_t> decoded;
    CHECK(codec.Encode(base, sparse, encoded));
    CHECK(encoded.size() < kFrame / 20U);
    CHECK(encoded.capacity() <= encoded.size() * 2U);
    CHECK(codec.Decode(base, encoded, decoded));
    CHECK(decoded == sparse);

    std::vector<std::uint8_t> identical;
    CHECK(codec.Encode(base, base, identical));
    CHECK(identical.size() < kFrame / 100U);
    CHECK(identical.capacity() <= identical.size() * 2U);
    CHECK(codec.Decode(base, identical, decoded));
    CHECK(decoded == base);

    const std::vector<std::uint8_t> wrong_sz(kFrame - 1U, 0U);
    std::vector<std::uint8_t> bad_out;
    CHECK(!codec.Encode(base, wrong_sz, bad_out));
    const std::array<std::uint8_t, 3> too_short = {0U, 0U, 0U};
    CHECK(!codec.Decode(base, too_short, decoded));
    if (encoded.empty())
    {
        CHECK(!encoded.empty());
        return;
    }
    auto bad_hdr = encoded;
    bad_hdr[0] ^= 0xFFU;
    CHECK(!codec.Decode(base, bad_hdr, decoded));

    const std::array<std::uint8_t, 5> huge_lz4 = {0xFFU, 0xFFU, 0xFFU, 0x7FU, 0x00U};
    std::vector<std::uint8_t> raw_out;
    CHECK(!Lz4DeltaCodec::Decompress(huge_lz4, raw_out));
}
}

void TestGameLoopSiteDetection()
{
    constexpr std::uint8_t kMainSite = 1U;
    constexpr std::uint8_t kTitleSite = 5U;
    constexpr std::uint8_t kGameLoopSite = 7U;
    CHECK(psx::IsGameLoopSites({kMainSite, kGameLoopSite, 0U, 0U, 0U, 0U, 0U, 0U}));
    CHECK(psx::IsGameLoopSites({kMainSite, 0U, kGameLoopSite, 0U, 0U, 0U, 0U, 0U}));
    CHECK(psx::IsGameLoopSites({kMainSite, 0U, 0U, 0U, 0U, 0U, 0U, kGameLoopSite}));
    CHECK(!psx::IsGameLoopSites({0U, kGameLoopSite, 0U, 0U, 0U, 0U, 0U, 0U}));
    CHECK(!psx::IsGameLoopSites({kMainSite, kTitleSite, 0U, 0U, 0U, 0U, 0U, 0U}));
    CHECK(!psx::IsGameLoopSites({kMainSite, kGameLoopSite, kGameLoopSite, 0U, 0U, 0U, 0U, 0U}));
    CHECK(!psx::IsGameLoopSites({kMainSite, kGameLoopSite, kTitleSite, 0U, 0U, 0U, 0U, 0U}));
    CHECK(!psx::IsGameLoopSites({kMainSite, 0U, 0U, 0U, 0U, 0U, 0U, 0U}));
}

void TestRewindTruncateAcrossGopsAndSmallBudget()
{
    RewindBuffer buf({.max_memory_bytes = 65536U, .keyframe_interval = 3U});
    std::vector<std::vector<std::uint8_t>> frames;
    auto frame = MakeBytes(4096U, 71U);
    for (std::size_t i = 0; i < 10U; ++i)
    {
        frame[(i * 131U) % 4096U] ^= static_cast<std::uint8_t>(i + 1U);
        frames.push_back(frame);
        CHECK(buf.Push(2000ULL + i, frame));
    }
    CHECK((buf.Size() == 10U && buf.GopCount() == 4U));
    buf.TruncateTo(5U);
    CHECK((buf.Size() == 5U && buf.GopCount() == 2U));
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> decoded;
    for (std::size_t i = 0; i < 5U; ++i)
    {
        CHECK((buf.PeekAt(i, vsync, decoded) && vsync == 2000ULL + i && decoded == frames[i]));
    }
    frame[0] ^= 0x33U;
    CHECK(buf.Push(2005U, frame));
    CHECK((buf.Pop(vsync, decoded) && vsync == 2005U && decoded == frame));

    RewindBuffer tight({.max_memory_bytes = 12000U, .keyframe_interval = 16U});
    auto noisy = MakeBytes(4096U, 17U);
    for (std::size_t i = 0; i < 12U; ++i)
    {
        for (std::size_t j = 0; j < 2048U; ++j)
        {
            noisy[(j * 2U) + (i & 1U)] = static_cast<std::uint8_t>((j * 37U + i * 19U) & 0xFFU);
        }
        CHECK(tight.Push(3000ULL + i, noisy));
    }
    CHECK((tight.Size() >= 2U && tight.MemoryBytes() <= 12000U));
}

void AllowedVSyncHandler() {}

void UnregisteredVSyncHandler() {}

std::int32_t AllowedEventHandler()
{
    return 0;
}

std::int32_t UnregisteredEventHandler()
{
    return 0;
}

void AllowedCdHandler([[maybe_unused]] unsigned char intr, [[maybe_unused]] unsigned char* res) {}

void UnregisteredCdHandler([[maybe_unused]] unsigned char intr, [[maybe_unused]] unsigned char* res)
{
}

template <typename T>
void WritePodField(std::vector<std::uint8_t>& bytes, std::size_t offset, T value)
{
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void TestEventKernelSnapshotGuards()
{
    constexpr std::uint32_t kOobIrqBit = 1U << static_cast<unsigned>(EventKernel::kIrqCount);
    constexpr auto kOobPending = static_cast<std::uint32_t>(EventKernel::kPendingCap + 1U);
    EventKernel kernel;
    kernel.VSyncCallback(&AllowedVSyncHandler);
    CHECK(kernel.OpenEvent(0xF0000001U, 0x0002U, 0x1000, &AllowedEventHandler) != -1);
    std::vector<std::uint8_t> base;
    CHECK((kernel.CaptureVSyncSnapshot(base) && EventKernel::ValidateVSyncSnapshot(base)));

    const std::uint32_t bad_cb = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(&UnregisteredVSyncHandler)));
    const std::uint32_t bad_ev = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(&UnregisteredEventHandler)));
    const std::uint32_t ram_ptr = kRamBase + 0x100U;
    CHECK((bad_cb != 0U && bad_ev != 0U));

    const std::size_t pod_end = base.size() - (4U * sizeof(std::uint64_t));
    const std::size_t irq0 =
        pod_end - ((static_cast<std::size_t>(EventKernel::kIrqCount) + EventKernel::kDmaChCount) *
                   sizeof(std::uint32_t));
    const std::size_t dma0 = pod_end - (EventKernel::kDmaChCount * sizeof(std::uint32_t));
    const std::array<std::pair<std::size_t, std::uint32_t>, 11> invalid_patches{{
        {28U, kOobPending},
        {32U, kOobIrqBit},
        {32U, 0xFFFFFFFFU},
        {36U, kOobIrqBit},
        {40U, kOobIrqBit},
        {44U, 1U << EventKernel::kDmaChCount},
        {52U, bad_cb},
        {52U, ram_ptr},
        {76U, bad_ev},
        {irq0, bad_cb},
        {dma0, bad_cb},
    }};
    for (const auto& [offset, value] : invalid_patches)
    {
        auto bad = base;
        WritePodField(bad, offset, value);
        CHECK((!EventKernel::ValidateVSyncSnapshot(bad) && !kernel.RestoreVSyncSnapshot(bad)));
    }
    CHECK(kernel.RestoreVSyncSnapshot(base));
}

void TestCdCallbackAllowlists()
{
    CdDrive drive;
    drive.SetSyncCallback(&AllowedCdHandler);
    drive.SetReadyCallback(&AllowedCdHandler);
    std::vector<std::uint8_t> cd_snap;
    CHECK(drive.CaptureSnapshot(cd_snap));
    CHECK(CdDrive::ValidateSnapshot(cd_snap));

    const std::uint32_t bad_cd_cb = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(&UnregisteredCdHandler)));
    const std::uint32_t guest_ram_ptr = kRamBase + 0x200U;
    CHECK(bad_cd_cb != 0U);
    constexpr std::size_t kCdTailWords = 8U;
    const std::size_t sync_off = cd_snap.size() - (kCdTailWords * sizeof(std::uint32_t));
    const std::size_t ready_off = sync_off + sizeof(std::uint32_t);
    for (const auto& [off, val] : std::array<std::pair<std::size_t, std::uint32_t>, 3>{
             {{sync_off, bad_cd_cb}, {ready_off, bad_cd_cb}, {sync_off, guest_ram_ptr}}})
    {
        auto bad = cd_snap;
        WritePodField(bad, off, val);
        CHECK(!CdDrive::ValidateSnapshot(bad));
        CHECK(!drive.RestoreSnapshot(bad));
    }
}

int RunSnapshotTest()
{
    TestGameLoopSiteDetection();
    TestSnapshotCrc32Compatibility();

    TestGPURegisters();
    TestChunksAndCorruption();
    TestEventKernelSnapshotGuards();
    TestCdCallbackAllowlists();
    TestXorRle();
    TestLz4DeltaCodec();
    RunRewind(std::size_t{1024} * 1024U, 14U, false);
    RunRewind(10000U, 30U, true);
    TestRewindBudgetEvictsOldestGops();
    TestRewindBudgetRekeysLatest();
    TestRewindTruncateAcrossGopsAndSmallBudget();
    return 0;
}
}
