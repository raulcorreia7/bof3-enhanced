#pragma once

#include <memory>

namespace platform::audio
{
class IAudioOutput;
} // namespace platform::audio

namespace platform::gfx
{
class IHostVideo;
} // namespace platform::gfx

namespace platform::input
{
class IPadInputSource;
} // namespace platform::input

namespace platform
{

class ILauncherWindow;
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

[[nodiscard]] std::unique_ptr<gfx::IHostVideo> CreateVideoBackend(const VideoBackendConfig& config);
[[nodiscard]] std::unique_ptr<audio::IAudioOutput>
CreateAudioBackend(const AudioBackendConfig& config);
[[nodiscard]] std::unique_ptr<input::IPadInputSource>
CreateInputBackend(const InputBackendConfig& config);
[[nodiscard]] std::unique_ptr<IWindowHost> CreateWindowHost(const WindowHostConfig& config);
[[nodiscard]] std::unique_ptr<ILauncherWindow> CreateLauncherWindow();

} // namespace platform
