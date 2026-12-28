#include "engine/platform/api/factories.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/api/host_os.h"
#include "engine/platform/api/window_host.h"
#include "engine/platform/input/null_input.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/window/host.h"

#include <memory>
#include <string>

namespace platform
{
namespace
{

class DefaultWindowHost final : public IWindowHost
{
public:
    [[nodiscard]] bool Init(bool headless) override { return InitHostVideo(headless); }

    void Shutdown() override { ShutdownHostPlatform(); }

    void PollEvents() override { PollHostEvents(); }

    [[nodiscard]] WindowHandle Handle() const noexcept override { return HostWindowHandle(); }

    [[nodiscard]] bool IsVisible() const noexcept override { return IsHostWindowVisible(); }

    [[nodiscard]] bool IsInBackground() const noexcept override { return IsHostInBackground(); }

    [[nodiscard]] bool IsHeadless() const noexcept override { return IsHeadlessMode(); }

    [[nodiscard]] WindowSize Size() const noexcept override
    {
        WindowSize size{};
        (void)HostOs().WindowSize(HostWindowHandle(), size.width, size.height);
        return size;
    }

    [[nodiscard]] float DisplayScale() const noexcept override
    {
        return HostOs().WindowDisplayScale(HostWindowHandle());
    }

    [[nodiscard]] std::string LastInitError() const override
    {
        return std::string(LastHostInitError());
    }
};

class HeadlessWindowHost final : public IWindowHost
{
public:
    [[nodiscard]] bool Init(bool /*headless*/) override { return true; }

    void Shutdown() override {}

    void PollEvents() override {}

    [[nodiscard]] WindowHandle Handle() const noexcept override { return {}; }

    [[nodiscard]] bool IsVisible() const noexcept override { return false; }

    [[nodiscard]] bool IsInBackground() const noexcept override { return false; }

    [[nodiscard]] bool IsHeadless() const noexcept override { return true; }

    [[nodiscard]] WindowSize Size() const noexcept override { return {}; }

    [[nodiscard]] float DisplayScale() const noexcept override { return 1.0F; }

    [[nodiscard]] std::string LastInitError() const override { return {}; }
};

} // namespace

std::unique_ptr<input::IPadInputSource> CreateInputBackend(const InputBackendConfig& config)
{
    if (config.headless)
    {
        return std::make_unique<input::NullPadInputSource>();
    }
    return input::CreateGamepadPool();
}

std::unique_ptr<IWindowHost> CreateWindowHost(const WindowHostConfig& config)
{
    if (config.headless)
    {
        return std::make_unique<HeadlessWindowHost>();
    }
    return std::make_unique<DefaultWindowHost>();
}

} // namespace platform
