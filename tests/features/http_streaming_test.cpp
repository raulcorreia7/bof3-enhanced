#include "compat/psx/cdrom/disc.h"
#include "engine/assets/http_vfs_backend.h"
#include "engine/console/cdrom/http_disc_source.h"
#include "engine/platform/net/transport.h"
#include "engine/settings/options.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using namespace platform::net;
constexpr std::size_t kBlock = 64UZ * 1024UZ;
constexpr std::uint32_t kSectors = 280000;
constexpr std::uint64_t kTotal = std::uint64_t{kSectors} * psx::kRawSectorSize;
constexpr auto kRoot = "http://localhost:8000";
constexpr auto kTag = R"("track-1")";
using Sector = std::array<std::uint8_t, psx::kRawSectorSize>;

StreamResponse TextReply(std::string_view text)
{
    StreamResponse reply{.status = 200};
    reply.body.resize(text.size());
    std::memcpy(reply.body.data(), text.data(), text.size());
    return reply;
}

class MockTransport final : public ITransport
{
public:
    bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::HTTP;
    }

    TransferResult Fetch(std::string_view, std::size_t, TransferPolicy) const override
    {
        FAIL_CHECK("Unbounded fallback");
        return {};
    }

    StreamResponse GetStream(std::string_view url, StreamRequest request) const override
    {
        if (before)
        {
            before(url, request);
        }
        const std::lock_guard lock(mutex);
        CHECK(url.starts_with(kRoot));
        calls.emplace_back(url);
        if (url.ends_with("/api/v1/disc/info"))
        {
            CHECK_FALSE(request.offset.has_value());
            return TextReply(std::format(
                R"({{"total_bytes":{},"sector_size":2352,"etag":"track-1","serial":"test","cue_text":""}})",
                kTotal));
        }
        if (url.ends_with("/api/v1/vfs/index"))
        {
            CHECK(request.accept_encoding);
            return TextReply(index);
        }
        if (url.ends_with("/api/v1/vfs/emi/bin/test.emi/1"))
        {
            return TextReply(std::string(psx::kSectorSize, 'v'));
        }
        if (url.ends_with("/api/v1/vfs/art/a%20b"))
        {
            if (!request.offset)
            {
                CHECK(request.max_bytes == 6U);
                CHECK(request.accept_encoding);
                return TextReply(asset);
            }
            CHECK_FALSE(request.accept_encoding);
            CHECK(request.Range() == "bytes=2-4");
            auto response = TextReply("cde");
            response.status = 206;
            response.content_range = "bytes 2-4/6";
            return response;
        }
        CHECK((url.ends_with("/api/v1/disc/range") || url.ends_with("/track.bin")));
        CHECK(request.offset.has_value());
        if (!request.offset)
        {
            return {};
        }
        const auto start = *request.offset;
        CHECK(start < kTotal);
        CHECK(start % kBlock == 0U);
        CHECK_FALSE(request.accept_encoding);
        CHECK(request.max_bytes <= 8U * kBlock);
        CHECK((request.max_bytes % kBlock == 0 || request.max_bytes == kTotal - start));
        const auto count = std::min<std::uint64_t>(request.max_bytes, kTotal - start);
        CHECK(request.max_bytes == count);
        if (start >= kTotal || request.max_bytes != count)
        {
            return {};
        }
        CHECK(request.Range() == std::format("bytes={}-{}", start, start + count - 1U));
        CHECK(request.if_match == (url.ends_with("/track.bin") && starts.empty() ? "" : kTag));
        starts.push_back(start);
        StreamResponse reply{.status = status,
                             .etag = tag,
                             .content_range =
                                 std::format("bytes {}-{}/{}", start, start + count - 1U, kTotal)};
        reply.body.resize(request.max_bytes);
        for (std::size_t i = 0; i < reply.body.size(); ++i)
        {
            reply.body[i] = static_cast<std::byte>((start + i) % 251U);
        }
        if (!start)
        {
            // Minimal Mode 2 ISO volume descriptor and one directory record.
            std::array<std::uint8_t, psx::kSectorSize> payload{};
            std::memcpy(payload.data(), "\1CD001\1", 7);
            payload[156] = 34;
            payload[158] = 18;
            payload[167] = 8;
            payload[188] = 1;
            psx::ComposeSector(16, payload,
                               reinterpret_cast<std::uint8_t*>(reply.body.data()) +
                                   16U * psx::kRawSectorSize);
            const auto directory =
                [&](unsigned lba, std::string_view name, std::uint8_t extent, std::uint8_t sectors)
            {
                payload.fill(0);
                payload[0] = static_cast<std::uint8_t>(33 + name.size());
                payload[2] = extent;
                payload[11] = static_cast<std::uint8_t>(8U * sectors);
                payload[32] = static_cast<std::uint8_t>(name.size());
                std::memcpy(payload.data() + 33, name.data(), name.size());
                psx::ComposeSector(lba, payload,
                                   reinterpret_cast<std::uint8_t*>(reply.body.data()) +
                                       lba * psx::kRawSectorSize);
            };
            directory(18, "BIN", 19, 1);
            directory(19, "TEST.EMI", 150, extent_sectors);
        }
        if (short_body)
        {
            reply.body.pop_back();
        }
        if (wrong_range)
        {
            reply.content_range = "bytes 0-1/2";
        }
        return reply;
    }

    mutable std::mutex mutex;
    std::function<void(std::string_view, StreamRequest)> before;
    std::string asset = "abcdef";
    mutable std::vector<std::string> calls;
    mutable std::vector<std::uint64_t> starts;
    std::uint8_t extent_sectors = 2;
    int status = 206;
    std::string tag = kTag;
    bool short_body = false;
    bool wrong_range = false;
    std::string index =
        R"({"entries":[{"path":"art/a b","size":6},{"path":"art/other","size":1}]})";
};

TEST_CASE("HTTP disc reads exact raw sectors across ranges and at the track end")
{
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    CHECK((*disc)->TotalSectors() == kSectors);
    CHECK(mock.starts == std::vector<std::uint64_t>{0U});
    Sector raw{};
    for (const std::uint32_t lba : {27U, 27U, kSectors - 1U})
    {
        CHECK((*disc)->ReadSector(lba, raw.data()));
        Sector expected{};
        for (std::size_t i = 0; i < expected.size(); ++i)
        {
            expected[i] =
                static_cast<std::uint8_t>((std::uint64_t{lba} * psx::kRawSectorSize + i) % 251U);
        }
        CHECK(raw == expected);
    }
    CHECK_FALSE((*disc)->ReadSector(kSectors, raw.data()));
    CHECK((mock.starts == std::vector<std::uint64_t>{0, kBlock, kTotal - kTotal % kBlock}));
}

TEST_CASE("A requested EMI extent strips raw headers across aligned block boundaries")
{
    MockTransport mock;
    mock.extent_sectors = 30;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    const auto data = (*disc)->ReadFile("BIN/TEST.EMI");
    CHECK(data.has_value());
    if (!data)
    {
        return;
    }
    CHECK((mock.starts == std::vector<std::uint64_t>{0, 5U * kBlock}));
    std::vector<std::uint8_t> expected(mock.extent_sectors * psx::kSectorSize);
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto offset = (150U + i / psx::kSectorSize) * psx::kRawSectorSize +
                            psx::kSectorDataOffset + i % psx::kSectorSize;
        expected[i] = static_cast<std::uint8_t>(offset % 251U);
    }
    CHECK(*data == expected);
}

TEST_CASE("Direct BIN reuses its probe and retains a visited SIEVE block")
{
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(std::string(kRoot) + "/track.bin", mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    Sector raw{};
    const auto read = [&](std::uint32_t block)
    {
        const auto lba = static_cast<std::uint32_t>((block * kBlock + raw.size() - 1) / raw.size());
        CHECK((*disc)->ReadSector(lba, raw.data()));
    };
    for (std::uint32_t i = 0; i < 512; ++i)
    {
        read(i);
    }
    read(0);
    read(512);
    read(0);
    CHECK(mock.calls.size() == 513U);
    read(1);
    CHECK(mock.calls.size() == 514U);
    CHECK((!mock.starts.empty() && mock.starts.back() == kBlock));
}

TEST_CASE("HTTP disc never publishes partial sectors or reuses stale blocks")
{
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    bool stale = false;
    SUBCASE("different ETag")
    {
        mock.tag = R"("other")";
        stale = true;
    }
    SUBCASE("precondition failed")
    {
        mock.status = 412;
        stale = true;
    }
    SUBCASE("ignored Range")
    {
        mock.status = 200;
    }
    SUBCASE("missing ETag")
    {
        mock.tag.clear();
    }
    SUBCASE("wrong Content-Range")
    {
        mock.wrong_range = true;
    }
    SUBCASE("truncated body")
    {
        mock.short_body = true;
    }
    Sector raw{};
    CHECK_FALSE((*disc)->ReadSector(27, raw.data()));
    CHECK(raw == Sector{});
    CHECK((*disc)->ReadSector(0, raw.data()) == !stale);
    CHECK(mock.starts.size() == 2U);
}

TEST_CASE("Sequential demand starts bounded prefetch and cancels it on seek or teardown")
{
    using namespace std::chrono_literals;
    MockTransport mock;
    std::binary_semaphore started(0);
    std::atomic_bool cancelled = false;
    mock.before = [&](std::string_view, StreamRequest request)
    {
        if (request.offset == kBlock)
        {
            started.release();
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (request.cancelled && !request.cancelled() &&
                   std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(1ms);
            }
            cancelled = request.cancelled && request.cancelled();
        }
    };
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    Sector raw{};
    for (unsigned lba = 0; lba < 8; ++lba)
    {
        CHECK((*disc)->ReadSector(lba, raw.data()));
    }
    CHECK(started.try_acquire_for(2s));
    SUBCASE("seek can finish during outstanding I/O")
    {
        CHECK((*disc)->ReadSector(120, raw.data()));
    }
    SUBCASE("destruction joins the worker") {}
    SUBCASE("idle stops speculative I/O")
    {
        const auto deadline = std::chrono::steady_clock::now() + 1s;
        while (!cancelled.load() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(1ms);
        }
        CHECK(cancelled.load());
    }
    disc->reset();
    CHECK(cancelled.load());
    CHECK(std::ranges::count(mock.starts, kBlock) == 1);
}

TEST_CASE("A prefetch validator change invalidates cached sectors and wakes demand")
{
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    mock.tag = R"("replaced")";
    Sector raw{};
    for (unsigned lba = 0; lba < 8; ++lba)
    {
        CHECK((*disc)->ReadSector(lba, raw.data()));
    }
    CHECK_FALSE((*disc)->ReadSector(28, raw.data()));
    CHECK_FALSE((*disc)->ReadSector(0, raw.data()));
}

TEST_CASE("A continuous sector stream grows its window without duplicate block requests")
{
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    Sector raw{};
    for (unsigned lba = 1000; lba < 1500; ++lba)
    {
        CHECK((*disc)->ReadSector(lba, raw.data()));
        CHECK(raw.front() == (std::uint64_t{lba} * psx::kRawSectorSize) % 251U);
    }
    disc->reset();
    CHECK(mock.starts.size() < 15U);
    std::ranges::sort(mock.starts);
    CHECK(std::ranges::adjacent_find(mock.starts) == mock.starts.end());
    CHECK(mock.starts.back() < 1500U * psx::kRawSectorSize + 8U * kBlock);
}

TEST_CASE("Concurrent HTTP misses share the same range or whole asset")
{
    using namespace std::chrono_literals;
    MockTransport mock;
    auto disc = runtime::OpenHttpDiscSource(kRoot, mock);
    auto vfs = runtime::OpenHttpVfsBackend(kRoot, mock);
    CHECK(disc.has_value());
    if (!disc)
    {
        return;
    }
    CHECK(vfs.has_value());
    if (!vfs)
    {
        return;
    }
    std::binary_semaphore entered(0);
    std::binary_semaphore resume(0);
    std::atomic_uint loads = 0;
    mock.before = [&](std::string_view, StreamRequest)
    {
        if (++loads == 1U)
        {
            entered.release();
            resume.try_acquire_for(2s);
        }
    };
    bool asset = false;
    SUBCASE("whole asset")
    {
        asset = true;
    }
    SUBCASE("sector") {}
    std::array<Sector, 2> results{};
    const auto read = [&](std::size_t n)
    {
        if (asset)
        {
            const auto data = (*vfs)->ReadAll("art/a b", 6);
            CHECK(data.has_value());
            if (data)
            {
                std::ranges::copy(*data, results[n].begin());
            }
        }
        else
        {
            CHECK((*disc)->ReadSector(120, results[n].data()));
        }
    };
    std::thread first(read, 0U);
    CHECK(entered.try_acquire_for(2s));
    Sector hot{};
    CHECK((*disc)->ReadSector(0, hot.data()));
    std::thread second(read, 1U);
    resume.release();
    first.join();
    second.join();
    CHECK(loads == 1U);
    CHECK(results[0] == results[1]);
}

TEST_CASE("HTTP VFS validates decoded size and indexes unique sorted children")
{
    MockTransport mock;
    mock.index =
        R"({"files":[{"path":"z/x","size":1},{"path":"art/c/d","size":1},{"path":"art/a b","size":6},{"path":"art/c/a","size":1}]})";
    auto source = runtime::OpenHttpVfsBackend(kRoot, mock);
    CHECK(source.has_value());
    if (!source)
    {
        return;
    }
    CHECK(((*source)->Enumerate("") == std::vector<std::string>{"art", "z"}));
    CHECK(((*source)->Enumerate("art") == std::vector<std::string>{"a b", "c"}));
    for (auto value : {"abcde", "abcdefg"})
    {
        mock.asset = value;
        CHECK_FALSE((*source)->ReadAll("art/a b", 6));
    }
    mock.asset = "abcdef";
    CHECK((*source)->ReadAll("art/a b", 6).has_value());
}

TEST_CASE("HTTP VFS mounts metadata only, bounds reads, and caches requested bytes")
{
    MockTransport mock;
    auto source = runtime::OpenHttpVfsBackend(kRoot, mock);
    CHECK(source.has_value());
    if (!source)
    {
        return;
    }
    runtime::AssetSource vfs;
    CHECK(vfs.MountStream(std::move(*source)));
    CHECK(vfs.MountCount() == 1U);
    CHECK(vfs.FileSize("art/a b") == 6U);
    CHECK((vfs.Enumerate("art") == std::vector<std::string>{"a b", "other"}));
    CHECK_FALSE(vfs.ReadAll("art/a b", 5));
    for (const auto* path : {"../art/a b", "art/../art/a b", "art\\..\\art/a b", "/art/a b",
                             "art/%2e%2e/a b", "art//a b", "art/a b?x"})
    {
        CHECK_FALSE(vfs.ReadAll(path));
    }
    CHECK(mock.calls.size() == 1U);
    std::array<std::uint8_t, 3> out{};
    for (int i = 0; i < 2; ++i)
    {
        CHECK(vfs.ReadAt("art/a b", 2, out) == 3U);
        CHECK(std::memcmp(out.data(), "cde", 3) == 0);
    }
    CHECK(mock.calls.size() == 2U);
    CHECK(vfs.ReadAll("art/a b"));
    CHECK(vfs.ReadAll("art/a b"));
    CHECK(vfs.ReadAt("art/a b", 5, out) == 1U);
    CHECK(out.front() == 'f');
    CHECK(mock.calls.size() == 3U);
}

TEST_CASE("EMI directory probes and unrelated sectors fetch no replacement data")
{
    MockTransport mock;
    mock.index =
        R"({"files":[{"path":"emi/bin/test.emi/0","size":2048},{"path":"emi/bin/test.emi/1","size":2048}]})";
    auto source = runtime::OpenHttpVfsBackend(kRoot, mock);
    auto image = runtime::OpenHttpDiscSource(kRoot, mock);
    CHECK((source && image));
    if (!source || !image)
    {
        return;
    }
    auto vfs = std::make_shared<runtime::AssetSource>();
    CHECK(vfs->MountStream(std::move(*source)));
    runtime::Game game{};
    game.resolve_asset = [](const char*, std::size_t, std::size_t entry, const std::uint8_t*,
                            std::size_t, std::uint32_t* offset,
                            std::uint32_t* size) noexcept -> bool
    {
        *offset = static_cast<std::uint32_t>(entry) * psx::kSectorSize;
        *size = psx::kSectorSize;
        return true;
    };
    auto disc = runtime::WrapDiscWithEmiOverrides(std::move(*image), game, vfs, false);
    CHECK(disc->Find("BIN/TEST.EMI").has_value());
    CHECK(mock.calls.size() == 3U);
    Sector raw{};
    CHECK(disc->ReadSector(151, raw.data()));
    CHECK(raw[psx::kSectorDataOffset] == 'v');
    CHECK(disc->ReadSector(151, raw.data()));
    CHECK(mock.calls.size() == 5U);
    CHECK(mock.calls.back().ends_with("/emi/bin/test.emi/1"));
}

TEST_CASE("HTTP index rejects traversal and ambiguous asset names before use")
{
    for (const auto* path : {"../file", "dir/./file", "dir//file", "dir/%252e%252e/file",
                             "file?url", "a#b", "C:/file", "asset;1"})
    {
        MockTransport mock;
        mock.index = std::format(R"({{"entries":[{{"path":"{}","size":1}}]}})", path);
        CHECK_FALSE(runtime::OpenHttpVfsBackend(kRoot, mock));
        CHECK(mock.calls.size() == 1U);
    }
}

TEST_CASE("Streaming options keep URLs separate from local paths")
{
    char app[] = "game", flag[] = "--disc-url", url[] = "https://example.test",
         vfs[] = "--vfs-url=http://localhost:8000";
    char* args[] = {app, flag, url, vfs};
    const auto options = runtime::ParseOptions(4, args);
    CHECK(options.parse_error.empty());
    CHECK(options.disc.empty());
    CHECK(options.disc_url == url);
    CHECK(options.vfs_url == kRoot);
    CHECK_FALSE(runtime::ParseOptions(2, args).parse_error.empty());
}
}
