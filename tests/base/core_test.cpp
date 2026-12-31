#include "engine/core/clock.h"
#include "engine/core/fs/file_watcher.h"
#include "engine/core/fs/fs.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/log/log_core.h"
#include "engine/core/log/metrics.h"
#include "engine/core/math/bits.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/math.h"
#include "engine/core/math/rng.h"
#include "engine/core/math/sha256.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/cache_pool.h"
#include "engine/core/memory/memory.h"
#include "engine/core/memory/raii.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"

#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
#include <filesystem>
#include <limits>
#include <memory_resource>
#include <new>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace core::test
{
namespace
{
namespace fs = std::filesystem;
namespace u = core;

constexpr std::array<std::uint8_t, 8> kSample = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
static_assert(core::endian::ReadLe16(kSample.data()) == 0x2301U &&
              core::endian::ReadBe16(kSample.data()) == 0x0123U &&
              core::endian::ReadLe32(kSample.data()) == 0x67452301U &&
              core::endian::ReadBe32(kSample.data()) == 0x01234567U &&
              core::endian::ReadLe64(kSample.data()) == 0xEFCDAB8967452301ULL);
static_assert(
    []
    {
        std::array<std::uint8_t, 16> b{};
        core::endian::WriteLe16(b.data(), 0xCAFEU);
        core::endian::WriteLe32(b.data() + 2, 0x12345678U);
        core::endian::WriteInt<std::uint16_t, true>(b.data() + 6, 0xABCDU);
        core::endian::WriteLe64(b.data() + 8, 0x0123456789ABCDEFULL);
        return b[6] == 0xAB && core::endian::TryReadInt<std::uint16_t, true>(b, 6) == 0xABCDU &&
               core::endian::ReadLe16(b.data()) == 0xCAFEU &&
               core::endian::TryReadLe32(b, 2) == 0x12345678U &&
               !core::endian::TryReadLe32(b, 13).has_value() &&
               core::endian::ReadLe64(b.data() + 8) == 0x0123456789ABCDEFULL &&
               core::endian::ReadBe24(kSample.data()) == 0x012345U &&
               core::endian::ReadLe<std::int16_t>(b.data()) == static_cast<std::int16_t>(0xCAFEU) &&
               core::endian::TryReadLe<std::int16_t>(b, 0) == static_cast<std::int16_t>(0xCAFEU) &&
               !core::endian::TryReadLe<std::int16_t>(b, 15).has_value();
    }());
static_assert(
    []
    {
        std::array<std::uint8_t, 10> buf{};
        core::endian::WriteLe<std::int16_t>(buf.data(), -1234);
        core::endian::WriteLe64(buf.data() + 2, 0x1122334455667788ULL);
        core::endian::ByteReader rd(buf);
        std::int16_t s = 0;
        std::uint64_t q = 0;
        return rd.Position() == 0U && rd.Remaining() == 10U && rd.ReadLe(s) && s == -1234 &&
               rd.ReadLe(q) && q == 0x1122334455667788ULL && rd.Empty() && !rd.ReadLe(s);
    }());
static_assert(core::string::IsAsciiSpace(' ') && core::string::IsAsciiSpace('\t') &&
              !core::string::IsAsciiSpace('a') && core::string::IsAsciiDigit('7') &&
              !core::string::IsAsciiDigit('g') && core::string::IsAsciiAlpha('Q') &&
              core::string::IsAsciiAlnum('9') && core::string::IsAsciiHex('f') &&
              core::string::IsAsciiHex('F') && !core::string::IsAsciiHex('z') &&
              core::string::ToLowerAsciiChar('Z') == 'z' &&
              core::string::ToUpperAsciiChar('a') == 'A');
static_assert(core::rng::SplitMix64Mix(0ULL) == 0ULL);
static_assert(
    []
    {
        std::uint64_t state = 0ULL;
        const std::uint64_t first = core::rng::NextSplitMix64(state);
        auto prng = core::rng::Xoshiro256::Seed(12345ULL);
        const std::uint64_t sample = prng.Next();
        const std::uint64_t bounded = prng.NextBounded(100ULL);
        return state == 0x9E3779B97F4A7C15ULL && first == 0xE220A8397B1DCDAFULL && sample != 0ULL &&
               bounded < 100ULL;
    }());
constexpr std::array<std::int16_t, 4> kSampleWords = {0x2301, 0x6745, -0x5477, -0x1033};
constexpr std::uint64_t kSampleFnv = 0x9ED00E1AF2C13F65ULL;
static_assert(core::hash::Fnv1a64(kSample) == kSampleFnv);
static_assert(core::hash::Fnv1a64Le16<std::int16_t>(kSampleWords) == kSampleFnv);
static_assert(core::hash::Fnv1a64Update(core::hash::Fnv1a64(std::span(kSample).first<3>()),
                                        std::span(kSample).subspan<3>()) == kSampleFnv);
static_assert(core::math::Clamp(-5, 1, 10) == 1 && core::math::Clamp(4, 1, 10) == 4 &&
              core::math::Clamp(99, 1, 10) == 10 && core::math::Clamp(7, 7, 7) == 7 &&
              core::math::Clamp<std::uint64_t>(5U, 10U, 20U) == 10U &&
              core::math::Clamp(2.5F, 0.0F, 1.0F) == 1.0F &&
              core::math::Clamp(-0.5F, 0.0F, 1.0F) == 0.0F &&
              core::math::Clamp(0.25F, 0.0F, 1.0F) == 0.25F &&
              core::math::Clamp16(70000) == 32767 && core::math::Clamp16(-70000) == -32768 &&
              core::math::Clamp16(-3) == -3);
static_assert(core::math::CeilDiv(0, 100) == 0 && core::math::CeilDiv(1, 100) == 1 &&
              core::math::CeilDiv(100, 100) == 1 && core::math::CeilDiv(101, 100) == 2 &&
              core::math::CeilDiv(-1, 10) == 0 && core::math::CeilDiv(-11, 10) == -1 &&
              core::math::CeilDiv<std::uint32_t>(7U, 2U) == 4U);
static_assert(core::math::DivRoundNearest(255, 31) == 8 &&
              core::math::DivRoundNearest(31 * 255, 31) == 255 &&
              core::math::DivRoundNearest(127, 255) == 0 &&
              core::math::DivRoundNearest(128, 255) == 1 &&
              core::math::DivRoundNearest(100, 100) == 1);
static_assert(core::math::MoveTowards(0.0F, 1.0F, 0.25F) == 0.25F &&
              core::math::MoveTowards(1.0F, 0.0F, 0.25F) == 0.75F &&
              core::math::MoveTowards(0.9F, 1.0F, 0.25F) == 1.0F &&
              core::math::MoveTowards(3, 3, 10) == 3);
static_assert(core::math::PosMod(-1, 12) == 11 && core::math::PosMod(13, 12) == 1 &&
              core::math::PosMod(-12, 12) == 0 && core::math::PosMod(5, 12) == 5);
static_assert(core::math::SignExtend<11>(0x7FFU) == -1 &&
              core::math::SignExtend<11>(0x400U) == -1024 &&
              core::math::SignExtend<11>(0x3FFU) == 1023 &&
              core::math::SignExtend<11>(0xFFFFU) == -1);
static_assert(core::math::AlignUp(13U, 4U) == 16U && core::math::AlignDown(13U, 4U) == 12U &&
              core::math::AlignUp(2353U, 2352U) == 4704U && core::math::AlignUp(100U, 0U) == 100U &&
              core::math::SignExtend<4>(0xFU) == -1 &&
              core::math::SignExtend<12>(0x800U) == -2048 &&
              core::math::XorChecksum(kSample) ==
                  (0x01U ^ 0x23U ^ 0x45U ^ 0x67U ^ 0x89U ^ 0xABU ^ 0xCDU ^ 0xEFU));

CORE_NOINLINE void TestStringsAndFs()
{
    CHECK((core::string::TrimAscii(" \t hi \r\n") == "hi" &&
           core::string::TrimAscii(" \t ").empty() &&
           core::string::TrimRightAscii(" \t hi \r\n") == " \t hi"));
    CHECK((core::string::LowerAscii("AbC-1_z!") == "abc-1_z!" &&
           core::string::UpperAscii("AbC-1_z!") == "ABC-1_Z!"));
    CHECK((core::string::EqualsIgnoreCaseAscii("SLUS_004.22", "slus_004.22") &&
           !core::string::EqualsIgnoreCaseAscii("abc", "abd") &&
           core::string::StartsWithIgnoreCaseAscii("BOOT = cdrom:", "boot =") &&
           !core::string::StartsWithIgnoreCaseAscii("ab", "abc") &&
           core::string::EndsWithIgnoreCaseAscii("Game.CUE", ".cue") &&
           !core::string::EndsWithIgnoreCaseAscii("a", ".cue") &&
           core::string::ContainsIgnoreCaseAscii("AlphaBetaGamma", "BETA") &&
           core::string::ContainsIgnoreCaseAscii("abc", "") &&
           !core::string::ContainsIgnoreCaseAscii("ab", "abc")));
    std::string replaced = "foo/bar/foo";
    core::string::ReplaceAll(replaced, "foo", "baz");
    CHECK(replaced == "baz/bar/baz");
    CHECK(core::string::ParseInt<int>("42") == 42);
    CHECK(core::string::ParseInt<int>("-17") == -17);
    CHECK(core::string::ParseInt<std::uint32_t>("ff", 16) == 255U);
    CHECK(!core::string::ParseInt<int>("42x").has_value());
    CHECK(!core::string::ParseInt<int>(" 42").has_value());
    CHECK(!core::string::ParseInt<int>("").has_value());
    CHECK(core::string::ParseFiniteFloat<double>("3.5") == doctest::Approx(3.5));
    CHECK(core::string::ParseFiniteFloat<float>("-0.25") == doctest::Approx(-0.25F));
    CHECK(!core::string::ParseFiniteFloat<double>("inf").has_value());
    CHECK(!core::string::ParseFiniteFloat<double>("nan").has_value());
    CHECK(!core::string::ParseFiniteFloat<double>("1.0x").has_value());
    CHECK(!core::string::ParseFiniteFloat<double>(" 1.0").has_value());
    const std::string_view hash_text = "bof3";
    CHECK(core::hash::Fnv1a64(hash_text) == core::hash::Fnv1a64(core::hash::AsBytes(hash_text)));
    CHECK(core::hash::FastHash64(hash_text) ==
          core::hash::FastHash64(core::hash::AsBytes(hash_text)));
    CHECK(core::hash::Fnv1a64Update(core::hash::kFnv1a64OffsetBasis, hash_text) ==
          core::hash::Fnv1a64(hash_text));
    const std::uint64_t val64 = 0x0102030405060708ULL;
    CHECK(core::hash::Fnv1a64UpdateLe64(core::hash::kFnv1a64OffsetBasis, val64) ==
          core::hash::Fnv1a64(core::hash::AsBytes(val64)));
    CHECK(core::hash::HashCombine64(1ULL, 2ULL) != 1ULL);
    std::vector<std::uint8_t> appended;
    core::endian::AppendLe<std::int16_t>(appended, -513);
    CHECK((appended.size() == 2U && core::endian::TryReadLe<std::int16_t>(appended, 0) == -513));
    std::vector<std::byte> appended_bytes;
    core::endian::AppendLe<std::uint32_t>(appended_bytes, 0x12345678U);
    core::endian::AppendLe<std::uint32_t>(appended_bytes, 3U);
    for (const char c : std::string_view("abc"))
    {
        appended_bytes.push_back(static_cast<std::byte>(c));
    }
    core::endian::ByteReader br_bytes(appended_bytes);
    std::uint32_t roundtrip_u32 = 0U;
    std::string roundtrip_str;
    CHECK((br_bytes.ReadLe(roundtrip_u32) && roundtrip_u32 == 0x12345678U &&
           br_bytes.ReadStringLe32(roundtrip_str) && roundtrip_str == "abc" && br_bytes.Empty()));
    std::array<std::uint8_t, 12> br_buf{};
    core::endian::WriteLe32(br_buf.data(), std::bit_cast<std::uint32_t>(1.5F));
    core::endian::WriteLe64(br_buf.data() + 4, std::bit_cast<std::uint64_t>(-2.25));
    core::endian::ByteReader br(br_buf);
    float f32 = 0.0F;
    double f64 = 0.0;
    CHECK((br.ReadF32Le(f32) && f32 == 1.5F && br.ReadF64Le(f64) && f64 == -2.25 && br.Empty()));
    CHECK((core::hash::AsBytes(std::span<const std::int16_t>(kSampleWords.data(), 0U)).empty()));
    CHECK((core::hash::AsBytes(val64).size() == sizeof(val64)));
    const auto split = core::string::SplitTrimmed(" , alpha , , beta , ", ',');
    CHECK((split.size() == 2 && split[0] == "alpha" && split[1] == "beta" &&
           core::string::SplitTrimmed("A ++ B", '+', false).size() == 3));
    const std::array<std::uint8_t, 4> hex = {0x00, 0x0A, 0xDE, 0xAF};
    CHECK((core::string::HexEncode(hex) == "000adeaf" &&
           core::string::HexEncode(hex, true) == "000ADEAF"));
    CHECK(core::fs::PathUTF8(fs::path{}).empty());
    CHECK(core::fs::PathUTF8(fs::path("dir/file name.bin")) == "dir/file name.bin");
    CHECK(core::fs::PathUTF8(fs::path(u8"caf\u00E9/\u65E5\u672C\u8A9E.bin")) ==
          "caf\xC3\xA9/\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E.bin");
#if !defined(__EMSCRIPTEN__)
    std::string launch_err;
    CHECK(!core::os::LaunchProcessDetached(fs::path("/nonexistent/bof3_launch_detached_missing"),
                                           {}, &launch_err));
    CHECK(!launch_err.empty());
#endif

    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path(ec) / ("bof3-utils-test-" + std::to_string(stamp));
    fs::remove_all(dir, ec);
    std::string err;
    const fs::path file = dir / "a" / "b" / "data.bin";
    const std::vector<std::uint8_t> v1 = {0x00, 0x01, 0xFF};
    const std::vector<std::uint8_t> v2 = {0x42, 0x43};
    CHECK((core::fs::WriteFileAtomic(file, v1, &err) && err.empty() &&
           core::fs::ReadFileBytes(file) == v1 &&
           !fs::exists(fs::path(file.string() + ".tmp"), ec)));
    CHECK((core::fs::WriteFileAtomic(file, v2, &err) && core::fs::ReadFileBytes(file) == v2 &&
           !core::fs::ReadFileBytes(dir / "missing.bin", &err).has_value() && !err.empty()));
    const fs::path out_path = dir / "out" / "audio.bin";
    CHECK(core::fs::EnsureParentDir(out_path, &err));
    if (u::memory::UniqueFile out = core::fs::OpenFile(out_path, "wb"))
    {
        (void)std::fwrite("RIFF", 1U, 4U, out.get());
    }
    CHECK(!core::fs::OpenFile(out_path, "wbx"));
    CHECK((core::fs::ReadFileBytes(out_path) == std::vector<std::uint8_t>{'R', 'I', 'F', 'F'} &&
           !core::fs::OpenFile(dir, "wb")));
    fs::remove_all(dir, ec);
}

struct DummyOwner
{
    int release_count = 0;
    int last_id = 0;
};

struct DummyResource
{
    int id = 0;
};

void ReleaseDummyResource(DummyOwner* owner, DummyResource* res)
{
    ++owner->release_count;
    owner->last_id = res->id;
}

using DummyBound = core::memory::BoundHandle<DummyOwner, DummyResource, ReleaseDummyResource>;

void TestRaii()
{
    int exit_hits = 0;
    {
        auto guard = core::memory::MakeScopeExit([&]() { ++exit_hits; });
        auto moved = std::move(guard);
    }
    CHECK(exit_hits == 1);
    {
        auto released = core::memory::MakeScopeExit([&]() { ++exit_hits; });
        released.Release();
    }
    CHECK(exit_hits == 1);

    DummyOwner owner{};
    DummyResource r1{.id = 7};
    DummyResource r2{.id = 9};
    {
        DummyBound h(&owner, &r1);
        CHECK((static_cast<bool>(h) && h.Get() == &r1 && h.OwnerPtr() == &owner));
        DummyBound h2 = std::move(h);
        CHECK((owner.release_count == 0 && h2.Get() == &r1));
        h2.Reset(&owner, &r2);
        CHECK((owner.release_count == 1 && owner.last_id == 7));
    }
    CHECK((owner.release_count == 2 && owner.last_id == 9));

    core::memory::UniqueMalloc<int> mem(static_cast<int*>(std::malloc(sizeof(int))));
    CHECK(mem != nullptr);
}

void TestAsyncLog()
{
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path log_file =
        fs::temp_directory_path(ec) / ("bof3-log-test-" + std::to_string(stamp) + ".log");
    u::Log::SetStderr(false);
    u::Log::SetLevel(u::LogLevel::Debug);
    CHECK((u::Log::Open(log_file) && u::Log::Path() == log_file));
    constexpr int kThreads = 4;
    constexpr int kPerThread = 64;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t)
    {
        workers.emplace_back(
            [t]()
            {
                for (int i = 0; i < kPerThread; ++i)
                {
                    u::Log::Info("mt", "worker={} item={}", t, i);
                }
                for (int i = 0; i < kPerThread; ++i)
                {
                    u::Log::Flush();
                }
            });
    }
    for (std::thread& w : workers)
    {
        w.join();
    }
    u::Log::Flush();
    std::array<char, 256> tail{};
    CHECK(u::Log::CopyTailUnsafe(tail) > 0U);
    u::Log::Close();
    const auto bytes = core::fs::ReadFileBytes(log_file);
    CHECK((bytes.has_value() && !bytes->empty()));
    fs::remove(log_file, ec);
    u::Log::SetStderr(true);
}

void TestLogChannelsAndDirectCalls()
{
    u::Log::SetStderr(false);
    u::Log::ClearChannelLevels();
    u::Log::SetLevel(u::LogLevel::Warn);
    CHECK(u::Log::ApplyChannelSpec("cd=debug,spu=off"));
    CHECK(u::Log::ShouldLog(u::LogLevel::Debug, "cd"));
    CHECK(!u::Log::ShouldLog(u::LogLevel::Error, "spu"));
    CHECK(!u::Log::ShouldLog(u::LogLevel::Info, "other"));
    u::Log::ClearChannelLevels();
    u::Log::SetStderr(true);
}

void TestLogRingAndRotation()
{
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path log_file =
        fs::temp_directory_path(ec) / ("bof3-log-rot-" + std::to_string(stamp) + ".log");
    fs::path prev_file = log_file;
    prev_file.replace_extension(".previous.log");

    u::Log::SetStderr(false);
    std::vector<u::LogEntry> latest;
    const std::uint64_t seq_before = u::Log::ReadRing(0U, latest, 1U);
    constexpr std::size_t kCapBytes = 120U;
    constexpr int kRotLines = 6;
    u::Log::SetMaxFileBytes(kCapBytes);
    CHECK(u::Log::Open(log_file));
    for (int i = 0; i < kRotLines; ++i)
    {
        u::Log::Error("cd", "rotation-entry-{:02}-payload-padding", i);
    }
    u::Log::Flush();
    u::Log::Close();
    u::Log::SetMaxFileBytes(u::Log::kDefaultMaxFileBytes);

    std::vector<u::LogEntry> ring;
    u::Log::ReadRing(seq_before, ring);
    CHECK(ring.size() >= static_cast<std::size_t>(kRotLines));
    CHECK(fs::exists(prev_file, ec));
    fs::remove(log_file, ec);
    fs::remove(prev_file, ec);
    u::Log::SetStderr(true);
}

void CheckBorrowedArena()
{
    u::memory::Arena empty;
    CHECK((empty.Capacity() == 0U && empty.Used() == 0U && empty.Remaining() == 0U));
    CHECK((empty.AllocBytes(1U) == nullptr && !empty.Owns(&empty)));

    alignas(std::max_align_t) std::array<std::byte, 128U> buf{};
    u::memory::Arena arena(std::span<std::byte>(buf.data(), buf.size()));
    CHECK((arena.Capacity() == 128U && arena.Remaining() == 128U && arena.Peak() == 0U));
    CHECK((arena.Owns(buf.data()) && arena.Owns(buf.data() + 127U)));
    CHECK((!arena.Owns(buf.data() + 128U) && !arena.Owns(nullptr) && !arena.Owns(&arena)));

    const auto* first = arena.Alloc<std::uint32_t>(2U);
    CHECK((first != nullptr && arena.Owns(first) && arena.Used() == 8U && arena.Peak() == 8U));
    CHECK(arena.AllocSpan<std::uint32_t>(0U).empty());
    const std::size_t peak = arena.Peak();
    arena.Reset();
    CHECK((arena.Used() == 0U && arena.Peak() == peak));
}

void CheckStackArenaAndScope()
{
    u::memory::StackArena<256> stack_arena;
    u::memory::Arena& arena = stack_arena.Get();
    CHECK((arena.Capacity() == 256U && arena.Used() == 0U));

    auto* a = stack_arena.Alloc<std::uint32_t>(4U);
    CHECK(a != nullptr);
    CHECK(reinterpret_cast<std::uintptr_t>(a) % alignof(std::uint32_t) == 0U);
    const u::memory::ArenaMark mark = arena.Mark();
    CHECK(mark.IsValid());
    {
        u::memory::ArenaScope scope(stack_arena);
        CHECK((arena.AllocBytes(16U, 8U) != nullptr && arena.Used() > mark.offset));
        {
            u::memory::ArenaScope inner(arena);
            CHECK(arena.AllocBytes(17U, 32U) != nullptr);
            CHECK(arena.Used() > mark.offset + 17U);
        }
        CHECK(arena.Used() < arena.Peak());
    }
    CHECK((arena.Used() == mark.offset && arena.Peak() > mark.offset));
    CHECK(arena.AllocBytes(512U) == nullptr);
    arena.Reset();
    CHECK(arena.Used() == 0U);
}

void CheckHeapArenaMoveSemantics()
{
    u::memory::HeapArena empty_heap(0U);
    CHECK((empty_heap.Capacity() == 0U && empty_heap.Alloc<std::uint8_t>() == nullptr));

    u::memory::HeapArena heap_arena(128U);
    const u::memory::ArenaMark start = heap_arena.Mark();
    auto span = heap_arena.AllocSpan<std::uint64_t>(4U);
    CHECK(span.size() == 4U);
    const std::size_t used_before = heap_arena.Used();
    const std::size_t peak_before = heap_arena.Peak();
    CHECK((used_before == 32U && peak_before == 32U));

    u::memory::HeapArena moved(std::move(heap_arena));
    CHECK((moved.Capacity() == 128U && moved.Used() == used_before && moved.Peak() == peak_before));
    CHECK((moved.Remaining() == 128U - used_before && moved.Owns(span.data())));
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK((heap_arena.Capacity() == 0U && heap_arena.Used() == 0U));
    CHECK(heap_arena.Alloc<std::uint32_t>() == nullptr);
    CHECK(!heap_arena.Rewind(start));
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(moved.AllocSpan<std::uint64_t>(4U).size() == 4U);
    CHECK((moved.Used() == 64U && moved.Rewind(start) && moved.Used() == 0U));

    CHECK(moved.AllocBytes(24U) != nullptr);
    u::memory::HeapArena assigned(64U);
    CHECK(assigned.AllocBytes(8U) != nullptr);
    assigned = std::move(moved);
    CHECK((assigned.Capacity() == 128U && assigned.Used() == 24U && assigned.Peak() == 64U));
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK((moved.Capacity() == 0U && moved.Used() == 0U));
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
}

void CheckArenaMarkAndRewind()
{
    u::memory::StackArena<128> a;
    u::memory::StackArena<128> b;
    CHECK(!u::memory::ArenaMark{}.IsValid());
    CHECK(!a.Rewind(u::memory::ArenaMark{}));

    const auto* first = a.Alloc<std::uint8_t>(16U);
    CHECK(first != nullptr);
    const u::memory::ArenaMark m1 = a.Mark();
    CHECK(a.Alloc<std::uint8_t>(16U) != nullptr);
    const u::memory::ArenaMark m2 = a.Mark();
    CHECK(a.Alloc<std::uint8_t>(16U) != nullptr);

    // Wrong owner rejected.
    CHECK(b.Alloc<std::uint8_t>(48U) != nullptr);
    CHECK((!b.Rewind(m1) && b.Used() == 48U));

    // Rewind with keep_bytes preserves prefix and rejects out-of-range keeps.
    CHECK((!a.Rewind(m1, 33U) && a.Used() == 48U));
    CHECK(!a.Rewind(m1, std::numeric_limits<std::size_t>::max()));
    CHECK((a.Rewind(m1, 8U) && a.Used() == 24U));
    CHECK((!a.Rewind(m2) && a.Used() == 24U));
    CHECK((a.Rewind(m1) && a.Used() == 16U));

    // Reset bumps generation and invalidates prior marks even after re-allocating.
    a.Reset();
    CHECK(a.Alloc<std::uint8_t>(32U) != nullptr);
    CHECK((!a.Rewind(m1) && a.Used() == 32U));
}

void CheckArenaOverflowAndAlignment()
{
    u::memory::StackArena<64> arena;
    constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();
    CHECK(arena.AllocBytes(8U, 0U) == nullptr);
    CHECK(arena.AllocBytes(8U, 3U) == nullptr);
    CHECK(arena.AllocBytes(8U, 6U) == nullptr);
    constexpr std::size_t kHugeAlign = std::size_t{1}
                                       << (std::numeric_limits<std::size_t>::digits - 1);
    CHECK(arena.AllocBytes(8U, kHugeAlign) == nullptr);
    CHECK(arena.AllocBytes(kMaxSize, 8U) == nullptr);
    CHECK(arena.Alloc<std::uint64_t>(kMaxSize) == nullptr);
    CHECK(arena.Alloc<std::uint64_t>((kMaxSize / sizeof(std::uint64_t)) + 1U) == nullptr);
    CHECK(arena.AllocSpan<std::uint64_t>(kMaxSize).empty());
    CHECK(arena.Used() == 0U);

    auto* aligned = arena.AllocBytes(4U, 32U);
    CHECK((aligned != nullptr && reinterpret_cast<std::uintptr_t>(aligned) % 32U == 0U));
}

void CheckArenaAsanPoisoning()
{
    alignas(std::max_align_t) std::array<std::byte, 128U> buf{};
    {
        u::memory::Arena arena(buf);
        if constexpr (u::memory::kArenaAsanEnabled)
        {
            CHECK(u::memory::detail::IsAddressPoisoned(buf.data()));
        }
        auto* byte_ptr = static_cast<std::byte*>(arena.AllocBytes(1U, 1U));
        CHECK(byte_ptr != nullptr);
        const u::memory::ArenaMark mark = arena.Mark();
        auto* aligned = static_cast<std::byte*>(arena.AllocBytes(8U, 16U));
        CHECK((aligned != nullptr && aligned > byte_ptr + 1U));
        if constexpr (u::memory::kArenaAsanEnabled)
        {
            CHECK(!u::memory::detail::IsAddressPoisoned(byte_ptr));
            CHECK(u::memory::detail::IsAddressPoisoned(byte_ptr + 1U));
            CHECK(!u::memory::detail::IsAddressPoisoned(aligned));
            CHECK(u::memory::detail::IsAddressPoisoned(aligned + 8U));
        }
        CHECK(arena.Rewind(mark));
        if constexpr (u::memory::kArenaAsanEnabled)
        {
            CHECK(u::memory::detail::IsAddressPoisoned(aligned));
        }
    }
    if constexpr (u::memory::kArenaAsanEnabled)
    {
        CHECK(!u::memory::detail::IsAddressPoisoned(buf.data()));
        CHECK(!u::memory::detail::IsAddressPoisoned(buf.data() + 127U));
    }
    buf[0] = std::byte{0x42};
    buf[127] = std::byte{0x24};
    CHECK((buf[0] == std::byte{0x42} && buf[127] == std::byte{0x24}));
}

void CheckArenaZeroAndNoZero()
{
    alignas(std::max_align_t) std::array<std::byte, 128U> buf{};
    buf.fill(std::byte{0xAB});
    u::memory::Arena arena(buf);

    const std::span<std::byte> raw(static_cast<std::byte*>(arena.AllocBytesNoZero(8U, 8U)), 8U);
    CHECK((raw.data() != nullptr && raw[0] == std::byte{0xAB} && raw[7] == std::byte{0xAB}));
    const auto* raw_typed = arena.AllocNoZero<std::uint8_t>(4U);
    CHECK((raw_typed != nullptr && raw_typed[0] == 0xABU));
    const std::span<std::uint8_t> raw_span = arena.AllocSpanNoZero<std::uint8_t>(4U);
    CHECK((raw_span.size() == 4U && raw_span[0] == 0xABU));

    arena.Reset();
    const std::span<std::byte> zeroed(static_cast<std::byte*>(arena.AllocBytes(8U, 8U)), 8U);
    CHECK((zeroed.data() != nullptr && zeroed[0] == std::byte{0} && zeroed[7] == std::byte{0}));
    const auto* zero_u32 = arena.Alloc<std::uint32_t>(2U);
    CHECK((zero_u32 != nullptr && zero_u32[0] == 0U && zero_u32[1] == 0U));
    const std::span<std::uint64_t> zero_span = arena.AllocSpan<std::uint64_t>(2U);
    CHECK((zero_span.size() == 2U && zero_span[0] == 0U && zero_span[1] == 0U));
}

void CheckArenaNew()
{
    struct Pair
    {
        std::uint32_t a;
        std::uint32_t b;
    };

    u::memory::StackArena<64> arena;
    const Pair* p = arena.New<Pair>(10U, 20U);
    CHECK((p != nullptr && p->a == 10U && p->b == 20U));
    CHECK(arena.AllocBytes(64U) == nullptr);
    CHECK(arena.AllocBytes(arena.Remaining(), 1U) != nullptr);
    CHECK(arena.New<Pair>(1U, 2U) == nullptr);
}

void CheckArenaStringsSpansAndFormat()
{
    u::memory::StackArena<128> arena;
    const std::string_view copied = arena.AllocString("bof3");
    CHECK(copied == "bof3");
    CHECK(copied.data()[copied.size()] == '\0');
    CHECK(arena.Owns(copied.data()));

    const std::array<std::uint32_t, 3> src = {7U, 11U, 13U};
    const std::span<std::uint32_t> span = arena.CopySpan<std::uint32_t>(src);
    CHECK(span.size() == 3U);
    CHECK((span[0] == 7U && span[1] == 11U && span[2] == 13U));

    const std::string_view formatted = arena.Format("tier={} hp={}", 5, 999);
    CHECK(formatted == "tier=5 hp=999");
    CHECK(formatted.data()[formatted.size()] == '\0');
    CHECK(arena.Owns(formatted.data()));

    const std::string_view overflow = arena.Format("{:0200d}", 1);
    CHECK(overflow.empty());
}

void CheckVirtualArena()
{
    constexpr std::size_t kReserve = std::size_t{2U} * 1024U * 1024U;
    constexpr std::size_t kGran = std::size_t{64U} * 1024U;
    u::memory::VirtualArena arena(kReserve, kGran);
    CHECK(arena.Capacity() >= kReserve);
    if (arena.IsVirtualBacked())
    {
        CHECK(arena.Committed() == 0U);
    }

    auto* first = arena.Alloc<std::uint64_t>(16U);
    CHECK(first != nullptr);
    CHECK(arena.Committed() >= kGran);
    if constexpr (u::memory::kArenaAsanEnabled)
    {
        CHECK(!u::memory::detail::IsAddressPoisoned(first));
        CHECK(
            u::memory::detail::IsAddressPoisoned(reinterpret_cast<const std::byte*>(first) + 256U));
    }

    const u::memory::ArenaMark mark = arena.Mark();
    const std::span<std::uint8_t> big = arena.AllocSpanNoZero<std::uint8_t>(kGran * 3U);
    CHECK(big.size() == kGran * 3U);
    big.front() = 0x5AU;
    big.back() = 0xA5U;
    const std::size_t peak_committed = arena.Committed();
    CHECK(peak_committed >= kGran * 4U);

    CHECK(arena.Rewind(mark));
    if constexpr (u::memory::kArenaAsanEnabled)
    {
        CHECK(u::memory::detail::IsAddressPoisoned(big.data()));
    }

    arena.Trim(kGran);
    if (arena.IsVirtualBacked())
    {
        CHECK(arena.Committed() == kGran);
    }

    u::memory::VirtualArena moved(std::move(arena));
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(arena.Capacity() == 0U);
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    const std::span<std::uint8_t> grown = moved.AllocSpanNoZero<std::uint8_t>(kGran * 2U);
    CHECK(grown.size() == kGran * 2U);
    moved.Reset();
    moved.Trim(0U);
    if (moved.IsVirtualBacked())
    {
        CHECK(moved.Committed() == 0U);
    }
}

void CheckArenaResource()
{
    u::memory::StackArena<256> arena_a;
    u::memory::StackArena<256> arena_b;
    u::memory::ArenaResource res_a(arena_a.Get());
    u::memory::ArenaResource res_b(arena_b.Get());
    CHECK(res_a.is_equal(res_a));
    CHECK(!res_a.is_equal(res_b));

    std::pmr::vector<int> vec(&res_a);
    vec.reserve(8U);
    for (int i = 0; i < 8; ++i)
    {
        vec.push_back(i * 3);
    }
    CHECK((vec.size() == 8U && vec[7] == 21));
    CHECK(arena_a.Owns(vec.data()));
}

void CheckConflictFreeScopedScratch()
{
    u::memory::ScopedScratch outer;
    u::memory::Arena& a = outer.Get();
    auto* outer_val = a.Alloc<std::uint32_t>(1U);
    CHECK(outer_val != nullptr);
    *outer_val = 0x12345678U;
    const std::size_t outer_used = a.Used();

    {
        u::memory::ScopedScratch inner(&a);
        u::memory::Arena& b = inner.Get();
        CHECK(&b != &a);
        auto* inner_val = b.Alloc<std::uint32_t>(1U);
        CHECK(inner_val != nullptr);
        *inner_val = 0x87654321U;
        CHECK(*outer_val == 0x12345678U);
        CHECK(a.Used() == outer_used);

        const std::array<const u::memory::Arena*, 1U> conflicts = {&b};
        u::memory::ScopedScratch nested(conflicts);
        CHECK(&nested.Get() == &a);
    }
    CHECK(*outer_val == 0x12345678U);
    CHECK(a.Used() == outer_used);
}

void TestArenaAndMappedFile()
{
    CheckBorrowedArena();
    CheckStackArenaAndScope();
    CheckHeapArenaMoveSemantics();
    CheckArenaMarkAndRewind();
    CheckArenaOverflowAndAlignment();
    CheckArenaAsanPoisoning();
    CheckArenaZeroAndNoZero();
    CheckArenaNew();
    CheckArenaStringsSpansAndFormat();
    CheckVirtualArena();
    CheckArenaResource();
    CheckConflictFreeScopedScratch();

    const fs::path map_file = fs::temp_directory_path() / "bof3_mapped_file_test.bin";
    const std::array<std::uint8_t, 5> payload = {1U, 2U, 3U, 4U, 5U};
    CHECK(core::fs::WriteFileAtomic(map_file, payload));
    {
        const core::fs::MappedFile mapped = core::fs::MappedFile::Open(map_file, true);
        CHECK(mapped.IsOpen());
        CHECK(mapped.Size() == payload.size());
        CHECK(mapped.Bytes().size() == payload.size());
        CHECK((mapped.Data()[0] == 1U && mapped.Data()[4] == 5U));
    }
    std::error_code ec;
    fs::remove(map_file, ec);
}

void TestSharedScratchLease()
{
    CHECK(u::memory::SharedScratchUserCount() == 0U);
    CHECK(u::memory::SharedScratchCapacity() == 0U);
    CHECK(u::memory::SharedScratchArena().Used() == 0U);
    {
        u::memory::ScratchLease lease_a;
        CHECK(!lease_a.IsHeld());
        lease_a.Acquire();
        lease_a.Acquire();
        CHECK((lease_a.IsHeld() && u::memory::SharedScratchUserCount() == 1U));
        CHECK(u::memory::SharedScratchCapacity() == u::memory::kSharedScratchArenaBytes);
        {
            u::memory::ScratchLease lease_b;
            lease_b.Acquire();
            CHECK(u::memory::SharedScratchUserCount() == 2U);
            CHECK(!u::memory::SharedScratchArena().AllocSpan<std::uint8_t>(64U).empty());
            u::memory::ScratchLease moved(std::move(lease_b));
            // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
            CHECK((!lease_b.IsHeld() && moved.IsHeld()));
            // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
            CHECK(u::memory::SharedScratchUserCount() == 2U);
            u::memory::ScratchLease replaced;
            replaced.Acquire();
            CHECK(u::memory::SharedScratchUserCount() == 3U);
            replaced = std::move(moved);
            CHECK((replaced.IsHeld() && u::memory::SharedScratchUserCount() == 2U));
        }
        CHECK(u::memory::SharedScratchUserCount() == 1U);
        CHECK(u::memory::SharedScratchCapacity() == u::memory::kSharedScratchArenaBytes);
        lease_a.Release();
        lease_a.Release();
        CHECK((!lease_a.IsHeld() && u::memory::SharedScratchUserCount() == 0U));
    }
    CHECK(u::memory::SharedScratchUserCount() == 0U);
    CHECK(u::memory::SharedScratchCapacity() == 0U);
}

void TestFastHash()
{
    const std::uint64_t empty = core::hash::FastHash64(std::span<const std::uint8_t>{});
    CHECK(empty == core::hash::FastHash64(std::span<const std::uint8_t>{}));
    CHECK(empty != core::hash::FastHash64(std::span<const std::uint8_t>{}, 1ULL));
    std::vector<std::uint8_t> buf(256U);
    for (std::size_t i = 0U; i < buf.size(); ++i)
    {
        buf[i] = static_cast<std::uint8_t>((i * 37U) + 11U);
    }
    for (const std::size_t len :
         {std::size_t{1U}, std::size_t{3U}, std::size_t{4U}, std::size_t{8U}, std::size_t{16U},
          std::size_t{17U}, std::size_t{48U}, std::size_t{49U}, std::size_t{256U}})
    {
        const std::span<const std::uint8_t> slice(buf.data(), len);
        const std::uint64_t h0 = core::hash::FastHash64(slice);
        CHECK(h0 == core::hash::FastHash64(slice));
        buf[len - 1U] ^= 1U;
        CHECK(core::hash::FastHash64(slice) != h0);
        buf[len - 1U] ^= 1U;
    }
}

void TestSha256()
{
    CHECK(!core::hash::Sha256::BackendName().empty());

    struct Vector
    {
        std::string_view input;
        std::string_view expected;
    };

    constexpr std::array<Vector, 4> kVectors = {{
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqr"
         "lmnopqrsmnopqrstnopqrstu",
         "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"},
    }};
    for (const Vector& v : kVectors)
    {
        const std::string one_shot = core::hash::Sha256::Hex(v.input);
        CHECK(one_shot == v.expected);

        core::hash::Sha256 stream;
        CHECK(stream.Ok());
        stream.Update(v.input);
        CHECK(stream.FinalizeHex() == v.expected);
        CHECK(!stream.Finalize().has_value());
    }

    const std::string million_a(1000000U, 'a');
    constexpr std::string_view kMillionExpected =
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
    CHECK(core::hash::Sha256::Hex(million_a) == kMillionExpected);
    core::hash::Sha256 chunked;
    constexpr std::size_t kChunk = 16384U;
    for (std::size_t off = 0U; off < million_a.size(); off += kChunk)
    {
        const std::size_t n = std::min(kChunk, million_a.size() - off);
        chunked.Update(std::string_view(million_a).substr(off, n));
    }
    CHECK(chunked.FinalizeHex() == kMillionExpected);

    std::vector<std::uint8_t> buf(65537U);
    for (std::size_t i = 0U; i < buf.size(); ++i)
    {
        buf[i] = static_cast<std::uint8_t>((i * 73U + 19U) & 0xFFU);
    }
    for (const std::size_t len :
         {std::size_t{0U}, std::size_t{1U}, std::size_t{55U}, std::size_t{56U}, std::size_t{63U},
          std::size_t{64U}, std::size_t{65U}, std::size_t{119U}, std::size_t{120U},
          std::size_t{128U}, std::size_t{4096U}, std::size_t{65537U}})
    {
        const std::span<const std::uint8_t> u8_span(buf.data(), len);
        const std::span<const std::byte> byte_span(reinterpret_cast<const std::byte*>(buf.data()),
                                                   len);
        const std::string hex = core::hash::Sha256::Hex(u8_span);
        CHECK(hex.size() == core::hash::kSha256HexChars);
        CHECK(core::hash::Sha256::Hex(byte_span) == hex);
        const auto digest = core::hash::Sha256::Digest(u8_span);
        CHECK(digest.has_value());
        if (digest)
        {
            CHECK(core::hash::Sha256::FormatHex(*digest) == hex);
        }
        core::hash::Sha256 split;
        const std::size_t half = len / 2U;
        split.Update(u8_span.first(half));
        split.Update(u8_span.subspan(half));
        CHECK(split.FinalizeHex() == hex);
    }
}

void CheckMemory()
{
    std::array<char, 8> dst{};
    CHECK(u::memory::MemoryCopy(dst.data(), "abc", 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "abc", 3) == 0);
    CHECK(u::memory::MemoryCopy(dst.data(), nullptr, 0) == dst.data());
    CHECK(u::memory::MemoryCopy(nullptr, "abc", 3) == nullptr);
    std::array<char, 6> overlap{'a', 'b', 'c', 'd', 'e', 'f'};
    CHECK(u::memory::MemoryCopy(overlap.data() + 1, overlap.data(), 4) == overlap.data() + 1);
    CHECK(std::memcmp(overlap.data(), "aabcd", 5) == 0);
    CHECK(u::memory::MemorySet(dst.data(), 'x', 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "xxx", 3) == 0);
    CHECK(u::memory::MemorySet(nullptr, 'x', 3) == nullptr);
    CHECK(u::memory::MemorySet(dst.data(), 'y', 0) == dst.data());
}

void CheckSprintf()
{
    std::array<char, 256> out{};
    CHECK(CoreWriteFormatted(out.data(), "%3d", 7) == 3);
    CHECK(std::strcmp(out.data(), "  7") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%02d", 5) == 2);
    CHECK(std::strcmp(out.data(), "05") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%d", -42) == 3);
    CHECK(std::strcmp(out.data(), "-42") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%05d", -42) == 5);
    CHECK(std::strcmp(out.data(), "-0042") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%d", INT_MIN) == 11);
    CHECK(std::strcmp(out.data(), "-2147483648") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%02X", 0xAB) == 2);
    CHECK(std::strcmp(out.data(), "AB") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%u", 4000000000U) == 10);
    CHECK(std::strcmp(out.data(), "4000000000") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%-5d|", 7) == 6);
    CHECK(std::strcmp(out.data(), "7    |") == 0);
    CHECK(CoreWriteFormatted(out.data(), "%s-%c-%%", "hi", 'x') == 6);
    CHECK(std::strcmp(out.data(), "hi-x-%") == 0);
    std::array<char, 64> expected{};
    std::snprintf(expected.data(), expected.size(), "%f", 1.5);
    CHECK(CoreWriteFormatted(out.data(), "%f", 1.5) ==
          static_cast<int>(std::strlen(expected.data())));
    CHECK(std::strcmp(out.data(), expected.data()) == 0);
    const std::string long_text(300, 'a');
    CHECK(CoreWriteFormatted(out.data(), "%s", long_text.c_str()) == 128);
    CHECK(std::strlen(out.data()) == 128);
    CHECK(CoreWriteFormatted(nullptr, "%d", 1) == -1);
    CHECK(CoreWriteFormatted(out.data(), nullptr) == -1);
    CHECK(out[0] == '\0');
}

void TestClockRatesAndPause()
{
    const auto ntsc = core::clock::TickRateFor(core::clock::VideoStandard::Ntsc);
    const auto pal = core::clock::TickRateFor(core::clock::VideoStandard::Pal);
    CHECK((ntsc.num == 29913 && ntsc.den == 500 && pal.num == 50 && pal.den == 1));
    core::clock::FrameClock clock(core::clock::VideoStandard::Pal);
    clock.SetPaused(true);
    CHECK(clock.Advance(core::clock::FrameClock::kNsPerSecond).vblanks == 0U);
    clock.RequestSingleStep();
    CHECK((clock.Advance(0).vblanks == 1U && clock.Advance(0).vblanks == 0U));

    // --shot START..END[:STEP] range parsing alongside discrete anchors.
    const auto range = core::clock::ParseAnchorListStrict("100..120:5,200");
    CHECK(range.has_value());
    if (range)
    {
        CHECK(range->size() == 6U);
        if (range->size() == 6U)
        {
            CHECK((*range)[0].offset == 100);
            CHECK((*range)[4].offset == 120);
            CHECK((*range)[5].offset == 200);
        }
    }
    CHECK_FALSE(core::clock::ParseAnchorListStrict("120..100:5").has_value());
    CHECK_FALSE(core::clock::ParseAnchorListStrict("10..20:0").has_value());
}

void RunMetricsWorkerAsync()
{
    using u::Subsystem;
    std::atomic<bool> go{false};
    std::thread worker(
        [&go]
        {
            while (!go.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }
            CHECK(!u::Metrics::Instance().IsFrameThread());
            {
                u::AsyncScopedTimer async_timer(Subsystem::Texture);
                for (int i = 0; i < 100; ++i)
                {
                    u::Metrics::Instance().AddAsyncNs(Subsystem::Texture, 10'000U);
                }
            }
        });
    go.store(true, std::memory_order_release);
    worker.join();
}

void CheckMetricsSubsystems(const u::FrameSummary& summary)
{
    using u::Subsystem;
    const auto gpu = static_cast<std::size_t>(Subsystem::GPU);
    const auto texture = static_cast<std::size_t>(Subsystem::Texture);
    CHECK(summary.subsystems[gpu].active_max_us >= 1000U);
    CHECK(summary.subsystems[gpu].blocking_max_us >= 400U);
    CHECK(summary.subsystems[texture].async_total_us >= 1000U);
}

void TestMetricsAccounting()
{
    using u::Subsystem;
    auto& metrics = u::Metrics::Instance();
    metrics.Reset();
    metrics.SetBudgetUs(1U);
    CHECK(metrics.ComputeSummary().count == 0U);
    CHECK(!metrics.IsFrameThread());
    CHECK(metrics.CurrentFrameActiveNs() == 0U);
    metrics.BeginFrame();
    CHECK(metrics.IsFrameThread());
    metrics.AddActiveNs(Subsystem::GPU, 1'200'000U);
    metrics.AddBlockingNs(Subsystem::GPU, 400'000U, "test");
    while (metrics.CurrentFrameActiveNs() < 2'000U)
    {
    }
    CHECK(metrics.CurrentFrameActiveNs() >= 1'000U);
    CHECK(metrics.OverBudget());
    CHECK(metrics.RemainingBudgetNs() == 0U);
    RunMetricsWorkerAsync();
    metrics.EndFrame();
    CHECK(!metrics.IsFrameThread());
    CHECK(metrics.CurrentFrameActiveNs() == 0U);
    const auto summary = metrics.ComputeSummary();
    const auto last = metrics.LastFrame();
    CHECK(last.valid);
    CHECK(last.active_us == summary.max_us);
    CHECK(last.active_us_by_subsystem[static_cast<std::size_t>(Subsystem::GPU)] >= 1000U);
    CHECK(summary.count == 1U);
    CHECK(summary.total_frames == 1U);
    CHECK(summary.budget_us == 1U);
    CHECK(summary.over_budget_frames == 1U);
    CheckMetricsSubsystems(summary);
    metrics.Reset();
    metrics.SetBudgetUs(u::Metrics::kDefaultBudgetUs);
    CHECK(metrics.ComputeSummary().total_frames == 0U);
    CHECK(metrics.ComputeSummary().count == 0U);
}

void WaitForTaskPoolDrain(const u::jobs::TaskPool& pool)
{
    for (int i = 0; i < 2000; ++i)
    {
        const auto stats = pool.Stats();
        if (stats.completed == stats.submitted && stats.queued == 0U)
        {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void WaitForTaskPoolEntered(const std::atomic<bool>& entered)
{
    for (int i = 0; i < 2000 && !entered.load(); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void WaitOnTaskGate(std::atomic<bool>& entered, const std::atomic<bool>& gate)
{
    entered.store(true);
    while (!gate.load(std::memory_order_acquire))
    {
        std::this_thread::yield();
    }
}

void RecordTaskOrder(int index, std::atomic<int>& order, std::atomic<int>& first,
                     std::atomic<int>& second)
{
    if (index == 0)
    {
        first.store(order.fetch_add(1));
    }
    else
    {
        second.store(order.fetch_add(1));
    }
}

void CheckTaskPoolCompletion()
{
    u::jobs::TaskPool pool(2, 256);
    std::atomic<int> count{0};
    for (int i = 0; i < 200; ++i)
    {
        CHECK(pool.Submit([&count] { count.fetch_add(1); }));
    }
    WaitForTaskPoolDrain(pool);
    const auto stats = pool.Stats();
    CHECK(stats.submitted == 200U);
    CHECK(stats.completed == 200U);
    CHECK(stats.dropped == 0U);
    CHECK(count.load() == 200);
    pool.Shutdown();
    CHECK(pool.IsShutdown());
    CHECK(!pool.Submit([] {}));
}

void CheckTaskPoolCapacity()
{
    u::jobs::TaskPool pool(1, 4);
    std::atomic<bool> gate{false};
    std::atomic<bool> entered{false};
    std::atomic<int> order{0};
    std::atomic<int> first{0};
    std::atomic<int> second{0};
    CHECK(pool.Submit([&] { WaitOnTaskGate(entered, gate); }));
    WaitForTaskPoolEntered(entered);
    CHECK(entered.load());
    bool accepted = true;
    for (int i = 0; i < 4; ++i)
    {
        accepted = accepted && pool.Submit([&, i] { RecordTaskOrder(i, order, first, second); });
    }
    CHECK(accepted);
    CHECK(!pool.Submit([] {}));
    CHECK(pool.Stats().dropped == 1U);
    gate.store(true, std::memory_order_release);
    WaitForTaskPoolDrain(pool);
    CHECK(pool.Stats().completed == pool.Stats().submitted);
    CHECK(pool.Stats().completed == 5U);
}

void CheckTaskPoolPriority()
{
    u::jobs::TaskPool pool(1, 8);
    std::atomic<bool> gate{false};
    std::atomic<bool> entered{false};
    std::atomic<int> order{0};
    std::atomic<int> high_rank{0};
    std::atomic<int> normal_rank{0};
    CHECK(pool.Submit([&] { WaitOnTaskGate(entered, gate); }));
    WaitForTaskPoolEntered(entered);
    CHECK(entered.load());
    CHECK(pool.Submit([&] { normal_rank.store(order.fetch_add(1) + 1); },
                      u::jobs::TaskPriority::Normal));
    CHECK(
        pool.Submit([&] { high_rank.store(order.fetch_add(1) + 1); }, u::jobs::TaskPriority::High));
    gate.store(true, std::memory_order_release);
    for (int i = 0; i < 2000; ++i)
    {
        if (high_rank.load() != 0 && normal_rank.load() != 0)
        {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(high_rank.load() == 1);
    CHECK(normal_rank.load() == 2);
}

void CheckTaskPoolCounterAndHandle()
{
    u::jobs::TaskPool pool(2, 64);
    std::array<std::size_t, 32> values{};
    u::jobs::TaskCounter counter;
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        CHECK(pool.Submit([&values, i] { values[i] = (i * 3U) + 1U; }, counter));
    }
    pool.Wait(counter);
    CHECK(counter.IsComplete());
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        CHECK(values[i] == (i * 3U) + 1U);
    }
    int detached = 0;
    const u::jobs::JobHandle handle = pool.SubmitWithHandle([&detached] { detached = 42; });
    CHECK(handle.Valid());
    pool.Wait(handle);
    CHECK(handle.IsComplete());
    CHECK(detached == 42);
    pool.Shutdown();
    CHECK(!pool.SubmitWithHandle([] {}).Valid());
    CHECK(!pool.Submit([] {}, counter));
    CHECK(counter.IsComplete());
}

void CheckTaskPoolNestedWait()
{
    u::jobs::TaskPool pool(1, 16);
    int total = 0;
    const u::jobs::JobHandle outer = pool.SubmitWithHandle(
        [&pool, &total]
        {
            std::array<int, 12> parts{};
            u::jobs::TaskCounter inner;
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                CHECK(pool.Submit([&parts, i] { parts[i] = static_cast<int>(i + 1U); }, inner));
            }
            pool.Wait(inner);
            for (const int part : parts)
            {
                total += part;
            }
        });
    CHECK(outer.Valid());
    pool.Wait(outer);
    CHECK(total == 78);
}

void CheckTaskPoolParallelForEdges()
{
    u::jobs::TaskPool pool(3, 64);
    int empty_calls = 0;
    pool.ParallelFor(0U, 4U, [&empty_calls](std::size_t) { ++empty_calls; });
    CHECK(empty_calls == 0);
    std::vector<int> one(1U, 0);
    pool.ParallelFor(1U, 0U, [&one](std::size_t i) { one[i] = 7; });
    CHECK(one[0] == 7);
    constexpr std::size_t kCount = 137U;
    std::vector<int> hits(kCount, 0);
    pool.ParallelFor(kCount, 11U,
                     [&hits](std::size_t begin, std::size_t end)
                     {
                         for (std::size_t i = begin; i < end; ++i)
                         {
                             hits[i] += 1;
                         }
                     });
    for (const int hit : hits)
    {
        CHECK(hit == 1);
    }
}

void CheckTaskPoolParallelForNested()
{
    u::jobs::TaskPool pool(4, 64);
    constexpr std::size_t kRows = 24U;
    constexpr std::size_t kCols = 17U;
    std::vector<int> grid(kRows * kCols, 0);
    pool.ParallelFor(kRows, 3U,
                     [&pool, &grid](std::size_t r)
                     {
                         pool.ParallelFor(kCols, 4U, [&grid, r](std::size_t c)
                                          { grid[(r * kCols) + c] += 1; });
                     });
    for (const int cell : grid)
    {
        CHECK(cell == 1);
    }
}

void RunNestedStealBurst(u::jobs::TaskPool& pool, std::atomic<int>& done, int fanout)
{
    u::jobs::TaskCounter inner;
    for (int j = 0; j < fanout; ++j)
    {
        if (!pool.Submit([&done] { done.fetch_add(1, std::memory_order_relaxed); }, inner))
        {
            done.fetch_add(1, std::memory_order_relaxed);
        }
    }
    pool.Wait(inner);
}

void CheckTaskPoolWorkStealingStress()
{
    constexpr int kParents = 32;
    constexpr int kFanout = 96;
    u::jobs::TaskPool pool(4, 256);
    std::atomic<int> done{0};
    u::jobs::TaskCounter outer;
    for (int i = 0; i < kParents; ++i)
    {
        CHECK(pool.Submit([&pool, &done] { RunNestedStealBurst(pool, done, kFanout); }, outer));
    }
    pool.Wait(outer);
    const auto stats = pool.Stats();
    CHECK(done.load() == kParents * kFanout);
    CHECK(stats.completed == stats.submitted);
    CHECK(stats.queued == 0U);
    CHECK(stats.completed + stats.dropped == static_cast<std::uint64_t>(kParents * (kFanout + 1)));

    std::vector<std::thread> closers;
    closers.reserve(4U);
    for (int i = 0; i < 4; ++i)
    {
        closers.emplace_back([&pool] { pool.Shutdown(); });
    }
    for (auto& t : closers)
    {
        t.join();
    }
    CHECK(pool.IsShutdown());
}

void CheckTaskPoolDrainPendingWaits()
{
    u::jobs::TaskPool default_pool;
    const auto default_stats = default_pool.Stats();
    CHECK(default_stats.workers >= 1U);
    CHECK(default_stats.workers <= 8U);
    default_pool.DrainPending();

    u::jobs::TaskPool pool(2, 64);
    std::atomic<bool> entered{false};
    std::atomic<bool> finished{false};
    CHECK(pool.Submit(
        [&entered, &finished]
        {
            entered.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            finished.store(true, std::memory_order_release);
        }));
    WaitForTaskPoolEntered(entered);
    pool.DrainPending();
    CHECK(finished.load(std::memory_order_acquire));
    CHECK(pool.Stats().queued == 0U);

    // Stress concurrent DrainPending waiters against bursts of short jobs to catch lost wakeups.
    u::jobs::TaskPool stress_pool(4, 256);
    std::atomic<int> total{0};
    for (int iter = 0; iter < 200; ++iter)
    {
        for (int j = 0; j < 4; ++j)
        {
            CHECK(stress_pool.Submit([&total] { total.fetch_add(1, std::memory_order_relaxed); }));
        }
        std::thread waiter([&stress_pool] { stress_pool.DrainPending(); });
        stress_pool.DrainPending();
        waiter.join();
    }
    CHECK(total.load(std::memory_order_acquire) == 800);
    CHECK(stress_pool.Stats().queued == 0U);
}

void TestTaskPool()
{
    CheckTaskPoolCompletion();
    CheckTaskPoolCapacity();
    CheckTaskPoolPriority();
    CheckTaskPoolCounterAndHandle();
    CheckTaskPoolNestedWait();
    CheckTaskPoolParallelForEdges();
    CheckTaskPoolParallelForNested();
    CheckTaskPoolWorkStealingStress();
    CheckTaskPoolDrainPendingWaits();
}

void TestMemory()
{
    CheckMemory();
    CheckSprintf();
}

void WriteTextFile(const fs::path& path, std::string_view text)
{
    std::string err;
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());
    CHECK(core::fs::WriteFileAtomic(path, bytes, &err));
}

void CheckFileWatcherModifyAndDebounce(const fs::path& dir)
{
    const fs::path target = dir / "config.toml";
    WriteTextFile(target, "a=1\n");
    core::fs::FileWatcher watcher;
    constexpr std::uint32_t kDebounceMs = 150U;
    const std::uint64_t id = watcher.AddFile("config", target, kDebounceMs);
    CHECK((id != 0U && watcher.Count() == 1U));
    CHECK(watcher.Poll(100U).empty());

    WriteTextFile(target, "a=12345\n");
    CHECK(watcher.Poll(200U).empty());
    auto snap = watcher.Snapshot();
    CHECK((snap.size() == 1U && snap[0].pending && !snap[0].missing));

    CHECK(watcher.Poll(300U).empty());
    const auto fired = watcher.Poll(350U);
    CHECK((fired.size() == 1U && fired[0] == id));
    CHECK(watcher.Poll(500U).empty());

    snap = watcher.Snapshot();
    CHECK((!snap[0].pending && snap[0].change_count == 1U));
}

void CheckFileWatcherCreateDeleteAndForce(const fs::path& dir)
{
    const fs::path target = dir / "later.txt";
    core::fs::FileWatcher watcher;
    constexpr std::uint32_t kZeroDebounceMs = 0U;
    const std::uint64_t id = watcher.AddFile("later", target, kZeroDebounceMs);
    CHECK(watcher.Snapshot()[0].missing);
    CHECK(watcher.Poll(10U).empty());

    WriteTextFile(target, "created");
    const auto created = watcher.Poll(20U);
    CHECK((created.size() == 1U && created[0] == id && !watcher.Snapshot()[0].missing));

    std::error_code ec;
    fs::remove(target, ec);
    const auto removed = watcher.Poll(30U);
    CHECK((removed.size() == 1U && removed[0] == id && watcher.Snapshot()[0].missing));

    CHECK(watcher.ForceTrigger(id));
    CHECK(!watcher.ForceTrigger(9999U));
    const auto forced = watcher.Poll(31U);
    CHECK((forced.size() == 1U && forced[0] == id));
    CHECK((watcher.Remove(id) && !watcher.Remove(id) && watcher.Count() == 0U));
}

void CheckFileWatcherDirectoryFilters(const fs::path& dir)
{
    const fs::path sub = dir / "nested";
    std::error_code ec;
    fs::create_directories(sub, ec);
    core::fs::FileWatcher watcher;
    constexpr std::uint32_t kZeroDebounceMs = 0U;
    const std::uint64_t flat_id =
        watcher.AddDirectory("flat", dir, {"lua"}, false, kZeroDebounceMs);
    const std::uint64_t deep_id =
        watcher.AddDirectory("deep", dir, {".LUA"}, true, kZeroDebounceMs);
    CHECK(watcher.Poll(10U).empty());

    WriteTextFile(dir / "ignore.txt", "nope");
    CHECK(watcher.Poll(20U).empty());

    WriteTextFile(sub / "inner.lua", "return 1");
    const auto nested_hit = watcher.Poll(30U);
    CHECK((nested_hit.size() == 1U && nested_hit[0] == deep_id));

    WriteTextFile(dir / "root.lua", "return 2");
    const auto both_hit = watcher.Poll(40U);
    CHECK(both_hit.size() == 2U);
    CHECK((both_hit[0] == flat_id && both_hit[1] == deep_id));

    watcher.Clear();
    CHECK(watcher.Count() == 0U);
}

void CheckFileWatcherNestedSubdirAndIgnore(const fs::path& dir)
{
    const fs::path root = dir / "dynamic";
    std::error_code ec;
    fs::create_directories(root, ec);
    core::fs::FileWatcher watcher;
    constexpr std::uint32_t kZeroDebounceMs = 0U;
    const std::uint64_t id = watcher.AddDirectory("dyn", root, {".lua"}, true, kZeroDebounceMs);
    CHECK(watcher.Poll(10U).empty());

    WriteTextFile(root / "notes.txt", "ignored");
    CHECK(watcher.Poll(20U).empty());

    const fs::path late_dir = root / "late" / "deep";
    fs::create_directories(late_dir, ec);
    WriteTextFile(late_dir / "mod.lua", "return 42");
    const auto added = watcher.Poll(30U);
    CHECK((added.size() == 1U && added[0] == id));
    CHECK(watcher.Poll(40U).empty());

    fs::remove(late_dir / "mod.lua", ec);
    const auto deleted = watcher.Poll(50U);
    CHECK((deleted.size() == 1U && deleted[0] == id));

    // Broken symlink must be ignored without throwing or crashing.
    fs::create_symlink(dir / "does_not_exist.lua", root / "broken.lua", ec);
    (void)watcher.Poll(60U);

    // Moving a directory containing a matching file into the watch root must attach watches to it.
    const fs::path external_dir = dir / "external_mod";
    fs::create_directories(external_dir, ec);
    WriteTextFile(external_dir / "entry.lua", "return 1");
    const fs::path moved_dir = root / "moved_in";
    fs::rename(external_dir, moved_dir, ec);
    const auto moved_hit = watcher.Poll(70U);
    CHECK((moved_hit.size() == 1U && moved_hit[0] == id));

    // Editing and renaming a file inside the moved-in directory must still fire.
    WriteTextFile(moved_dir / "entry.lua", "return 2345");
    const auto edited_hit = watcher.Poll(80U);
    CHECK((edited_hit.size() == 1U && edited_hit[0] == id));

    fs::rename(moved_dir / "entry.lua", moved_dir / "renamed.lua", ec);
    const auto renamed_hit = watcher.Poll(90U);
    CHECK((renamed_hit.size() == 1U && renamed_hit[0] == id));

    // Repeated add/remove cycles must remain clean.
    for (int i = 0; i < 16; ++i)
    {
        const std::uint64_t tmp_id = watcher.AddDirectory("tmp", root, {".lua"}, true, 0U);
        CHECK(watcher.Remove(tmp_id));
    }
    CHECK(watcher.Count() == 1U);
}

void TestFileWatcher()
{
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path(ec) / ("bof3-watch-test-" + std::to_string(stamp));
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    CheckFileWatcherModifyAndDebounce(dir);
    CheckFileWatcherCreateDeleteAndForce(dir);
    CheckFileWatcherDirectoryFilters(dir);
    CheckFileWatcherNestedSubdirAndIgnore(dir);

    fs::remove_all(dir, ec);
}

CORE_NOINLINE void TestMathEpsilon()
{
    static_assert(core::math::kEpsilon<float> == 1e-5F);
    static_assert(core::math::kEpsilon<double> == 1e-9);
    static_assert(core::math::kEpsilon<long double> == 1e-12L);
    static_assert(core::math::NearZero(0.0F) && core::math::NearZero(-0.0F));
    static_assert(core::math::NearZero(core::math::kEpsilon<float>) &&
                  core::math::NearZero(-core::math::kEpsilon<float>));
    static_assert(!core::math::NearZero(1e-4F) && !core::math::NearZero(-1e-4F));
    static_assert(core::math::NearZero(0.05F, 0.1F) && !core::math::NearZero(-0.2F, 0.1F));
    static_assert(core::math::NearlyEqual(1.0, 1.0 + 5e-10) &&
                  core::math::NearlyEqual(-1.0, -1.0 - 5e-10));
    static_assert(!core::math::NearlyEqual(1.0, 1.0 + 1e-8) &&
                  !core::math::NearlyEqual(-1.0, -1.0 - 1e-8));
    static_assert(core::math::NearlyEqual(1.0L, 1.0L + 5e-13L) &&
                  !core::math::NearlyEqual(1.0L, 1.0L + 1e-11L));

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(
        (!core::math::NearZero(qnan) && !core::math::NearZero(inf) && !core::math::NearZero(-inf)));
    CHECK((!core::math::NearlyEqual(qnan, 0.0) && !core::math::NearlyEqual(0.0, qnan) &&
           !core::math::NearlyEqual(qnan, qnan)));
    CHECK(!core::math::NearlyEqual(inf, inf));
}

CORE_NOINLINE void TestHex()
{
    CHECK((core::string::IsHexDigest("", 0U) && !core::string::IsHexDigest("", 1U)));
    CHECK(core::string::IsHexDigest("0123456789abcdef", 16U));
    CHECK(core::string::IsHexDigest("0123456789ABCDEF", 16U));
    CHECK(core::string::IsHexDigest("0123456789ABCDEF", 16U, true));
    CHECK(!core::string::IsHexDigest("0123456789ABCDEF", 16U, false));
    CHECK(core::string::IsHexDigest("0123456789abcdef", 16U, false));
    CHECK((!core::string::IsHexDigest("abcd", 6U) && !core::string::IsHexDigest("abcdef", 4U)));
    CHECK((!core::string::IsHexDigest("abg0", 4U) && !core::string::IsHexDigest("ab 0", 4U)));

    const auto empty_hex = core::string::HexDecode("");
    CHECK((empty_hex.has_value() && empty_hex->empty()));
    const auto decoded = core::string::HexDecode("000aDeAF");
    CHECK((decoded.has_value() && *decoded == (std::vector<std::uint8_t>{0x00, 0x0A, 0xDE, 0xAF})));
    CHECK(
        (!core::string::HexDecode("a").has_value() && !core::string::HexDecode("abc").has_value()));
    CHECK(
        (!core::string::HexDecode("zz").has_value() && !core::string::HexDecode("0g").has_value()));
}

CORE_NOINLINE void TestUTF8()
{
    std::string utf8;
    core::string::AppendUTF8(utf8, U'A');
    core::string::AppendUTF8(utf8, 0x00U);
    core::string::AppendUTF8(utf8, 0x7FU);
    CHECK(utf8 == std::string("A\0\x7F", 3U));

    utf8.clear();
    core::string::AppendUTF8(utf8, 0x80U);
    core::string::AppendUTF8(utf8, 0xE9U);
    core::string::AppendUTF8(utf8, 0x7FFU);
    CHECK(utf8 == "\xC2\x80\xC3\xA9\xDF\xBF");

    utf8.clear();
    core::string::AppendUTF8(utf8, 0x800U);
    core::string::AppendUTF8(utf8, 0x3042U);
    core::string::AppendUTF8(utf8, 0xFFFFU);
    CHECK(utf8 == "\xE0\xA0\x80\xE3\x81\x82\xEF\xBF\xBF");

    utf8.clear();
    core::string::AppendUTF8(utf8, 0x10000U);
    core::string::AppendUTF8(utf8, 0x1F600U);
    core::string::AppendUTF8(utf8, 0x10FFFFU);
    CHECK(utf8 == "\xF0\x90\x80\x80\xF0\x9F\x98\x80\xF4\x8F\xBF\xBF");

    const std::string replacement = "\xEF\xBF\xBD";
    for (const char32_t bad :
         {char32_t{0xD800U}, char32_t{0xDFFFU}, char32_t{0x110000U}, char32_t{0xFFFFFFFFU}})
    {
        utf8.clear();
        core::string::AppendUTF8(utf8, bad);
        CHECK(utf8 == replacement);
    }
}

CORE_NOINLINE void TestCachePool()
{
    u::cache::CachePool<int> pool;
    CHECK(pool.Empty());
    CHECK(pool.Size() == 0U);
    CHECK(pool.FrontIndex() == u::cache::CachePool<int>::kInvalid);
    CHECK(pool.BackIndex() == u::cache::CachePool<int>::kInvalid);
    CHECK(pool.SelectVictim() == u::cache::CachePool<int>::kInvalid);

    const std::uint32_t s0 = pool.EmplaceFront(10);
    const std::uint32_t s1 = pool.EmplaceFront(20);
    const std::uint32_t s2 = pool.EmplaceFront(30);
    CHECK(pool.Size() == 3U);
    CHECK(pool.FrontIndex() == s2);
    CHECK(pool.BackIndex() == s0);
    CHECK(pool.At(s0) == 10);
    CHECK(pool.At(s1) == 20);
    CHECK(pool.At(s2) == 30);

    // SIEVE scan resistance: touching s0 sets its visited bit without relinking.
    // SelectVictim clears s0's visited bit and evicts unvisited s1 instead.
    pool.Touch(s0);
    CHECK(pool.IsVisited(s0));
    CHECK(pool.FrontIndex() == s2);
    CHECK(pool.BackIndex() == s0);

    const std::uint32_t victim1 = pool.SelectVictim();
    CHECK(victim1 == s1);
    CHECK(!pool.IsVisited(s0));
    pool.Erase(victim1);
    CHECK(pool.Size() == 2U);

    // Erased slot is recycled on the next EmplaceFront; cold scan items get evicted while hot s0
    // survives whenever re-touched.
    const std::uint32_t reused = pool.EmplaceFront(40);
    CHECK(reused == s1);
    CHECK(pool.Size() == 3U);
    CHECK(pool.FrontIndex() == reused);
    CHECK(pool.At(reused) == 40);

    pool.Touch(s0);
    const std::uint32_t victim2 = pool.SelectVictim();
    CHECK(victim2 == s2);
    pool.Erase(victim2);
    CHECK(pool.Size() == 2U);
    CHECK(pool.At(s0) == 10);

    pool.Clear();
    CHECK(pool.Empty());
    CHECK(pool.Size() == 0U);
    CHECK(pool.FrontIndex() == u::cache::CachePool<int>::kInvalid);
    CHECK(pool.BackIndex() == u::cache::CachePool<int>::kInvalid);
}

CORE_NOINLINE void TestJson()
{
    CHECK(u::json::Escape("a\"b\\c\n\t\x01") == R"(a\"b\\c\n\t\u0001)");

    u::json::Writer writer;
    writer.BeginObject()
        .Key("name")
        .Value("Ryu \"Dragon\"")
        .Key("level")
        .Value(42)
        .Key("neg")
        .Value(static_cast<std::int64_t>(-7))
        .Key("big")
        .Value(std::numeric_limits<std::uint64_t>::max())
        .Key("ok")
        .Value(true)
        .Key("empty")
        .NullValue()
        .Key("nan")
        .Value(std::numeric_limits<double>::quiet_NaN())
        .Key("items")
        .BeginArray()
        .Value(1U)
        .Value(2.5)
        .RawJson("{\"x\":3}")
        .EndArray()
        .EndObject();
    const std::string written = writer.Take();

    const auto parsed = u::json::Parse(written);
    CHECK(parsed.has_value());
    if (!parsed)
    {
        return;
    }
    CHECK(parsed->IsObject());
    CHECK(parsed->Find("name")->AsString() == "Ryu \"Dragon\"");
    CHECK(parsed->Find("level")->AsU64() == 42U);
    CHECK(parsed->Find("neg")->AsI64() == -7);
    CHECK(!parsed->Find("neg")->AsU64().has_value());
    CHECK(parsed->Find("big")->AsU64() == std::numeric_limits<std::uint64_t>::max());
    CHECK(!parsed->Find("big")->AsI64().has_value());
    CHECK(parsed->Find("ok")->AsBool() == true);
    CHECK(parsed->Find("empty")->IsNull());
    CHECK(parsed->Find("nan")->IsNull());
    const auto* items = parsed->Find("items")->AsArray();
    CHECK(items != nullptr);
    if (items != nullptr)
    {
        CHECK(items->size() == 3U);
        if (items->size() == 3U)
        {
            CHECK((*items)[0].AsU64() == 1U);
            CHECK((*items)[1].AsF64() == 2.5);
            CHECK((*items)[2].Find("x")->AsU64() == 3U);
        }
    }

    const std::string pretty = u::json::Serialize(*parsed, true);
    CHECK(pretty.find("\"level\": 42") != std::string::npos);
    const auto roundtrip = u::json::Parse(pretty);
    CHECK(roundtrip.has_value());
    if (roundtrip)
    {
        CHECK(roundtrip->Find("name")->AsString() == "Ryu \"Dragon\"");
    }

    CHECK(!u::json::Parse("").has_value());
    CHECK(!u::json::Parse("{bad").has_value());
    std::string deep(u::json::kMaxParseDepth + 2U, '[');
    deep.append(u::json::kMaxParseDepth + 2U, ']');
    CHECK(!u::json::Parse(deep).has_value());
}

}
}

TEST_CASE("core_test")
{
    core::test::TestStringsAndFs();
    core::test::TestMathEpsilon();
    core::test::TestHex();
    core::test::TestUTF8();
    core::test::TestRaii();
    core::test::TestAsyncLog();
    core::test::TestLogChannelsAndDirectCalls();
    core::test::TestLogRingAndRotation();
    core::test::TestArenaAndMappedFile();
    core::test::TestSharedScratchLease();
    core::test::TestCachePool();
    core::test::TestJson();
    core::test::TestFastHash();
    core::test::TestSha256();
    core::test::TestClockRatesAndPause();
    core::test::TestMetricsAccounting();
    core::test::TestTaskPool();
    core::test::TestMemory();
    core::test::TestFileWatcher();
}
