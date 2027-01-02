#pragma once

#include "engine/platform/api/handles.h"

#include <memory>

namespace platform::input
{
class IPadInputSource;
} // namespace platform::input

namespace platform::gfx
{
class IUi2dRenderer;
} // namespace platform::gfx

namespace platform
{

class ILauncherWindow;
class IWindowHost;

struct InputBackendConfig
{
    bool headless = false;
};

struct WindowHostConfig
{
    bool headless = false;
};

[[nodiscard]] std::unique_ptr<input::IPadInputSource>
CreateInputBackend(const InputBackendConfig& config);
[[nodiscard]] std::unique_ptr<IWindowHost> CreateWindowHost(const WindowHostConfig& config);
[[nodiscard]] std::unique_ptr<ILauncherWindow> CreateLauncherWindow();
[[nodiscard]] std::unique_ptr<gfx::IUi2dRenderer> CreateUi2dRenderer();
[[nodiscard]] std::unique_ptr<gfx::IUi2dRenderer> OpenUi2dRenderer(GpuDeviceHandle device,
                                                                   TextureFormat color_format);

} // namespace platform
