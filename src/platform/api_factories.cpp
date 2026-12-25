#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include "platform/api/factories.h"
#include "platform/api/handles.h"
#include "platform/api/host_os.h"
#include "platform/api/window_host.h"
#include "platform/audio/audio_out.h"
#include "platform/audio/null_audio.h"
#include "platform/input/null_input.h"
#include "platform/input/pad_input.h"
#include "platform/video/null_video.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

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

class SoftwareVideoProxy final : public gfx::IHostVideo
{
public:
    void Present(bool flush_pending = true) override { gfx::HostVideo().Present(flush_pending); }

    void Reset() override { gfx::HostVideo().Reset(); }

    void HardReset() override { gfx::HostVideo().HardReset(); }

    void DisplayEnable(bool on) override { gfx::HostVideo().DisplayEnable(on); }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        gfx::HostVideo().DisplayArea(x, y);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        gfx::HostVideo().DisplayHorizontalRange(start, end);
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        gfx::HostVideo().DisplayVerticalRange(start, end);
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        gfx::HostVideo().SetDisplayMode(mode);
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        gfx::HostVideo().SetTexpageMode(mode);
    }

    void SetTextureWindow(unsigned int mx, unsigned int my, unsigned int ox,
                          unsigned int oy) override
    {
        gfx::HostVideo().SetTextureWindow(mx, my, ox, oy);
    }

    void SetSceneLayer(psx::SceneLayer layer, FieldEnvironment env) override
    {
        gfx::HostVideo().SetSceneLayer(layer, env);
    }

    void SetDrawBucket(psx::DrawBucket bucket) override { gfx::HostVideo().SetDrawBucket(bucket); }

    void CaptureScene(std::vector<std::uint8_t>& out) override
    {
        gfx::HostVideo().CaptureScene(out);
    }

    void RestoreScene(std::span<const std::uint8_t> data) override
    {
        gfx::HostVideo().RestoreScene(data);
    }

    void SetViewportClip(bool enabled) override { gfx::HostVideo().SetViewportClip(enabled); }

    void SetAreaStart(int x, int y) override { gfx::HostVideo().SetAreaStart(x, y); }

    void SetAreaEnd(int x, int y) override { gfx::HostVideo().SetAreaEnd(x, y); }

    void SetOffset(int x, int y) override { gfx::HostVideo().SetOffset(x, y); }

    void SetMask(int set_mask, int check_mask) override
    {
        gfx::HostVideo().SetMask(set_mask, check_mask);
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override
    {
        gfx::HostVideo().ClearImage(rect, r, g, b);
    }

    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override
    {
        gfx::HostVideo().LoadImage(rect, pixels);
    }

    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override
    {
        gfx::HostVideo().StoreImage(rect, pixels);
    }

    void MoveImage(const psx::VideoRect& rect, unsigned int dx, unsigned int dy) override
    {
        gfx::HostVideo().MoveImage(rect, dx, dy);
    }

    int PushPrim(const std::uint32_t* packets, int max_len) override
    {
        return gfx::HostVideo().PushPrim(packets, max_len);
    }

    void FlushBuffer() override { gfx::HostVideo().FlushBuffer(); }

    int ExequeSync() override { return gfx::HostVideo().ExequeSync(); }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override
    {
        return gfx::HostVideo().GetFrameInfo();
    }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& gpu_out) override
    {
        return gfx::HostVideo().CaptureSnapshot(vram_out, gpu_out);
    }

    [[nodiscard]] bool
    ValidateSnapshot(std::span<const std::uint8_t> vram_in,
                     std::span<const std::uint8_t> gpu_in) const noexcept override
    {
        return gfx::HostVideo().ValidateSnapshot(vram_in, gpu_in);
    }

    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                       std::span<const std::uint8_t> gpu_in) override
    {
        return gfx::HostVideo().RestoreSnapshot(vram_in, gpu_in);
    }
};

} // namespace

std::unique_ptr<gfx::IHostVideo> CreateVideoBackend(const VideoBackendConfig& config)
{
    if (config.headless)
    {
        return std::make_unique<gfx::NullHostVideo>();
    }
    if (config.software)
    {
        return std::make_unique<SoftwareVideoProxy>();
    }
    return std::make_unique<gfx::Sdl3VideoBackend>();
}

std::unique_ptr<audio::IAudioOutput> CreateAudioBackend(const AudioBackendConfig& config)
{
    if (config.headless)
    {
        return std::make_unique<audio::NullAudioOutput>();
    }
    return std::make_unique<audio::AudioOut>();
}

std::unique_ptr<input::IPadInputSource> CreateInputBackend(const InputBackendConfig& config)
{
    if (config.headless)
    {
        return std::make_unique<input::NullPadInputSource>();
    }
    return std::make_unique<input::GamepadPool>();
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
