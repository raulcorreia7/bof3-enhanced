#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace platform::gfx
{
class IMovieSource;
}

namespace platform::media
{
[[nodiscard]] int OpeningDisplayHeight();
[[nodiscard]] const char* ActiveYuvSimdName() noexcept;
void ConvertYuv420ToRgbaScalar(const std::uint8_t* y_plane, int y_stride,
                               const std::uint8_t* cb_plane, const std::uint8_t* cr_plane,
                               int c_stride, int width, int height, std::uint8_t* dst_rgba,
                               int dst_stride_bytes) noexcept;
void ConvertYuv420ToRgba(const std::uint8_t* y_plane, int y_stride, const std::uint8_t* cb_plane,
                         const std::uint8_t* cr_plane, int c_stride, int width, int height,
                         std::uint8_t* dst_rgba, int dst_stride_bytes) noexcept;
std::unique_ptr<platform::gfx::IMovieSource> OpenMovie(std::vector<std::byte> bytes,
                                                       int required_height = 0, bool probe = false,
                                                       int limit = 0, bool buffered = false);
}
