#pragma once

#include "engine/core/feature_flags.h"

#include <cstdint>

namespace platform::gfx
{

struct GpuPlatformPolicy
{
    bool is_android = false;
    unsigned max_render_target_dim = 16384U;
    bool force_vsync_present_mode = false;
    bool require_explicit_hdr = false;
    std::uint32_t target_frames_in_flight = 2U;
    bool warm_deferred_pipelines = true;
    bool recover_software_present_failure = false;
};

[[nodiscard]] constexpr GpuPlatformPolicy ResolveGpuPlatformPolicy(bool is_android) noexcept
{
    if (is_android)
    {
        return {
            .is_android = true,
            .max_render_target_dim = 4096U,
            .force_vsync_present_mode = true,
            .require_explicit_hdr = true,
            .target_frames_in_flight = 1U,
            .warm_deferred_pipelines = false,
            .recover_software_present_failure = true,
        };
    }
    return {};
}

inline constexpr GpuPlatformPolicy kCurrentGpuPlatformPolicy =
    ResolveGpuPlatformPolicy(core::kPlatformAndroid);

} // namespace platform::gfx
