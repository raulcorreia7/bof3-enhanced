#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace platform
{

struct RedumpTrackSpec
{
    std::string_view name;
    std::uint64_t size;
    std::string_view sha1_hex;
};

[[nodiscard]] std::span<const RedumpTrackSpec> DefaultRedumpTracks() noexcept;

class ScopedRedumpTracksForTest
{
  public:
    explicit ScopedRedumpTracksForTest(std::span<const RedumpTrackSpec> tracks) noexcept;
    ~ScopedRedumpTracksForTest() noexcept;

    ScopedRedumpTracksForTest(const ScopedRedumpTracksForTest&) = delete;
    ScopedRedumpTracksForTest& operator=(const ScopedRedumpTracksForTest&) = delete;
    ScopedRedumpTracksForTest(ScopedRedumpTracksForTest&&) = delete;
    ScopedRedumpTracksForTest& operator=(ScopedRedumpTracksForTest&&) = delete;

  private:
    std::span<const RedumpTrackSpec> m_previous;
};

} // namespace platform
