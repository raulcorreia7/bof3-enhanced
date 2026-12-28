#include "engine/media/opening.h"

#include "engine/assets/asset_source.h"
#include "engine/core/log/log.h"
#include "engine/platform/video/mpeg1.h"
#include "engine/platform/video/video.h"
#include "engine/settings/cli_options.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::media
{
using namespace runtime;

namespace
{
struct Candidate
{
    std::string_view path;
    int height;
};

constexpr std::array kStreams{
    Candidate{"media/movies/opening-1440.mpg", static_cast<int>(OpeningTier::Qhd)},
    Candidate{"media/movies/opening-1080.mpg", static_cast<int>(OpeningTier::Hd)},
    Candidate{"media/movies/opening.mpg", 0},
    Candidate{"media/movies/opening-720.mpg", static_cast<int>(OpeningTier::Small)},
};

bool Eligible(int height, int limit, bool automatic)
{
    return height == 0 || (automatic ? height <= limit : height == limit);
}

bool TryOpening(const IAssetSource& assets, const Candidate& stream, std::uint64_t size,
                OpeningTier tier, int limit, bool buffered)
{
    constexpr std::size_t kMaxBytes = 256UZ * 1024 * 1024;
    if (size == 0 || size > kMaxBytes)
    {
        return false;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    const auto got = assets.ReadAt(
        stream.path, 0U,
        std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(bytes.data()), bytes.size()));
    if (!got || *got != size)
    {
        bytes.clear();
        const auto raw = assets.ReadAll(stream.path, kMaxBytes);
        if (!raw || raw->size() != size)
        {
            return false;
        }
        bytes.resize(raw->size());
        std::memcpy(bytes.data(), raw->data(), raw->size());
    }
    const bool automatic = tier == OpeningTier::Auto;
    const auto exact = automatic ? stream.height : static_cast<int>(tier);
    auto movie = platform::media::OpenMovie(std::move(bytes), exact, automatic, limit, buffered);
    if (!movie)
    {
        return false;
    }
    platform::gfx::SetMovieSource(std::move(movie));
    core::Log::Info("disc", "Mounted {} ({} bytes), original XA timing", stream.path, size);
    return true;
}
}

void InstallOpening(const IAssetSource& assets, OpeningTier tier, bool buffered)
{
    if (tier == OpeningTier::Native)
    {
        return;
    }
    const bool automatic = tier == OpeningTier::Auto;
    const int limit = automatic ? platform::media::OpeningDisplayHeight() : static_cast<int>(tier);
    bool found = false;
    for (const auto& stream : kStreams)
    {
        const auto size = assets.FileSize(stream.path);
        if (!size)
        {
            continue;
        }
        found = true;
        if (!Eligible(stream.height, limit, automatic))
        {
            continue;
        }
        if (TryOpening(assets, stream, *size, tier, limit, buffered))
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
