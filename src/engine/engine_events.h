#pragma once

#include <cstdint>
#include <string_view>

namespace runtime
{

struct Settings;

struct SettingsChangedEvent
{
    const Settings* settings = nullptr;
};

struct ModuleReloadedEvent
{
    std::string_view module_name;
    std::uint64_t generation = 0U;
};

struct ToastRequestedEvent
{
    std::string_view message;
    std::string_view style = "info";
};

struct AudioCueRequestedEvent
{
    std::string_view cue;
};

struct DragonTierChangedEvent
{
    int previous_tier = 0;
    int active_tier = 0;
};

struct FramePresentedEvent
{
    std::uint64_t frame_index = 0U;
    float frame_ms = 0.0F;
    bool fast_forward = false;
};

} // namespace runtime
