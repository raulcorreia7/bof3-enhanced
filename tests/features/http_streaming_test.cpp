#include "compat/psx/cdrom/disc.h"
#include "engine/assets/http_vfs_backend.h"
#include "engine/console/cdrom/http_disc_source.h"
#include "engine/platform/net/transport.h"
#include "engine/settings/options.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace platform::net;
constexpr std::size_t kBlock = 256UZ * 1024UZ;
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
                return TextReply("abcdef");
            }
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
        const auto count = std::min<std::uint64_t>(kBlock, kTotal - start);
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
            directory(19, "TEST.EMI", 150, 2);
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

    mutable std::vector<std::string> calls;
    mutable std::vector<std::uint64_t> starts;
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
    for (const std::uint32_t lba : {111U, 111U, kSectors - 1U})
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

TEST_CASE("Direct BIN reuses its probe and evicts the least recently read block")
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
    for (std::uint32_t i = 0; i < 128; ++i)
    {
        read(i);
    }
    read(0);
    read(128);
    read(0);
    CHECK(mock.calls.size() == 129U);
    read(1);
    CHECK(mock.calls.size() == 130U);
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
    CHECK_FALSE((*disc)->ReadSector(111, raw.data()));
    CHECK(raw == Sector{});
    CHECK((*disc)->ReadSector(0, raw.data()) == !stale);
    CHECK(mock.starts.size() == 2U);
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
