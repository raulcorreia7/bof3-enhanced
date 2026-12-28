#include "engine/core/text/strings.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/prompts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

constexpr auto kBindingLabels = std::to_array<std::pair<InputAction, std::string_view>>({
    {InputAction::Up, "D-Pad Up"},
    {InputAction::Down, "D-Pad Down"},
    {InputAction::Left, "D-Pad Left"},
    {InputAction::Right, "D-Pad Right"},
    {InputAction::Cross, "Cross (Confirm)"},
    {InputAction::Circle, "Circle (Cancel)"},
    {InputAction::Square, "Square"},
    {InputAction::Triangle, "Triangle (Menu)"},
    {InputAction::L1, "L1 (Camera Left)"},
    {InputAction::R1, "R1 (Camera Right)"},
    {InputAction::L2, "L2"},
    {InputAction::R2, "R2"},
    {InputAction::L3, "L3"},
    {InputAction::R3, "R3"},
    {InputAction::Start, "Start"},
    {InputAction::Select, "Select"},
    {InputAction::Menu, "Pause Menu"},
    {InputAction::Help, "Controls Shortcut"},
    {InputAction::Radial, "Radial Quick Menu"},
    {InputAction::FastForward, "Fast-Forward"},
    {InputAction::FastForwardHold, "Fast-Forward (Hold)"},
    {InputAction::FastForwardCycle, "Cycle Fast-Forward Speed"},
    {InputAction::QuickSave, "Quick Save"},
    {InputAction::QuickLoad, "Quick Load"},
    {InputAction::PrevSlot, "Previous Save Slot"},
    {InputAction::NextSlot, "Next Save Slot"},
    {InputAction::Rewind, "Rewind Timeline"},
    {InputAction::Fullscreen, "Toggle Fullscreen"},
    {InputAction::Screenshot, "Screenshot"},
    {InputAction::Pause, "Quick Pause"},
    {InputAction::SoftReset, "Soft Reset"},
    {InputAction::MetricsHUD, "Cycle Performance HUD"},
    {InputAction::PocketGuide, "Pocket Guide"},
});

std::string BindingDisplayName(const ActionSpec& spec)
{
    const std::span labels(kBindingLabels);
    const auto it =
        std::ranges::find(labels, spec.action, &std::pair<InputAction, std::string_view>::first);
    if (it != labels.end())
    {
        return std::string(it->second);
    }
    std::string label(spec.name);
    std::ranges::replace(label, '_', ' ');
    if (!label.empty())
    {
        label[0] = core::string::ToUpperAsciiChar(label[0]);
    }
    return label;
}

ui::Device ControllerDevice(const OverlayState& ov)
{
    constexpr std::array<ui::Device, 3> kForced = {ui::Device::PlayStation, ui::Device::Xbox,
                                                   ui::Device::Switch};
    const int style = ov.cfg.host.settings != nullptr ? ov.cfg.host.settings->glyph_style : 0;
    return style >= 1 && std::cmp_less_equal(style, kForced.size())
               ? kForced[static_cast<std::size_t>(style - 1)]
               : ov.pad_device;
}

std::string FormatPadBinding(const OverlayState& ov, std::string_view spec)
{
    const ui::Device device = ControllerDevice(ov);
    std::string out;
    for (const std::string_view part : core::string::SplitTrimmed(spec, '+', false))
    {
        if (!out.empty())
        {
            out += '+';
        }
        out += ui::PadChip(device, ParsePadToken(part)).text;
    }
    return out;
}

std::string FormatBindings(const OverlayState& ov, InputAction action, bool pad)
{
    if (ov.rebind.active && ov.rebind.action == action)
    {
        return pad ? "Press a button..." : "Press a key...";
    }
    const auto i = static_cast<std::size_t>(action);
    const std::vector<std::string>& list = pad ? ov.bindings.pad[i] : ov.bindings.keys[i];
    std::string out;
    for (const std::string& s : list)
    {
        if (!out.empty())
        {
            out += ", ";
        }
        out += pad ? FormatPadBinding(ov, s) : s;
    }
    return out.empty() ? std::string("Unbound") : out;
}

ui::Row MakeBindingRow(OverlayState& ov, bool pad, const ActionSpec& spec, bool ps1_buttons)
{
    const std::string label = BindingDisplayName(spec);
    const auto index = static_cast<std::size_t>(spec.action);
    const bool bound = !(pad ? ov.bindings.pad[index] : ov.bindings.keys[index]).empty();
    std::string help = bound ? "Confirm to bind, or use Unbind to clear." : "Confirm to bind.";
    if (!ps1_buttons && !spec.source.empty())
    {
        help = std::format("{} · {}", spec.source, help);
    }
    ui::Row row = ui::Action(
        label, [&ov, spec, pad] { ov.rebind.Begin(spec.action, pad); },
        [&ov, action = spec.action, pad] { return FormatBindings(ov, action, pad); }, {}, help);
    row.id = std::format("binding:{}:{}", pad ? "pad" : "key", spec.name);
    if (!bound)
    {
        return row;
    }
    row.secondary_label = "Unbind";
    row.secondary_run = [&ov, action = spec.action, pad, label]
    {
        const auto idx = static_cast<std::size_t>(action);
        auto& list = pad ? ov.bindings.pad[idx] : ov.bindings.keys[idx];
        if (list.empty())
        {
            return;
        }
        list.clear();
        SaveCurrentKeybindings(ov);
        PushToast(ov, std::format("Unbound {}", label), ActiveTheme(ov).accent);
    };
    return row;
}

void AppendBindingGroup(OverlayState& ov, bool pad, bool ps1_buttons, ui::PageBuilder& builder)
{
    for (const ActionSpec& spec : ActionRegistry())
    {
        if (spec.is_pad_button == ps1_buttons && (ps1_buttons || BindingAvailable(ov, spec.action)))
        {
            builder.Add(MakeBindingRow(ov, pad, spec, ps1_buttons));
        }
    }
}

} // namespace

void BuildBindingsPage(ui::PageBuilder& builder, ui::MenuContext& context, bool pad)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    builder.Header("PS1 Controller", "group:ps1_controller");
    AppendBindingGroup(ov, pad, true, builder);
    builder.Header("Overlay & Shortcuts", "group:overlay_shortcuts");
    AppendBindingGroup(ov, pad, false, builder);
}

} // namespace ui::detail
