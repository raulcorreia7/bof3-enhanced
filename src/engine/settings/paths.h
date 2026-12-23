#pragma once

#include <filesystem>
#include <string_view>

namespace runtime
{

std::filesystem::path ExecutableDir();
[[nodiscard]] bool IsPortableMode();
std::filesystem::path SettingsDir(std::string_view config_name);

} // namespace runtime
