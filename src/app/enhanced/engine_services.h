#pragma once

#include "base/event_bus.h"
#include "base/log/log.h"
#include "engine/engine_events.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core::jobs
{
class TaskPool;
} // namespace core::jobs

namespace platform
{
class IWindowHost;

namespace audio
{
class IAudioOutput;
}

namespace gfx
{
class IHostVideo;
}

namespace input
{
class IPadInputSource;
}
} // namespace platform

namespace runtime
{

class DiskWorker;
struct Settings;

enum class SubsystemHealth : std::uint8_t
{
    Uninitialized = 0,
    Active,
    Degraded,
    Disabled,
};

// Lifecycle interface for services composed inside the application session.
class ISubsystem
{
public:
    virtual ~ISubsystem() = default;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;

    [[nodiscard]] virtual bool IsOptional() const noexcept { return true; }

    [[nodiscard]] virtual bool Init() = 0;

    virtual void Tick(std::uint64_t /*now_ms*/) {}

    virtual void OnSettingsChanged(const Settings& settings) = 0;
    virtual void Shutdown() = 0;
};

struct SubsystemEntry
{
    std::unique_ptr<ISubsystem> instance;
    SubsystemHealth health = SubsystemHealth::Uninitialized;
    std::string last_error{};
};

// Composition root container for backend interfaces owned or borrowed by a session.
struct EngineServices
{
    platform::IWindowHost* window = nullptr;
    platform::gfx::IHostVideo* video = nullptr;
    platform::audio::IAudioOutput* audio = nullptr;
    platform::input::IPadInputSource* input = nullptr;
    core::jobs::TaskPool* jobs = nullptr;
    runtime::DiskWorker* disk = nullptr;
    core::EventBus* events = nullptr;
    std::vector<SubsystemEntry> subsystems;

    void PublishToast(std::string_view message, std::string_view style = "info") const
    {
        if (events != nullptr)
        {
            events->Publish(ToastRequestedEvent{.message = message, .style = style});
        }
    }

    void Register(std::unique_ptr<ISubsystem> subsystem)
    {
        if (subsystem)
        {
            subsystems.push_back(SubsystemEntry{.instance = std::move(subsystem)});
        }
    }

    [[nodiscard]] bool InitAll()
    {
        for (SubsystemEntry& entry : subsystems)
        {
            if (!entry.instance)
            {
                entry.health = SubsystemHealth::Disabled;
                continue;
            }
            if (entry.instance->Init())
            {
                entry.health = SubsystemHealth::Active;
                entry.last_error.clear();
                continue;
            }
            entry.health = SubsystemHealth::Degraded;
            entry.last_error =
                "subsystem '" + std::string(entry.instance->Name()) + "' failed to initialize";
            core::Log::Warn("session", "{}; continuing in degraded mode", entry.last_error);
            PublishToast(entry.last_error, "error");
            if (!entry.instance->IsOptional())
            {
                return false;
            }
        }
        return true;
    }

    void TickAll(std::uint64_t now_ms)
    {
        for (SubsystemEntry& entry : subsystems)
        {
            if (entry.instance && entry.health == SubsystemHealth::Active)
            {
                entry.instance->Tick(now_ms);
            }
        }
    }

    [[nodiscard]] SubsystemHealth HealthOf(std::string_view name) const noexcept
    {
        for (const SubsystemEntry& entry : subsystems)
        {
            if (entry.instance && entry.instance->Name() == name)
            {
                return entry.health;
            }
        }
        return SubsystemHealth::Disabled;
    }

    [[nodiscard]] std::size_t DegradedCount() const noexcept
    {
        std::size_t count = 0U;
        for (const SubsystemEntry& entry : subsystems)
        {
            if (entry.health == SubsystemHealth::Degraded)
            {
                ++count;
            }
        }
        return count;
    }

    void NotifySettingsChanged(const Settings& settings)
    {
        for (const SubsystemEntry& entry : subsystems)
        {
            if (entry.instance && entry.health == SubsystemHealth::Active)
            {
                entry.instance->OnSettingsChanged(settings);
            }
        }
        if (events != nullptr)
        {
            events->Publish(SettingsChangedEvent{.settings = &settings});
        }
    }

    void ShutdownAll()
    {
        for (auto it = subsystems.rbegin(); it != subsystems.rend(); ++it)
        {
            if (it->instance && it->health == SubsystemHealth::Active)
            {
                it->instance->Shutdown();
            }
            it->health = SubsystemHealth::Disabled;
        }
        subsystems.clear();
        window = nullptr;
        video = nullptr;
        audio = nullptr;
        input = nullptr;
        jobs = nullptr;
        disk = nullptr;
        events = nullptr;
    }
};

} // namespace runtime
