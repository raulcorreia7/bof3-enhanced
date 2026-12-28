#pragma once

#include <memory>

namespace platform::input
{
class IPadInputSource;
} // namespace platform::input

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

} // namespace platform
