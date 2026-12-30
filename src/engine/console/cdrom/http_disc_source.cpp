#include "engine/console/cdrom/http_disc_source.h"

#include "engine/core/feature_flags.h"
#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/cache_pool.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::size_t kBlockBytes = 64UZ * 1024UZ;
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

    ~HttpDiscSource() override
    {
        {
            const std::lock_guard lock(m_mutex);
            Stop();
        }
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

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
        const auto offset = lba * m_track.stride;
        const auto start = offset - offset % kBlockBytes;
        const auto within = static_cast<std::size_t>(offset - start);
        const auto stride = static_cast<std::size_t>(m_track.stride);
        std::unique_lock lock(m_mutex);
        const auto now = Clock::now();
        if (lba != m_next || now - m_last > kIdle)
        {
            CancelAhead();
            m_streak = 0;
        }
        else if (m_ahead && !m_ahead->Expired() &&
                 m_ahead->deadline.load() != Clock::time_point::max())
        {
            m_ahead->deadline = now + kIdle;
        }
        m_last = now;
        m_next = lba + 1U;
        ++m_streak;
        const auto first = BlockAt(lock, start, start + kBlockBytes);
        if (!first)
        {
            return false;
        }
        // Both halves must be valid before publishing even one byte of a spanning sector.
        const auto count = std::min(stride, kBlockBytes - within);
        Request second;
        if (count < stride)
        {
            second = BlockAt(lock, start + kBlockBytes, start + 2U * kBlockBytes);
            if (!second)
            {
                return false;
            }
        }
        if (m_invalid)
        {
            return false;
        }
        if (m_next == lba + 1U)
        {
            m_last = Clock::now();
            Schedule(lock, start);
        }
        lock.unlock();
        const auto* data = first->At(offset);
        if (stride == psx::kRawSectorSize)
        {
            std::memcpy(raw, data, count);
            if (second)
            {
                std::memcpy(raw + count, second->At(start + kBlockBytes), stride - count);
            }
            return true;
        }
        if (!second)
        {
            psx::ComposeSector(lba, {data, stride}, raw);
            return true;
        }
        std::array<std::uint8_t, psx::kXaSectorSize> payload;
        std::memcpy(payload.data(), data, count);
        std::memcpy(payload.data() + count, second->At(start + kBlockBytes), stride - count);
        psx::ComposeSector(lba, std::span(payload).first(stride), raw);
        return true;
    }

    std::optional<std::vector<std::uint8_t>> ReadExtent(const psx::DiscFile& file)
    {
        const auto sectors = (std::uint64_t{file.size} + psx::kSectorSize - 1) / psx::kSectorSize;
        const auto end = file.lba + sectors;
        if (end > TotalSectors())
        {
            return std::nullopt;
        }
        // ISO stores payloads only. XA omits the raw sync and header but keeps the subheader.
        const auto prefix = m_track.stride == psx::kSectorSize
                                ? 0U
                                : psx::kSectorDataOffset - (psx::kRawSectorSize - m_track.stride);
        auto at = file.lba * m_track.stride + prefix;
        std::vector<std::uint8_t> data;
        data.reserve(std::min(file.size, 1024U * 1024U));
        std::unique_lock lock(m_mutex);
        CancelAhead();
        m_streak = 0;
        while (data.size() < file.size)
        {
            const auto start = at - at % kBlockBytes;
            const auto block = BlockAt(lock, start, end * m_track.stride);
            if (!block)
            {
                return std::nullopt;
            }
            lock.unlock();
            // Pin one indexed block while copying just the requested file payloads.
            const auto limit = start + kBlockBytes;
            while (at < limit && data.size() < file.size)
            {
                const auto remaining = psx::kSectorSize - data.size() % psx::kSectorSize;
                const auto count = std::min<std::size_t>(
                    {remaining, file.size - data.size(), static_cast<std::size_t>(limit - at)});
                const auto* payload = block->At(at);
                data.insert(data.end(), payload, payload + count);
                at += count;
                if (count == remaining)
                {
                    at += m_track.stride - psx::kSectorSize;
                }
            }
            lock.lock();
        }
        if (m_invalid)
        {
            return std::nullopt;
        }
        return data;
    }

    bool AcceptProbe(platform::net::StreamResponse response)
    {
        const auto bytes = std::min<std::uint64_t>(m_track.bytes, kBlockBytes);
        if (!response.MatchesRange(0, bytes, m_track.bytes))
        {
            return false;
        }
        auto block = std::make_shared<Flight>();
        block->data = std::move(response.body);
        Store(0, block);
        return true;
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kIdle = std::chrono::milliseconds(100);
    static constexpr std::size_t kMaxAhead = 8;

    struct Flight
    {
        std::uint64_t start = 0;
        std::size_t bytes = 0;
        std::vector<std::byte> data;
        std::size_t residents = 0;
        std::atomic<Clock::time_point> deadline{Clock::time_point::max()};

        bool Expired() const { return Clock::now() >= deadline.load(); }

        bool done = false;

        const std::uint8_t* At(std::uint64_t offset) const
        {
            return reinterpret_cast<const std::uint8_t*>(data.data()) + (offset - start);
        }
    };

    using Request = std::shared_ptr<Flight>;

    struct Slot
    {
        std::uint64_t start;
        Request block;
    };

    void CancelAhead()
    {
        if (m_ahead)
        {
            m_ahead->deadline = Clock::time_point::min();
            if (m_browser)
            {
                m_browser.reset();
                const auto flight = m_ahead;
                Complete(flight, {});
            }
        }
    }

    void Stop()
    {
        m_invalid = true;
        CancelAhead();
        m_cache.Clear();
        m_cachedBytes = 0;
        m_index.clear();
        m_changed.notify_all();
    }

    void Store(std::uint64_t start, const Request& block)
    {
        // Slots share the original response. Charge its full size until its last slot leaves.
        if (block->residents == 0)
        {
            while (m_cachedBytes + block->data.size() > kBlockBytes * kMaxBlocks)
            {
                const auto victim = m_cache.SelectVictim();
                const auto& slot = m_cache.At(victim);
                m_index.erase(slot.start);
                if (--slot.block->residents == 0)
                {
                    m_cachedBytes -= slot.block->data.size();
                }
                m_cache.Erase(victim);
            }
            m_cachedBytes += block->data.size();
        }
        ++block->residents;
        m_index.emplace(start, m_cache.EmplaceFront(start, block));
    }

    Request Reserve(std::uint64_t start, std::uint64_t limit)
    {
        auto flight = std::make_shared<Flight>();
        flight->start = start;
        for (std::size_t i = 0; i < kMaxAhead; ++i)
        {
            const auto at = start + flight->bytes;
            if (at >= limit || at >= m_track.bytes || m_index.contains(at) ||
                m_pending.contains(at))
            {
                break;
            }
            m_pending.emplace(at, flight);
            flight->bytes +=
                static_cast<std::size_t>(std::min<std::uint64_t>(kBlockBytes, m_track.bytes - at));
        }
        return flight;
    }

    platform::net::StreamRequest Range(const Flight& flight, bool speculative = false) const
    {
        platform::net::StreamRequest request{
            .max_bytes = flight.bytes, .offset = flight.start, .if_match = m_track.etag};
        if (speculative)
        {
            request.cancelled = [&flight] { return flight.Expired(); };
        }
        return request;
    }

    void Complete(const Request& flight, platform::net::StreamResponse response)
    {
        if (response.status == 412 || (!response.etag.empty() && response.etag != m_track.etag))
        {
            Stop();
            core::Log::Error("disc", "HTTP disc changed during play. Reopen the disc.");
        }
        const bool valid = !m_invalid && !flight->Expired() && response.etag == m_track.etag &&
                           response.MatchesRange(flight->start, flight->bytes, m_track.bytes);
        if (valid)
        {
            flight->data = std::move(response.body);
        }
        for (std::size_t i = 0; i < flight->bytes; i += kBlockBytes)
        {
            const auto at = flight->start + i;
            m_pending.erase(at);
            if (valid)
            {
                Store(at, flight);
            }
        }
        flight->done = true;
        if (m_ahead == flight)
        {
            m_ahead.reset();
        }
        m_changed.notify_all();
    }

    Request BlockAt(std::unique_lock<std::mutex>& lock, std::uint64_t start, std::uint64_t end)
    {
        while (!m_invalid)
        {
            if (const auto hit = m_index.find(start); hit != m_index.end())
            {
                m_cache.Touch(hit->second);
                return m_cache.At(hit->second).block;
            }
            const auto it = m_pending.find(start);
            const bool owner = it == m_pending.end();
            const auto flight = owner ? Reserve(start, end) : it->second;
            // A reader waiting for this range is active demand, even on a slow link.
            if (!owner && !flight->Expired())
            {
                flight->deadline = Clock::time_point::max();
            }
            if (owner || (m_browser && flight == m_ahead))
            {
                // A whole-file miss can overlap its first two bounded ranges without
                // speculating beyond the requested file or fetching a cached block.
                const auto next = start + flight->bytes;
                if (owner && !m_fast && !m_ahead && next < end && next < m_track.bytes &&
                    !m_index.contains(next) && !m_pending.contains(next))
                {
                    StartAhead(lock, next, end, true);
                }
                auto browser = owner ? nullptr : std::move(m_browser);
                lock.unlock();
                const auto begin = Clock::now();
                auto response = browser ? browser->Finish()
                                        : m_transport.GetStream(m_track.url, Range(*flight));
                const auto elapsed = Clock::now() - begin;
                lock.lock();
                // Reusing a warm connection beats opening a second one on low-latency links.
                m_fast = elapsed < std::chrono::milliseconds(1);
                Complete(flight, std::move(response));
            }
            else
            {
                m_changed.wait(lock, [&] { return m_invalid || flight->done; });
            }
            if (!flight->Expired())
            {
                return m_invalid || flight->data.empty() ? nullptr : flight;
            }
        }
        return nullptr;
    }

    void Schedule(std::unique_lock<std::mutex>& lock, std::uint64_t start)
    {
        if (m_ahead || m_streak < 8U)
        {
            return;
        }
        // Only continued sector demand advances the horizon. Completion never schedules work.
        const auto ahead = m_streak >= 112U ? 8U : m_streak >= 56U ? 4U : m_streak >= 28U ? 2U : 1U;
        const auto end = std::min<std::uint64_t>(m_track.bytes, start + (ahead + 1U) * kBlockBytes);
        auto at = start + kBlockBytes;
        if (m_index.contains(at))
        {
            at += kBlockBytes;
        }
        if (at >= end || m_pending.contains(at) || m_index.contains(at))
        {
            return;
        }
        StartAhead(lock, at, end, false);
    }

    void StartAhead(std::unique_lock<std::mutex>& lock, std::uint64_t at, std::uint64_t end,
                    bool whole)
    {
        m_ahead = Reserve(at, end);
        if (!whole)
        {
            m_ahead->deadline = m_last + kIdle;
        }
        if constexpr (core::kPlatformWasm)
        {
            const auto flight = m_ahead;
            lock.unlock();
            auto browser = m_transport.BeginStream(m_track.url, Range(*flight, true));
            lock.lock();
            if (browser)
            {
                m_browser = std::move(browser);
                return;
            }
        }
        if (!m_worker.joinable())
        {
            m_worker = std::thread([this] { Prefetch(); });
        }
        m_changed.notify_all();
    }

    void Prefetch()
    {
        std::unique_lock lock(m_mutex);
        while (true)
        {
            m_changed.wait(lock, [&] { return m_invalid || m_ahead; });
            if (m_invalid)
            {
                return;
            }
            const auto flight = m_ahead;
            if (flight->Expired())
            {
                Complete(flight, {});
                continue;
            }
            lock.unlock();
            auto response = m_transport.GetStream(m_track.url, Range(*flight, true));
            lock.lock();
            Complete(flight, std::move(response));
        }
    }

    Track m_track;
    const platform::net::ITransport& m_transport;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_invalid = false;
    bool m_fast = false;
    core::cache::CachePool<Slot> m_cache;
    std::size_t m_cachedBytes = 0;
    ankerl::unordered_dense::map<std::uint64_t, std::uint32_t> m_index;
    ankerl::unordered_dense::map<std::uint64_t, Request> m_pending;
    Request m_ahead;
    std::unique_ptr<platform::net::PendingStream> m_browser;
    std::thread m_worker;
    Clock::time_point m_last{};
    std::uint32_t m_next = 0;
    std::uint32_t m_streak = 0;
};

// Directory probes stay sector-sized. Only explicit whole-file reads authorize batching
// through the last sector of the requested extent.
class IndexedTrack final : public psx::IDiscSource
{
public:
    IndexedTrack(std::unique_ptr<psx::IDiscSource> image, HttpDiscSource& source)
        : m_image(std::move(image)), m_source(source)
    {
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        const std::lock_guard lock(m_directory);
        return m_image->Find(path);
    }

    std::string Describe() const override { return m_source.Describe(); }

    std::uint32_t TotalSectors() const override { return m_source.TotalSectors(); }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        return m_source.ReadSector(lba, raw);
    }

    std::optional<std::vector<std::uint8_t>> ReadFile(std::string_view path) override
    {
        const auto file = Find(path);
        return file ? m_source.ReadExtent(*file) : std::nullopt;
    }

private:
    std::unique_ptr<psx::IDiscSource> m_image;
    HttpDiscSource& m_source;
    std::mutex m_directory;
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
    if (probe.status && !source->AcceptProbe(std::move(probe)))
    {
        return std::unexpected("Invalid initial HTTP disc range");
    }
    auto& track_source = *source;
    auto image = psx::OpenSectorImage(std::move(source));
    if (!image)
    {
        return std::unexpected("Cannot read HTTP disc volume descriptor");
    }
    return std::make_unique<IndexedTrack>(std::move(image), track_source);
}
}
