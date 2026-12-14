#include "console/cdrom/disc.h"

#include "base/os.h"
#include "features/achievements/probe.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <rc_consoles.h>
#include <rc_hash.h>
#include <span>
#include <string>

namespace
{
bool CheckReads()
{
    constexpr auto kArea = 1326848U;
    constexpr auto kValue = 4660U;
    const auto read = []() -> std::uint16_t { return kValue; };
    std::array<std::uint8_t, 2> data{};
    constexpr std::array<std::uint8_t, 2> kExpected{52, 18};
    if (achievements::ReadArea(read, kArea, data) != 2U || data != kExpected)
    {
        return false;
    }
    auto one = std::span(data).first(1);
    return achievements::ReadArea(read, kArea + 1U, one) == 1U && one[0] == kExpected[1] &&
           achievements::ReadArea(read, kArea + 1U, data) == 0U &&
           achievements::ReadArea(read, kArea - 1U, data) == 0U &&
           achievements::ReadArea(nullptr, kArea, data) == 0U &&
           achievements::ReadArea(read, std::numeric_limits<std::uint32_t>::max(), one) == 0U;
}
}

int main(int argc, char** /*argv*/)
{
    if (argc == 1)
    {
        return CheckReads() ? 0 : 1;
    }
    const auto* path = core::GetEnv("BOF3_DISC");
    if (!path || !*path)
    {
        return 77;
    }
    const auto disc = psx::OpenCueImage(path);
    if (!disc || !psx::VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok)
    {
        return 1;
    }
    rc_hash_iterator_t original{};
    rc_hash_initialize_iterator(&original, path, nullptr, 0);
    constexpr std::size_t kHashBytes = 33U;
    std::array<char, kHashBytes> expected{};
    const bool success = rc_hash_generate(expected.data(), RC_CONSOLE_PLAYSTATION, &original) != 0;
    rc_hash_destroy_iterator(&original);
    const auto actual = achievements::DiscHash(*disc);
    std::printf("CUE %s, mounted %s\n", expected.data(), actual.c_str());
    return success && !actual.empty() && actual == expected.data() ? 0 : 1;
}
