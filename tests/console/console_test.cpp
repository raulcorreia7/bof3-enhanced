#include "console/bus/console.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"
#include "console/psyq/kernel.h"

#include "../test_util.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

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

    CHECK(res_a[2] == 0x03U && res_a[4] == 0x11U);
    CHECK(res_b[2] == 0x09U && res_b[4] == 0x22U);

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

void TestXoshiroMixBackend()
{
    // Independent vectors from SplitMix64-seeded xoshiro256++ first outputs,
    // taken over the advancing LCG seeds from 0xFFFFFFFF.
    constexpr std::uint32_t kSeed = 0xFFFFFFFFU;
    constexpr std::array<int, 4> kXoshiroMix = {11449, 10231, 28029, 273};
    EventKernel xoshiro;
    xoshiro.SetRngBackend(RngBackend::XoshiroMix);
    xoshiro.SetRandSeed(kSeed);
    for (const int expected : kXoshiroMix)
    {
        CHECK(xoshiro.NextRand() == expected);
    }
    constexpr int kOriginalFifth = 8713;
    xoshiro.SetRngBackend(RngBackend::Original);
    CHECK(xoshiro.NextRand() == kOriginalFifth);

    xoshiro.SetRngBackend(RngBackend::XoshiroMix);
    xoshiro.Reset();
    CHECK(xoshiro.GetRngBackend() == RngBackend::XoshiroMix && xoshiro.RandSeed() == 0U);
    constexpr int kXoshiroFirstFromZero = 18122;
    CHECK(xoshiro.NextRand() == kXoshiroFirstFromZero);
    // The draw position is shared: the next permuted (now xoshiro256++) and original rolls are
    // the second and third values of their from-zero sequences.
    xoshiro.SetRngBackend(RngBackend::Permuted);
    constexpr int kXoshiroSecondFromZero = 1677;
    CHECK(xoshiro.NextRand() == kXoshiroSecondFromZero);
    xoshiro.SetRngBackend(RngBackend::Original);
    constexpr int kOriginalThirdFromZero = 9988;
    CHECK(xoshiro.NextRand() == kOriginalThirdFromZero);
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

    // Independent vectors from SplitMix64-seeded xoshiro256++ (replaces legacy PCG mix).
    constexpr std::uint32_t kSeed = 0xFFFFFFFFU;
    constexpr std::array<int, 4> kPermuted = {11449, 10231, 28029, 273};
    EventKernel permuted;
    permuted.SetRngBackend(RngBackend::Permuted);
    permuted.SetRandSeed(kSeed);
    for (const int expected : kPermuted)
    {
        CHECK(permuted.NextRand() == expected);
    }
    constexpr int kOriginalFifth = 8713;
    permuted.SetRngBackend(RngBackend::Original);
    CHECK(permuted.NextRand() == kOriginalFifth);

    permuted.SetRngBackend(RngBackend::Permuted);
    permuted.Reset();
    CHECK(permuted.GetRngBackend() == RngBackend::Permuted && permuted.RandSeed() == 0U);
    constexpr int kPermutedFirstFromZero = 18122;
    CHECK(permuted.NextRand() == kPermutedFirstFromZero);
    TestXoshiroMixBackend();
}

void TestRandSnapshots()
{
    constexpr std::uint32_t kSeed = 0x12345678U;
    EventKernel kernel;
    kernel.SetRngBackend(RngBackend::Permuted);
    kernel.SetRandSeed(kSeed);
    constexpr int kPermutedFirst = 817;
    constexpr int kPermutedSecond = 14859;
    CHECK(kernel.NextRand() == kPermutedFirst);
    std::vector<std::uint8_t> snapshot;
    CHECK(kernel.CaptureVSyncSnapshot(snapshot));
    kernel.SetRngBackend(RngBackend::Original);
    kernel.SetRandSeed(0U);
    CHECK(kernel.RestoreVSyncSnapshot(snapshot));
    CHECK(kernel.GetRngBackend() == RngBackend::Permuted);
    CHECK(kernel.NextRand() == kPermutedSecond);

    kernel.SetRngBackend(RngBackend::XoshiroMix);
    kernel.SetRandSeed(kSeed);
    constexpr int kXoshiroFirst = 817;
    constexpr int kXoshiroSecond = 14859;
    CHECK(kernel.NextRand() == kXoshiroFirst);
    CHECK(kernel.CaptureVSyncSnapshot(snapshot));
    kernel.SetRngBackend(RngBackend::Original);
    kernel.SetRandSeed(0U);
    CHECK(kernel.RestoreVSyncSnapshot(snapshot));
    CHECK(kernel.GetRngBackend() == RngBackend::XoshiroMix);
    CHECK(kernel.NextRand() == kXoshiroSecond);

    // VSync snapshot layout before RNG selection. A clear flag bit means retail RNG.
    constexpr std::size_t kLegacySnapshotBytes = 816U;
    constexpr std::size_t kSeedOffset = 56U;
    std::array<std::uint8_t, kLegacySnapshotBytes> legacy{};
    std::memcpy(legacy.data() + kSeedOffset, &kSeed, sizeof(kSeed));
    CHECK(kernel.RestoreVSyncSnapshot(legacy));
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
    CHECK(ev != -1 && k1.EnableEvent(ev) == 1);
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

} // namespace

int RunConsoleTest()
{
    TestIndependentCdDrives();
    TestIndependentMemoryCards();
    TestRandBackends();
    TestRandSnapshots();
    TestIndependentEventKernelsAndConsole();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("console tests: all passed\n");
    return 0;
}

} // namespace psx::test
