#pragma once

#include <string_view>

namespace runtime
{
// Discovery only accepts complete modern palettes. An empty profile is a reset
// command for ApplyModTheme, never a valid theme file.
[[nodiscard]] bool ValidateModTheme(std::string_view toml);
[[nodiscard]] bool ApplyModTheme(std::string_view toml);
}
