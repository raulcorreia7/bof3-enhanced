#pragma once

#include "engine/modding/script/prototype_graph.h"
#include "engine/modding/script/rule_pipeline.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{
struct Setting;

struct RowOverride
{
    std::uint16_t index = 0;
    std::vector<std::uint8_t> bytes;
};

struct FuncCallResult
{
    bool handled = false;
    std::int32_t value = 0;
};

using OriginalFunc = std::function<std::int32_t(std::span<const std::int64_t>)>;

struct MenuBindings
{
    std::function<std::span<const Setting>()> rows;
    std::function<int(std::size_t)> get;
    std::function<void(std::size_t, int)> set;
    std::function<bool(std::string_view)> append;
};

struct DataStageState
{
    PrototypeGraph graph;
    bool frozen = false;
};

struct ModVersionChange
{
    std::optional<std::string> old_version;
    std::optional<std::string> new_version;
};

struct ConfigurationChangeEvent
{
    std::map<std::string, ModVersionChange, std::less<>> mod_changes;
    bool mod_startup_settings_changed = false;
};

struct RemoteInterfaceDescriptor
{
    std::string name;
    std::vector<std::string> methods;
};

struct RegisteredCommandDescriptor
{
    std::string name;
    std::string help;
    std::string owner;
};

using RemoteRegisterCallback = std::function<std::expected<void, std::string>(
    std::string_view owner, std::string_view name, std::vector<std::string> methods)>;
using RemoteRemoveCallback = std::function<bool(std::string_view owner, std::string_view name)>;
using RemoteCallCallback = std::function<std::expected<std::string, std::string>(
    std::string_view name, std::string_view fn_name, std::string_view encoded_args)>;
using RemoteListCallback = std::function<std::vector<RemoteInterfaceDescriptor>()>;

using CommandRegisterCallback = std::function<std::expected<void, std::string>(
    std::string_view owner, std::string_view name, std::string_view help)>;
using CommandRemoveCallback = std::function<bool(std::string_view owner, std::string_view name)>;
using CommandCallCallback = std::function<std::expected<std::string, std::string>(
    std::string_view name, std::string_view parameter)>;
using CommandListCallback = std::function<std::vector<RegisteredCommandDescriptor>()>;

using ReloadCallback = std::function<std::expected<void, std::string>(std::string_view id)>;

} // namespace modding
