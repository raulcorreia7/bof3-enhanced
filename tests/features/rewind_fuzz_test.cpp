#include "base/memory/scratch_arena.h"
#include "features/rewind/rewind.h"
#include "features/rewind/snapshot_codec.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <doctest.h>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace
{

struct XorShift64
{
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;

    [[nodiscard]] std::uint64_t Next() noexcept
    {
        std::uint64_t x = state;
        x ^= x << 13U;
        x ^= x >> 7U;
        x ^= x << 17U;
        state = x;
        return x;
    }

    [[nodiscard]] std::size_t Range(std::size_t lo, std::size_t hi) noexcept
    {
        if (lo >= hi)
        {
            return lo;
        }
        return lo + static_cast<std::size_t>(Next() % (hi - lo + 1U));
    }

    [[nodiscard]] bool Chance(std::size_t num, std::size_t den) noexcept
    {
        return (Next() % den) < num;
    }
};

struct OracleFrame
{
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
};

struct OracleModel
{
    std::deque<OracleFrame> frames;
    std::size_t budget = 0;

    void SyncSuffix(std::size_t live_size)
    {
        CHECK(live_size <= frames.size());
        while (frames.size() > live_size)
        {
            frames.pop_front();
        }
    }
};

std::vector<std::uint8_t> MutatePrevFrame(XorShift64& rng, const std::vector<std::uint8_t>& prev,
                                          std::size_t pattern)
{
    std::vector<std::uint8_t> out = prev;
    if (pattern == 0U)
    {
        return out;
    }
    const std::size_t mutations = (pattern == 1U) ? rng.Range(1U, 16U) : rng.Range(32U, 512U);
    for (std::size_t i = 0; i < mutations; ++i)
    {
        const std::size_t idx = rng.Range(0U, out.size() - 1U);
        out[idx] ^= static_cast<std::uint8_t>(rng.Next() & 0xFFU);
    }
    return out;
}

void FillFreshFrame(XorShift64& rng, std::vector<std::uint8_t>& out, std::size_t pattern)
{
    if (pattern == 3U)
    {
        std::ranges::fill(out, static_cast<std::uint8_t>(rng.Next() & 0xFFU));
        return;
    }
    if (pattern == 4U)
    {
        std::ranges::fill(out, static_cast<std::uint8_t>(rng.Next() & 0xFFU));
        const std::size_t dirty = std::min<std::size_t>(out.size(), rng.Range(1U, 64U));
        for (std::size_t i = 0; i < dirty; ++i)
        {
            out[rng.Range(0U, out.size() - 1U)] = static_cast<std::uint8_t>(rng.Next() & 0xFFU);
        }
        return;
    }
    for (std::uint8_t& b : out)
    {
        b = static_cast<std::uint8_t>(rng.Next() & 0xFFU);
    }
}

std::vector<std::uint8_t> MakeFuzzFrame(XorShift64& rng, const std::vector<std::uint8_t>& prev,
                                        std::size_t max_size)
{
    const std::size_t pattern = rng.Range(0U, 5U);
    if (!prev.empty() && pattern <= 2U && prev.size() <= max_size)
    {
        return MutatePrevFrame(rng, prev, pattern);
    }
    constexpr std::array<std::size_t, 11> kSizes = {
        0U, 1U, 63U, 255U, 256U, 257U, 511U, 513U, 4095U, 4096U, 8193U,
    };
    std::size_t sz = kSizes[rng.Range(0U, kSizes.size() - 1U)];
    if (sz > max_size && rng.Chance(4U, 5U))
    {
        sz = rng.Range(0U, max_size);
    }
    std::vector<std::uint8_t> out(sz);
    FillFreshFrame(rng, out, pattern);
    return out;
}

void VerifyInvariantsAndOracle(const runtime::RewindBuffer& buf, const OracleModel& oracle)
{
    const std::size_t n = buf.Size();
    const std::size_t mem = buf.MemoryBytes();
    const std::size_t budget = buf.MemoryBudgetBytes();
    const std::size_t gops = buf.GopCount();

    CHECK(budget == oracle.budget);
    CHECK(mem <= budget);
    CHECK(buf.CanRewind() == (n > 0U));
    CHECK(n == oracle.frames.size());
    if (n == 0U)
    {
        CHECK(mem == 0U);
        CHECK(gops == 0U);
    }
    else
    {
        CHECK(gops >= 1U);
        CHECK(gops <= n);
    }

    std::uint64_t oob_vs = 0;
    std::vector<std::uint8_t> oob_bytes;
    CHECK(!buf.PeekAt(n, oob_vs, oob_bytes));
    CHECK(!buf.VSyncAt(n).has_value());

    std::uint64_t got_vs = 0;
    std::vector<std::uint8_t> got_bytes;
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto vs_opt = buf.VSyncAt(i);
        CHECK(vs_opt.has_value());
        if (vs_opt)
        {
            CHECK(*vs_opt == oracle.frames[i].vsync);
        }
        CHECK(buf.PeekAt(i, got_vs, got_bytes));
        CHECK(got_vs == oracle.frames[i].vsync);
        CHECK(got_bytes == oracle.frames[i].bytes);
    }
}

void StepSyncPush(XorShift64& rng, runtime::RewindBuffer& buf, OracleModel& oracle,
                  std::uint64_t& vsync, std::vector<std::uint8_t>& last_frame)
{
    vsync += rng.Range(1U, 180U);
    auto frame = MakeFuzzFrame(rng, last_frame, 32UZ * 1024UZ);
    const bool accepted = buf.Push(vsync, frame);
    if (oracle.budget == 0U || frame.size() > oracle.budget)
    {
        CHECK(!accepted);
        return;
    }
    CHECK(accepted);
    oracle.frames.push_back(OracleFrame{.vsync = vsync, .bytes = frame});
    oracle.SyncSuffix(buf.Size());
    CHECK(buf.Size() >= 1U);
    last_frame = std::move(frame);
}

void StepSyncPop(runtime::RewindBuffer& buf, OracleModel& oracle)
{
    std::uint64_t got_vs = 0;
    std::vector<std::uint8_t> got_bytes;
    const bool ok = buf.Pop(got_vs, got_bytes);
    if (oracle.frames.empty())
    {
        CHECK(!ok);
        return;
    }
    CHECK(ok);
    if (ok)
    {
        CHECK(got_vs == oracle.frames.back().vsync);
        CHECK(got_bytes == oracle.frames.back().bytes);
    }
    oracle.frames.pop_back();
}

void StepSyncOp(XorShift64& rng, runtime::RewindBuffer& buf, OracleModel& oracle,
                std::uint64_t& vsync, std::vector<std::uint8_t>& last_frame)
{
    const std::size_t action = rng.Range(0U, 99U);
    if (action < 58U)
    {
        StepSyncPush(rng, buf, oracle, vsync, last_frame);
        return;
    }
    if (action < 75U)
    {
        StepSyncPop(buf, oracle);
        return;
    }
    if (action < 85U)
    {
        const std::size_t keep = rng.Range(0U, oracle.frames.size() + 3U);
        buf.TruncateTo(keep);
        if (keep < oracle.frames.size())
        {
            oracle.frames.resize(keep);
        }
        return;
    }
    if (action < 95U)
    {
        constexpr std::array<std::size_t, 7> kBudgets = {
            0U, 16U, 1024U, 8192U, 24576U, 65536U, 262144U,
        };
        const std::size_t next_budget = kBudgets[rng.Range(0U, kBudgets.size() - 1U)];
        buf.SetMemoryBudget(next_budget);
        oracle.budget = next_budget;
        if (next_budget == 0U)
        {
            oracle.frames.clear();
        }
        else
        {
            oracle.SyncSuffix(buf.Size());
        }
        return;
    }
    buf.Clear();
    oracle.frames.clear();
}

void RunSyncOracleSession(std::size_t run, std::size_t keyframe_interval)
{
    XorShift64 rng{0x123456789ABCDEF0ULL ^ (static_cast<std::uint64_t>(run) * 0x9E3779B9ULL)};
    constexpr std::size_t kInitBudget = 64UZ * 1024UZ;
    runtime::RewindBuffer buf(runtime::RewindConfig{
        .max_memory_bytes = kInitBudget,
        .keyframe_interval = keyframe_interval,
        .async_compress = false,
    });
    OracleModel oracle;
    oracle.budget = kInitBudget;
    std::uint64_t vsync = 100U;
    std::vector<std::uint8_t> last_frame;

    constexpr std::size_t kOps = 600U;
    for (std::size_t op = 0; op < kOps; ++op)
    {
        StepSyncOp(rng, buf, oracle, vsync, last_frame);
        if ((op % 8U) == 0U || op + 1U == kOps)
        {
            VerifyInvariantsAndOracle(buf, oracle);
        }
        else
        {
            CHECK(buf.Size() == oracle.frames.size());
            CHECK(buf.MemoryBytes() <= buf.MemoryBudgetBytes());
        }
    }
    buf.Clear();
}

TEST_CASE("rewind_fuzz: sync oracle")
{
    constexpr std::array<std::size_t, 5> kIntervals = {
        1U, 2U, 4U, 8U, 16U,
    };
    for (std::size_t run = 0; run < kIntervals.size(); ++run)
    {
        RunSyncOracleSession(run, kIntervals[run]);
    }
    CHECK(core::memory::SharedScratchUserCount() == 0U);
}

void VerifyParity(const runtime::RewindBuffer& sync_buf, const runtime::RewindBuffer& async_buf)
{
    async_buf.FlushAsync();
    CHECK(async_buf.Size() == sync_buf.Size());
    CHECK(async_buf.GopCount() == sync_buf.GopCount());
    CHECK(async_buf.MemoryBytes() == sync_buf.MemoryBytes());
    CHECK(async_buf.MemoryBudgetBytes() == sync_buf.MemoryBudgetBytes());
    CHECK(async_buf.CanRewind() == sync_buf.CanRewind());

    std::uint64_t sv = 0;
    std::uint64_t av = 0;
    std::vector<std::uint8_t> sb;
    std::vector<std::uint8_t> ab;
    const std::size_t n = sync_buf.Size();
    for (std::size_t i = 0; i < n; ++i)
    {
        CHECK(sync_buf.VSyncAt(i) == async_buf.VSyncAt(i));
        CHECK(sync_buf.PeekAt(i, sv, sb));
        CHECK(async_buf.PeekAt(i, av, ab));
        CHECK(sv == av);
        CHECK(sb == ab);
    }
}

void StepAsyncBurstPush(XorShift64& rng, runtime::RewindBuffer& sync_buf,
                        runtime::RewindBuffer& async_buf, std::uint64_t& vsync,
                        std::vector<std::uint8_t>& prev)
{
    const std::size_t burst = rng.Range(1U, 10U);
    for (std::size_t b = 0; b < burst; ++b)
    {
        vsync += rng.Range(1U, 60U);
        auto frame = MakeFuzzFrame(rng, prev, 24UZ * 1024UZ);
        const bool s_ok = sync_buf.Push(vsync, frame);
        const bool a_ok = async_buf.Push(vsync, frame);
        CHECK(s_ok == a_ok);
        if (s_ok)
        {
            prev = std::move(frame);
        }
    }
}

void StepAsyncPop(runtime::RewindBuffer& sync_buf, runtime::RewindBuffer& async_buf)
{
    std::uint64_t sv = 0;
    std::uint64_t av = 0;
    std::vector<std::uint8_t> sb;
    std::vector<std::uint8_t> ab;
    const bool s_ok = sync_buf.Pop(sv, sb);
    const bool a_ok = async_buf.Pop(av, ab);
    CHECK(s_ok == a_ok);
    if (s_ok && a_ok)
    {
        CHECK(sv == av);
        CHECK(sb == ab);
    }
}

void StepAsyncLockstepOp(XorShift64& rng, runtime::RewindBuffer& sync_buf,
                         runtime::RewindBuffer& async_buf, std::uint64_t& vsync,
                         std::vector<std::uint8_t>& prev)
{
    const std::size_t action = rng.Range(0U, 99U);
    if (action < 55U)
    {
        StepAsyncBurstPush(rng, sync_buf, async_buf, vsync, prev);
        return;
    }
    if (action < 70U)
    {
        StepAsyncPop(sync_buf, async_buf);
        return;
    }
    if (action < 78U)
    {
        const std::size_t keep = rng.Range(0U, sync_buf.Size() + 2U);
        sync_buf.TruncateTo(keep);
        async_buf.TruncateTo(keep);
        return;
    }
    if (action < 86U)
    {
        constexpr std::array<std::size_t, 6> kBudgets = {
            0U, 4096U, 16384U, 49152U, 98304U, 262144U,
        };
        const std::size_t next_budget = kBudgets[rng.Range(0U, kBudgets.size() - 1U)];
        sync_buf.SetMemoryBudget(next_budget);
        async_buf.SetMemoryBudget(next_budget);
        return;
    }
    if (action < 92U)
    {
        async_buf.SetAsyncCompress(!async_buf.AsyncCompressEnabled());
        return;
    }
    if (action < 96U)
    {
        sync_buf.Clear();
        async_buf.Clear();
        return;
    }
    VerifyParity(sync_buf, async_buf);
}

TEST_CASE("rewind_fuzz: async sync lockstep")
{
    XorShift64 rng{0xCAFEBABEDEADBEEFULL};
    constexpr std::size_t kInitBudget = 96UZ * 1024UZ;
    runtime::RewindBuffer sync_buf(runtime::RewindConfig{
        .max_memory_bytes = kInitBudget,
        .keyframe_interval = 6U,
        .async_compress = false,
    });
    runtime::RewindBuffer async_buf(runtime::RewindConfig{
        .max_memory_bytes = kInitBudget,
        .keyframe_interval = 6U,
        .async_compress = true,
    });

    std::uint64_t vsync = 1U;
    std::vector<std::uint8_t> prev;
    constexpr std::size_t kRounds = 400U;
    for (std::size_t r = 0; r < kRounds; ++r)
    {
        StepAsyncLockstepOp(rng, sync_buf, async_buf, vsync, prev);
        if ((r % 15U) == 0U || r + 1U == kRounds)
        {
            VerifyParity(sync_buf, async_buf);
        }
    }
    sync_buf.Clear();
    async_buf.Clear();
    CHECK(sync_buf.AllocatedBytes() == 0U);
    CHECK(async_buf.AllocatedBytes() == 0U);
    CHECK(core::memory::SharedScratchUserCount() == 0U);
}

TEST_CASE("rewind_fuzz: owned capture reuse and accounting")
{
    runtime::RewindBuffer buf(runtime::RewindConfig{
        .max_memory_bytes = 64UZ * 1024UZ,
        .keyframe_interval = 4U,
        .async_compress = true,
    });
    constexpr std::size_t kFrameBytes = 4096U;
    std::vector<std::vector<std::uint8_t>> expected;
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        auto cap = buf.AcquireCaptureBuffer(kFrameBytes);
        CHECK(cap.capacity >= kFrameBytes);
        for (std::size_t j = 0U; j < kFrameBytes; ++j)
        {
            cap.data[j] = static_cast<std::uint8_t>((j + (i * 17U)) & 0xFFU);
        }
        cap.size = kFrameBytes;
        expected.emplace_back(cap.data.get(), cap.data.get() + cap.size);
        CHECK(buf.TryPushOwned(500ULL + i, std::move(cap)));
        buf.FlushAsync();
        CHECK(buf.AllocatedBytes() >= buf.MemoryBytes());
    }
    CHECK(buf.Size() == expected.size());
    CHECK(core::memory::SharedScratchUserCount() == 0U);
    std::uint64_t vs = 0U;
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0U; i < expected.size(); ++i)
    {
        CHECK((buf.PeekAt(i, vs, out) && vs == 500ULL + i && out == expected[i]));
    }
    buf.Clear();
    CHECK(buf.AllocatedBytes() == 0U);
}

TEST_CASE("rewind_fuzz: delta header validation and tight 8MiB GOP wraps")
{
    runtime::Lz4DeltaCodec codec;
    std::vector<std::uint8_t> out;

    // Odd and non-multiple-of-256 sizes round-trip, and unused bitmap tail bits are rejected.
    constexpr std::array<std::size_t, 7> kEdgeSizes = {0U, 1U, 255U, 256U, 257U, 511U, 4097U};
    for (const std::size_t sz : kEdgeSizes)
    {
        std::vector<std::uint8_t> base(sz, 0x11U);
        std::vector<std::uint8_t> target = base;
        if (sz > 0U)
        {
            target[0] ^= 0x5AU;
            target[sz - 1U] ^= 0xA5U;
        }
        std::vector<std::uint8_t> delta;
        CHECK(codec.Encode(base, target, delta));
        CHECK(runtime::Lz4DeltaCodec::Decode(base, delta, out));
        CHECK(out == target);

        // Wrong page size (4096B / 512B), corrupt magic, and truncated headers fail cleanly.
        if (delta.size() >= 10U)
        {
            auto bad_magic = delta;
            bad_magic[0] ^= 0x01U;
            CHECK(!runtime::Lz4DeltaCodec::Decode(base, bad_magic, out));

            auto old_page = delta;
            if (old_page.size() >= 10U)
            {
                old_page[8] = 0x00U;
                old_page[9] = 0x10U; // 4096
                CHECK(!runtime::Lz4DeltaCodec::Decode(base, old_page, out));
            }

            auto page_512 = delta;
            if (page_512.size() >= 10U)
            {
                page_512[8] = 0x00U;
                page_512[9] = 0x02U; // 512
                CHECK(!runtime::Lz4DeltaCodec::Decode(base, page_512, out));
            }

            auto truncated = delta;
            truncated.resize(delta.size() - 1U);
            CHECK(!runtime::Lz4DeltaCodec::Decode(base, truncated, out));
        }
        if (sz == 257U && delta.size() > 10U)
        {
            // 257 bytes = 2 pages; bits 2..7 in the 1-byte bitmap are out of bounds.
            auto oob_bit = delta;
            oob_bit[10] |= 0x80U;
            CHECK(!runtime::Lz4DeltaCodec::Decode(base, oob_bit, out));
        }
    }

    // Legacy headerless format ([raw_size:u32 LE][bitmap][lz4]) is rejected by BDL2 magic check.
    const std::vector<std::uint8_t> legacy_base(512U, 0x22U);
    std::vector<std::uint8_t> legacy_blob(16U, 0U);
    legacy_blob[1] = 0x02U; // 512 in little-endian u32
    CHECK(!runtime::Lz4DeltaCodec::Decode(legacy_base, legacy_blob, out));

    // Multiple GOP wraps and budget eviction at tight 8 MiB budget with ~4.38 MiB frames.
    constexpr std::size_t kFrameBytes = (4UZ * 1024UZ * 1024UZ) + 137U;
    constexpr std::size_t kTightBudget = 8UZ * 1024UZ * 1024UZ;
    runtime::RewindBuffer buf(runtime::RewindConfig{
        .max_memory_bytes = kTightBudget,
        .keyframe_interval = 4U,
        .async_compress = true,
    });
    XorShift64 rng{0x13579BDF2468ACE0ULL};
    std::vector<std::uint8_t> frame(kFrameBytes);
    // Mix zeroed and random blocks so keyframes compress to ~2.7 MiB (multi-GOP wrap + eviction).
    for (std::size_t off = 0U; off < kFrameBytes; off += 256U)
    {
        const std::size_t end = std::min(kFrameBytes, off + 256U);
        const bool zero_block = ((off / 256U) % 3U) == 0U;
        for (std::size_t j = off; j < end; j += 8U)
        {
            const std::uint64_t r = zero_block ? 0U : rng.Next();
            const std::size_t chunk_end = std::min(end, j + 8U);
            for (std::size_t k = j; k < chunk_end; ++k)
            {
                frame[k] = static_cast<std::uint8_t>(r >> ((k - j) * 8U));
            }
        }
    }
    std::uint64_t last_vsync = 0U;
    bool saw_eviction = false;
    std::size_t max_size = 0U;
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        for (std::size_t off = 0U; off < 64UZ * 1024UZ; off += 257U)
        {
            frame[(i * 4096U + off) % kFrameBytes] ^= static_cast<std::uint8_t>(i + 1U);
        }
        auto cap = buf.AcquireCaptureBuffer(kFrameBytes);
        std::copy(frame.begin(), frame.end(), cap.data.get());
        cap.size = kFrameBytes;
        last_vsync = 1000ULL + (i * 180ULL);
        CHECK(buf.TryPushOwned(last_vsync, std::move(cap)));
        buf.FlushAsync();
        CHECK(buf.MemoryBytes() <= kTightBudget);
        CHECK(buf.AllocatedBytes() >= buf.MemoryBytes());
        if (buf.Size() < max_size)
        {
            saw_eviction = true;
        }
        max_size = std::max(max_size, buf.Size());
    }
    CHECK(saw_eviction);
    CHECK(buf.GopCount() >= 2U);
    std::uint64_t got_vs = 0U;
    CHECK((buf.Pop(got_vs, out) && got_vs == last_vsync && out == frame));
    buf.Clear();
    CHECK(buf.AllocatedBytes() == 0U);
}

void FuzzRandomGarbage(XorShift64& rng, std::span<const std::uint8_t> base)
{
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < 200U; ++i)
    {
        std::vector<std::uint8_t> junk(rng.Range(0U, 256U));
        for (std::uint8_t& b : junk)
        {
            b = static_cast<std::uint8_t>(rng.Next() & 0xFFU);
        }
        (void)runtime::Lz4DeltaCodec::Decompress(junk, out, 64UZ * 1024UZ);
        (void)runtime::Lz4DeltaCodec::Decode(base, junk, out);
        (void)runtime::XorRleDecode(base, junk, out);
    }
}

void MutatePayload(XorShift64& rng, std::vector<std::uint8_t>& buf, std::size_t mode,
                   bool corrupt_bitmap)
{
    if (buf.empty())
    {
        return;
    }
    if (mode == 0U)
    {
        buf.resize(rng.Range(0U, buf.size() - 1U));
        return;
    }
    if (mode == 1U)
    {
        buf[rng.Range(0U, buf.size() - 1U)] ^= static_cast<std::uint8_t>(1U << rng.Range(0U, 7U));
        return;
    }
    if (buf.size() >= 4U)
    {
        buf[3] = 0x7FU;
    }
    if (corrupt_bitmap && buf.size() >= 11U)
    {
        buf[10] |= 0x80U;
    }
    buf.push_back(0xFFU);
}

TEST_CASE("rewind_fuzz: corrupt codecs")
{
    XorShift64 rng{0xFEEDFACE12345678ULL};
    runtime::Lz4DeltaCodec codec;
    constexpr std::size_t kBaseSize = 8192U;
    std::vector<std::uint8_t> base(kBaseSize);
    for (std::uint8_t& b : base)
    {
        b = static_cast<std::uint8_t>(rng.Next() & 0xFFU);
    }
    std::vector<std::uint8_t> target = base;
    for (std::size_t i = 0; i < 64U; ++i)
    {
        target[rng.Range(0U, kBaseSize - 1U)] ^= 0xA5U;
    }

    std::vector<std::uint8_t> valid_comp;
    std::vector<std::uint8_t> valid_delta;
    std::vector<std::uint8_t> valid_rle;
    CHECK(codec.Compress(base, valid_comp));
    CHECK(codec.Encode(base, target, valid_delta));
    CHECK(runtime::XorRleEncode(base, target, valid_rle));

    FuzzRandomGarbage(rng, base);

    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < 200U; ++i)
    {
        auto mut_comp = valid_comp;
        auto mut_delta = valid_delta;
        auto mut_rle = valid_rle;
        const std::size_t mode = rng.Range(0U, 2U);
        MutatePayload(rng, mut_comp, mode, false);
        MutatePayload(rng, mut_delta, mode, true);
        MutatePayload(rng, mut_rle, mode, false);
        (void)runtime::Lz4DeltaCodec::Decompress(mut_comp, out, 64UZ * 1024UZ);
        (void)runtime::Lz4DeltaCodec::Decode(base, mut_delta, out);
        (void)runtime::XorRleDecode(base, mut_rle, out);
    }

    CHECK(runtime::Lz4DeltaCodec::Decompress(valid_comp, out));
    CHECK(out == base);
    CHECK(runtime::Lz4DeltaCodec::Decode(base, valid_delta, out));
    CHECK(out == target);
    CHECK(runtime::XorRleDecode(base, valid_rle, out));
    CHECK(out == target);
}
} // namespace
