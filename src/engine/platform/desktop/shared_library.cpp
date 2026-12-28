#include "engine/platform/window/shared_library.h"

#include <SDL3/SDL_log.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace platform
{

namespace detail
{

std::filesystem::path ResolveFallbackLibraryPath(const std::filesystem::path&)
{
    return {};
}

} // namespace detail

void ReportStartupError(std::string_view, std::string_view message)
{
    const std::string message_str(message);
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "bof3-enhanced: %s", message_str.c_str());
}

} // namespace platform
