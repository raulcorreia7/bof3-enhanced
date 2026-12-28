#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ui
{
class Backend;
class UITextureBank;
struct ThemeSpriteOverrides;

// Discovery accepts modern or game palettes. An empty profile is a reset
// command for ApplyModTheme, never a valid theme file.
[[nodiscard]] bool ValidateModTheme(std::string_view toml);
[[nodiscard]] bool ApplyModTheme(std::string_view toml);
[[nodiscard]] std::uint64_t ThemeRevision() noexcept;

using ThemeAssetReader = std::function<std::optional<std::string>(std::string_view rel_path)>;
[[nodiscard]] bool RegisterThemeSprites(Backend* backend, UITextureBank& bank,
                                        const ThemeSpriteOverrides& overrides,
                                        const ThemeAssetReader& read_asset);
} // namespace ui
