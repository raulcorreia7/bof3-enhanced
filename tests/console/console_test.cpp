#include "../test_util.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/kernel/kernel.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/psyq/kernel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace psx::test
{
namespace
{

class CFakeDisc final : public IDiscSource
{
public:
    explicit CFakeDisc(std::uint8_t tag) : m_tag(tag) {}

    std::optional<DiscFile> Find(std::string_view /*path*/) override { return std::nullopt; }

    bool ReadSector(std::uint32_t lba, std::uint8_t* out) override
    {
        std::memset(out, 0, kRawSectorSize);
        out[12] = 0x00U;
        out[13] = 0x02U;
        out[14] = static_cast<std::uint8_t>(lba & 0xFFU);
        out[15] = 0x02U;
        out[16] = m_tag;
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "dummy"; }

private:
    std::uint8_t m_tag = 0;
};

void OnTestCdCb(unsigned char status, unsigned char* result)
{
    if (result != nullptr)
    {
        *result = status;
    }
}

void TestIndependentCdDrives()
{
    CFakeDisc disc_a(0x11U);
    CFakeDisc disc_b(0x22U);

    CdDrive drive_a;
    CdDrive drive_b;
    drive_a.AttachDisc(disc_a);
    drive_b.AttachDisc(disc_b);

    const CdLocation loc_a{.minute = 0x00U, .second = 0x02U, .sector = 0x03U, .track = 0U};
    const CdLocation loc_b{.minute = 0x00U, .second = 0x02U, .sector = 0x09U, .track = 0U};
    CHECK(drive_a.ControlWrite(0x02U, reinterpret_cast<const std::uint8_t*>(&loc_a), nullptr) == 0);
    CHECK(drive_a.ControlWrite(0x15U, nullptr, nullptr) == 0);
    CHECK(drive_b.ControlWrite(0x02U, reinterpret_cast<const std::uint8_t*>(&loc_b), nullptr) == 0);
    CHECK(drive_b.ControlWrite(0x15U, nullptr, nullptr) == 0);

    std::array<std::uint8_t, CdDrive::kResultBytes> res_a{};
    std::array<std::uint8_t, CdDrive::kResultBytes> res_b{};
    CHECK(drive_a.ControlWrite(0x10U, nullptr, res_a.data()) == 0);
    CHECK(drive_b.ControlWrite(0x10U, nullptr, res_b.data()) == 0);

    CHECK((res_a[2] == 0x03U && res_a[4] == 0x11U));
    CHECK((res_b[2] == 0x09U && res_b[4] == 0x22U));

    // Zero-alloc snapshot buffer reuse check
    drive_a.SetSyncCallback(&OnTestCdCb);
    drive_a.SetReadyCallback(&OnTestCdCb);
    std::vector<std::uint8_t> snap;
    CHECK(drive_a.CaptureSnapshot(snap));
    const std::size_t cap = snap.capacity();
    CHECK(drive_a.CaptureSnapshot(snap));
    CHECK(snap.capacity() == cap);
    CHECK(drive_b.RestoreSnapshot(snap));
    CHECK(drive_b.Pos().sector == 0x03U);
    CHECK(drive_b.SyncCallback() == &OnTestCdCb);
    CHECK(drive_b.ReadyCallback() == &OnTestCdCb);

    // Negative / zero word counts must be rejected without unsigned wraparound
    std::array<std::uint32_t, 4> scratch{};
    CHECK(drive_a.GetSector(scratch.data(), -1) == -1);
    CHECK(drive_a.GetSector(scratch.data(), 0) == -1);
}

void TestIndependentMemoryCards()
{
    auto mc_a_owner = test_util::MakeOnHeap<MemoryCards>();
    auto mc_b_owner = test_util::MakeOnHeap<MemoryCards>();
    MemoryCards& mc_a = *mc_a_owner;
    MemoryCards& mc_b = *mc_b_owner;
    mc_a.Configure({});
    mc_b.Configure({});

    constexpr int kFlagCreat = 0x0200;
    const int fd = mc_a.Open("bu00:SAVE_A", (1 << 16) | kFlagCreat);
    CHECK(fd >= 0);
    const char payload[] = "ALPHA";
    CHECK(mc_a.Write(fd, payload, sizeof(payload)) == static_cast<std::int32_t>(sizeof(payload)));
    CHECK(mc_a.Close(fd) == 0);

    MemCardDirEntry entry{};
    CHECK(mc_a.FirstFile("bu00:*", entry));
    CHECK(std::string_view(entry.name.data()) == "SAVE_A");
    // mc_b must remain completely clean (zero cross-instance pollution).
    CHECK(!mc_b.FirstFile("bu00:*", entry));

    // Zero-alloc snapshot reuse check
    std::vector<std::uint8_t> snap;
    CHECK(mc_a.CaptureSnapshot(snap));
    const std::size_t cap = snap.capacity();
    CHECK(mc_a.CaptureSnapshot(snap));
    CHECK(snap.capacity() == cap);
    CHECK(mc_b.RestoreSnapshot(snap));
    CHECK(mc_b.FirstFile("bu00:*", entry));
    CHECK(std::string_view(entry.name.data()) == "SAVE_A");
}

int g_vsync_cb_hits = 0;

void OnTestVSyncCb()
{
    ++g_vsync_cb_hits;
}

void TestRandBackends()
{
    constexpr std::array<int, 6> kOriginal = {0, 21468, 9988, 22117, 3498, 16927};
    EventKernel original;
    CHECK(original.GetRngBackend() == RngBackend::Original);
    for (const int expected : kOriginal)
    {
        CHECK(original.NextRand() == expected);
    }

    // Modern uses true stateful xoshiro256++ seeded via SplitMix64 (advances all 4 state words).
    constexpr std::uint32_t kSeed = 0xFFFFFFFFU;
    EventKernel modern_a;
    EventKernel modern_b;
    modern_a.SetRngBackend(RngBackend::Modern);
    modern_b.SetRngBackend(RngBackend::Modern);
    modern_a.SetRandSeed(kSeed);
    modern_b.SetRandSeed(kSeed);
    const auto state_before = modern_a.XoshiroState();
    std::int64_t sum = 0;
    constexpr int kDraws = 4096;
    bool all_four_words_changed = true;
    for (int i = 0; i < kDraws; ++i)
    {
        const int a = modern_a.NextRand();
        const int b = modern_b.NextRand();
        CHECK(a == b);
        CHECK((a >= 0 && a <= 0x7FFF));
        sum += a;
    }
    const auto state_after = modern_a.XoshiroState();
    for (std::size_t i = 0; i < 4U; ++i)
    {
        all_four_words_changed = all_four_words_changed && (state_after[i] != state_before[i]);
    }
    CHECK(all_four_words_changed);
    const double mean = static_cast<double>(sum) / static_cast<double>(kDraws);
    CHECK((mean > 14000.0 && mean < 18500.0));

    // Switching back to Original leaves Original's LCG stream untouched.
    modern_a.SetRngBackend(RngBackend::Original);
    CHECK(modern_a.RandSeed() == kSeed);
    constexpr int kOriginalFirstFromMax = 15929;
    CHECK(modern_a.NextRand() == kOriginalFirstFromMax);

    modern_a.SetRngBackend(RngBackend::Modern);
    modern_a.Reset();
    CHECK((modern_a.GetRngBackend() == RngBackend::Modern && modern_a.RandSeed() == 0U));
    EventKernel zero_fresh;
    zero_fresh.SetRngBackend(RngBackend::Modern);
    CHECK(modern_a.NextRand() == zero_fresh.NextRand());
}

void TestRandSnapshots()
{
    constexpr std::size_t kLegacySnapshotBytes = 816U;
    constexpr std::size_t kV2SnapshotBytes = kLegacySnapshotBytes + (4U * sizeof(std::uint64_t));
    constexpr std::uint32_t kSeed = 0x12345678U;
    EventKernel kernel;
    kernel.SetRngBackend(RngBackend::Modern);
    kernel.SetRandSeed(kSeed);
    (void)kernel.NextRand();
    std::vector<std::uint8_t> captured;
    CHECK((kernel.CaptureVSyncSnapshot(captured) && captured.size() == kV2SnapshotBytes));
    if (captured.size() != kV2SnapshotBytes)
    {
        return;
    }
    std::array<std::uint8_t, kV2SnapshotBytes> snapshot{};
    std::memcpy(snapshot.data(), captured.data(), kV2SnapshotBytes);
    const int expected_next = kernel.NextRand();
    kernel.SetRngBackend(RngBackend::Original);
    kernel.SetRandSeed(0U);
    CHECK(kernel.RestoreVSyncSnapshot(captured));
    CHECK(kernel.GetRngBackend() == RngBackend::Modern);
    CHECK(kernel.NextRand() == expected_next);

    constexpr std::size_t kFlagsOffset = 48U;
    constexpr std::uint32_t kReservedBit = 1U << 6U;
    constexpr std::uint32_t kModernBit = 1U << 7U;
    auto reserved_flag = snapshot;
    std::memcpy(reserved_flag.data() + kFlagsOffset, &kReservedBit, sizeof(std::uint32_t));
    kernel.SetRngBackend(RngBackend::Original);
    CHECK(!kernel.RestoreVSyncSnapshot(reserved_flag));
    CHECK(kernel.GetRngBackend() == RngBackend::Original);
    auto canonical_modern = snapshot;
    canonical_modern[kFlagsOffset] = static_cast<std::uint8_t>(kModernBit);
    canonical_modern[kFlagsOffset + 1U] = 0U;
    canonical_modern[kFlagsOffset + 2U] = 0U;
    canonical_modern[kFlagsOffset + 3U] = 0U;
    CHECK(kernel.RestoreVSyncSnapshot(canonical_modern));
    CHECK(kernel.GetRngBackend() == RngBackend::Modern);

    // Legacy 816-byte snapshot with clear RNG flag restores cleanly into Original.
    constexpr std::size_t kSeedOffset = 56U;
    std::array<std::uint8_t, kLegacySnapshotBytes> clear_flags{};
    std::memcpy(clear_flags.data() + kSeedOffset, &kSeed, sizeof(kSeed));
    CHECK(kernel.RestoreVSyncSnapshot(clear_flags));
    CHECK(kernel.GetRngBackend() == RngBackend::Original);
    constexpr int kOriginalFirst = 2929;
    CHECK(kernel.NextRand() == kOriginalFirst);
}

void TestIndependentEventKernelsAndConsole()
{
    EventKernel k1;
    EventKernel k2;

    k1.ConsumeOneVBlank();
    k1.ConsumeOneVBlank();
    CHECK(k1.VSyncCount() == 2U);
    CHECK(k2.VSyncCount() == 0U);

    g_vsync_cb_hits = 0;
    CHECK(k1.VSyncCallback(&OnTestVSyncCb) == 0);
    const std::intptr_t prev_cb = k1.VSyncCallback(nullptr);
    CHECK(prev_cb == reinterpret_cast<std::intptr_t>(&OnTestVSyncCb));
    k1.VSyncCallback(&OnTestVSyncCb);
    k2.VBlank();
    CHECK(g_vsync_cb_hits == 0);
    k1.VBlank();
    CHECK(g_vsync_cb_hits == 1);

    const std::int32_t ev = k1.OpenEvent(HwVBLANK, EvSpTRAP, EvMdNOINTR, nullptr);
    CHECK((ev != -1 && k1.EnableEvent(ev) == 1));
    std::vector<std::uint8_t> vs_snap;
    CHECK(k1.CaptureVSyncSnapshot(vs_snap));
    const std::size_t cap = vs_snap.capacity();
    CHECK(k1.CaptureVSyncSnapshot(vs_snap));
    CHECK(vs_snap.capacity() == cap);
    CHECK(EventKernel::ValidateVSyncSnapshot(vs_snap));
    CHECK(k2.RestoreVSyncSnapshot(vs_snap));
    CHECK(k2.VSyncCount() == 2U);
    k2.VBlank();
    CHECK(g_vsync_cb_hits == 2);
    CHECK(k2.CloseEvent(ev) == 1);

    // Console owns all hardware subsystems cleanly and supports binding/unbinding.
    auto c1_owner = test_util::MakeOnHeap<Console>();
    Console& c1 = *c1_owner;
    c1.Init();
    Console* prev = SetActiveConsole(&c1);
    CHECK(ActiveConsole() == &c1);
    c1.SoftReset();
    c1.Shutdown();
    SetActiveConsole(prev);
}

void CheckBackendEncounterVariety(RngBackend backend)
{
    constexpr int kFormationBuckets = 16;
    constexpr int kWeightedBuckets = 8;
    constexpr int kDraws = 512;
    constexpr int kLow4Mask = 0xF;
    constexpr int kLow6Mask = 0x3F;
    constexpr std::array<int, kWeightedBuckets> kWeights = {16, 12, 12, 8, 8, 4, 2, 2};
    EventKernel kernel;
    kernel.SetRngBackend(backend);
    kernel.SetRandSeed(0x13579BDFU);
    std::array<bool, kFormationBuckets> seen_formations{};
    std::array<bool, kWeightedBuckets> seen_weighted{};
    for (int i = 0; i < kDraws; ++i)
    {
        seen_formations[static_cast<std::size_t>(kernel.NextRand() & kLow4Mask)] = true;
        int roll = kernel.NextRand() & kLow6Mask;
        for (std::size_t idx = 0U; idx < kWeights.size(); ++idx)
        {
            if (roll < kWeights[idx])
            {
                seen_weighted[idx] = true;
                break;
            }
            roll -= kWeights[idx];
        }
    }
    for (const bool hit : seen_formations)
    {
        CHECK(hit);
    }
    for (const bool hit : seen_weighted)
    {
        CHECK(hit);
    }
}

void CheckLaunchSeedsVaryEncounterRolls(RngBackend backend)
{
    constexpr int kSeedCount = 16;
    constexpr int kLow4Mask = 0xF;
    constexpr int kLow6Mask = 0x3F;
    constexpr std::uint32_t kSeedBase = 0x10203040U;
    constexpr std::uint32_t kSeedStep = 0x9E3779B9U;
    std::array<bool, kLow4Mask + 1> seen_first_formation{};
    std::array<bool, kLow6Mask + 1> seen_first_weighted{};
    int distinct_formations = 0;
    int distinct_weighted = 0;
    for (int i = 0; i < kSeedCount; ++i)
    {
        EventKernel kernel;
        kernel.SetRngBackend(backend);
        kernel.SetRandSeed(kSeedBase + (static_cast<std::uint32_t>(i) * kSeedStep));
        const auto f_idx = static_cast<std::size_t>(kernel.NextRand() & kLow4Mask);
        const auto w_idx = static_cast<std::size_t>(kernel.NextRand() & kLow6Mask);
        if (!seen_first_formation[f_idx])
        {
            seen_first_formation[f_idx] = true;
            ++distinct_formations;
        }
        if (!seen_first_weighted[w_idx])
        {
            seen_first_weighted[w_idx] = true;
            ++distinct_weighted;
        }
    }
    CHECK(distinct_formations >= 4);
    CHECK(distinct_weighted >= 6);
}

void TestEncounterRollVarietyAndSeeding()
{
    CheckBackendEncounterVariety(RngBackend::Original);
    CheckBackendEncounterVariety(RngBackend::Modern);
    CheckLaunchSeedsVaryEncounterRolls(RngBackend::Original);
    CheckLaunchSeedsVaryEncounterRolls(RngBackend::Modern);
}

int g_cross_closed_runs = 0;
int g_self_closed_runs = 0;
std::int32_t g_self_close_handle = 0;

std::int32_t CrossClosedWorker()
{
    ++g_cross_closed_runs;
    ChangeTh(0);
    return 0;
}

std::int32_t SelfClosingWorker()
{
    ++g_self_closed_runs;
    CloseTh(g_self_close_handle);
    ChangeTh(0);
    return 0;
}

void WorkerPoolAndCloseThMain()
{
    constexpr int kCycles = 128;
    // Cross-close and self-close churn far beyond the 4-slot worker pool capacity.
    for (int i = 0; i < kCycles; ++i)
    {
        const std::int32_t th = OpenTh(CrossClosedWorker, 0U, 0U);
        CHECK(th != -1);
        CHECK(ChangeTh(th) == 1);
        CHECK(CloseTh(th) == 1);

        const std::int32_t self_th = OpenTh(SelfClosingWorker, 0U, 0U);
        CHECK(self_th != -1);
        g_self_close_handle = self_th;
        CHECK(ChangeTh(self_th) == 1);
    }

    // All 4 worker slots live concurrently, run in round-robin, then closed and reused.
    std::array<std::int32_t, 4> batch{};
    for (std::int32_t& h : batch)
    {
        h = OpenTh(CrossClosedWorker, 0U, 0U);
        CHECK(h != -1);
    }
    for (const std::int32_t h : batch)
    {
        CHECK(ChangeTh(h) == 1);
    }
    for (const std::int32_t h : batch)
    {
        CHECK(CloseTh(h) == 1);
    }
    const std::int32_t reused = OpenTh(CrossClosedWorker, 0U, 0U);
    CHECK(reused != -1);
    CHECK(ChangeTh(reused) == 1);
    CHECK(CloseTh(reused) == 1);
    psx::YieldAtVSync();
}

void TestWorkerCoroutinePoolAndCloseThReclaim()
{
    auto console = std::make_unique<Console>();
    console->Init();
    Console* const prev = ActiveConsole();
    SetActiveConsole(console.get());

    g_cross_closed_runs = 0;
    g_self_closed_runs = 0;
    g_self_close_handle = 0;
    psx::StartGame(WorkerPoolAndCloseThMain);
    psx::ResumeGame();
    psx::ShutdownKernel();

    CHECK(g_cross_closed_runs == 133);
    CHECK(g_self_closed_runs == 128);
    SetActiveConsole(prev);
}

} // namespace

int RunConsoleTest()
{
    TestIndependentCdDrives();
    TestIndependentMemoryCards();
    TestRandBackends();
    TestRandSnapshots();
    TestEncounterRollVarietyAndSeeding();
    TestIndependentEventKernelsAndConsole();
    TestWorkerCoroutinePoolAndCloseThReclaim();
    return 0;
}

} // namespace psx::test
