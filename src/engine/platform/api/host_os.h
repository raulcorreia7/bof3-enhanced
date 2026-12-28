#pragma once

#include "engine/platform/api/events.h"
#include "engine/platform/api/handles.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{

struct LocaleInfo
{
    std::string language;
    std::string country;
};

struct FileDialogFilter
{
    const char* name = nullptr;
    const char* pattern = nullptr;
};

using FileDialogCallback = void (*)(void* userdata, const char* const* filelist, int filter);

// Host OS and windowing queries exposed above Layer 3 without leaking SDL3 headers.
class IHostOs
{
public:
    virtual ~IHostOs() = default;

    [[nodiscard]] virtual std::vector<LocaleInfo> PreferredLocales() const = 0;
    [[nodiscard]] virtual std::string PrefPath(const char* org, const char* app) const = 0;
    [[nodiscard]] virtual std::uint64_t TicksNs() const noexcept = 0;
    [[nodiscard]] virtual std::string ClipboardText() const = 0;
    virtual void SetClipboardText(const char* text) const = 0;
    virtual void ShowOpenFileDialog(FileDialogCallback callback, void* userdata,
                                    WindowHandle window, std::span<const FileDialogFilter> filters,
                                    const char* default_location, bool allow_many) const = 0;
    virtual void ShowOpenFolderDialog(FileDialogCallback callback, void* userdata,
                                      WindowHandle window, const char* default_location,
                                      bool allow_many) const = 0;
    [[nodiscard]] virtual bool IsKeyDown(ScanCode scancode) const noexcept = 0;
    [[nodiscard]] virtual std::span<const bool> KeyboardState() const noexcept = 0;
    [[nodiscard]] virtual std::uint16_t CurrentKeyMod() const noexcept = 0;
    [[nodiscard]] virtual std::string ScanCodeName(std::uint16_t raw_scancode) const = 0;
    [[nodiscard]] virtual int ResolveKeyScancode(std::string_view name) const = 0;
    [[nodiscard]] virtual GamepadButtonLabel
    ButtonLabelForType(GamepadType type, GamepadButton button) const noexcept = 0;
    virtual void StartTextInput(WindowHandle window) const = 0;
    virtual void StopTextInput(WindowHandle window) const = 0;
    virtual bool WindowSize(WindowHandle window, int& width, int& height) const noexcept = 0;
    virtual bool WindowSizeInPixels(WindowHandle window, int& width,
                                    int& height) const noexcept = 0;
    [[nodiscard]] virtual float WindowDisplayScale(WindowHandle window) const noexcept = 0;
    [[nodiscard]] virtual int DisplayHeight(WindowHandle window) const noexcept = 0;
    virtual void SetWindowSize(WindowHandle window, int width, int height) const = 0;
    [[nodiscard]] virtual TextureFormat
    SwapchainTextureFormat(GpuDeviceHandle device, WindowHandle window) const noexcept = 0;
};

[[nodiscard]] const IHostOs& HostOs() noexcept;

} // namespace platform
