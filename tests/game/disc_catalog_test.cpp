#include "compat/psx/bus/arena.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/psyq/libcd.h"
#include "compat/psx/psyq/libgpu.h"
#include "engine/core/math/endian.h"
#include "games/bof3/disc_catalog.h"
#include "games/bof3/emi.h"
#include "games/bof3/hooks.h"
#include <sys/lz77.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/cd_format.h>
#include <sys/emi.h>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
#include "sys/sched.h"

    struct AreaCameraMotionView
    {
        uint8_t bytes[0x0C];
    };

    constexpr std::size_t kOffCamMoving = 0x0AU;
    extern AreaCameraMotionView g_AreaCameraMotion;

    struct EmiStreamView
    {
        uint8_t bytes[0x32C];
    };

    constexpr uint8_t kCdStateIdle = 0U;
    constexpr std::size_t kOffRequestedSlot = 0x18U;
    constexpr std::size_t kOffReadStatus = 0x30U;
    constexpr std::size_t kOffVabUploadBusy = 0x36U;
    constexpr std::size_t kOffCdState = 0x3AU;
    constexpr std::size_t kOffState = 0x44U;

    struct SndXAView
    {
        uint8_t bytes[0x28];
    };

    constexpr std::size_t kOffXaServiceState = 0x21U;

    extern SndXAView g_SndXA;
    extern DiscLba g_EmiSlotLbas[EMI_SLOT_COUNT + 1];
    extern EmiStreamView g_EmiStream;
    extern uint8_t g_EmiStreamMode;
    extern uint8_t g_EmiStreamFlags;
    extern RECT g_EmiUploadRect;
    extern uint8_t g_EmiVRAMType;
    extern uint8_t g_EmiVRAMRow;
    extern uint8_t g_EmiVRAMEntryCount;
    extern uint8_t g_EmiVRAMStep;
    extern char g_EmiHeaderTag[EMI_MAGIC_SIZE];

    void* psx_host_ptr(uint32_t address);
    void LZ77_DecodeBegin(uint8_t* dest);
    int32_t LZ77_DecodeStep(void);
    int Port_FastEmiArchiveLoad(uint32_t emi_id);
    void EMI_ArchiveLoad(uint32_t emi_id);
    void EMI_Update(void);
    int EMI_IsReady(void);
    int NativeIsLoadingTransition(void);
    void Game_UpdateMain(void);
}
// NOLINTEND(readability-identifier-naming)

namespace
{

constexpr std::uint32_t kCopyDestAddr = 0x801D0C00U;
constexpr std::uint32_t kPackedDestAddr = 0x801D4000U;
constexpr std::uint32_t kQueuedDestAddr = 0x801DC000U;
constexpr std::uint32_t kLz77RefDestAddr = 0x801E4000U;
constexpr std::size_t kCopyPayloadSize = 4500U;
constexpr std::size_t kBenchCopySize = 64ULL * 1024ULL;
constexpr std::size_t kBenchLz77ExpectedSize = 16ULL * 1024ULL;
constexpr std::size_t kScratchChunkSize = 1024U;
constexpr std::size_t kBenchIterations = 50U;
constexpr std::size_t kMagicOffset = 8U;
constexpr std::size_t kTocEntryBytes = 16U;

class MemoryDisc final : public psx::IDiscSource
{
public:
    void WriteUserSector(std::uint32_t lba, std::span<const std::uint8_t> data)
    {
        std::array<std::uint8_t, psx::kRawSectorSize> raw{};
        std::memcpy(raw.data(), psx::kSectorSync.data(), psx::kSectorSync.size());
        const std::uint32_t frames = lba + 150U;
        const auto to_bcd = [](std::uint32_t v) -> std::uint8_t
        { return static_cast<std::uint8_t>(((v / 10U) << 4U) | (v % 10U)); };
        raw[12] = to_bcd(frames / (60U * 75U));
        raw[13] = to_bcd((frames / 75U) % 60U);
        raw[14] = to_bcd(frames % 75U);
        raw[15] = 2U;
        std::memcpy(raw.data() + psx::kSectorDataOffset, data.data(),
                    std::min<std::size_t>(data.size(), psx::kSectorSize));
        m_sectors[lba] = raw;
    }

    void Clear() { m_sectors.clear(); }

    std::optional<psx::DiscFile> Find(std::string_view /*path*/) override { return std::nullopt; }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        const auto it = m_sectors.find(lba);
        if (it == m_sectors.end())
        {
            return false;
        }
        std::memcpy(raw, it->second.data(), psx::kRawSectorSize);
        return true;
    }

    [[nodiscard]] std::uint32_t TotalSectors() const override { return 300000U; }

    [[nodiscard]] std::string Describe() const override { return "memory-test-disc"; }

private:
    std::map<std::uint32_t, std::array<std::uint8_t, psx::kRawSectorSize>> m_sectors;
};

struct EmiBuildEntry
{
    std::uint16_t type = 0U;
    std::uint32_t load_arg = 0U;
    std::uint32_t first_word = 0U;
    std::vector<std::uint8_t> payload;
};

void WriteArchiveToDisc(MemoryDisc& disc, std::uint32_t base_lba, std::string_view magic,
                        std::span<const EmiBuildEntry> entries)
{
    std::array<std::uint8_t, psx::kSectorSize> toc{};
    core::endian::WriteLe32(toc.data(), static_cast<std::uint32_t>(entries.size()));
    core::endian::WriteLe32(toc.data() + 4U, 1U);
    std::memcpy(toc.data() + kMagicOffset, magic.data(),
                std::min<std::size_t>(magic.size(), EMI_MAGIC_SIZE));
    for (std::size_t i = 0U; i < entries.size(); ++i)
    {
        std::uint8_t* row = toc.data() + ((i + 1U) * kTocEntryBytes);
        core::endian::WriteLe32(row, static_cast<std::uint32_t>(entries[i].payload.size()));
        core::endian::WriteLe32(row + 4U, entries[i].load_arg);
        core::endian::WriteLe32(row + 8U, entries[i].first_word);
        core::endian::WriteLe16(row + 12U, entries[i].type);
        core::endian::WriteLe16(row + 14U, 0U);
    }
    disc.WriteUserSector(base_lba, toc);
    std::uint32_t lba = base_lba + 1U;
    for (const EmiBuildEntry& entry : entries)
    {
        const std::size_t sectors =
            (entry.payload.size() + psx::kSectorSize - 1U) / psx::kSectorSize;
        for (std::size_t s = 0U; s < sectors; ++s)
        {
            const std::size_t off = s * psx::kSectorSize;
            const std::size_t chunk =
                std::min<std::size_t>(psx::kSectorSize, entry.payload.size() - off);
            std::array<std::uint8_t, psx::kSectorSize> sector{};
            std::memcpy(sector.data(), entry.payload.data() + off, chunk);
            disc.WriteUserSector(lba++, sector);
        }
    }
}

void AppendLiteral(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> bytes)
{
    std::size_t off = 0U;
    while (off < bytes.size())
    {
        const std::size_t rem = bytes.size() - off;
        if (rem >= 16U)
        {
            const std::size_t chunk = std::min<std::size_t>(rem, 271U);
            out.push_back(0x10U);
            out.push_back(static_cast<std::uint8_t>(chunk - 16U));
            out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(off),
                       bytes.begin() + static_cast<std::ptrdiff_t>(off + chunk));
            off += chunk;
        }
        else
        {
            const auto ctrl = static_cast<std::uint8_t>(0x20U - rem);
            out.push_back(ctrl);
            out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(off),
                       bytes.begin() + static_cast<std::ptrdiff_t>(off + rem));
            off += rem;
        }
    }
}

void AppendMatch(std::vector<std::uint8_t>& out, std::size_t distance, std::size_t length)
{
    const std::uint32_t raw_dist = 0x800U - static_cast<std::uint32_t>(distance);
    const auto dist_hi = static_cast<std::uint8_t>((raw_dist >> 3U) & 0xE0U);
    const auto dist_lo = static_cast<std::uint8_t>(raw_dist & 0xFFU);
    const std::size_t len_field = length - 3U;
    if (len_field >= 15U)
    {
        out.push_back(static_cast<std::uint8_t>(dist_hi | 0x0FU));
        out.push_back(dist_lo);
        out.push_back(static_cast<std::uint8_t>(len_field - 15U));
    }
    else
    {
        out.push_back(static_cast<std::uint8_t>(dist_hi | static_cast<std::uint8_t>(len_field)));
        out.push_back(dist_lo);
    }
}

void AppendLz77RepeatBlocks(std::vector<std::uint8_t>& stream,
                            std::vector<std::uint8_t>& expected_out)
{
    for (int block = 0; block < 5; ++block)
    {
        std::vector<std::uint8_t> chunk(250U);
        for (std::size_t i = 0U; i < chunk.size(); ++i)
        {
            chunk[i] =
                static_cast<std::uint8_t>((i + static_cast<std::size_t>(block * 19)) & 0xFFU);
        }
        AppendLiteral(stream, chunk);
        expected_out.insert(expected_out.end(), chunk.begin(), chunk.end());
    }
    AppendMatch(stream, 40U, 24U);
    for (std::size_t i = 0U; i < 24U; ++i)
    {
        expected_out.push_back(expected_out[expected_out.size() - 40U]);
    }
}

std::vector<std::uint8_t> BuildComplexLz77Stream(std::vector<std::uint8_t>& expected_out)
{
    std::vector<std::uint8_t> stream(LZ77_HEADER_SIZE, 0U);
    expected_out.clear();
    const std::vector<std::uint8_t> short_lit = {'B', 'O', 'F', '3', 'L', 'Z', '7', '7'};
    AppendLiteral(stream, short_lit);
    expected_out.insert(expected_out.end(), short_lit.begin(), short_lit.end());
    std::vector<std::uint8_t> long_lit(48U);
    for (std::size_t i = 0U; i < long_lit.size(); ++i)
    {
        long_lit[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);
    }
    AppendLiteral(stream, long_lit);
    expected_out.insert(expected_out.end(), long_lit.begin(), long_lit.end());
    AppendMatch(stream, 1U, 12U);
    for (std::size_t i = 0U; i < 12U; ++i)
    {
        expected_out.push_back(expected_out.back());
    }
    AppendMatch(stream, 3U, 35U);
    for (std::size_t i = 0U; i < 35U; ++i)
    {
        expected_out.push_back(expected_out[expected_out.size() - 3U]);
    }
    AppendLz77RepeatBlocks(stream, expected_out);
    stream.push_back(LZ77_CONTROL_END);
    core::endian::WriteLe32(stream.data(), static_cast<std::uint32_t>(expected_out.size()));
    core::endian::WriteLe16(stream.data() + LZ77_MARKER_OFFSET, LZ77_MARKER);
    return stream;
}

std::vector<std::uint8_t> BuildBenchLz77Stream(std::size_t target_bytes)
{
    std::vector<std::uint8_t> stream(LZ77_HEADER_SIZE, 0U);
    std::vector<std::uint8_t> seed(64U);
    for (std::size_t i = 0U; i < seed.size(); ++i)
    {
        seed[i] = static_cast<std::uint8_t>((i * 29U + 5U) & 0xFFU);
    }
    AppendLiteral(stream, seed);
    std::size_t produced = seed.size();
    while (produced < target_bytes)
    {
        const std::size_t len = std::min<std::size_t>(200U, target_bytes - produced);
        AppendMatch(stream, 64U, len);
        produced += len;
    }
    stream.push_back(LZ77_CONTROL_END);
    core::endian::WriteLe32(stream.data(), static_cast<std::uint32_t>(produced));
    core::endian::WriteLe16(stream.data() + LZ77_MARKER_OFFSET, LZ77_MARKER);
    return stream;
}

void RunRetailLz77(std::span<const std::uint8_t> packed, std::uint32_t dest_guest_addr)
{
    auto* dest = static_cast<std::uint8_t*>(psx_host_ptr(dest_guest_addr));
    auto* sp = static_cast<std::uint8_t*>(Psx_ScratchpadBase());
    LZ77_DecodeBegin(dest);
    std::size_t offset = 0U;
    int32_t status = 0;
    while (status == 0)
    {
        std::memset(sp, 0, kScratchChunkSize);
        const std::size_t chunk = std::min<std::size_t>(kScratchChunkSize, packed.size() - offset);
        CHECK(chunk > 0U);
        std::memcpy(sp, packed.data() + offset, chunk);
        offset += chunk;
        status = LZ77_DecodeStep();
    }
    CHECK(status == 15);
}

void TestLz77BitIdentical()
{
    std::vector<std::uint8_t> expected;
    const std::vector<std::uint8_t> packed = BuildComplexLz77Stream(expected);

    std::vector<std::uint8_t> host_out(expected.size() + 64U, 0xAAU);
    std::size_t written = 0U;
    CHECK(bof3::DecodeEmiLz77(packed, host_out.data(), host_out.size(), &written));
    CHECK(written == expected.size());
    CHECK(std::equal(expected.begin(), expected.end(), host_out.begin()));

    auto* retail_dest = static_cast<std::uint8_t*>(psx_host_ptr(kLz77RefDestAddr));
    std::memset(retail_dest, 0x55, expected.size() + 64U);
    RunRetailLz77(packed, kLz77RefDestAddr);
    CHECK(std::memcmp(retail_dest, host_out.data(), expected.size()) == 0);

    // Malformed cases must fail cleanly without overflowing.
    std::vector<std::uint8_t> bad_marker = packed;
    CHECK(bad_marker.size() > LZ77_MARKER_OFFSET);
    if (bad_marker.size() > LZ77_MARKER_OFFSET)
    {
        bad_marker[LZ77_MARKER_OFFSET] = 0xFEU;
        CHECK(!bof3::DecodeEmiLz77(bad_marker, host_out.data(), host_out.size()));
    }
    CHECK(!bof3::DecodeEmiLz77(packed, host_out.data(), expected.size() - 1U));
    std::vector<std::uint8_t> no_end(packed.begin(), packed.end() - 1);
    CHECK(!bof3::DecodeEmiLz77(no_end, host_out.data(), host_out.size()));
    CHECK(!bof3::DecodeEmiLz77(std::span<const std::uint8_t>{packed.data(), 4U}, host_out.data(),
                               host_out.size()));
}

int s_overlay_hook_calls = 0;
std::uint32_t s_first_bytes_left = 0U;
std::uint32_t s_last_bytes_left = 0U;

int RecordOverlayCall(std::uint32_t load_arg, std::uint32_t /*first_word*/,
                      std::uint32_t bytes_left)
{
    if (load_arg == kCopyDestAddr)
    {
        if (s_overlay_hook_calls == 0)
        {
            s_first_bytes_left = bytes_left;
        }
        s_last_bytes_left = bytes_left;
        ++s_overlay_hook_calls;
    }
    return 0;
}

void VerifyFastEmiCacheLifecycle()
{
    auto stats = bof3::GetFastEmiStats();
    CHECK((stats.loads == 1U && stats.cache_misses == 2U && stats.cache_hits == 0U &&
           stats.lz77_decodes == 2U));
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    stats = bof3::GetFastEmiStats();
    CHECK((stats.cache_hits == 2U && stats.lz77_decodes == 2U));
    psx::BumpDiscAssetEpoch();
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    stats = bof3::GetFastEmiStats();
    CHECK((stats.cache_misses == 4U && stats.lz77_decodes == 4U));
    bof3::InvalidateFastEmiCache();
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    stats = bof3::GetFastEmiStats();
    CHECK((stats.cache_misses == 6U && stats.lz77_decodes == 6U));
    psx::SetAssetCacheEnabled(false);
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    stats = bof3::GetFastEmiStats();
    CHECK((stats.cache_hits == 2U && stats.lz77_decodes == 8U));
}

void TestDirectHostEmiAndCache(MemoryDisc& disc)
{
    std::vector<std::uint8_t> copy_data(kCopyPayloadSize);
    for (std::size_t i = 0U; i < copy_data.size(); ++i)
    {
        copy_data[i] = static_cast<std::uint8_t>((i * 13U + 7U) & 0xFFU);
    }
    std::vector<std::uint8_t> packed_expected;
    const std::vector<std::uint8_t> packed_data = BuildComplexLz77Stream(packed_expected);
    std::vector<std::uint8_t> gfx_data(static_cast<std::size_t>(psx::kSectorSize) * 2U, 0x3CU);
    const std::array<EmiBuildEntry, 4> entries = {{
        {EMI_ENTRY_COPY, kCopyDestAddr, core::endian::ReadLe32(copy_data.data()), copy_data},
        {EMI_ENTRY_PACKED, kPackedDestAddr, 0U, packed_data},
        {EMI_ENTRY_QUEUED, kQueuedDestAddr, 0U, packed_data},
        {EMI_ENTRY_GRAPHICS, (2U << 8U), 0U, gfx_data},
    }};
    WriteArchiveToDisc(disc, g_EmiSlotLbas[0], std::string_view(g_EmiHeaderTag, EMI_MAGIC_SIZE),
                       entries);
    std::memset(psx_host_ptr(kCopyDestAddr), 0, copy_data.size());
    std::memset(psx_host_ptr(kPackedDestAddr), 0, packed_expected.size());
    std::memset(psx_host_ptr(kQueuedDestAddr), 0, packed_expected.size());
    s_overlay_hook_calls = 0;
    s_first_bytes_left = 0U;
    s_last_bytes_left = 0U;
    bof3::HookSystem::BindEmiLoadEntry(&RecordOverlayCall);
    bof3::InvalidateFastEmiCache();
    bof3::ResetFastEmiStats();
    psx::SetFastCdLoad(true);
    psx::SetAssetCacheEnabled(true);
    psx::SetDeterministicMode(false);
    g_EmiStreamMode = 0U;
    g_EmiStreamFlags = 0U;
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    bof3::HookSystem::ClearEmiLoadEntry();
    CHECK((s_overlay_hook_calls == 2 && s_first_bytes_left == kCopyPayloadSize &&
           s_last_bytes_left <= psx::kSectorSize));
    CHECK((core::endian::ReadLe32(g_EmiStream.bytes + kOffRequestedSlot) == 0U &&
           g_EmiStreamMode == 1U && g_EmiStream.bytes[kOffState] == 2U &&
           g_EmiStream.bytes[kOffCdState] == kCdStateIdle && g_EmiStreamFlags == 0U &&
           g_EmiStream.bytes[kOffReadStatus] == 0U && g_EmiStream.bytes[kOffVabUploadBusy] == 0U));
    CHECK(EMI_IsReady() == 0);
    EMI_Update();
    CHECK(g_EmiStream.bytes[kOffState] == 3U);
    CHECK(EMI_IsReady() == 1);
    CHECK((g_EmiUploadRect.w == 0x20 && g_EmiUploadRect.h == 0x20 && g_EmiVRAMEntryCount == 2U &&
           g_EmiVRAMRow == 1U && g_EmiVRAMStep == 0U));
    CHECK((std::memcmp(psx_host_ptr(kCopyDestAddr), copy_data.data(), copy_data.size()) == 0 &&
           std::memcmp(psx_host_ptr(kPackedDestAddr), packed_expected.data(),
                       packed_expected.size()) == 0 &&
           std::memcmp(psx_host_ptr(kQueuedDestAddr), packed_expected.data(),
                       packed_expected.size()) == 0));
    VerifyFastEmiCacheLifecycle();
}

void TestFallbacks(MemoryDisc& disc)
{
    psx::SetFastCdLoad(false);
    CHECK(Port_FastEmiArchiveLoad(0U) == 0);
    psx::SetFastCdLoad(true);

    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_FastEmiArchiveLoad(0U) == 0);
    bof3::HookSystem::SetVanillaMode(false);

    psx::SetDeterministicMode(true);
    CHECK(Port_FastEmiArchiveLoad(0U) == 0);
    psx::SetDeterministicMode(false);

    g_EmiStreamMode = 2U;
    g_SndXA.bytes[kOffXaServiceState] = 1U; // SND_XA_STATE_SEEK
    CHECK(Port_FastEmiArchiveLoad(0U) == 0);
    g_SndXA.bytes[kOffXaServiceState] = 0U; // SND_XA_STATE_IDLE
    CHECK(Port_FastEmiArchiveLoad(0U) == 1);
    g_EmiStreamMode = 0U;

    CHECK(Port_FastEmiArchiveLoad(EMI_SLOT_COUNT) == 0);

    // Invalid magic tag.
    const std::array<EmiBuildEntry, 1> bad_magic_entries = {{
        {EMI_ENTRY_COPY, kCopyDestAddr, 0U, std::vector<std::uint8_t>(64U, 1U)},
    }};
    WriteArchiveToDisc(disc, g_EmiSlotLbas[1], "BAD_TAG!", bad_magic_entries);
    CHECK(Port_FastEmiArchiveLoad(1U) == 0);

    // Unknown entry type.
    const std::array<EmiBuildEntry, 1> unknown_type_entries = {{
        {99U, kCopyDestAddr, 0U, std::vector<std::uint8_t>(64U, 1U)},
    }};
    WriteArchiveToDisc(disc, g_EmiSlotLbas[2], std::string_view(g_EmiHeaderTag, EMI_MAGIC_SIZE),
                       unknown_type_entries);
    CHECK(Port_FastEmiArchiveLoad(2U) == 0);
}

void TestFastLoadThrottleFix(psx::Console& console)
{
    psx::SetFastCdLoad(true);
    // Simulate PendingVBlanks() > 1 while fast load is enabled.
    console.events.SetPendingVBlanks(4);
    std::vector<std::uint32_t> dest(
        psx::CdDrive::kFastLoadSectorsPerFrame * (psx::kSectorSize / 4U), 0U);
    CHECK(console.cd.ReadSectors(static_cast<int>(psx::CdDrive::kFastLoadSectorsPerFrame),
                                 dest.data(), CdlModeSpeed) == 1);
    psx::DeliverCdSectors();
    CHECK(console.cd.ReadSync(nullptr) == 0);
}

long long MeasureHostEmiUs(bool use_cache)
{
    psx::SetFastCdLoad(true);
    psx::SetAssetCacheEnabled(use_cache);
    psx::SetDeterministicMode(false);
    g_EmiStreamMode = 0U;
    g_EmiStreamFlags = 0U;
    if (use_cache)
    {
        bof3::InvalidateFastEmiCache();
        CHECK(Port_FastEmiArchiveLoad(3U) == 1);
    }
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0U; i < kBenchIterations; ++i)
    {
        CHECK(Port_FastEmiArchiveLoad(3U) == 1);
    }
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                 t0)
        .count();
}

void BenchmarkEmiLoad(MemoryDisc& disc)
{
    std::vector<std::uint8_t> copy_payload(kBenchCopySize, 0x5AU);
    const std::vector<std::uint8_t> lz77_payload = BuildBenchLz77Stream(kBenchLz77ExpectedSize);
    const std::array<EmiBuildEntry, 2> entries = {{
        {EMI_ENTRY_COPY, kCopyDestAddr, core::endian::ReadLe32(copy_payload.data()), copy_payload},
        {EMI_ENTRY_PACKED, kPackedDestAddr, core::endian::ReadLe32(lz77_payload.data()),
         lz77_payload},
    }};
    WriteArchiveToDisc(disc, g_EmiSlotLbas[3], std::string_view(g_EmiHeaderTag, EMI_MAGIC_SIZE),
                       entries);
    const long long fast_us = MeasureHostEmiUs(false);
    const long long cached_us = MeasureHostEmiUs(true);
    CHECK(psx::AttachDisc(disc));
    psx::SetFastCdLoad(false);
    g_EmiStreamMode = 0U;
    g_EmiStreamFlags = 0U;
    std::memset(&g_EmiStream, 0, sizeof(g_EmiStream));
    std::uint64_t retail_vblanks = 0U;
    const auto retail_t0 = std::chrono::steady_clock::now();
    EMI_ArchiveLoad(3U);
    constexpr std::uint64_t kMaxRetailVBlanks = 2000U;
    while (g_EmiStream.bytes[kOffState] != 3U && retail_vblanks < kMaxRetailVBlanks)
    {
        psx::DeliverCdSectors();
        EMI_Update();
        ++retail_vblanks;
    }
    const auto retail_us = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - retail_t0)
                               .count();
    std::printf("EMI benchmark (64KB COPY + 16KB LZ77): retail=%lldus (%llu vblanks), "
                "host_cold=%.1fus (0 vblanks), host_cached=%.1fus (0 vblanks)\n",
                static_cast<long long>(retail_us), static_cast<unsigned long long>(retail_vblanks),
                static_cast<double>(fast_us) / static_cast<double>(kBenchIterations),
                static_cast<double>(cached_us) / static_cast<double>(kBenchIterations));
    CHECK(g_EmiStream.bytes[kOffState] == 3U);
}

} // namespace

TEST_CASE("disc_catalog_test")
{
    static_assert(bof3::kDiscCatalog.size() == EMI_SLOT_COUNT);
    for (std::size_t slot = 0; slot < bof3::kDiscCatalog.size(); ++slot)
    {
        const auto& file = bof3::kDiscCatalog[slot];
        INFO("slot ", slot, " (", file.path, ")");
        CHECK(file.lba == g_EmiSlotLbas[slot]);
        if (file.lba != g_EmiSlotLbas[slot])
        {
            return;
        }
    }

    auto console = std::make_unique<psx::Console>();
    console->Init();
    psx::SetActiveConsole(console.get());
    MemoryDisc disc;
    const bool attached = psx::AttachDisc(disc);
    CHECK(attached);
    if (!attached)
    {
        psx::SetActiveConsole(nullptr);
        return;
    }

    TestLz77BitIdentical();
    TestDirectHostEmiAndCache(disc);
    TestFallbacks(disc);
    TestFastLoadThrottleFix(*console);
    BenchmarkEmiLoad(disc);

    // LoadingTurbo must never fire when XA is active (g_EmiStreamMode == 2 or XA service busy)
    // or during battle WalkIn (2) / Setup (4) substates.
    {
        const auto saved_entry = g_SysThreads[0].entry;
        const auto saved_mode = g_SysThreads[0].tail.game_entry.state;
        const auto saved_substate = g_SysThreads[0].tail.game_entry.substate;
        const uint8_t saved_cam = g_AreaCameraMotion.bytes[kOffCamMoving];
        const uint8_t saved_emi_mode = g_EmiStreamMode;
        const uint8_t saved_emi_state = g_EmiStream.bytes[kOffState];
        const uint8_t saved_xa_state = g_SndXA.bytes[kOffXaServiceState];

        constexpr uint8_t kGameModeBattle = 5U;
        g_SysThreads[0].entry = &Game_UpdateMain;
        g_SysThreads[0].tail.game_entry.state = kGameModeBattle;
        g_AreaCameraMotion.bytes[kOffCamMoving] = 0U;
        g_EmiStream.bytes[kOffState] = 1U; // EMI_IsReady() == 0
        g_SndXA.bytes[kOffXaServiceState] = 0U;

        // LoadArchive (3) with EMI data load active -> PureBlockingLoad (1).
        g_SysThreads[0].tail.game_entry.substate = 3U;
        g_EmiStreamMode = 1U;
        CHECK(NativeIsLoadingTransition() == 1);

        // Return (7) with EMI data load active -> PureBlockingLoad (1).
        g_SysThreads[0].tail.game_entry.substate = 7U;
        CHECK(NativeIsLoadingTransition() == 1);

        // WalkIn (2) and Setup (4) must never trigger LoadingTurbo.
        g_SysThreads[0].tail.game_entry.substate = 2U;
        CHECK(NativeIsLoadingTransition() == 0);
        g_SysThreads[0].tail.game_entry.substate = 4U;
        CHECK(NativeIsLoadingTransition() == 0);

        // Active XA stream (g_EmiStreamMode == 2) or busy XA service must never trigger
        // LoadingTurbo.
        g_SysThreads[0].tail.game_entry.substate = 3U;
        g_EmiStreamMode = 2U;
        CHECK(NativeIsLoadingTransition() == 0);
        g_EmiStreamMode = 1U;
        g_SndXA.bytes[kOffXaServiceState] = 1U;
        CHECK(NativeIsLoadingTransition() == 0);

        g_SysThreads[0].entry = saved_entry;
        g_SysThreads[0].tail.game_entry.state = saved_mode;
        g_SysThreads[0].tail.game_entry.substate = saved_substate;
        g_AreaCameraMotion.bytes[kOffCamMoving] = saved_cam;
        g_EmiStreamMode = saved_emi_mode;
        g_EmiStream.bytes[kOffState] = saved_emi_state;
        g_SndXA.bytes[kOffXaServiceState] = saved_xa_state;
    }

    psx::DetachDisc();
    psx::SetActiveConsole(nullptr);
}
