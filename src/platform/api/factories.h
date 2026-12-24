#pragma once

#include <memory>

namespace platform
{

class IAudioOutput;
class IHostVideo;
class ILauncherWindow;
class IPadInputSource;
class IWindowHost;

struct VideoBackendConfig
{
    bool headless = false;
    bool software = false;
};

struct AudioBackendConfig
{
    bool headless = false;
};

struct InputBackendConfig
{
    bool headless = false;
};

struct WindowHostConfig
{
    bool headless = false;
};

[[nodiscard]] std::unique_ptr<IHostVideo> CreateVideoBackend(const VideoBackendConfig& config);
[[nodiscard]] std::unique_ptr<IAudioOutput> CreateAudioBackend(const AudioBackendConfig& config);
[[nodiscard]] std::unique_ptr<IPadInputSource> CreateInputBackend(const InputBackendConfig& config);
[[nodiscard]] std::unique_ptr<IWindowHost> CreateWindowHost(const WindowHostConfig& config);
[[nodiscard]] std::unique_ptr<ILauncherWindow> CreateLauncherWindow();

} // namespace platform
