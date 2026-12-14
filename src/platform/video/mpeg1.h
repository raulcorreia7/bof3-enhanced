#pragma once

#include "platform/video/video.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace frontend::media
{
[[nodiscard]] int OpeningDisplayHeight();
std::unique_ptr<frontend::IMovieSource> OpenMovie(std::vector<std::byte> bytes,
                                                  int required_height = 0, bool probe = false,
                                                  int limit = 0, bool buffered = false);
}
