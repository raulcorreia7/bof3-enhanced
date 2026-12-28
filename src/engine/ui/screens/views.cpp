#include "engine/ui/screens/views.h"

#include "engine/input/keybindings.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kStickCaptureThreshold = 0.65F;
constexpr float kTriggerCaptureThreshold = 0.5F;

void AppendAxisToken(float value, PadToken neg, PadToken pos, std::vector<PadToken>& out)
{
    if (value <= -kStickCaptureThreshold)
    {
        out.push_back(neg);
    }
    else if (value >= kStickCaptureThreshold)
    {
        out.push_back(pos);
    }
}

std::vector<PadToken> ActivePadTokens(const PadDeviceState& pad)
{
    std::vector<PadToken> active;
    for (std::size_t i = 1U; i < kPadTokenCount; ++i)
    {
        if (pad.buttons[i])
        {
            active.push_back(static_cast<PadToken>(i));
        }
    }
    if (pad.left_trigger >= kTriggerCaptureThreshold)
    {
        active.push_back(PadToken::LeftTrigger);
    }
    if (pad.right_trigger >= kTriggerCaptureThreshold)
    {
        active.push_back(PadToken::RightTrigger);
    }
    AppendAxisToken(pad.left_x, PadToken::LeftStickLeft, PadToken::LeftStickRight, active);
    AppendAxisToken(pad.left_y, PadToken::LeftStickUp, PadToken::LeftStickDown, active);
    AppendAxisToken(pad.right_x, PadToken::RightStickLeft, PadToken::RightStickRight, active);
    AppendAxisToken(pad.right_y, PadToken::RightStickUp, PadToken::RightStickDown, active);
    return active;
}

std::string FormatPadTokenChord(std::span<const PadToken> tokens)
{
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        if (i > 0U)
        {
            out += '+';
        }
        out += PadTokenName(tokens[i]);
    }
    return out;
}

}

void RebindState::Begin(InputAction target, bool pad_mode)
{
    active = true;
    for_pad = pad_mode;
    action = target;
    waiting_release = pad_mode;
    peak_pad_chord.clear();
}

void RebindState::Cancel()
{
    active = false;
    action = InputAction::Count;
    waiting_release = false;
    peak_pad_chord.clear();
}

bool RebindState::HandleKeyDown(const RebindKey& key, Keybindings& bindings)
{
    if (!active)
    {
        return false;
    }
    if (key.kind == RebindKind::Cancel)
    {
        Cancel();
        return false;
    }
    const auto idx = static_cast<std::size_t>(action);
    if (key.kind == RebindKind::Clear)
    {
        if (for_pad)
        {
            bindings.pad[idx].clear();
        }
        else
        {
            bindings.keys[idx].clear();
        }
        Cancel();
        return true;
    }
    if (for_pad || key.kind != RebindKind::Bind)
    {
        return false;
    }
    bindings.keys[idx] = {key.chord};
    Cancel();
    return true;
}

bool RebindState::PollGamepadCapture(const PadDeviceState& pad, Keybindings& bindings)
{
    if (!active || !for_pad)
    {
        return false;
    }
    const std::vector<PadToken> cur = ActivePadTokens(pad);
    if (waiting_release)
    {
        if (cur.empty())
        {
            waiting_release = false;
        }
        return false;
    }
    if (cur.size() > peak_pad_chord.size())
    {
        peak_pad_chord = cur;
        return false;
    }
    if (!peak_pad_chord.empty() && cur.size() < peak_pad_chord.size())
    {
        const std::string spec = FormatPadTokenChord(peak_pad_chord);
        if (!spec.empty())
        {
            bindings.pad[static_cast<std::size_t>(action)] = {spec};
        }
        Cancel();
        return !spec.empty();
    }
    return false;
}

} // namespace ui
