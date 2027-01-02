#pragma once

#include <cstdint>

namespace platform
{

using TextureHandle = std::uint64_t;
inline constexpr TextureHandle kInvalidTextureHandle = 0U;

struct WindowHandle
{
    void* value = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const WindowHandle&) const noexcept = default;
};

struct GpuDeviceHandle
{
    enum class Kind : std::uint8_t
    {
        Gpu,
        Renderer2D,
    };

    void* value = nullptr;
    Kind kind = Kind::Gpu;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const GpuDeviceHandle&) const noexcept = default;
};

struct CommandBufferHandle
{
    void* value = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const CommandBufferHandle&) const noexcept = default;
};

struct RenderPassHandle
{
    void* value = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const RenderPassHandle&) const noexcept = default;
};

struct GpuTextureHandle
{
    void* value = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const GpuTextureHandle&) const noexcept = default;
};

struct GamepadHandle
{
    void* value = nullptr;

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value != nullptr; }

    [[nodiscard]] constexpr bool operator==(const GamepadHandle&) const noexcept = default;
};

using TextureFormat = std::uint32_t;
inline constexpr TextureFormat kTextureFormatInvalid = 0U;

} // namespace platform
