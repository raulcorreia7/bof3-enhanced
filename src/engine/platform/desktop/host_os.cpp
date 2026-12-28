#include "engine/platform/window/host.h"
#include <SDL3/SDL_filesystem.h>

#include <cstdint>

namespace platform
{

namespace detail
{

const char* HostExecutableBasePath() noexcept
{
    return SDL_GetBasePath();
}

} // namespace detail

AndroidPlatformContext GetAndroidPlatformContext() noexcept
{
    return {};
}

bool VibrateHostDevice(std::uint16_t, std::uint16_t, std::uint32_t) noexcept
{
    return false;
}

void StopHostVibration() noexcept {}

} // namespace platform
