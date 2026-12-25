#pragma once

#include <cstdint>

namespace platform::gfx
{

struct VulkanDeviceFeatures
{
    bool anisotropy = false;
    bool depth_clamping = false;
    bool clip_distance = false;
    bool indirect_draw_first_instance = false;
};

struct VulkanDeviceProfile
{
    std::uint32_t api_major = 1U;
    std::uint32_t api_minor = 0U;
    VulkanDeviceFeatures features{};
    bool use_vulkan_options = true;
};

[[nodiscard]] constexpr std::uint32_t MakeVulkanApiVersion(std::uint32_t major, std::uint32_t minor,
                                                           std::uint32_t patch = 0U) noexcept
{
    constexpr std::uint32_t kMajorShift = 22U;
    constexpr std::uint32_t kMinorShift = 12U;
    return (major << kMajorShift) | (minor << kMinorShift) | patch;
}

} // namespace platform::gfx
