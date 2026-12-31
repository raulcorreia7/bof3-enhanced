#include "compat/psx/bus/address_space.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/cd_xa.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/kernel/kernel.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/psyq/_backend.h"
#include "compat/psx/psyq/kernel.h"
#include "compat/psx/psyq/libcd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <doctest.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
int s_last_sync_intr = -1;
std::array<std::uint8_t, 8> s_last_sync_result{};
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CdPosToInt(CdlLOC* p)
    {
        constexpr int kFramesPerSecond = 75;
        constexpr int kSecondsPerMinute = 60;
        constexpr int kLeadInFrames = 150;
        const auto from_bcd = [](std::uint8_t bcd) -> int
        { return (static_cast<int>(bcd >> 4U) * 10) + static_cast<int>(bcd & 0x0FU); };
        const int minute = from_bcd(p->minute);
        const int second = from_bcd(p->second);
        const int sector = from_bcd(p->sector);
        return (((minute * kSecondsPerMinute) + second) * kFramesPerSecond) + sector -
               kLeadInFrames;
    }

    void PsxBackend_PadsGet([[maybe_unused]] int port, [[maybe_unused]] char* dst,
                            [[maybe_unused]] int len)
    {
    }

    int PsxBackend_InitPad([[maybe_unused]] char* buf_a, [[maybe_unused]] int len_a,
                           [[maybe_unused]] char* buf_b, [[maybe_unused]] int len_b)
    {
        return 0;
    }

    int VSync(int mode);
    int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result,
              std::int32_t timeout);
    int CD_sync(int mode, std::uint8_t* result);
    int CD_getsector(void* destination, int words);
    extern CdlCB CD_cbsync;
    extern CdlCB CD_cbready;
}

// NOLINTEND(readability-identifier-naming)

namespace psx::test
{
namespace
{

constexpr std::size_t kSectorUserOffset = 24;
constexpr std::size_t kSectorCodingOffset = 19;
constexpr std::size_t kGroupBytes = 128;
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kGroupsPerSector = 18;
constexpr std::uint8_t kCodingStereo = 0x01;
constexpr std::uint8_t kCodingHalfRate = 0x04;
constexpr std::uint8_t kCodingEightBit = 0x10;
constexpr std::uint8_t kDefaultUnityAtv = 128;

std::array<std::uint8_t, kRawSectorSize> MakeXaSector(std::uint8_t coding, std::uint8_t header_byte,
                                                      std::uint8_t sample_byte)
{
    std::array<std::uint8_t, kRawSectorSize> sector{};
    sector[18] = 0x44U; // realtime + audio
    sector[kSectorCodingOffset] = coding;
    for (std::size_t g = 0; g < kGroupsPerSector; ++g)
    {
        std::uint8_t* group = sector.data() + kSectorUserOffset + (g * kGroupBytes);
        for (std::size_t h = 0; h < kHeaderBytes; ++h)
        {
            group[h] = header_byte;
        }
        std::memset(group + kHeaderBytes, sample_byte, kGroupBytes - kHeaderBytes);
    }
    return sector;
}

std::vector<std::int16_t> DecodeSingleSector(const std::array<std::uint8_t, kRawSectorSize>& sector,
                                             std::span<const std::uint8_t> replacement = {})
{
    XaReset();
    XaSetMute(false);
    XaSetVolume({kDefaultUnityAtv, 0, kDefaultUnityAtv, 0});
    XaPlay(sector.data(), replacement);
    std::vector<std::int16_t> pcm(std::size_t{16384U} * 2U, 0);
    const std::size_t frames = XaPullSamples(pcm.data(), 16384);
    pcm.resize(frames * 2);
    return pcm;
}

void TestNativePcmReplacement()
{
    // At range 4, nibble 4 decodes to 1024 and nibble E to -512.
    for (const std::uint8_t coding :
         std::array<std::uint8_t, 3>{0, kCodingStereo, kCodingStereo | kCodingHalfRate})
    {
        const auto silence = MakeXaSector(coding, 0x04U, 0);
        const auto reference = MakeXaSector(coding, 0x04U, coding ? 0xE4U : 0x44U);
        std::array<std::uint8_t, 4032UZ * 2> pcm{};
        for (std::size_t i = 1; i < pcm.size(); i += 2)
        {
            pcm[i] = (coding && i % 4 == 3) ? 0xFEU : 4U;
        }
        CHECK(DecodeSingleSector(silence, pcm) == DecodeSingleSector(reference));
        CHECK(DecodeSingleSector(silence, std::span(pcm).first(pcm.size() - 1)) ==
              DecodeSingleSector(silence));
    }

    // Original filter history must survive a replaced sector. A following sector
    // using predictor 1 would otherwise start with silence.
    const auto first = MakeXaSector(0, 0x04U, 0x44U);
    const auto next = MakeXaSector(0, 0x14U, 0);
    const auto decode = [&](std::span<const std::uint8_t> replacement)
    {
        XaReset();
        XaPlay(first.data(), replacement);
        XaPlay(next.data());
        std::vector<std::int16_t> output(20000);
        const auto frames = XaPullSamples(output.data(), output.size() / 2);
        output.resize(frames * 2);
        return output;
    };
    const auto original = decode({});
    const auto muted = decode(std::array<std::uint8_t, 4032UZ * 2>{});
    CHECK(original != muted);
    CHECK(original.size() == muted.size());
    constexpr std::size_t kAfterFilterTail = ((4032UZ * 7 / 6) + 32) * 2;
    CHECK(std::ranges::equal(std::span(original).subspan(kAfterFilterTail),
                             std::span(muted).subspan(kAfterFilterTail)));
}

void TestXaRangeClampAndEightBit()
{
    // 4-bit: range > 12 must clamp to range 9 per PS1 hardware specification.
    const auto sector_4bit_r15 = MakeXaSector(0x00U, 0x0FU, 0x22U);
    const auto sector_4bit_r9 = MakeXaSector(0x00U, 0x09U, 0x22U);
    const auto pcm_4bit_r15 = DecodeSingleSector(sector_4bit_r15);
    const auto pcm_4bit_r9 = DecodeSingleSector(sector_4bit_r9);
    CHECK(!pcm_4bit_r15.empty());
    CHECK(pcm_4bit_r15 == pcm_4bit_r9);

    // 8-bit mono: range > 8 must clamp to range 9, and non-zero samples produce valid non-zero PCM.
    const auto sector_8bit_r12 = MakeXaSector(kCodingEightBit, 0x0CU, 0x20U);
    const auto sector_8bit_r9 = MakeXaSector(kCodingEightBit, 0x09U, 0x20U);
    const auto pcm_8bit_r12 = DecodeSingleSector(sector_8bit_r12);
    const auto pcm_8bit_r9 = DecodeSingleSector(sector_8bit_r9);
    CHECK(!pcm_8bit_r12.empty());
    CHECK(pcm_8bit_r12 == pcm_8bit_r9);
    CHECK(std::ranges::any_of(pcm_8bit_r12, [](std::int16_t s) { return s != 0; }));

    // 8-bit stereo produces half as many frames per sector as 8-bit mono (plus 64-frame tail
    // decay).
    const auto sector_8bit_stereo = MakeXaSector(kCodingEightBit | kCodingStereo, 0x04U, 0x10U);
    const auto pcm_8bit_stereo = DecodeSingleSector(sector_8bit_stereo);
    CHECK(!pcm_8bit_stereo.empty());
    CHECK(pcm_8bit_stereo.size() * 2 <= pcm_8bit_r9.size() + 256);
}

void TestXaHalfRateResampler()
{
    // 18.9 kHz 4-bit stereo (half rate) upsamples 2x via 29-tap half-band FIR then 6:7 polyphase.
    // Feed constant DC samples (filter 0, range 6 -> sample value = (2 << 8) >> 6 = +8... use +4 ->
    // (4 << 12) >> 4 = +1024 in 4-bit) across several sectors and check steady-state DC unity gain.
    const auto dc_sector = MakeXaSector(kCodingStereo | kCodingHalfRate, 0x04U, 0x44U);
    XaReset();
    XaSetMute(false);
    XaSetVolume({kDefaultUnityAtv, 0, kDefaultUnityAtv, 0});
    for (int i = 0; i < 4; ++i)
    {
        XaPlay(dc_sector.data());
    }
    std::vector<std::int16_t> pcm(std::size_t{65536U} * 2U, 0);
    const std::size_t frames = XaPullSamples(pcm.data(), 65536);
    // 4 sectors * 18 groups * 4 blocks * 28 samples = 8064 frames at 18.9 kHz -> ~18816 at 44.1 kHz
    CHECK((frames > 18000 && frames < 19200));
    // Sample well past filter startup transient: DC gain of both filters must be unity (~1024).
    const std::size_t probe = (frames / 2) * 2;
    CHECK(std::abs(static_cast<int>(pcm[probe]) - 1024) <= 2);
    CHECK(std::abs(static_cast<int>(pcm[probe + 1]) - 1024) <= 2);
}

class CFakeDiscSource final : public IDiscSource
{
public:
    explicit CFakeDiscSource(std::size_t sector_count) : m_sectors(sector_count)
    {
        for (std::size_t lba = 0; lba < sector_count; ++lba)
        {
            auto& raw = m_sectors[lba];
            raw[12] = 0x00U;
            raw[13] = 0x02U;
            raw[14] = static_cast<std::uint8_t>(lba & 0xFFU);
            raw[15] = 0x02U; // Mode 2
            raw[16] = 0x05U; // file
            raw[17] = 0x03U; // channel
            raw[18] = 0x64U; // submode
            raw[19] = 0x05U; // coding
        }
    }

    std::optional<DiscFile> Find([[maybe_unused]] std::string_view path) override
    {
        return std::nullopt;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* out) override
    {
        if (lba >= m_sectors.size())
        {
            return false;
        }
        std::memcpy(out, m_sectors[lba].data(), kRawSectorSize);
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "memory"; }

private:
    std::vector<std::array<std::uint8_t, kRawSectorSize>> m_sectors;
};

void OnSyncCallback(unsigned char intr, unsigned char* result)
{
    s_last_sync_intr = static_cast<int>(intr);
    if (result != nullptr)
    {
        std::memcpy(s_last_sync_result.data(), result, s_last_sync_result.size());
    }
}

void TestCdSeekGetlocLAndFlush()
{
    CFakeDiscSource disc(16);
    AttachDisc(disc);
    CD_cbsync = OnSyncCallback;
    s_last_sync_intr = -1;

    // SetLoc to LBA 7 (00:02:07 BCD) then SeekL.
    CdlLOC loc = {0x00U, 0x02U, 0x07U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x15U, nullptr, nullptr, 0) == 0); // CdlSeekL

    // CdlGetlocL with result == nullptr (as CdControlF(CdlGetlocL, 0) uses) must still populate
    // all 8 bytes from real sector raw[12..19] and deliver them to CD_cbsync and CD_sync.
    s_last_sync_result.fill(0);
    CHECK(CD_cw(0x10U, nullptr, nullptr, 0) == 0);
    CHECK(s_last_sync_intr == 2); // CdlComplete
    CHECK((s_last_sync_result[0] == 0x00U && s_last_sync_result[1] == 0x02U &&
           s_last_sync_result[2] == 0x07U && s_last_sync_result[3] == 0x02U &&
           s_last_sync_result[4] == 0x05U && s_last_sync_result[5] == 0x03U &&
           s_last_sync_result[6] == 0x64U && s_last_sync_result[7] == 0x05U));

    std::array<std::uint8_t, 8> sync_copy{};
    CHECK(CD_sync(0, sync_copy.data()) == 2);
    CHECK(sync_copy == s_last_sync_result);

    // Queue XA samples, then issue CdlStop and verify XA queue flushes.
    const auto sector = MakeXaSector(0x00U, 0x04U, 0x22U);
    XaPlay(sector.data());
    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    std::array<std::int16_t, 64> drain{};
    CHECK(XaPullSamples(drain.data(), 32) == 0);

    // CdlPause also flushes XA queue.
    XaPlay(sector.data());
    CHECK(CD_cw(0x09U, nullptr, nullptr, 0) == 0); // CdlPause
    CHECK(XaPullSamples(drain.data(), 32) == 0);
    CD_cbsync = nullptr;
}

std::uint32_t s_fast_ready_calls = 0U;
std::uint32_t s_fast_consume_limit = 0U;
bool s_fast_header_only = false;

void OnFastReadyConsume([[maybe_unused]] unsigned char intr, [[maybe_unused]] unsigned char* result)
{
    ++s_fast_ready_calls;
    if (s_fast_ready_calls <= s_fast_consume_limit)
    {
        std::array<std::uint32_t, 3> hdr{};
        (void)CD_getsector(hdr.data(), 3);
        if (!s_fast_header_only)
        {
            std::array<std::uint32_t, 512> user{};
            (void)CD_getsector(user.data(), 512);
        }
    }
}

void BeginDoubleSpeedRead(CFakeDiscSource& disc)
{
    AttachDisc(disc);
    ResetVSyncState();
    CD_cbready = OnFastReadyConsume;
    std::uint8_t mode = 0x80U; // double-speed, non-realtime
    CHECK(CD_cw(0x0EU, &mode, nullptr, 0) == 0);
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0); // CdlReadN
}

void TestVanillaDefaultCdRate()
{
    CFakeDiscSource disc(128);
    BeginDoubleSpeedRead(disc);
    CHECK(!IsFastCdLoadEnabled());

    // First VBlank pays INT3 + read-start lock-on (~0.44 VBlanks), then sustains 2x rate
    // (150 sectors/sec ~= 2.51 sectors/VBlank).
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 1U);
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 3U);
    for (int v = 0; v < 8; ++v)
    {
        DeliverCdSectors();
    }
    // Across 10 VBlanks at 2x (minus ~0.44 startup), expect 23 sectors delivered.
    CHECK(s_fast_ready_calls == 23U);

    CHECK(CD_cw(0x09U, nullptr, nullptr, 0) == 0); // CdlPause (2-response)
    CHECK(CD_sync(1, nullptr) == 0); // CdlNoIntr while pausing
    while (CD_sync(1, nullptr) == 0)
    {
        DeliverCdSectors();
    }
    CHECK(CD_sync(1, nullptr) == 2); // CdlComplete
    CD_cbready = nullptr;
}

void TestVanillaSingleSpeedCdRate()
{
    CFakeDiscSource disc(128);
    AttachDisc(disc);
    ResetVSyncState();
    CD_cbready = OnFastReadyConsume;
    std::uint8_t mode_1x = 0x00U;
    CHECK(CD_cw(0x0EU, &mode_1x, nullptr, 0) == 0);
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0);
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    for (int v = 0; v < 20 && s_fast_ready_calls == 0U; ++v)
    {
        DeliverCdSectors();
    }
    const std::uint32_t after_first = s_fast_ready_calls;
    CHECK(after_first > 0U);
    for (int v = 0; v < 10; ++v)
    {
        DeliverCdSectors();
    }
    const std::uint32_t delivered_1x = s_fast_ready_calls - after_first;
    CHECK((delivered_1x >= 12U && delivered_1x <= 13U));

    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    CHECK(CD_sync(0, nullptr) == 2);
    CD_cbready = nullptr;
}

void TestCdReadAtVideoClockBoundaries()
{
    constexpr int kSectors = 420;
    CFakeDiscSource disc(kSectors);
    std::vector<std::uint32_t> buffer(kSectors * (kSectorSize / sizeof(std::uint32_t)));
    const auto sectors_read = [&](bool pal, int vblanks)
    {
        CdDrive drive;
        drive.AttachDisc(disc);
        CdlLOC start = {0, 2, 0, 0};
        CHECK(drive.ControlWrite(CdlSetloc, reinterpret_cast<std::uint8_t*>(&start), nullptr) == 0);
        CHECK(drive.ReadSectors(kSectors, buffer.data(), CdlModeSpeed) == 1);
        for (int i = 0; i < vblanks; ++i)
        {
            drive.DeliverSectors(CdDrive::kFastLoadSectorsPerFrame, pal);
        }
        return kSectors - drive.ReadSync(nullptr);
    };

    // At 150 sectors/s, after the 247009-cycle startup, the fractional counts are
    // just above 360 in NTSC and just below 412 in PAL.
    CHECK(sectors_read(false, 144) == 360);
    CHECK(sectors_read(true, 137) == 411);
    CHECK(CdDrive::CyclesPerVBlank(false) == 566'204ULL);
    CHECK(CdDrive::CyclesPerVBlank(true) == 680'823ULL);
}

void TestBankSeekWaitsForCompletion()
{
    CFakeDiscSource disc(8);
    AttachDisc(disc);
    auto& drive = ActiveConsole()->cd;
    constexpr std::uint32_t kPreviousHead = 120000;
    drive.SetHeadLba(kPreviousHead);
    std::uint8_t mode = CdlModeSpeed | CdlModeSize1;
    CHECK(CD_cw(CdlSetmode, &mode, nullptr, 0) == 0);
    CdlLOC target = {0, 2, 7, 0};
    CHECK(CD_cw(CdlSetloc, reinterpret_cast<std::uint8_t*>(&target), nullptr, 0) == 0);

    // The EMI loader polls CdSync before ReadN. Acknowledging SeekP cannot release that wait.
    CD_cbsync = OnSyncCallback;
    s_last_sync_intr = -1;
    CHECK(CD_cw(CdlSeekP, nullptr, nullptr, 0) == 0);
    DeliverCdSectors();
    CHECK(CD_sync(1, nullptr) == CdlNoIntr);
    CHECK(s_last_sync_intr == -1);
    CHECK(drive.HeadLba() == kPreviousHead);

    for (int i = 0; i < 60 && CD_sync(1, nullptr) == CdlNoIntr; ++i)
    {
        DeliverCdSectors();
    }
    CHECK(CD_sync(1, nullptr) == CdlComplete);
    CHECK(s_last_sync_intr == CdlComplete);
    CHECK(drive.HeadLba() == 7U);
    CD_cbsync = nullptr;
}

void TestCdSeekSpinUpAndAsyncRead()
{
    // Seek latency scales monotonically with LBA distance.
    const std::uint64_t zero_seek = CdDrive::SeekCycles(1000U, 1000U);
    const std::uint64_t near_seek = CdDrive::SeekCycles(1000U, 2000U);
    const std::uint64_t far_seek = CdDrive::SeekCycles(1000U, 200000U);
    CHECK((zero_seek < near_seek && near_seek < far_seek));

    CFakeDiscSource disc(32);
    AttachDisc(disc);
    ResetVSyncState();
    SetFastCdLoad(false);

    // Stopping the motor makes the next Seek/Standby pay spin-up latency (> 50 VBlanks).
    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    CHECK(CD_sync(0, nullptr) == 2);
    CHECK(!ActiveConsole()->cd.MotorRunning());
    CHECK(CD_cw(0x07U, nullptr, nullptr, 0) == 0); // CdlStandby
    int spinup_vblanks = 0;
    while (CD_sync(1, nullptr) == 0 && spinup_vblanks < 120)
    {
        DeliverCdSectors();
        ++spinup_vblanks;
    }
    CHECK((spinup_vblanks >= 55 && spinup_vblanks <= 65));
    CHECK(ActiveConsole()->cd.MotorRunning());

    // Async CdRead delivers sectors across VBlanks and decrements CdReadSync(1) to 0.
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    std::vector<std::uint32_t> buf(std::size_t{10U} * std::size_t{512U}, 0U);
    CHECK(CdRead(10, buf.data(), 0x80) == 1);
    CHECK(CdReadSync(1, nullptr) == 10);
    int read_vblanks = 0;
    while (CdReadSync(1, nullptr) > 0 && read_vblanks < 30)
    {
        DeliverCdSectors();
        ++read_vblanks;
    }
    CHECK(CdReadSync(1, nullptr) == 0);
    CHECK((read_vblanks >= 4 && read_vblanks <= 15));
}

void TestCdReadSnapshot()
{
    CFakeDiscSource disc(8);
    AttachDisc(disc);
    auto& drive = ActiveConsole()->cd;
    drive.SetFastLoad(false);
    CdlLOC start = {0, 2, 0, 0};
    CHECK(drive.ControlWrite(CdlSetloc, reinterpret_cast<std::uint8_t*>(&start), nullptr) == 0);
    constexpr int kSectors = 4;
    using Buffer = std::array<std::uint32_t, kSectors*(kSectorSize / sizeof(std::uint32_t))>;
    Buffer source{};
    source.fill(1U);
    CHECK(drive.ReadSectors(kSectors, source.data(), CdlModeSpeed) == 1);
    drive.DeliverSectors();
    CHECK((drive.ReadSync(nullptr) > 0 && drive.ReadSync(nullptr) < kSectors));
    std::vector<std::uint8_t> snapshot;
    CHECK(!CaptureCdSnapshot(snapshot));
    RegisterResidentRegion(reinterpret_cast<std::uint8_t*>(source.data()), sizeof(source));
    CHECK(CaptureCdSnapshot(snapshot));
    ClearResidentRegions();

    Buffer target = source;
    auto* bytes = reinterpret_cast<std::uint8_t*>(target.data());
    RegisterResidentRegion(bytes, sizeof(target) - 1U);
    drive.Reset();
    CHECK(!drive.RestoreSnapshot(snapshot));
    CHECK(!drive.IsReading());
    ClearResidentRegions();
    RegisterResidentRegion(bytes, sizeof(target));
    CHECK(drive.RestoreSnapshot(snapshot));
    for (int tick = 0; tick < 30 && drive.IsReading(); ++tick)
    {
        drive.DeliverSectors();
    }
    CHECK(!drive.IsReading());
    CHECK(target == Buffer{});
    ClearResidentRegions();
}

void TestFastCdBurstCapAndBackpressure()
{
    CFakeDiscSource disc(128);
    BeginDoubleSpeedRead(disc);
    SetFastCdLoad(true);
    CHECK(IsFastCdLoadEnabled());

    // Opt-in fast CD load: burst must stay strictly below BOF3's 23-slot EMI ring (22).
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);

    // Fast CD load pauses bursting while PendingVBlanks() > 1 so un-drained EMI rings cannot
    // overflow during multi-VBlank stalls, then resumes full bursts once PendingVBlanks() <= 1.
    ActiveConsole()->events.SetPendingVBlanks(2);
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls < CdDrive::kFastLoadSectorsPerFrame);
    ConsumeOneVBlank();
    s_fast_ready_calls = 0U;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);
    ConsumeOneVBlank();

    // Backpressure: if callback does not consume sector 5, burst stops immediately on sector 5.
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 4U;
    s_fast_header_only = false;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == 5U);

    // Header-only consumer (native code overlay skipping payload copy): must still advance LBA.
    CdlLOC loc = {0x00U, 0x02U, 0x00U, 0x00U};
    CHECK(CD_cw(0x02U, reinterpret_cast<std::uint8_t*>(&loc), nullptr, 0) == 0);
    CHECK(CD_cw(0x06U, nullptr, nullptr, 0) == 0); // CdlReadN
    s_fast_ready_calls = 0U;
    s_fast_consume_limit = 100U;
    s_fast_header_only = true;
    DeliverCdSectors();
    CHECK(s_fast_ready_calls == CdDrive::kFastLoadSectorsPerFrame);
    s_fast_header_only = false;

    CHECK(CD_cw(0x08U, nullptr, nullptr, 0) == 0); // CdlStop
    ActiveConsole()->cd.Reset();
    CHECK(IsFastCdLoadEnabled());
    SetFastCdLoad(false);
    CHECK(!IsFastCdLoadEnabled());
    CD_cbready = nullptr;
}

std::int32_t SuspendGameWorker()
{
    psx::SetResumeSite(7);
    ChangeTh(0);
    // A nested wait in the next iteration must not inherit the loop marker.
    ChangeTh(0);
    return 0;
}

void TestGameLoopResumeSite()
{
    constexpr ResumeSites kGameLoop{1, 7};
    CHECK(ValidResumeSites(kGameLoop));
    CHECK(!ValidResumeSites(ResumeSites{1, 8}));
    CHECK(StartGame(+[]()
                    {
                        const auto worker = OpenTh(SuspendGameWorker, 0, 0);
                        for (int i = 0; i < 2; ++i)
                        {
                            ChangeTh(worker);
                            psx::SetResumeSite(1);
                            YieldAtVSync();
                        }
                    }));
    CHECK(ResumeGame());
    CHECK(CurrentResumeSites() == kGameLoop);
    CHECK(CanResume(kGameLoop));
    CHECK(!CanResume(ResumeSites{1, 5}));
    CHECK(!CanResume(ResumeSites{1, 0, 7}));
    CHECK(ResumeGame());
    CHECK(!CurrentResumeSites());
    CHECK(!CanResume(kGameLoop));
    CHECK(!CanResume(ResumeSites{1, 5}, SuspendGameWorker));
    CHECK(CanResume(kGameLoop, SuspendGameWorker));
    CHECK(RestoreWorkers(kGameLoop, SuspendGameWorker));
    CHECK(CurrentResumeSites() == kGameLoop);
    ShutdownKernel();
}

void TestXaCreditsGetlocLZeroUnderrun()
{
    // Reproduce t62x Ending Credits XA streaming with async CdlGetlocL polled every 4 VBlanks:
    // 5 warmup ticks + 1595 NTSC ticks, silent stereo XA every 8 LBAs, filter file=5 chan=0.
    class SilentStereoXaDisc final : public IDiscSource
    {
    public:
        std::optional<DiscFile> Find(std::string_view) override { return std::nullopt; }

        bool ReadSector(std::uint32_t lba, std::uint8_t* dst2352) override
        {
            std::memset(dst2352, 0, CdDrive::kRawSectorBytes);
            dst2352[15] = 2U; // Mode 2 Form 2
            dst2352[16] = 5U; // file
            dst2352[17] = static_cast<std::uint8_t>(lba % 8U); // channel
            dst2352[18] = 0x64U; // audio (0x04) + realtime (0x40) + form2 (0x20)
            dst2352[19] = 0x01U; // stereo 37.8 kHz 4-bit ADPCM
            dst2352[20] = dst2352[16];
            dst2352[21] = dst2352[17];
            dst2352[22] = dst2352[18];
            dst2352[23] = dst2352[19];
            return true;
        }

        std::string Describe() const override { return "silent-stereo-xa"; }
    };

    const auto run_stream = [](bool poll_getlocl)
    {
        SilentStereoXaDisc disc;
        auto xa = std::make_unique<XaDecoder>();
        CdDrive drive;
        drive.AttachDisc(disc);
        drive.SetXaDecoder(xa.get());
        std::uint8_t mode = CdlModeRT | CdlModeSF | CdlModeSpeed;
        CHECK(drive.ControlWrite(CdlSetmode, &mode, nullptr) == 0);
        std::uint8_t filter[2] = {5U, 0U};
        CHECK(drive.ControlWrite(CdlSetfilter, filter, nullptr) == 0);
        CdlLOC start{0U, 2U, 0U, 0U};
        CHECK(drive.ControlWrite(CdlSetloc, reinterpret_cast<std::uint8_t*>(&start), nullptr) == 0);
        CHECK(drive.ControlWrite(CdlReadS, nullptr, nullptr) == 0);

        for (int i = 0; i < 5; ++i)
        {
            drive.DeliverSectors(CdDrive::kFastLoadSectorsPerFrame, false);
        }
        std::array<std::int16_t, 2048> pcm{};
        std::uint64_t frac_num = 0ULL;
        constexpr std::uint64_t kFramesPerSec = 44100ULL;
        constexpr std::uint64_t kNtscDen = 5994ULL;
        constexpr std::uint64_t kNtscNum = 100ULL;
        int short_pulls = 0;
        std::size_t missing_frames = 0U;
        for (int tick = 0; tick < 1595; ++tick)
        {
            if (poll_getlocl && (tick % 4) == 0)
            {
                std::uint8_t loc_res[8]{};
                CHECK(drive.ControlWrite(CdlGetlocL, nullptr, loc_res, true) == 0);
            }
            drive.DeliverSectors(CdDrive::kFastLoadSectorsPerFrame, false);
            frac_num += kFramesPerSec * kNtscNum;
            const auto want = static_cast<std::size_t>(frac_num / kNtscDen);
            frac_num %= kNtscDen;
            const std::size_t got = xa->PullSamples(pcm.data(), want);
            if (got < want)
            {
                ++short_pulls;
                missing_frames += (want - got);
            }
        }
        return std::tuple{drive.HeadLba(), short_pulls, missing_frames};
    };

    const auto [head_none, short_none, miss_none] = run_stream(false);
    const auto [head_poll, short_poll, miss_poll] = run_stream(true);
    CHECK(short_none == 0);
    CHECK(miss_none == 0U);
    CHECK(short_poll == 0);
    CHECK(miss_poll == 0U);
    CHECK(head_poll == head_none);
}

void TestDeterministicVSync()
{
    ResetVSyncState();
    CHECK(VSync(-1) == 0);
    const int first_hblank = VSync(1);
    const int second_hblank = VSync(1);
    CHECK((first_hblank > 0 && first_hblank < 0xF1));
    CHECK((second_hblank > first_hblank && second_hblank < 0xF1));
    for (int i = 0; i < 32; ++i)
    {
        CHECK(VSync(1) < 0xF1);
    }

    ConsumeOneVBlank();
    CHECK(VSync(-1) == 1);
    // HBlank counter resets deterministically on the new VBlank.
    CHECK(VSync(1) == first_hblank);

    ConsumeOneVBlank();
    CHECK(VSync(-1) == 2);
}

} // namespace

int RunAudioCdVsyncTest()
{
    TestNativePcmReplacement();
    TestXaRangeClampAndEightBit();
    TestXaHalfRateResampler();
    TestCdSeekGetlocLAndFlush();
    TestVanillaDefaultCdRate();
    TestVanillaSingleSpeedCdRate();
    TestCdReadAtVideoClockBoundaries();
    TestBankSeekWaitsForCompletion();
    TestCdSeekSpinUpAndAsyncRead();
    TestCdReadSnapshot();
    TestFastCdBurstCapAndBackpressure();
    TestXaCreditsGetlocLZeroUnderrun();
    TestDeterministicVSync();
    TestGameLoopResumeSite();
    return 0;
}

} // namespace psx::test
