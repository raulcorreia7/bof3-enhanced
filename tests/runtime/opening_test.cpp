#include "../suite.h"
#include "platform/video/mpeg1.h"
#include "platform/video/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

int CheckMalformedOpenings(std::vector<std::byte>& input)
{
    input.front() = std::byte{1};
    if (platform::media::OpenMovie(input))
    {
        return 1;
    }
    input.front() = std::byte{0};
    input.pop_back();
    if (platform::media::OpenMovie(input))
    {
        return 1;
    }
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
        if (platform::media::OpenMovie(std::vector<std::byte>(bytes.begin(), bytes.end())))
        {
            return 1;
        }
    }
    return 0;
}
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    auto input = BlackOpening();
    constexpr int kWrongHeight = 1440;
    constexpr int kSmallDisplay = 480;
    if (platform::media::OpenMovie(input, kWrongHeight) ||
        platform::media::OpenMovie(input, 0, false, kSmallDisplay))
    {
        return 5;
    }
    auto movie = platform::media::OpenMovie(input);
    if (!movie)
    {
        return 1;
    }
    constexpr unsigned kPictureWidth = 960;
    constexpr unsigned kPictureHeight = 720;
    constexpr std::uint32_t kBlack = 0xff000000U;
    const auto frame = movie->Frame(0);
    if (frame.width != kPictureWidth || frame.height != kPictureHeight || frame.pixels.empty() ||
        frame.pixels.front() != kBlack || movie->Frame(2).pixels.empty() ||
        !movie->Frame(1).pixels.empty() || movie->Frame(kFrameCount - 1).pixels.empty() ||
        !movie->Frame(kFrameCount).pixels.empty())
    {
        return 2;
    }
    auto queued = platform::media::OpenMovie(input, 0, false, 0, true);
    if (!queued || queued->Frame(0).pixels.empty() || queued->Repeats() != 0 ||
        queued->Frame(kFrameCount - 1).pixels.empty() || queued->Repeats() != 1)
    {
        return 1;
    }
    return CheckMalformedOpenings(input);
}

const test_suite::Entry kEntry{"opening_test", RunTest};

} // namespace
