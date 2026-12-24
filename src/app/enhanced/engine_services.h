#pragma once

#include <memory>
#include <string_view>
#include <vector>

namespace platform
{
class IAudioOutput;
class IHostVideo;
class IPadInputSource;
class IWindowHost;
} // namespace platform

namespace runtime
{

struct Settings;

// Lifecycle interface for services composed inside the application session.
class ISubsystem
{
public:
    virtual ~ISubsystem() = default;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;
    [[nodiscard]] virtual bool Init() = 0;
    virtual void OnSettingsChanged(const Settings& settings) = 0;
    virtual void Shutdown() = 0;
};

// Composition root container for backend interfaces owned or borrowed by a session.
struct EngineServices
{
    platform::IWindowHost* window = nullptr;
    platform::IHostVideo* video = nullptr;
    platform::IAudioOutput* audio = nullptr;
    platform::IPadInputSource* input = nullptr;
    std::vector<std::unique_ptr<ISubsystem>> subsystems;

    void NotifySettingsChanged(const Settings& settings)
    {
        for (const auto& sub : subsystems)
        {
            if (sub)
            {
                sub->OnSettingsChanged(settings);
            }
        }
    }

    void ShutdownAll()
    {
        for (auto it = subsystems.rbegin(); it != subsystems.rend(); ++it)
        {
            if (*it)
            {
                (*it)->Shutdown();
            }
        }
        subsystems.clear();
    }
};

} // namespace runtime
