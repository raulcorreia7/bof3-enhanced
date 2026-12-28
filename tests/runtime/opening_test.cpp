#include "engine/platform/video/mpeg1.h"
#include "engine/platform/video/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <span>
#include <vector>

namespace
{
constexpr std::size_t kFrameCount = 462;

std::vector<std::byte> BlackOpening()
{
    constexpr auto kHeader = std::to_array<std::uint8_t>(
        {0,    0,    1,    0xb3, 0x3c, 0x02, 0xd0, 0x18, 0xff, 0xff, 0xe0, 0x18, 0,
         0,    1,    0xb8, 0,    8,    0,    0x40, 0,    0,    1,    0,    0,    0x0f,
         0xff, 0xf8, 0,    0,    1,    1,    0x1b, 0xf8, 0x7d, 0x29, 0x48});
    constexpr auto kBlackBlocks = std::to_array<std::uint8_t>(
        {0x8b, 0x94, 0xa5, 0x22, 0x2e, 0x52, 0x94, 0x88, 0xb9, 0x4a, 0x52, 0x22, 0xe5, 0x29, 0x48});
    constexpr auto kStop = std::to_array<std::uint8_t>({0, 0, 1, 0xb7});
    constexpr std::size_t kPictureBytes = 10159;
    std::array<std::uint8_t, kPictureBytes> picture{};
    for (std::size_t i = 0; i < picture.size(); ++i)
    {
        picture[i] = i < kHeader.size() ? kHeader[i]
                                        : kBlackBlocks[(i - kHeader.size()) % kBlackBlocks.size()];
    }
    std::vector<std::byte> bytes((picture.size() * kFrameCount) + kStop.size());
    auto* out = bytes.data();
    for (std::size_t i = 0; i < kFrameCount; ++i)
    {
        std::memcpy(out, picture.data(), picture.size());
        out += picture.size();
    }
    std::memcpy(out, kStop.data(), kStop.size());
    return bytes;
}

void CheckMalformedOpenings(std::vector<std::byte>& input)
{
    input.front() = std::byte{1};
    CHECK_FALSE(platform::media::OpenMovie(input));
    input.front() = std::byte{0};
    input.pop_back();
    CHECK_FALSE(platform::media::OpenMovie(input));
    constexpr std::array<std::byte, 4> kTruncatedHeader{std::byte{0}, std::byte{0}, std::byte{1},
                                                        std::byte{0xb3}};
    constexpr std::array<std::byte, 16> kGarbage{std::byte{0xde}, std::byte{0xad}, std::byte{0xbe},
                                                 std::byte{0xef}};
    const std::array<std::span<const std::byte>, 4> malformed{
        std::span<const std::byte>{},
        kTruncatedHeader,
        kGarbage,
        std::span<const std::byte>(input).first(64U),
    };
    for (const auto bytes : malformed)
    {
        CHECK_FALSE(platform::media::OpenMovie(std::vector<std::byte>(bytes.begin(), bytes.end())));
    }
}
} // namespace

TEST_CASE("opening_test: decode, repeat, and reject malformed streams")
{
    auto input = BlackOpening();
    constexpr int kWrongHeight = 1440;
    constexpr int kSmallDisplay = 480;
    CHECK_FALSE(platform::media::OpenMovie(input, kWrongHeight));
    CHECK_FALSE(platform::media::OpenMovie(input, 0, false, kSmallDisplay));
    auto movie = platform::media::OpenMovie(input);
    CHECK(movie);
    if (!movie)
    {
        return;
    }
    constexpr unsigned kPictureWidth = 960;
    constexpr unsigned kPictureHeight = 720;
    constexpr std::uint32_t kBlack = 0xff000000U;
    const auto frame = movie->Frame(0);
    CHECK(frame.width == kPictureWidth);
    CHECK(frame.height == kPictureHeight);
    CHECK_FALSE(frame.pixels.empty());
    if (frame.pixels.empty())
    {
        return;
    }
    CHECK(frame.pixels.front() == kBlack);
    CHECK_FALSE(movie->Frame(2).pixels.empty());
    CHECK(movie->Frame(1).pixels.empty());
    CHECK_FALSE(movie->Frame(kFrameCount - 1).pixels.empty());
    CHECK(movie->Frame(kFrameCount).pixels.empty());
    auto queued = platform::media::OpenMovie(input, 0, false, 0, true);
    CHECK(queued);
    if (!queued)
    {
        return;
    }
    CHECK_FALSE(queued->Frame(0).pixels.empty());
    CHECK(queued->Repeats() == 0);
    CHECK_FALSE(queued->Frame(kFrameCount - 1).pixels.empty());
    CHECK(queued->Repeats() == 1);
    CheckMalformedOpenings(input);
}
