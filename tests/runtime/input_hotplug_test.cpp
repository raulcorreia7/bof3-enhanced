#include "base/geometry.h"
#include "engine/input/actions.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "platform/input/pad_input.h"
#include "platform/input/touch_pad.h"
#include "platform/window/host.h"
#include "platform/window/sdl_convert.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#define CHECK(expr) ::runtime::test::Check((expr), #expr, __FILE__, __LINE__)

namespace runtime::test
{
namespace
{
constexpr int kFrames = 120;
constexpr int kAttachFrame = 30;
constexpr int kDetachFrame = 90;
constexpr int kBurstCount = 2;
constexpr std::uint64_t kFrameBudgetNs = 8'000'000U;
constexpr std::uint64_t kNsPerUs = 1'000U;
int s_failures = 0;

using platform::TouchControl;
using platform::TouchLayoutInput;
using platform::TouchPadController;

[[maybe_unused]] void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
    }
}

struct RumbleProbe
{
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    int starts = 0;
    int stops = 0;
};

bool SDLCALL RecordRumble(void* user, Uint16 low, Uint16 high)
{
    auto& probe = *static_cast<RumbleProbe*>(user);
    probe.low = low;
    probe.high = high;
    if (low != 0U || high != 0U)
    {
        ++probe.starts;
    }
    else
    {
        ++probe.stops;
    }
    return true;
}

SDL_JoystickID AttachVirtualPad(RumbleProbe* rumble = nullptr)
{
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Hotplug Test Pad";
    if (rumble != nullptr)
    {
        desc.userdata = rumble;
        desc.Rumble = RecordRumble;
    }
    return SDL_AttachVirtualJoystick(&desc);
}

void TestHotplugKeepsFramesWithinBudget()
{
    CSDLInput input;
    input.Install({});
    const int base = input.ConnectedGamepadCount();

    SDL_JoystickID id = 0;
    std::uint64_t worst_ns = 0U;
    std::uint64_t attach_ns = 0U;
    int worst_frame = -1;
    int frames = 0;
    bool seen = false;
    for (int frame = 0; frame < kFrames; ++frame)
    {
        if (frame == kAttachFrame)
        {
            id = AttachVirtualPad();
            CHECK(id != 0);
        }
        if (frame == kDetachFrame)
        {
            CHECK(SDL_DetachVirtualJoystick(id));
        }
        const std::uint64_t t0 = SDL_GetTicksNS();
        platform::PollHostEvents();
        (void)input.PollRouter();
        const std::uint64_t dt = SDL_GetTicksNS() - t0;
        if (dt > worst_ns)
        {
            worst_ns = dt;
            worst_frame = frame;
        }
        if (!seen && input.ConnectedGamepadCount() > base)
        {
            seen = true;
            attach_ns = dt;
        }
        ++frames;
    }

    std::printf("pad frame %llu us, worst frame %llu us (#%d), budget %llu us\n",
                static_cast<unsigned long long>(attach_ns / kNsPerUs),
                static_cast<unsigned long long>(worst_ns / kNsPerUs), worst_frame,
                static_cast<unsigned long long>(kFrameBudgetNs / kNsPerUs));
    CHECK(frames == kFrames);
    CHECK(seen);
    CHECK(input.ConnectedGamepadCount() == base);
    CHECK(worst_ns < kFrameBudgetNs);
    input.Close();
}

void TestCoalescedAndPacedHotplug()
{
    CSDLInput input;
    input.Install({});
    const int base = input.ConnectedGamepadCount();

    const SDL_JoystickID transient = AttachVirtualPad();
    CHECK(transient != 0);
    CHECK(SDL_DetachVirtualJoystick(transient));
    platform::PollHostEvents();
    (void)input.PollRouter();
    CHECK(input.ConnectedGamepadCount() == base);

    if (base + kBurstCount <= static_cast<int>(IInput::kMaxGamepads))
    {
        std::array<SDL_JoystickID, kBurstCount> ids{};
        for (SDL_JoystickID& id : ids)
        {
            id = AttachVirtualPad();
            CHECK(id != 0);
        }
        platform::PollHostEvents();
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base + 1);
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base + kBurstCount);
        for (const SDL_JoystickID id : ids)
        {
            CHECK(SDL_DetachVirtualJoystick(id));
        }
        platform::PollHostEvents();
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base);
    }
    input.Close();
}

void PollPads(CSDLInput& input)
{
    SDL_UpdateJoysticks();
    platform::PollHostEvents();
    (void)input.PollRouter();
}

void PressVirtualPad(CSDLInput& input, SDL_JoystickID id)
{
    SDL_Joystick* joystick = SDL_GetGamepadJoystick(SDL_GetGamepadFromID(id));
    CHECK(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    PollPads(input);
    CHECK(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false));
    PollPads(input);
}

void MoveVirtualPad(CSDLInput& input, SDL_JoystickID id, std::int16_t value)
{
    SDL_Joystick* joystick = SDL_GetGamepadJoystick(SDL_GetGamepadFromID(id));
    CHECK(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, value));
    PollPads(input);
}

void TestDisconnectReleasesFastForward()
{
    CSDLInput input;
    input.Install({});
    constexpr ActionMask kHold = ActionBit(InputAction::FastForwardHold);
    PollPads(input);
    const ActionMask physical_hold = input.PollRouter().shell_active & kHold;
    const SDL_JoystickID id = AttachVirtualPad();
    CHECK(id != 0);
    PollPads(input);
    SDL_Joystick* joystick = SDL_GetGamepadJoystick(SDL_GetGamepadFromID(id));
    CHECK(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_LEFT_STICK, true));
    PollPads(input);
    CHECK((input.PollRouter().shell_active & kHold) != 0U);
    CHECK(SDL_DetachVirtualJoystick(id));
    PollPads(input);
    CHECK((input.PollRouter().shell_active & kHold) == physical_hold);
}

void TestRumbleFollowsActivePad()
{
    RumbleProbe first;
    RumbleProbe second;
    CSDLInput input;
    input.Install({});
    if (input.ConnectedGamepadCount() != 0)
    {
        return;
    }
    const SDL_JoystickID first_id = AttachVirtualPad(&first);
    const SDL_JoystickID second_id = AttachVirtualPad(&second);
    CHECK(first_id != 0 && second_id != 0);
    PollPads(input);
    PollPads(input);
    CHECK(input.ConnectedGamepadCount() == 2);

    constexpr std::uint16_t kLow = 9000U;
    constexpr std::uint16_t kHigh = 3000U;
    constexpr std::uint32_t kDurationMs = 1000U;
    CHECK(!input.Rumble(kLow, kHigh, kDurationMs));
    PressVirtualPad(input, first_id);
    MoveVirtualPad(input, second_id, 200);
    CHECK(input.Rumble(kLow, kHigh, kDurationMs));
    CHECK(first.starts == 1 && first.low == kLow && first.high == kHigh);
    CHECK(second.starts == 0);

    MoveVirtualPad(input, second_id, -SDL_JOYSTICK_AXIS_MAX);
    CHECK(first.stops == 1 && first.low == 0U && first.high == 0U);
    CHECK(input.Rumble(kHigh, kLow, kDurationMs));
    CHECK(second.starts == 1 && second.low == kHigh && second.high == kLow);
    input.StopRumble();
    input.StopRumble();
    CHECK(first.stops == 1 && second.stops == 1 && second.low == 0U && second.high == 0U);

    input.Close();
    CHECK(SDL_DetachVirtualJoystick(first_id));
    CHECK(SDL_DetachVirtualJoystick(second_id));
}

void TestRumbleDoesNotTransferAfterDisconnect()
{
    RumbleProbe old;
    RumbleProbe replacement;
    CSDLInput input;
    input.Install({});
    if (input.ConnectedGamepadCount() != 0)
    {
        return;
    }
    const SDL_JoystickID old_id = AttachVirtualPad(&old);
    const SDL_JoystickID unsupported_id = AttachVirtualPad();
    CHECK(old_id != 0 && unsupported_id != 0);
    PollPads(input);
    PollPads(input);

    constexpr std::uint16_t kIntensity = 9000U;
    constexpr std::uint32_t kDurationMs = 1000U;
    PressVirtualPad(input, old_id);
    CHECK(input.Rumble(kIntensity, 0U, kDurationMs));
    CHECK(old.starts == 1);
    CHECK(SDL_DetachVirtualJoystick(old_id));
    PollPads(input);

    const SDL_JoystickID replacement_id = AttachVirtualPad(&replacement);
    CHECK(replacement_id != 0);
    PollPads(input);
    CHECK(!input.Rumble(kIntensity, 0U, kDurationMs));
    CHECK(replacement.starts == 0);
    PressVirtualPad(input, replacement_id);
    CHECK(input.Rumble(kIntensity, 0U, kDurationMs));
    PressVirtualPad(input, unsupported_id);
    CHECK(replacement.starts == 1 && replacement.stops == 1);
    CHECK(!input.Rumble(kIntensity, 0U, kDurationMs));

    PressVirtualPad(input, replacement_id);
    CHECK(input.Rumble(0U, kIntensity, kDurationMs));
    input.Close();
    CHECK(replacement.starts == 2 && replacement.stops == 2);
    CHECK(replacement.low == 0U && replacement.high == 0U);
    CHECK(!input.Rumble(kIntensity, 0U, kDurationMs));
    CHECK(SDL_DetachVirtualJoystick(replacement_id));
    CHECK(SDL_DetachVirtualJoystick(unsupported_id));
}

void TestActiveKindFollowsActivePadAndTriggerRumbleNoops()
{
    CSDLInput input;
    input.Install({});
    if (input.ConnectedGamepadCount() != 0)
    {
        return;
    }

    SDL_VirtualJoystickDesc ps_desc;
    SDL_INIT_INTERFACE(&ps_desc);
    ps_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    ps_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    ps_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    ps_desc.vendor_id = 0x054CU;
    ps_desc.product_id = 0x0CE6U;
    ps_desc.name = "Virtual DualSense";

    SDL_VirtualJoystickDesc xbox_desc;
    SDL_INIT_INTERFACE(&xbox_desc);
    xbox_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    xbox_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    xbox_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    xbox_desc.vendor_id = 0x045EU;
    xbox_desc.product_id = 0x02EAU;
    xbox_desc.name = "Virtual Xbox";

    const SDL_JoystickID ps_id = SDL_AttachVirtualJoystick(&ps_desc);
    const SDL_JoystickID xbox_id = SDL_AttachVirtualJoystick(&xbox_desc);
    CHECK(ps_id != 0 && xbox_id != 0);
    PollPads(input);
    PollPads(input);
    CHECK(input.ConnectedGamepadCount() == 2);

    PressVirtualPad(input, ps_id);
    CHECK(input.ActivePadKind() == PadKind::PlayStation);
    CHECK(!input.RumbleTriggers(10000U, 10000U, 100U));

    PressVirtualPad(input, xbox_id);
    CHECK(input.ActivePadKind() == PadKind::Xbox);
    CHECK(!input.RumbleTriggers(10000U, 10000U, 100U));

    input.Close();
    CHECK(SDL_DetachVirtualJoystick(ps_id));
    CHECK(SDL_DetachVirtualJoystick(xbox_id));
}

void TestIdleCursorHides()
{
    constexpr std::uint64_t kLongIdleNs = SDL_SECONDS_TO_NS(60);
    CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    CHECK(SDL_PushEvent(&motion));
    platform::PollHostEvents();
    CHECK(SDL_CursorVisible());
    platform::HideIdleHostCursor(SDL_GetTicksNS() + kLongIdleNs);
    CHECK(!SDL_CursorVisible());
    CHECK(SDL_PushEvent(&motion));
    platform::PollHostEvents();
    CHECK(SDL_CursorVisible());

    SDL_Event pad_btn{};
    pad_btn.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    CHECK(SDL_PushEvent(&pad_btn));
    platform::PollHostEvents();
    CHECK(!SDL_CursorVisible());

    CHECK(SDL_PushEvent(&motion));
    platform::PollHostEvents();
    CHECK(SDL_CursorVisible());

    SDL_Event pad_axis{};
    pad_axis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    pad_axis.gaxis.value = 1000;
    CHECK(SDL_PushEvent(&pad_axis));
    platform::PollHostEvents();
    CHECK(SDL_CursorVisible());

    pad_axis.gaxis.value = 20000;
    CHECK(SDL_PushEvent(&pad_axis));
    platform::PollHostEvents();
    CHECK(!SDL_CursorVisible());

    CHECK(SDL_PushEvent(&motion));
    platform::PollHostEvents();
    CHECK(SDL_CursorVisible());
}

struct Surface
{
    core::Vec2 size;
    float units_per_point;
    core::Insets safe;
};

constexpr std::array<Surface, 8> kSurfaces = {{
    {.size = {1200.0F, 640.0F}, .units_per_point = 2.0F, .safe = {}},
    {.size = {2400.0F, 1080.0F}, .units_per_point = 2.625F, .safe = {}},
    {.size = {2400.0F, 1080.0F},
     .units_per_point = 2.625F,
     .safe = {.left = 126.0F, .top = 0.0F, .right = 126.0F, .bottom = 63.0F}},
    {.size = {800.0F, 480.0F}, .units_per_point = 1.5F, .safe = {}},
    {.size = {1750.0F, 1680.0F}, .units_per_point = 2.5F, .safe = {}},
    {.size = {1080.0F, 2400.0F},
     .units_per_point = 2.625F,
     .safe = {.left = 0.0F, .top = 63.0F, .right = 0.0F, .bottom = 126.0F}},
    {.size = {2360.0F, 340.0F}, .units_per_point = 2.625F, .safe = {}},
    {.size = {1920.0F, 1080.0F}, .units_per_point = 1.0F, .safe = {}},
}};

TouchLayoutInput Input(const Surface& s, bool shortcuts)
{
    return TouchLayoutInput{.size = s.size,
                            .safe = s.safe,
                            .units_per_point = s.units_per_point,
                            .shortcuts = shortcuts};
}

void CheckLayoutKeepsControlsApart(const Surface& s, bool shortcuts)
{
    const auto layout = platform::TouchLayout::Place(Input(s, shortcuts));
    CHECK(layout.size > 0.0F);
    const core::Rect safe = core::Rect{0.0F, 0.0F, s.size.x, s.size.y}.Deflate(s.safe);
    for (std::size_t i = 0U; i < platform::kTouchControlCount; ++i)
    {
        const auto& r = layout.rects[i];
        if (r.Empty())
        {
            continue;
        }
        CHECK(r.Inside(safe));
        for (std::size_t j = i + 1U; j < platform::kTouchControlCount; ++j)
        {
            CHECK(layout.rects[j].Empty() || !r.Overlaps(layout.rects[j]));
        }
    }
    CHECK(layout.Rect(TouchControl::Menu).Empty() == !shortcuts);
}

void TestLayoutKeepsControlsApartInsideSafeArea()
{
    for (const bool shortcuts : {false, true})
    {
        for (const Surface& s : kSurfaces)
        {
            CheckLayoutKeepsControlsApart(s, shortcuts);
        }
    }
}

void TestCoveredViewCollapsesAndRecovers()
{
    TouchPadController pad;
    Surface covered = kSurfaces[0];
    covered.safe.bottom = covered.size.y;
    pad.Configure(Input(covered, true));
    for (const auto& r : pad.Layout().rects)
    {
        CHECK(r.Empty() && r.x1 >= r.x0 && r.y1 >= r.y0);
    }
    pad.Configure(Input(kSurfaces[0], true));
    CHECK(pad.Visible(TouchControl::Cross));
}

bool Held(const TouchPadController& pad, PadToken token)
{
    return pad.State().buttons[static_cast<std::size_t>(token)];
}

void TestDPadSlidesThroughDiagonals()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[1], true));
    const auto& d = pad.Layout().Rect(TouchControl::DPad);
    const float reach = d.W() / 3.0F;
    CHECK(pad.FingerDown(1U, d.Centre() + core::Vec2{reach, -reach}));
    CHECK(Held(pad, PadToken::DpadUp) && Held(pad, PadToken::DpadRight));
    pad.FingerMove(1U, d.Centre() + core::Vec2{reach, 0.0F});
    pad.Latch();
    CHECK(!Held(pad, PadToken::DpadUp) && Held(pad, PadToken::DpadRight));
    pad.FingerMove(1U, d.Centre());
    pad.Latch();
    CHECK(!Held(pad, PadToken::DpadRight));
    pad.FingerUp(1U);
    CHECK(!pad.Pressed(TouchControl::DPad));
}

void Press(TouchPadController& pad, std::uint64_t id, TouchControl control)
{
    CHECK(pad.FingerDown(id, pad.Layout().Rect(control).Centre()));
}

void TestSimultaneousHoldsReleaseTogether()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    Press(pad, 1U, TouchControl::Cross);
    Press(pad, 2U, TouchControl::L2);
    Press(pad, 3U, TouchControl::FastHold);
    Press(pad, 4U, TouchControl::L1);
    CHECK(Held(pad, PadToken::South) && Held(pad, PadToken::LeftStick));
    CHECK(Held(pad, PadToken::LeftShoulder) && pad.State().left_trigger > 0.0F);
    pad.SetGamepadConnected(true);
    CHECK(!Held(pad, PadToken::South) && pad.State().left_trigger == 0.0F);
    CHECK(!pad.Visible(TouchControl::Cross) && pad.Visible(TouchControl::Menu));
    pad.SetGamepadConnected(false);
    Press(pad, 5U, TouchControl::Menu);
    CHECK(pad.MenuHeld());
    pad.ReleaseAll();
    CHECK(!pad.MenuHeld());
}

void TestTapWithinOnePollStillCounts()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    Press(pad, 1U, TouchControl::Menu);
    pad.FingerUp(1U);
    Press(pad, 2U, TouchControl::Cross);
    pad.FingerUp(2U);
    CHECK(pad.MenuHeld() && Held(pad, PadToken::South));
    pad.Latch();
    CHECK(!pad.MenuHeld() && !Held(pad, PadToken::South));
}

void TestToggleKeepsMenuAndToggle()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    Press(pad, 1U, TouchControl::Toggle);
    pad.FingerUp(1U);
    CHECK(!pad.Shown() && !pad.Visible(TouchControl::Start));
    CHECK(pad.Visible(TouchControl::Menu) && pad.Visible(TouchControl::Toggle));
    CHECK(!pad.FingerDown(2U, pad.Layout().Rect(TouchControl::Start).Centre()));
}

void TestMissedFingerIsOneUITap()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    const core::Vec2 middle = kSurfaces[0].size * 0.5F;
    CHECK(!pad.FingerDown(7U, middle));
    pad.Latch();
    CHECK(pad.UIPointer().has_value() && pad.UIPointer()->down);
    pad.FingerUp(7U);
    pad.Latch();
    CHECK(pad.UIPointer().has_value() && pad.UIPointer()->released);
    pad.Latch();
    CHECK(!pad.UIPointer().has_value());
    CHECK(!pad.FingerDown(8U, middle));
    pad.Latch();
    pad.ReleaseAll();
    CHECK(!pad.UIPointer().has_value());
}

void TestBackOpensMenuThenStepsBack()
{
    constexpr auto kMenu = 1U << static_cast<unsigned>(InputAction::Menu);
    constexpr auto kEast = static_cast<std::size_t>(PadToken::East);
    CSDLInput input;
    input.Install({});
    SDL_Event back{};
    back.type = SDL_EVENT_KEY_DOWN;
    back.key.key = SDLK_AC_BACK;
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(back)));
    CHECK((input.PollRouter().shell_triggers & kMenu) != 0U);
    input.SetLayer(InputLayer::Overlay);
    (void)input.PollRouter();
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(back)));
    CHECK((input.PollRouter().shell_triggers & kMenu) == 0U);
    CHECK(input.GamepadState().buttons[kEast]);
    (void)input.PollRouter();
    CHECK(!input.GamepadState().buttons[kEast]);
    input.Close();
}

void TestEventDrivenGamepadCacheTracksButtonsAxesAndFocusLoss()
{
    constexpr float kAxisPressedThreshold = 0.9F;
    constexpr float kAxisCenterTolerance = 0.1F;
    CSDLInput input;
    input.Install({});
    const SDL_JoystickID id = AttachVirtualPad();
    CHECK(id != 0);
    platform::PollHostEvents();
    (void)input.PollRouter();

    SDL_Joystick* joy = SDL_OpenJoystick(id);
    CHECK(joy != nullptr);
    constexpr auto kSouth = static_cast<std::size_t>(PadToken::South);
    CHECK(SDL_SetJoystickVirtualButton(joy, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK(SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MAX));
    platform::PollHostEvents();
    (void)input.PollRouter();
    CHECK(input.GamepadState().buttons[kSouth]);
    CHECK(input.GamepadState().left_x > kAxisPressedThreshold);

    // Focus loss must clear cached pad state so held buttons never stick.
    SDL_Event focus_lost{};
    focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(focus_lost)));
    (void)input.PollRouter();
    CHECK(!input.GamepadState().buttons[kSouth]);

    // Focus gain must resync held state on the next sample.
    SDL_Event focus_gained{};
    focus_gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(focus_gained)));
    (void)input.PollRouter();
    CHECK(input.GamepadState().buttons[kSouth]);

    CHECK(SDL_SetJoystickVirtualButton(joy, SDL_GAMEPAD_BUTTON_SOUTH, false));
    CHECK(SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, 0));
    platform::PollHostEvents();
    (void)input.PollRouter();
    CHECK(!input.GamepadState().buttons[kSouth]);
    CHECK(input.GamepadState().left_x < kAxisCenterTolerance &&
          input.GamepadState().left_x > -kAxisCenterTolerance);

    SDL_CloseJoystick(joy);
    CHECK(SDL_DetachVirtualJoystick(id));
    platform::PollHostEvents();
    (void)input.PollRouter();
    input.Close();
}

void TestTouchInputStaysDisabledOffMobile()
{
    if (platform::IsTouchFirstPlatform())
    {
        return;
    }
    platform::TouchInput touch{true};
    CHECK(!touch.Active());
    touch.Finger(platform::FingerPhase::Down, 1U, 1U, {0.5F, 0.5F});
    CHECK(!touch.Active());
    SDL_Event fdown{};
    fdown.type = SDL_EVENT_FINGER_DOWN;
    fdown.tfinger.fingerID = 1U;
    fdown.tfinger.windowID = 1U;
    fdown.tfinger.x = 0.5F;
    fdown.tfinger.y = 0.5F;
    touch.Events().OnEvent(platform::detail::TranslateEvent(&(fdown)));
    CHECK(!touch.Active());
    SDL_Event fmove = fdown;
    fmove.type = SDL_EVENT_FINGER_MOTION;
    touch.Events().OnEvent(platform::detail::TranslateEvent(&(fmove)));
    SDL_Event fup = fdown;
    fup.type = SDL_EVENT_FINGER_UP;
    touch.Events().OnEvent(platform::detail::TranslateEvent(&(fup)));
    CHECK(!touch.Active());

    CSDLInput input;
    input.Install({});
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(fdown)));
    CHECK(input.TouchPad() == nullptr);
    input.Close();
}

void TestTouchVisibilityStateMachine()
{
    using platform::TouchVisibilityState;
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    CHECK(pad.VisibilityState() == TouchVisibilityState::Visible);
    CHECK(pad.Shown());

    // User toggle switches between Visible and HiddenByUser.
    Press(pad, 1U, TouchControl::Toggle);
    pad.FingerUp(1U);
    CHECK(pad.VisibilityState() == TouchVisibilityState::HiddenByUser);
    CHECK(!pad.Shown());
    Press(pad, 2U, TouchControl::Toggle);
    pad.FingerUp(2U);
    CHECK(pad.VisibilityState() == TouchVisibilityState::Visible);

    // Physical keyboard/mouse hides overlay; genuine touch tap restores it.
    pad.SetExternalKeyboardMouseActive(true);
    CHECK(pad.VisibilityState() == TouchVisibilityState::HiddenByExternalInput);
    CHECK(pad.ExternalInputHidden());
    pad.TickFade(0.25F);
    CHECK(pad.EffectiveOpacity() == 0.0F);
    CHECK(!pad.Visible(TouchControl::Cross));
    CHECK(!pad.Visible(TouchControl::Menu));
    CHECK(!pad.Visible(TouchControl::Toggle));
    const core::Vec2 middle = kSurfaces[0].size * 0.5F;
    (void)pad.FingerDown(3U, middle);
    pad.FingerUp(3U);
    CHECK(pad.VisibilityState() == TouchVisibilityState::Visible);
    CHECK(pad.EffectiveOpacity() > 0.0F);

    // Gamepad connection keeps overlay hidden even across touch taps until disconnected.
    pad.SetGamepadConnected(true);
    CHECK(pad.VisibilityState() == TouchVisibilityState::HiddenByExternalInput);
    pad.SetExternalKeyboardMouseActive(true);
    (void)pad.FingerDown(4U, middle);
    pad.FingerUp(4U);
    CHECK(pad.VisibilityState() == TouchVisibilityState::HiddenByExternalInput);
    pad.SetGamepadConnected(false);
    CHECK(pad.VisibilityState() == TouchVisibilityState::Visible);
}

void TestAnalogTouchStatePreservesVector()
{
    TouchPadController pad;
    pad.Configure(Input(kSurfaces[0], true));
    pad.SetStickMode(platform::TouchStickMode::Analog);
    const core::Rect dpad = pad.Layout().Rect(TouchControl::DPad);
    CHECK(pad.FingerDown(1U, {dpad.x1 - 4.0F, dpad.Centre().y}));
    pad.Latch();
    CHECK(pad.State().left_x > 0.5F);
    pad.FingerUp(1U);
}

void TestOverlayLayerSuppressesTouchInput()
{
    platform::TouchInput touch{true};
    CHECK(!touch.Suppressed());
    touch.SetSuppressed(true);
    CHECK(touch.Suppressed());
    SDL_Event fdown{};
    fdown.type = SDL_EVENT_FINGER_DOWN;
    fdown.tfinger.fingerID = 9U;
    fdown.tfinger.windowID = 1U;
    fdown.tfinger.x = 0.5F;
    fdown.tfinger.y = 0.5F;
    touch.Events().OnEvent(platform::detail::TranslateEvent(&(fdown)));
    CHECK(!touch.Pad().UIPointer().has_value());
    touch.SetSuppressed(false);
    CHECK(!touch.Suppressed());

    CSDLInput input;
    input.Install({});
    input.SetLayer(InputLayer::Overlay);
    input.EventListener()->OnEvent(platform::detail::TranslateEvent(&(fdown)));
    CHECK(input.PollRouter().game_pad == 0U);
    CHECK(!input.GamepadState().buttons[static_cast<std::size_t>(PadToken::South)]);
    input.SetLayer(InputLayer::Game);
    input.Close();
}

} // namespace

int RunInputHotplugTest()
{
    TestLayoutKeepsControlsApartInsideSafeArea();
    TestCoveredViewCollapsesAndRecovers();
    TestDPadSlidesThroughDiagonals();
    TestSimultaneousHoldsReleaseTogether();
    TestTapWithinOnePollStillCounts();
    TestToggleKeepsMenuAndToggle();
    TestMissedFingerIsOneUITap();
    TestBackOpensMenuThenStepsBack();
    TestTouchVisibilityStateMachine();
    TestAnalogTouchStatePreservesVector();
    TestOverlayLayerSuppressesTouchInput();
    TestTouchInputStaysDisabledOffMobile();
    TestIdleCursorHides();
    TestHotplugKeepsFramesWithinBudget();
    TestCoalescedAndPacedHotplug();
    TestDisconnectReleasesFastForward();
    TestRumbleFollowsActivePad();
    TestRumbleDoesNotTransferAfterDisconnect();
    TestEventDrivenGamepadCacheTracksButtonsAxesAndFocusLoss();
    TestActiveKindFollowsActivePadAndTriggerRumbleNoops();
    SDL_Quit();
    return s_failures == 0 ? 0 : 1;
}

} // namespace engine::test
