#include "engine/platform/api/host_os.h"

#include "engine/core/text/strings.h"
#include "engine/platform/api/events.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/window/sdl_convert.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform
{
namespace
{

SDL_GamepadType ToSdlGamepadType(GamepadType type) noexcept
{
    switch (type)
    {
    case GamepadType::XboxOne:
        return SDL_GAMEPAD_TYPE_XBOXONE;
    case GamepadType::PS5:
        return SDL_GAMEPAD_TYPE_PS5;
    case GamepadType::NintendoSwitchPro:
        return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    default:
        return SDL_GAMEPAD_TYPE_UNKNOWN;
    }
}

GamepadButtonLabel FromSdlButtonLabel(SDL_GamepadButtonLabel label) noexcept
{
    switch (label)
    {
    case SDL_GAMEPAD_BUTTON_LABEL_A:
        return GamepadButtonLabel::A;
    case SDL_GAMEPAD_BUTTON_LABEL_B:
        return GamepadButtonLabel::B;
    case SDL_GAMEPAD_BUTTON_LABEL_X:
        return GamepadButtonLabel::X;
    case SDL_GAMEPAD_BUTTON_LABEL_Y:
        return GamepadButtonLabel::Y;
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
        return GamepadButtonLabel::Cross;
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
        return GamepadButtonLabel::Circle;
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
        return GamepadButtonLabel::Square;
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
        return GamepadButtonLabel::Triangle;
    default:
        return GamepadButtonLabel::Unknown;
    }
}

class SdlHostOs final : public IHostOs
{
public:
    [[nodiscard]] std::vector<LocaleInfo> PreferredLocales() const override
    {
        int count = 0;
        const std::unique_ptr<SDL_Locale*, decltype(&SDL_free)> locales(
            SDL_GetPreferredLocales(&count), &SDL_free);
        std::vector<LocaleInfo> out;
        if (!locales || count <= 0)
        {
            return out;
        }
        out.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i)
        {
            const SDL_Locale* loc = locales.get()[i];
            if (loc == nullptr)
            {
                continue;
            }
            out.push_back(LocaleInfo{
                .language = loc->language != nullptr ? std::string(loc->language) : std::string{},
                .country = loc->country != nullptr ? std::string(loc->country) : std::string{},
            });
        }
        return out;
    }

    [[nodiscard]] std::string PrefPath(const char* org, const char* app) const override
    {
        const std::unique_ptr<char, decltype(&SDL_free)> raw(SDL_GetPrefPath(org, app), &SDL_free);
        return raw ? std::string(raw.get()) : std::string{};
    }

    [[nodiscard]] std::uint64_t TicksNs() const noexcept override { return SDL_GetTicksNS(); }

    [[nodiscard]] std::string ClipboardText() const override
    {
        const std::unique_ptr<char, decltype(&SDL_free)> raw(SDL_GetClipboardText(), &SDL_free);
        return raw ? std::string(raw.get()) : std::string{};
    }

    void SetClipboardText(const char* text) const override
    {
        (void)SDL_SetClipboardText(text != nullptr ? text : "");
    }

    void ShowOpenFileDialog(FileDialogCallback callback, void* userdata, WindowHandle window,
                            std::span<const FileDialogFilter> filters, const char* default_location,
                            bool allow_many) const override
    {
        std::vector<SDL_DialogFileFilter> sdl_filters;
        sdl_filters.reserve(filters.size());
        for (const FileDialogFilter& filter : filters)
        {
            sdl_filters.push_back(SDL_DialogFileFilter{
                .name = filter.name,
                .pattern = filter.pattern,
            });
        }
        SDL_ShowOpenFileDialog(callback, userdata, static_cast<SDL_Window*>(window.value),
                               sdl_filters.data(), static_cast<int>(sdl_filters.size()),
                               default_location, allow_many);
    }

    void ShowOpenFolderDialog(FileDialogCallback callback, void* userdata, WindowHandle window,
                              const char* default_location, bool allow_many) const override
    {
        SDL_ShowOpenFolderDialog(callback, userdata, static_cast<SDL_Window*>(window.value),
                                 default_location, allow_many);
    }

    [[nodiscard]] bool IsKeyDown(ScanCode scancode) const noexcept override
    {
        const auto keys = KeyboardState();
        const int idx = detail::ToSdlScanCode(scancode);
        return idx >= 0 && static_cast<std::size_t>(idx) < keys.size() &&
               keys[static_cast<std::size_t>(idx)];
    }

    [[nodiscard]] std::span<const bool> KeyboardState() const noexcept override
    {
        int count = 0;
        const bool* keys = SDL_GetKeyboardState(&count);
        return (keys != nullptr && count > 0)
                   ? std::span<const bool>(keys, static_cast<std::size_t>(count))
                   : std::span<const bool>{};
    }

    [[nodiscard]] std::uint16_t CurrentKeyMod() const noexcept override
    {
        return detail::MapKeyMod(static_cast<std::uint16_t>(SDL_GetModState()));
    }

    [[nodiscard]] std::string ScanCodeName(std::uint16_t raw_scancode) const override
    {
        const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(raw_scancode));
        return name != nullptr ? std::string(name) : std::string{};
    }

    [[nodiscard]] int ResolveKeyScancode(std::string_view name) const override
    {
        const std::string lower = core::string::LowerAscii(core::string::TrimAscii(name));
        if (lower.empty() || lower == "none" || lower == "unbound")
        {
            return static_cast<int>(SDL_SCANCODE_UNKNOWN);
        }

        static constexpr struct
        {
            std::string_view alias;
            SDL_Scancode code;
        } kAliases[] = {
            {"enter", SDL_SCANCODE_RETURN},   {"esc", SDL_SCANCODE_ESCAPE},
            {"spacebar", SDL_SCANCODE_SPACE}, {"shift", SDL_SCANCODE_LSHIFT},
            {"lshift", SDL_SCANCODE_LSHIFT},  {"rshift", SDL_SCANCODE_RSHIFT},
            {"ctrl", SDL_SCANCODE_LCTRL},     {"lctrl", SDL_SCANCODE_LCTRL},
            {"rctrl", SDL_SCANCODE_RCTRL},    {"alt", SDL_SCANCODE_LALT},
            {"lalt", SDL_SCANCODE_LALT},      {"ralt", SDL_SCANCODE_RALT},
            {"arrowup", SDL_SCANCODE_UP},     {"arrowdown", SDL_SCANCODE_DOWN},
            {"arrowleft", SDL_SCANCODE_LEFT}, {"arrowright", SDL_SCANCODE_RIGHT},
            {"back", SDL_SCANCODE_BACKSPACE}, {"del", SDL_SCANCODE_DELETE},
        };

        for (const auto& entry : kAliases)
        {
            if (entry.alias == lower)
            {
                return static_cast<int>(entry.code);
            }
        }
        const std::string owned(core::string::TrimAscii(name));
        return static_cast<int>(SDL_GetScancodeFromName(owned.c_str()));
    }

    [[nodiscard]] GamepadButtonLabel
    ButtonLabelForType(GamepadType type, GamepadButton button) const noexcept override
    {
        return FromSdlButtonLabel(SDL_GetGamepadButtonLabelForType(
            ToSdlGamepadType(type),
            static_cast<SDL_GamepadButton>(detail::ToSdlGamepadButton(button))));
    }

    void StartTextInput(WindowHandle window) const override
    {
        if (window)
        {
            (void)SDL_StartTextInput(static_cast<SDL_Window*>(window.value));
        }
    }

    void StopTextInput(WindowHandle window) const override
    {
        if (window)
        {
            (void)SDL_StopTextInput(static_cast<SDL_Window*>(window.value));
        }
    }

    bool WindowSize(WindowHandle window, int& width, int& height) const noexcept override
    {
        return window && SDL_GetWindowSize(static_cast<SDL_Window*>(window.value), &width, &height);
    }

    bool WindowSizeInPixels(WindowHandle window, int& width, int& height) const noexcept override
    {
        return window &&
               SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(window.value), &width, &height);
    }

    [[nodiscard]] float WindowDisplayScale(WindowHandle window) const noexcept override
    {
        return window ? std::max(1.0F,
                                 SDL_GetWindowDisplayScale(static_cast<SDL_Window*>(window.value)))
                      : 1.0F;
    }

    [[nodiscard]] int DisplayHeight(WindowHandle window) const noexcept override
    {
        if (!window)
        {
            return 0;
        }
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(
            SDL_GetDisplayForWindow(static_cast<SDL_Window*>(window.value)));
        return mode != nullptr ? mode->h : 0;
    }

    void SetWindowSize(WindowHandle window, int width, int height) const override
    {
        if (window)
        {
            (void)SDL_SetWindowSize(static_cast<SDL_Window*>(window.value), width, height);
        }
    }

    [[nodiscard]] TextureFormat SwapchainTextureFormat(GpuDeviceHandle device,
                                                       WindowHandle window) const noexcept override
    {
        if (!device || !window || device.kind != GpuDeviceHandle::Kind::Gpu)
        {
            return kTextureFormatInvalid;
        }
        return static_cast<TextureFormat>(SDL_GetGPUSwapchainTextureFormat(
            static_cast<SDL_GPUDevice*>(device.value), static_cast<SDL_Window*>(window.value)));
    }
};

} // namespace

const IHostOs& HostOs() noexcept
{
    static const SdlHostOs s_host_os;
    return s_host_os;
}

} // namespace platform
