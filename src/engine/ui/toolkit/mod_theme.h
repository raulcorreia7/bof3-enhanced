#pragma once

#include <cstdint>
#include <string_view>

namespace ui
{

// Discovery accepts modern or game palettes. An empty profile is a reset
// command for ApplyModTheme, never a valid theme file.
[[nodiscard]] bool ValidateModTheme(std::string_view toml);
[[nodiscard]] bool ApplyModTheme(std::string_view toml);
[[nodiscard]] std::uint64_t ThemeRevision() noexcept;

} // namespace ui
