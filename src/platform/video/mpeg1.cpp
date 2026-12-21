#include "platform/video/mpeg1.h"

#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <pl_mpeg.h>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace frontend::media
{
namespace
{
constexpr std::size_t kAhead = 6;
constexpr int kHeight = 1080;
constexpr int kAspectNumerator = 4;
constexpr int kAspectDenominator = 3;
constexpr std::size_t kFrames = 462;
constexpr std::uint8_t kSequence = 0xb3;
constexpr std::uint8_t kEnd = 0xb7;
constexpr std::size_t kCodeBytes = 4;
constexpr std::size_t kSequenceBytes = 12;
constexpr std::uint8_t kRate60 = 8;
constexpr std::uint8_t kNibble = 0x0f;
constexpr std::array kHeights{720, kHeight, 1440};

using PictureOffsets = std::array<std::size_t, kFrames>;

bool ValidHeader(std::span<const std::uint8_t> data)
{
    constexpr std::array<std::uint8_t, kCodeBytes> kStart{0, 0, 1, kSequence};
    constexpr std::array<std::uint8_t, kCodeBytes> kStop{0, 0, 1, kEnd};
    if (data.size() < kSequenceBytes || !std::ranges::equal(data.first(kCodeBytes), kStart) ||
        !std::ranges::equal(data.last(kCodeBytes), kStop))
    {
        return false;
    }
    constexpr int kByteBits = 8;
    const auto shape = data.subspan(kCodeBytes, kCodeBytes);
    const int width = (shape[0] << 4) | (shape[1] >> 4);
    const int height = ((shape[1] & kNibble) << kByteBits) | shape[2];
    return (shape.back() & kNibble) == kRate60 && std::ranges::contains(kHeights, height) &&
           width * kAspectDenominator == height * kAspectNumerator;
}

bool AcceptCode(std::span<const std::uint8_t> data, std::size_t offset, std::size_t& count,
                PictureOffsets& offsets)
{
    const auto part = data.subspan(offset);
    const auto code = part[kCodeBytes - 1];
    if (code == kSequence)
    {
        return part.size() >= kSequenceBytes &&
               std::ranges::equal(data.subspan(kCodeBytes, kCodeBytes),
                                  part.subspan(kCodeBytes, kCodeBytes));
    }
    if (code != 0)
    {
        return code != kEnd;
    }
    constexpr std::uint8_t kTypeMask = 7;
    constexpr std::size_t kPictureHeader = 8;
    if (part.size() < kPictureHeader || count == offsets.size())
    {
        return false;
    }
    const auto type = (part[kCodeBytes + 1] >> 3) & kTypeMask;
    if (type != 1 && (type != 2 || count == 0))
    {
        return false;
    }
    offsets[count++] = offset;
    return true;
}

bool IndexStream(std::span<const std::uint8_t> data, PictureOffsets& offsets)
{
    if (!ValidHeader(data))
    {
        return false;
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i + kCodeBytes < data.size(); ++i)
    {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1)
        {
            continue;
        }
        if (!AcceptCode(data, i, count, offsets))
        {
            return false;
        }
    }
    return count == kFrames;
}

class MpegMovie final : public frontend::IMovieSource
{
public:
    explicit MpegMovie(std::vector<std::byte> bytes) : m_bytes(std::move(bytes)) {}

    bool Start(int required_height, bool probe, int limit)
    {
        auto* raw = reinterpret_cast<std::uint8_t*>(m_bytes.data());
        if (!IndexStream({raw, m_bytes.size()}, m_offsets))
        {
            return false;
        }
        Reset();
        m_height = plm_video_get_height(m_decoder.get());
        m_width = plm_video_get_width(m_decoder.get());
        if (!std::ranges::contains(kHeights, m_height) ||
            m_width * kAspectDenominator != m_height * kAspectNumerator ||
            (required_height != 0 && required_height != m_height) ||
            (limit != 0 && m_height > limit))
        {
            return false;
        }
        if (probe)
        {
            if (!KeepsPace())
            {
                return false;
            }
            Reset();
        }
        return !Frame(0).pixels.empty();
    }

    frontend::MovieFrame Frame(std::uint64_t tick) override
    {
        if (tick >= kFrames || tick + 1 < m_next)
        {
            return {};
        }
        plm_frame_t* picture = nullptr;
        while (m_next <= tick)
        {
            if (m_next != 0)
            {
                Feed();
            }
            picture = plm_video_decode(m_decoder.get());
            if (!picture || !std::cmp_equal(picture->width, m_width) ||
                !std::cmp_equal(picture->height, m_height))
            {
                return {};
            }
            ++m_next;
        }
        if (picture)
        {
            constexpr std::uint32_t kOpaque = 0xff000000U;
            constexpr int kBytes = sizeof(std::uint32_t);
            m_pixels.resize(static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height),
                            kOpaque);
            plm_frame_to_rgba(picture, reinterpret_cast<std::uint8_t*>(m_pixels.data()),
                              m_width * kBytes);
        }
        return {static_cast<unsigned>(m_width), static_cast<unsigned>(m_height), m_pixels};
    }

    void Exchange(std::vector<std::uint32_t>& next) { m_pixels.swap(next); }

private:
    void Reset()
    {
        constexpr std::size_t kBufferBytes = 64UZ * 1024;
        m_next = 0;
        m_sent = 0;
        m_decoder.reset();
        m_buffer = plm_buffer_create_with_capacity(kBufferBytes);
        if (m_buffer == nullptr)
        {
            return;
        }
        Feed();
        m_decoder.reset(plm_video_create_with_buffer(m_buffer, 1));
        if (m_decoder == nullptr)
        {
            // The decoder adopts the buffer only when creation succeeds.
            plm_buffer_destroy(m_buffer);
            m_buffer = nullptr;
            return;
        }
        plm_video_set_no_delay(m_decoder.get(), 1);
    }

    void Feed()
    {
        constexpr std::size_t kLookAhead = 8;
        const auto next = m_next + 1;
        const auto end = next < kFrames ? m_offsets[static_cast<std::size_t>(next)] + kLookAhead
                                        : m_bytes.size();
        auto* raw = reinterpret_cast<std::uint8_t*>(m_bytes.data());
        plm_buffer_write(m_buffer, raw + m_sent, end - m_sent);
        m_sent = end;
        if (next == kFrames)
        {
            plm_buffer_signal_end(m_buffer);
        }
    }

    bool KeepsPace()
    {
        constexpr auto kSampleFrames = 30U;
        constexpr auto kProbeRate = 72;
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        for (unsigned i = 0; i < kSampleFrames; ++i)
        {
            if (Frame(i).pixels.empty())
            {
                return false;
            }
            if (i + 1 == kAhead)
            {
                start = Clock::now();
            }
            if (i >= kAhead && Clock::now() - start > std::chrono::seconds(i - kAhead + 1) /
                                                          static_cast<double>(kProbeRate))
            {
                return false;
            }
        }
        return true;
    }

    PictureOffsets m_offsets{};
    std::size_t m_sent = 0;
    plm_buffer_t* m_buffer = nullptr;
    std::vector<std::byte> m_bytes;
    std::unique_ptr<plm_video_t, decltype(&plm_video_destroy)> m_decoder{nullptr,
                                                                         plm_video_destroy};
    std::uint64_t m_next = 0;
    int m_height = 0;
    int m_width = 0;
    std::vector<std::uint32_t> m_pixels;
};

class BufferedMovie final : public frontend::IMovieSource
{
public:
    explicit BufferedMovie(std::unique_ptr<MpegMovie> source) : m_source(std::move(source)) {}

    BufferedMovie(const BufferedMovie&) = delete;
    BufferedMovie& operator=(const BufferedMovie&) = delete;

    ~BufferedMovie() override
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_stop = true;
        }
        m_space.notify_one();
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    bool Start()
    {
        for (; m_ready < kAhead; ++m_ready)
        {
            if (!Store(m_ready))
            {
                return false;
            }
        }
        m_worker = std::thread([this] { Fill(); });
        return true;
    }

    frontend::MovieFrame Frame(std::uint64_t tick) override
    {
        const std::scoped_lock lock(m_mutex);
        if (tick >= kFrames || m_failed || (m_last && tick < *m_last))
        {
            return {};
        }
        if (!m_last || *m_last != tick)
        {
            m_last = tick;
            if (tick < m_ready)
            {
                m_visible.swap(m_ring[static_cast<std::size_t>(tick % kAhead)]);
                m_used = tick + 1;
            }
            else
            {
                ++m_repeats;
                m_used = m_ready;
            }
            m_space.notify_one();
        }
        return {m_width, m_height, m_visible};
    }

    [[nodiscard]] unsigned Repeats() const noexcept override { return m_repeats; }

private:
    bool Store(std::uint64_t tick)
    {
        const auto frame = m_source->Frame(tick);
        if (frame.pixels.empty())
        {
            return false;
        }
        if (tick == 0)
        {
            m_width = frame.width;
            m_height = frame.height;
        }
        m_source->Exchange(m_ring[static_cast<std::size_t>(tick % kAhead)]);
        return true;
    }

    void Fill()
    {
        std::unique_lock lock(m_mutex);
        while (m_ready < kFrames)
        {
            m_space.wait(lock, [this] { return m_stop || m_ready - m_used < kAhead; });
            if (m_stop)
            {
                return;
            }
            const auto tick = m_ready;
            lock.unlock();
            const auto ok = Store(tick);
            lock.lock();
            if (!ok)
            {
                m_failed = true;
                return;
            }
            ++m_ready;
        }
    }

    std::unique_ptr<MpegMovie> m_source;
    std::mutex m_mutex;
    std::condition_variable m_space;
    std::thread m_worker;
    std::array<std::vector<std::uint32_t>, kAhead> m_ring;
    std::vector<std::uint32_t> m_visible;
    std::optional<std::uint64_t> m_last;
    std::uint64_t m_used = 0;
    std::uint64_t m_ready = 0;
    unsigned m_width = 0;
    unsigned m_height = 0;
    unsigned m_repeats = 0;
    bool m_stop = false;
    bool m_failed = false;
};
}

int OpeningDisplayHeight()
{
    auto* window = frontend::HostWindow();
    if (window == nullptr)
    {
        return kHeight;
    }
    const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    return mode == nullptr ? kHeight
                           : std::min(mode->h, mode->w * kAspectDenominator / kAspectNumerator);
}

std::unique_ptr<frontend::IMovieSource> OpenMovie(std::vector<std::byte> bytes, int required_height,
                                                  bool probe, int limit, bool buffered)
{
    auto movie = std::make_unique<MpegMovie>(std::move(bytes));
    if (!movie->Start(required_height, probe, limit))
    {
        return {};
    }
    if (buffered)
    {
        auto queue = std::make_unique<BufferedMovie>(std::move(movie));
        if (!queue->Start())
        {
            return {};
        }
        return queue;
    }
    return movie;
}
}
