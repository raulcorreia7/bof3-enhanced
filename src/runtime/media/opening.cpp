#include "runtime/media/opening.h"

#include "base/log.h"
#include "platform/video/mpeg1.h"
#include "platform/video/video.h"
#include "runtime/pack_archive.h"
#include "runtime/settings/options.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::media
{
namespace
{
struct Candidate
{
    std::string_view path;
    int height;
};

constexpr std::array kStreams{
    Candidate{"media/movies/opening-1440.mpg", static_cast<int>(OpeningTier::Qhd)},
    Candidate{"media/movies/opening.mpg", 0},
    Candidate{"media/movies/opening-720.mpg", static_cast<int>(OpeningTier::Small)},
};

bool Eligible(int height, int limit, bool automatic)
{
    return height == 0 || (automatic ? height <= limit : height == limit);
}

bool TryOpening(const PackSet& packs, const Candidate& stream, std::uint64_t size, OpeningTier tier,
                int limit, bool buffered)
{
    constexpr auto kMaxBytes = PackLimits{}.max_file_size;
    if (size == 0 || size > kMaxBytes)
    {
        return false;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (packs.Read(stream.path, 0, bytes) != bytes.size())
    {
        return false;
    }
    const bool automatic = tier == OpeningTier::Auto;
    const auto exact = automatic ? stream.height : static_cast<int>(tier);
    auto movie = frontend::media::OpenMovie(std::move(bytes), exact, automatic, limit, buffered);
    if (!movie)
    {
        return false;
    }
    frontend::SetMovieSource(std::move(movie));
    core::Log::Info("disc", "Mounted {} ({} bytes), original XA timing", stream.path, size);
    return true;
}
}

void InstallOpening(const PackSet& packs, OpeningTier tier, bool buffered)
{
    if (tier == OpeningTier::Native)
    {
        return;
    }
    const bool automatic = tier == OpeningTier::Auto;
    const int limit = automatic ? frontend::media::OpeningDisplayHeight() : static_cast<int>(tier);
    bool found = false;
    for (const auto& stream : kStreams)
    {
        const auto size = packs.FileSize(stream.path);
        if (!size)
        {
            continue;
        }
        found = true;
        if (!Eligible(stream.height, limit, automatic))
        {
            continue;
        }
        if (TryOpening(packs, stream, *size, tier, limit, buffered))
        {
            return;
        }
    }
    if (found)
    {
        core::Log::Warn("disc", "No suitable opening tier, using native video");
    }
}
}
