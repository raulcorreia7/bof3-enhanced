#pragma once

#include "engine/ui/provider/overlay_provider.h"
#include "sdk/runtime/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

inline constexpr std::string_view kGameUiUriPrefix = "game://ui/";
inline constexpr std::string_view kNativeThemesRcssPath = "ui/native_themes.rcss";

enum class GameUiTextureToken : std::uint8_t
{
    WindowFrame = 0U,
    CornerOrnament = 1U,
    Cursor = 2U,
    HpBar = 3U,
    ApBar = 4U,
    IconItem = 5U,
    IconMagic = 6U,
    Divider = 7U,
    PanelTile = 8U,
    ScrollbarThumb = 9U,
    Count = 10U,
};

enum class GameUiTextureSource : std::uint8_t
{
    None = 0U,
    PackOverride = 1U,
    DiscExtracted = 2U,
    ProceduralFallback = 3U,
};

enum class GameUiModernizeScale : std::uint8_t
{
    Scale1x = 1U,
    Scale2x = 2U,
    Scale4x = 4U,
};

struct GameUiTextureData
{
    std::int32_t width = 0;
    std::int32_t height = 0;
    GameUiTextureSource source = GameUiTextureSource::None;
    std::vector<std::uint8_t> rgba; // Premultiplied RGBA8 ready for RmlUi.

    [[nodiscard]] bool Valid() const noexcept
    {
        if (width <= 0 || height <= 0)
        {
            return false;
        }
        const std::size_t expected =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
        return rgba.size() == expected;
    }
};

struct GameUiTextureBridgeConfig
{
    std::string active_pack = "default";
    GameUiModernizeScale upscale = GameUiModernizeScale::Scale2x;
    bool allow_pack_overrides = true;
    bool allow_disc_extraction = true;
};

[[nodiscard]] std::optional<GameUiTextureToken> ParseGameUiTextureUri(
    std::string_view uri) noexcept;
[[nodiscard]] std::string_view GameUiTextureTokenName(GameUiTextureToken token) noexcept;
[[nodiscard]] std::string_view BuiltinNativeThemesRcss() noexcept;

class GameUiTextureBridge
{
public:
    GameUiTextureBridge();
    ~GameUiTextureBridge();

    GameUiTextureBridge(const GameUiTextureBridge&) = delete;
    GameUiTextureBridge& operator=(const GameUiTextureBridge&) = delete;

    void SetConfig(GameUiTextureBridgeConfig config);
    [[nodiscard]] const GameUiTextureBridgeConfig& Config() const noexcept;

    void SetFileLoader(OverlayFileLoader loader) noexcept;
    void SetBakedSkin(const runtime::BakedUISkin* baked_skin);
    void ClearCache() noexcept;

    [[nodiscard]] std::uint64_t Revision() const noexcept;
    [[nodiscard]] std::optional<GameUiTextureData> ResolveUri(std::string_view uri);
    [[nodiscard]] GameUiTextureData ResolveToken(GameUiTextureToken token);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ui
