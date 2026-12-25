#include "platform/input/pad_input.h"

#include "console/pad_bits.h"

#include "base/log/log.h"
#include "base/math/geometry.h"
#include "base/math/math.h"
#include "base/memory/raii.h"
#include "platform/api/events.h"
#include "platform/api/handles.h"
#include "platform/input/touch_pad.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_platform.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace platform::input
{
namespace
{
constexpr float kAxisMax = static_cast<float>(SDL_JOYSTICK_AXIS_MAX);
constexpr float kDigitalThreshold = 0.5F;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

float NormAxis(Sint16 raw)
{
    return core::Clamp(static_cast<float>(raw) / kAxisMax, -1.0F, 1.0F);
}

const char* PadName(SDL_Gamepad* pad)
{
    const char* n = pad != nullptr ? SDL_GetGamepadName(pad) : nullptr;
    return n != nullptr ? n : "Gamepad";
}

struct PadBtnEntry
{
    SDL_GamepadButton sdl;
    psx::PadToken tok;
    std::uint16_t bit;
};

constexpr std::array<PadBtnEntry, 15> kGamepadTable = {{
    {SDL_GAMEPAD_BUTTON_SOUTH, psx::PadToken::South, psx::detail::kCross},
    {SDL_GAMEPAD_BUTTON_EAST, psx::PadToken::East, psx::detail::kCircle},
    {SDL_GAMEPAD_BUTTON_WEST, psx::PadToken::West, psx::detail::kSquare},
    {SDL_GAMEPAD_BUTTON_NORTH, psx::PadToken::North, psx::detail::kTriangle},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, psx::PadToken::DpadUp, psx::detail::kUp},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, psx::PadToken::DpadDown, psx::detail::kDown},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, psx::PadToken::DpadLeft, psx::detail::kLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, psx::PadToken::DpadRight, psx::detail::kRight},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, psx::PadToken::LeftShoulder, psx::detail::kL1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, psx::PadToken::RightShoulder, psx::detail::kR1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, psx::PadToken::LeftStick, psx::detail::kL3},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, psx::PadToken::RightStick, psx::detail::kR3},
    {SDL_GAMEPAD_BUTTON_START, psx::PadToken::Start, psx::detail::kStart},
    {SDL_GAMEPAD_BUTTON_BACK, psx::PadToken::Back, psx::detail::kSelect},
    {SDL_GAMEPAD_BUTTON_GUIDE, psx::PadToken::Guide, 0U},
}};

psx::PadKind DetectPadKind(SDL_Gamepad* pad) noexcept
{
    if (pad == nullptr)
    {
        return psx::PadKind::Other;
    }
    switch (SDL_GetGamepadType(pad))
    {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return psx::PadKind::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return psx::PadKind::Switch;
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
        return psx::PadKind::Xbox;
    default:
        return psx::PadKind::Other;
    }
}

void MergePadDeviceState(const psx::PadDeviceState& src, psx::PadDeviceState& dst) noexcept
{
    for (std::size_t i = 0U; i < dst.buttons.size(); ++i)
    {
        dst.buttons[i] = dst.buttons[i] || src.buttons[i];
    }
    const auto pick = [](float sx, float sy, float& dx, float& dy) noexcept
    {
        if ((sx * sx) + (sy * sy) > (dx * dx) + (dy * dy))
        {
            dx = sx;
            dy = sy;
        }
    };
    pick(src.left_x, src.left_y, dst.left_x, dst.left_y);
    pick(src.right_x, src.right_y, dst.right_x, dst.right_y);
    dst.left_trigger = std::max(dst.left_trigger, src.left_trigger);
    dst.right_trigger = std::max(dst.right_trigger, src.right_trigger);
}
} // namespace

std::uint16_t PollDefaultKeyboard()
{
    static const auto s_scancodes = []
    {
        std::array<SDL_Scancode, psx::kDefaultPadBindings.size()> out{};
        for (std::size_t i = 0U; i < psx::kDefaultPadBindings.size(); ++i)
        {
            out[i] = SDL_GetScancodeFromName(std::string(psx::kDefaultPadBindings[i].key).c_str());
        }
        return out;
    }();
    int n = 0;
    const bool* keys = SDL_GetKeyboardState(&n);
    std::uint16_t mask = 0U;
    for (std::size_t i = 0U; keys != nullptr && i < s_scancodes.size(); ++i)
    {
        if (const int sc = static_cast<int>(s_scancodes[i]); sc > 0 && sc < n && keys[sc])
        {
            mask |= psx::kDefaultPadBindings[i].bit;
        }
    }
    return mask;
}

void MergeGamepadState(GamepadHandle pad_handle, psx::PadDeviceState& out)
{
    auto* pad = static_cast<SDL_Gamepad*>(pad_handle.value);
    for (const PadBtnEntry& e : kGamepadTable)
    {
        out.buttons[static_cast<std::size_t>(e.tok)] |= SDL_GetGamepadButton(pad, e.sdl);
    }
    const auto pick = [](float sx, float sy, float& dx, float& dy)
    {
        if ((sx * sx) + (sy * sy) > (dx * dx) + (dy * dy))
        {
            dx = sx;
            dy = sy;
        }
    };
    pick(NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)),
         NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)), out.left_x, out.left_y);
    pick(NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)),
         NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY)), out.right_x, out.right_y);
    out.left_trigger = std::max(out.left_trigger,
                                NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)));
    out.right_trigger = std::max(out.right_trigger,
                                 NormAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
}

template <typename Fn> void ForEachGamepadID(Fn&& fn)
{
    int n = 0;
    const core::memory::UniqueHandle<SDL_JoystickID, SDLFreeDeleter> ids(SDL_GetGamepads(&n));
    for (int i = 0; ids && i < n; ++i)
    {
        fn(ids.get()[i]);
    }
}

std::uint16_t PadStateToDigital(const psx::PadDeviceState& s) noexcept
{
    std::uint16_t mask = 0U;
    const auto add = [&](bool on, std::uint16_t bit)
    { mask = static_cast<std::uint16_t>(mask | (on ? bit : 0U)); };
    for (const PadBtnEntry& e : kGamepadTable)
    {
        add(s.buttons[static_cast<std::size_t>(e.tok)], e.bit);
    }
    add(s.left_x < -kDigitalThreshold, psx::detail::kLeft);
    add(s.left_x > kDigitalThreshold, psx::detail::kRight);
    add(s.left_y < -kDigitalThreshold, psx::detail::kUp);
    add(s.left_y > kDigitalThreshold, psx::detail::kDown);
    add(s.left_trigger > kDigitalThreshold, psx::detail::kL2);
    add(s.right_trigger > kDigitalThreshold, psx::detail::kR2);
    return mask;
}

void GamepadPool::Deleter::operator()(void* pad) const noexcept
{
    SDL_CloseGamepad(static_cast<SDL_Gamepad*>(pad));
}

void ConfigureGamepadHints()
{
    // SDL can start device discovery with video, before the first gamepad opens.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
#if defined(__linux__) && !defined(__ANDROID__)
    for (const char* hint : {SDL_HINT_HIDAPI_LIBUSB, SDL_HINT_HIDAPI_UDEV,
                             SDL_HINT_JOYSTICK_HIDAPI_8BITDO, SDL_HINT_JOYSTICK_HIDAPI})
    {
        SDL_SetHintWithPriority(hint, "0", SDL_HINT_DEFAULT);
    }
    SDL_SetHintWithPriority("SDL_JOYSTICK_DISABLE_UDEV", "1", SDL_HINT_DEFAULT);
#endif
}

void GamepadPool::SetEventDriven(bool enabled) noexcept
{
    m_event_driven = enabled;
    MarkDirty();
}

bool GamepadPool::OpenConnected(bool log_events)
{
    ConfigureGamepadHints();
    const bool ok = SDL_WasInit(SDL_INIT_GAMEPAD) != 0U || SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    ForEachGamepadID([&](SDL_JoystickID id)
                     { (void)Add(static_cast<std::uint32_t>(id), log_events); });
    return ok;
}

void GamepadPool::Close()
{
    StopRumble();
    m_last_active_id = 0U;
    m_pads.clear();
}

bool GamepadPool::HasID(std::uint32_t id) const noexcept
{
    return std::ranges::any_of(m_pads, [id](const Slot& s) { return s.id == id; });
}

GamepadHandle GamepadPool::Add(std::uint32_t id, bool log_events)
{
    if (HasID(id))
    {
        return {};
    }
    if (m_pads.size() >= kMaxGamepads)
    {
        if (log_events)
        {
            core::Log::Warn("input", "ignoring gamepad {}: max {} pads connected", id,
                            kMaxGamepads);
        }
        return {};
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(static_cast<SDL_JoystickID>(id));
    if (pad == nullptr)
    {
        if (log_events)
        {
            core::Log::Warn("input", "cannot open gamepad {}", id);
        }
        return {};
    }
    if (log_events)
    {
        core::Log::Info("input", "gamepad connected: \"{}\"", PadName(pad));
    }
    Slot slot{
        .id = id,
        .pad = core::memory::UniqueHandle<void, Deleter>(pad),
        .kind = DetectPadKind(pad),
        .state = {},
        .dirty = false,
    };
    MergeGamepadState(GamepadHandle{pad}, slot.state);
    m_pads.push_back(std::move(slot));
    return GamepadHandle{pad};
}

bool GamepadPool::Remove(std::uint32_t id, bool log_events)
{
    for (std::size_t i = 0U; i < m_pads.size(); ++i)
    {
        if (m_pads[i].id != id)
        {
            continue;
        }
        if (m_last_active_id == id)
        {
            StopRumble();
            m_last_active_id = 0U;
        }
        if (log_events)
        {
            core::Log::Info("input", "gamepad disconnected: \"{}\"",
                            PadName(static_cast<SDL_Gamepad*>(m_pads[i].pad.get())));
        }
        m_pads.erase(m_pads.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    }
    return false;
}

GamepadHandle GamepadPool::FindConnectedPad(std::uint32_t id) const noexcept
{
    const auto slot = std::ranges::find(m_pads, id, &Slot::id);
    if (slot == m_pads.end() || !slot->pad ||
        !SDL_GamepadConnected(static_cast<SDL_Gamepad*>(slot->pad.get())))
    {
        return {};
    }
    return GamepadHandle{slot->pad.get()};
}

void GamepadPool::OnButtonEvent(std::uint32_t id, std::uint8_t button, bool down) noexcept
{
    const auto slot = std::ranges::find(m_pads, id, &Slot::id);
    if (slot == m_pads.end())
    {
        return;
    }
    const auto sdl_btn = static_cast<SDL_GamepadButton>(button);
    for (const PadBtnEntry& e : kGamepadTable)
    {
        if (e.sdl == sdl_btn)
        {
            slot->state.buttons[static_cast<std::size_t>(e.tok)] = down;
            break;
        }
    }
}

void GamepadPool::OnAxisEvent(std::uint32_t id, std::uint8_t axis, std::int16_t value) noexcept
{
    const auto slot = std::ranges::find(m_pads, id, &Slot::id);
    if (slot == m_pads.end())
    {
        return;
    }
    const float norm = NormAxis(value);
    switch (static_cast<SDL_GamepadAxis>(axis))
    {
    case SDL_GAMEPAD_AXIS_LEFTX:
        slot->state.left_x = norm;
        break;
    case SDL_GAMEPAD_AXIS_LEFTY:
        slot->state.left_y = norm;
        break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        slot->state.right_x = norm;
        break;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        slot->state.right_y = norm;
        break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        slot->state.left_trigger = norm;
        break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        slot->state.right_trigger = norm;
        break;
    default:
        break;
    }
}

void GamepadPool::MarkDirty(std::uint32_t id) noexcept
{
    for (Slot& slot : m_pads)
    {
        if (id == 0U || slot.id == id)
        {
            slot.dirty = true;
            if (slot.pad)
            {
                slot.kind = DetectPadKind(static_cast<SDL_Gamepad*>(slot.pad.get()));
            }
        }
    }
}

void GamepadPool::ResetCachedStates() noexcept
{
    for (Slot& slot : m_pads)
    {
        slot.state = {};
    }
}

void GamepadPool::NoteActivity(std::uint32_t id) noexcept
{
    if (id == m_last_active_id || !FindConnectedPad(id))
    {
        return;
    }
    StopRumble();
    m_last_active_id = id;
}

bool GamepadPool::Rumble(std::uint16_t low_frequency, std::uint16_t high_frequency,
                         std::uint32_t duration_ms) noexcept
{
    if ((low_frequency == 0U && high_frequency == 0U) || duration_ms == 0U)
    {
        StopRumble();
        return false;
    }
    auto* pad = static_cast<SDL_Gamepad*>(FindConnectedPad(m_last_active_id).value);
    if (pad == nullptr || !SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad),
                                                  SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false))
    {
        return false;
    }
    const bool started = SDL_RumbleGamepad(pad, low_frequency, high_frequency, duration_ms);
    m_rumbling = m_rumbling || started;
    return started;
}

bool GamepadPool::RumbleTriggers(std::uint16_t left, std::uint16_t right,
                                 std::uint32_t duration_ms) noexcept
{
    if ((left == 0U && right == 0U) || duration_ms == 0U)
    {
        if (std::exchange(m_triggers_rumbling, false))
        {
            if (auto* pad = static_cast<SDL_Gamepad*>(FindConnectedPad(m_last_active_id).value))
            {
                (void)SDL_RumbleGamepadTriggers(pad, 0U, 0U, 0U);
            }
        }
        return false;
    }
    auto* pad = static_cast<SDL_Gamepad*>(FindConnectedPad(m_last_active_id).value);
    if (pad == nullptr ||
        !SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad),
                                SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false))
    {
        return false;
    }
    const bool started = SDL_RumbleGamepadTriggers(pad, left, right, duration_ms);
    m_triggers_rumbling = m_triggers_rumbling || started;
    return started;
}

void GamepadPool::StopRumble() noexcept
{
    const bool stop_motors = std::exchange(m_rumbling, false);
    const bool stop_triggers = std::exchange(m_triggers_rumbling, false);
    if (!stop_motors && !stop_triggers)
    {
        return;
    }
    if (auto* pad = static_cast<SDL_Gamepad*>(FindConnectedPad(m_last_active_id).value))
    {
        if (stop_motors)
        {
            (void)SDL_RumbleGamepad(pad, 0U, 0U, 0U);
        }
        if (stop_triggers)
        {
            (void)SDL_RumbleGamepadTriggers(pad, 0U, 0U, 0U);
        }
    }
}

int GamepadPool::ConnectedCount() const noexcept
{
    return static_cast<int>(std::ranges::count_if(
        m_pads, [](const Slot& s)
        { return s.pad && SDL_GamepadConnected(static_cast<SDL_Gamepad*>(s.pad.get())); }));
}

psx::PadKind GamepadPool::ActiveKind() const noexcept
{
    void* pad = nullptr;
    if (m_last_active_id != 0U)
    {
        pad = FindConnectedPad(m_last_active_id).value;
    }
    else if (!m_pads.empty())
    {
        pad = m_pads[0].pad.get();
    }
    if (pad == nullptr)
    {
        return psx::PadKind::Other;
    }
    for (const Slot& slot : m_pads)
    {
        if (slot.pad.get() == pad)
        {
            return slot.kind;
        }
    }
    return psx::PadKind::Other;
}

bool GamepadPool::SampleSlot(const Slot& slot, psx::PadDeviceState& out) const
{
    if (!slot.pad)
    {
        return false;
    }
    auto* sdl_pad = static_cast<SDL_Gamepad*>(slot.pad.get());
    if (!m_event_driven)
    {
        if (!SDL_GamepadConnected(sdl_pad))
        {
            return false;
        }
        MergeGamepadState(GamepadHandle{sdl_pad}, out);
        return true;
    }
    if (slot.dirty)
    {
        if (!SDL_GamepadConnected(sdl_pad))
        {
            return false;
        }
        slot.state = {};
        MergeGamepadState(GamepadHandle{sdl_pad}, slot.state);
        slot.dirty = false;
    }
    MergePadDeviceState(slot.state, out);
    return true;
}

int GamepadPool::Sample(psx::PadDeviceState& out) const
{
    int connected = 0;
    for (const Slot& slot : m_pads)
    {
        if (SampleSlot(slot, out))
        {
            ++connected;
        }
    }
    return connected;
}

namespace
{
void HandleHostKeyDown(const SDL_KeyboardEvent& key)
{
    if (key.repeat)
    {
        return;
    }
    const bool alt = (key.mod & SDL_KMOD_ALT) != 0U;
    if (key.key == SDLK_ESCAPE)
    {
        RequestQuit();
    }
    else if (key.key == SDLK_F11 || (alt && key.key == SDLK_RETURN))
    {
        ToggleFullscreen();
    }
}
} // namespace

namespace
{
constexpr std::array<std::string_view, 2> kTouchFirstPlatforms = {"Android", "iOS"};

bool TouchFirstPlatform() noexcept
{
    const std::string_view platform = SDL_GetPlatform();
    return std::ranges::find(kTouchFirstPlatforms, platform) != kTouchFirstPlatforms.end();
}
} // namespace

bool IsTouchFirstPlatform() noexcept
{
    return TouchFirstPlatform();
}

namespace
{
std::atomic<const TouchPadController*> s_fallback_touch_pad{nullptr};
} // namespace

void SetActiveTouchPadForFallback(const TouchPadController* pad) noexcept
{
    s_fallback_touch_pad.store(pad, std::memory_order_release);
}

const TouchPadController* ActiveTouchPadForFallback() noexcept
{
    return s_fallback_touch_pad.load(std::memory_order_acquire);
}

class TouchEvents final : public IEventListener
{
public:
    explicit TouchEvents(TouchInput& touch) noexcept : m_touch(touch) {}

    void OnEvent(const HostEvent& host_event) override
    {
        if (host_event.native == nullptr)
        {
            return;
        }
        const auto& event = *static_cast<const SDL_Event*>(host_event.native);
        switch (event.type)
        {
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            m_touch.WindowChanged(event.window.windowID);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
        case SDL_EVENT_FINGER_CANCELED:
            m_touch.Release();
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_MOTION:
            HandleKeyOrMouse(event);
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
            HandleFinger(event);
            break;
        default:
            break;
        }
    }

private:
    void HandleKeyOrMouse(const SDL_Event& event)
    {
        if (event.type == SDL_EVENT_KEY_DOWN)
        {
            if (event.key.key == SDLK_AC_BACK && !event.key.repeat)
            {
                if (UsesSdlRendererFallback())
                {
                    RequestQuit();
                    return;
                }
                m_touch.Back();
            }
            else if (m_touch.Active() && event.key.key != SDLK_AC_BACK)
            {
                m_touch.SetExternalKeyboardMouseActive(true);
            }
            return;
        }
        if (!m_touch.Active())
        {
            return;
        }
        const SDL_MouseID which =
            event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? event.button.which : event.motion.which;
        if (which != SDL_TOUCH_MOUSEID)
        {
            m_touch.SetExternalKeyboardMouseActive(true);
        }
    }

    void HandleFinger(const SDL_Event& event)
    {
        if (!m_touch.Active() || m_touch.Suppressed())
        {
            return;
        }
        const SDL_TouchFingerEvent& f = event.tfinger;
        FingerPhase phase = FingerPhase::Up;
        if (event.type == SDL_EVENT_FINGER_DOWN)
        {
            phase = FingerPhase::Down;
        }
        else if (event.type == SDL_EVENT_FINGER_MOTION)
        {
            phase = FingerPhase::Move;
        }
        m_touch.Finger(phase, f.fingerID, f.windowID, {f.x, f.y});
    }

    TouchInput& m_touch;
};

TouchInput::TouchInput(bool shortcuts)
    : m_events(std::make_unique<TouchEvents>(*this)), m_shortcuts(shortcuts),
      m_active(TouchFirstPlatform())
{
    if (m_active)
    {
        SetActiveTouchPadForFallback(&m_pad);
    }
}

TouchInput::~TouchInput()
{
    if (ActiveTouchPadForFallback() == &m_pad)
    {
        SetActiveTouchPadForFallback(nullptr);
    }
}

void TouchInput::Configure(std::uint32_t window_id)
{
    SDL_Window* window = SDL_GetWindowFromID(window_id);
    int width = 0;
    int height = 0;
    SDL_Rect safe{};
    if (window == nullptr || !SDL_GetWindowSize(window, &width, &height) ||
        !SDL_GetWindowSafeArea(window, &safe))
    {
        return;
    }
    const float density = SDL_GetWindowPixelDensity(window);
    const float scale = SDL_GetWindowDisplayScale(window);
    m_window = window_id;
    m_size = {static_cast<float>(width), static_cast<float>(height)};
    m_pad.Configure(TouchLayoutInput{
        .size = m_size,
        .safe = {.left = static_cast<float>(safe.x),
                 .top = static_cast<float>(safe.y),
                 .right = static_cast<float>(width - safe.x - safe.w),
                 .bottom = static_cast<float>(height - safe.y - safe.h)},
        .units_per_point = density > 0.0F && scale > 0.0F ? scale / density : 1.0F,
        .shortcuts = m_shortcuts,
        .scale = m_scale,
        .layout_preset = m_layout_preset,
    });
}

void TouchInput::ApplyPreferences(float scale, int layout_preset, float opacity,
                                  TouchStickMode stick_mode, bool auto_dim) noexcept
{
    m_pad.SetOpacity(opacity);
    m_pad.SetStickMode(stick_mode);
    m_pad.SetAutoDim(auto_dim);
    const bool layout_changed =
        std::fabs(m_scale - scale) > 0.001F || m_layout_preset != layout_preset;
    m_scale = scale;
    m_layout_preset = layout_preset;
    if (layout_changed && m_window != 0U)
    {
        Configure(m_window);
    }
}

void TouchInput::ConfigureFromHostWindow()
{
    if (m_active && m_window == 0U && static_cast<SDL_Window*>(HostWindowHandle().value) != nullptr)
    {
        Configure(SDL_GetWindowID(static_cast<SDL_Window*>(HostWindowHandle().value)));
    }
}

void TouchInput::Release() noexcept
{
    m_pad.ReleaseAll();
    m_back = false;
}

void TouchInput::WindowChanged(std::uint32_t window_id)
{
    if (m_active)
    {
        Configure(window_id);
    }
}

void TouchInput::Finger(FingerPhase phase, std::uint64_t id, std::uint32_t window_id,
                        core::Vec2 normalized)
{
    if (!m_active)
    {
        return;
    }
    if (phase == FingerPhase::Down && window_id != m_window)
    {
        Configure(window_id);
    }
    const core::Vec2 position{normalized.x * m_size.x, normalized.y * m_size.y};
    switch (phase)
    {
    case FingerPhase::Down:
        (void)m_pad.FingerDown(id, position);
        break;
    case FingerPhase::Move:
        m_pad.FingerMove(id, position);
        break;
    case FingerPhase::Up:
        m_pad.FingerUp(id);
        break;
    }
}

DefaultPadHost::DefaultPadHost()
{
    (void)m_pads.OpenConnected();
    m_touch.ConfigureFromHostWindow();
    if (m_touch.Active())
    {
        ShowTouchOverlay();
    }
    SetHostEventListener(HostEventPriority::Input, this);
}

DefaultPadHost::~DefaultPadHost()
{
    RemoveHostEventListener(HostEventPriority::Input, this);
    if (m_overlay)
    {
        gfx::SetOverlayHooks(nullptr);
        m_overlay->OnDestroy();
    }
}

namespace
{
TouchOverlayFactory s_touch_overlay_factory = nullptr;
} // namespace

void SetTouchOverlayFactory(TouchOverlayFactory factory) noexcept
{
    s_touch_overlay_factory = factory;
}

void DefaultPadHost::ShowTouchOverlay()
{
    if (s_touch_overlay_factory != nullptr)
    {
        m_overlay = s_touch_overlay_factory(m_touch.Pad());
    }
    gfx::SetOverlayHooks(m_overlay.get());
}

void DefaultPadHost::OnEvent(const HostEvent& host_event)
{
    if (host_event.native == nullptr)
    {
        return;
    }
    const auto& event = *static_cast<const SDL_Event*>(host_event.native);
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        (void)m_pads.Add(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        (void)m_pads.Remove(static_cast<std::uint32_t>(event.gdevice.which));
    }
    else if (event.type == SDL_EVENT_KEY_DOWN)
    {
        HandleHostKeyDown(event.key);
    }
    m_touch.Events().OnEvent(host_event);
    if (m_touch.Active() && !m_overlay)
    {
        ShowTouchOverlay();
    }
}

std::uint16_t DefaultPadHost::PollPort1()
{
    if (!IsWindowFocused())
    {
        m_touch.Release();
        return 0U;
    }
    psx::PadDeviceState snap{};
    const int connected = m_pads.Sample(snap);
    auto mask = static_cast<std::uint16_t>(PollDefaultKeyboard() | PadStateToDigital(snap));
    m_touch.ConfigureFromHostWindow();
    m_touch.Pad().SetGamepadConnected(connected > 0);
    mask = static_cast<std::uint16_t>(mask | PadStateToDigital(m_touch.Pad().State()));
    m_touch.Pad().Latch();
    return mask;
}

} // namespace platform::input
