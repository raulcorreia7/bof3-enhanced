#pragma once

#include "engine/dev/console_registry.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

struct DevCommandCallbacks
{
    std::function<std::string()> status = {};
    std::function<std::string()> telemetry = {};
    std::function<void(bool)> set_paused = {};
    std::function<void()> reset = {};
    std::function<int(int)> set_turbo = {};
    std::function<void(bool)> set_muted = {};
    std::function<void(float)> set_volume = {};
    std::function<bool(std::string_view)> set_preset = {};
    std::function<bool(std::string_view)> set_aspect = {};
    std::function<int(int)> quick_save = {};
    std::function<int(int)> quick_load = {};
    std::function<bool(int)> stage_area = {};
    std::function<bool(int)> stage_encounter = {};
    std::function<bool(int)> stage_room = {};
    std::function<bool(std::string_view)> take_shot = {};
};

struct DevScriptStep
{
    std::uint64_t wait_vblanks = 0U;
    std::string command;
};

[[nodiscard]] ConsoleRegistry BuildDevCommandRegistry(DevCommandCallbacks cb);

[[nodiscard]] bool ParseDevScriptText(std::string_view text, std::vector<DevScriptStep>& out,
                                      std::string& error);

[[nodiscard]] bool LoadDevScript(const std::filesystem::path& path, std::vector<DevScriptStep>& out,
                                 std::string& error);

} // namespace runtime
