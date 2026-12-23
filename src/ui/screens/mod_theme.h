#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ui
{
class Backend;
class UITextureBank;
struct ThemeSpriteOverrides;
} // namespace ui

namespace runtime
{
// Discovery only accepts complete modern palettes. An empty profile is a reset
// command for ApplyModTheme, never a valid theme file.
[[nodiscard]] bool ValidateModTheme(std::string_view toml);
[[nodiscard]] bool ApplyModTheme(std::string_view toml);

using ThemeAssetReader = std::function<std::optional<std::string>(std::string_view rel_path)>;
[[nodiscard]] bool RegisterThemeSprites(ui::Backend* backend, ui::UITextureBank& bank,
                                        const ui::ThemeSpriteOverrides& overrides,
                                        const ThemeAssetReader& read_asset);
} // namespace runtime
