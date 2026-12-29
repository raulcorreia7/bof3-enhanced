#include "engine/console/cdrom/http_disc_source.h"

#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <list>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kBlockBytes = 256UZ * 1024UZ;
constexpr std::size_t kMaxBlocks = 32UZ * 1024UZ * 1024UZ / kBlockBytes;

struct Track
{
    std::string url;
    std::string etag;
    std::uint64_t bytes;
    std::uint64_t stride;
};

std::expected<Track, std::string> ReadTrackInfo(std::string_view root,
                                                const platform::net::ITransport& transport)
{
    const auto response =
        transport.GetStream(std::format("{}/api/v1/disc/info", root), {.max_bytes = kBlockBytes});
    if (response.status != 200 || !response.error.empty())
    {
        return std::unexpected(
            std::format("disc/info HTTP {} {}", response.status, response.error));
    }
    const auto info = core::json::Parse(response.Text());
    const auto* total = info ? info->Find("total_bytes") : nullptr;
    const auto* size = info ? info->Find("sector_size") : nullptr;
    const auto* tag = info ? info->Find("etag") : nullptr;
    if (!total || !size || !tag || !tag->AsString())
    {
        return std::unexpected("Invalid disc/info metadata");
    }
    // The endpoint serves one contiguous data track. Never resolve cue filenames on the host
    // or trust the advertised serial in place of verifying SYSTEM.CNF on the mounted disc.
    return Track{.url = std::format("{}/api/v1/disc/range", root),
                 .etag = platform::net::QuoteETag(*tag->AsString()),
                 .bytes = total->AsU64().value_or(0),
                 .stride = size->AsU64().value_or(0)};
}

class HttpDiscSource final : public psx::IDiscSource
{
public:
    HttpDiscSource(Track track, const platform::net::ITransport& transport)
        : m_track(std::move(track)), m_transport(transport)
    {
    }

    // psx::OpenSectorImage owns ISO directory lookup for all sector providers.
    std::optional<psx::DiscFile> Find(std::string_view) override { return std::nullopt; }

    std::string Describe() const override { return "HTTP data track"; }

    std::uint32_t TotalSectors() const override
    {
        return static_cast<std::uint32_t>(m_track.bytes / m_track.stride);
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (!raw || lba >= TotalSectors())
        {
            return false;
        }
        const std::lock_guard lock(m_mutex);
        if (m_invalid)
        {
            return false;
        }
        std::array<std::uint8_t, psx::kRawSectorSize> sector;
        auto out = std::span(sector).first(static_cast<std::size_t>(m_track.stride));
        auto offset = lba * m_track.stride;
        while (!out.empty())
        {
            const auto start = offset - offset % kBlockBytes;
            const auto block = BlockAt(start);
            if (block.empty())
            {
                return false;
            }
            const auto part = block.subspan(static_cast<std::size_t>(offset - start));
            const auto count = std::min(out.size(), part.size());
            std::memcpy(out.data(), part.data(), count);
            out = out.subspan(count);
            offset += count;
        }
        if (m_track.stride == psx::kRawSectorSize)
        {
            std::memcpy(raw, sector.data(), sector.size());
        }
        else
        {
            psx::ComposeSector(
                lba, std::span(sector).first(static_cast<std::size_t>(m_track.stride)), raw);
        }
        return true;
    }

    bool AcceptBlock(std::uint64_t start, platform::net::StreamResponse response)
    {
        if (response.status == 412 || (!response.etag.empty() && response.etag != m_track.etag))
        {
            m_invalid = true;
            m_blocks.clear();
            core::Log::Error("disc", "HTTP disc changed during play. Reopen the disc.");
            return false;
        }
        const auto count = std::min<std::uint64_t>(kBlockBytes, m_track.bytes - start);
        if (response.etag.empty() || !response.MatchesRange(start, count, m_track.bytes))
        {
            core::Log::Error("disc", "Invalid disc range at byte {} (HTTP {} {})", start,
                             response.status, response.error);
            return false;
        }
        if (m_blocks.size() == kMaxBlocks)
        {
            m_blocks.pop_back();
        }
        // The CLI transport may retain space for headers after stripping them.
        if (response.body.capacity() > kBlockBytes)
        {
            response.body.shrink_to_fit();
        }
        m_blocks.push_front({start, std::move(response.body)});
        return true;
    }

private:
    struct Block
    {
        std::uint64_t start;
        std::vector<std::byte> data;
    };

    std::span<const std::byte> BlockAt(std::uint64_t start)
    {
        const auto it = std::ranges::find(m_blocks, start, &Block::start);
        if (it != m_blocks.end())
        {
            m_blocks.splice(m_blocks.begin(), m_blocks, it);
            return m_blocks.front().data;
        }
        const auto count = std::min<std::uint64_t>(kBlockBytes, m_track.bytes - start);
        auto response =
            m_transport.GetStream(m_track.url, {.max_bytes = static_cast<std::size_t>(count),
                                                .offset = start,
                                                .if_match = m_track.etag});
        if (!AcceptBlock(start, std::move(response)))
        {
            return {};
        }
        return m_blocks.front().data;
    }

    Track m_track;
    const platform::net::ITransport& m_transport;
    std::mutex m_mutex;
    bool m_invalid = false;
    std::list<Block> m_blocks;
};
}

std::expected<std::unique_ptr<psx::IDiscSource>, std::string>
OpenHttpDiscSource(std::string_view url, const platform::net::ITransport& transport)
{
    while (url.ends_with('/'))
    {
        url.remove_suffix(1);
    }
    Track track{};
    platform::net::StreamResponse probe;
    const bool iso = core::string::EndsWithIgnoreCaseAscii(url, ".iso");
    if (iso || core::string::EndsWithIgnoreCaseAscii(url, ".bin"))
    {
        probe = transport.GetStream(url, {.max_bytes = kBlockBytes, .offset = 0});
        const std::string_view range(probe.content_range);
        const auto slash = range.find('/');
        if (probe.status != 206 || slash == range.npos)
        {
            return std::unexpected("Direct disc URL requires HTTP 206 and Content-Range");
        }
        const auto total = range.substr(slash + 1);
        const auto [end, ec] =
            std::from_chars(total.data(), total.data() + total.size(), track.bytes);
        if (ec != std::errc{} || end != total.data() + total.size())
        {
            return std::unexpected("Invalid disc length");
        }
        track.url = url;
        track.etag = probe.etag;
        track.stride = iso ? psx::kSectorSize : psx::kRawSectorSize;
    }
    else
    {
        auto info = ReadTrackInfo(url, transport);
        if (!info)
        {
            return std::unexpected(info.error());
        }
        track = std::move(*info);
    }
    if (!platform::net::IsStrongETag(track.etag) ||
        (track.stride != psx::kRawSectorSize && track.stride != psx::kSectorSize &&
         track.stride != psx::kXaSectorSize) ||
        !track.bytes || track.bytes % track.stride ||
        track.bytes / track.stride > std::numeric_limits<std::uint32_t>::max())
    {
        return std::unexpected("Invalid HTTP disc geometry or missing strong ETag");
    }
    auto source = std::make_unique<HttpDiscSource>(std::move(track), transport);
    if (probe.status && !source->AcceptBlock(0, std::move(probe)))
    {
        return std::unexpected("Invalid initial HTTP disc range");
    }
    auto image = psx::OpenSectorImage(std::move(source));
    if (!image)
    {
        return std::unexpected("Cannot read HTTP disc volume descriptor");
    }
    return image;
}
}
