#pragma once

#include "engine/core/math/geometry.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{

inline constexpr std::size_t kMaxLocalizationCatalogBytes = 16UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxLocalizationFontBytes = 8UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxLocalizationOutlineFontBytes = 16UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxLocalizationTotalTableBytes = 64UZ * 1024UZ * 1024UZ;

struct OutlineFontSet
{
    std::vector<std::uint8_t> regular;
    std::vector<std::uint8_t> bold;

    [[nodiscard]] bool Empty() const noexcept { return regular.empty() && bold.empty(); }
};

using LocalizationCatalog = std::vector<std::pair<std::string, std::string>>;

class IModLocalization
{
public:
    IModLocalization() = default;
    virtual ~IModLocalization() = default;

    IModLocalization(const IModLocalization&) = delete;
    IModLocalization& operator=(const IModLocalization&) = delete;
    IModLocalization(IModLocalization&&) = delete;
    IModLocalization& operator=(IModLocalization&&) = delete;

    virtual void SetScriptCatalog(LocalizationCatalog catalog) = 0;
    [[nodiscard]] virtual bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                               std::span<const std::string> extra_tables = {},
                                               OutlineFontSet outline_fonts = {}) = 0;
    virtual void SetModOutlineFonts(OutlineFontSet outline_fonts) = 0;
    [[nodiscard]] virtual bool ApplyLanguage(std::string_view data, std::string_view font,
                                             const std::filesystem::path& directory = {},
                                             std::span<const std::string> extra_tables = {},
                                             OutlineFontSet outline_fonts = {}) = 0;
    [[nodiscard]] virtual std::string_view Text(std::string_view id,
                                                std::string_view fallback) const = 0;
};

struct ModCanvasFrame
{
    core::math::Vec2 size{};
    core::math::Rect safe{};
    float dpi = 1.0F;
};

constexpr std::uint32_t PackModRgba32(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                      std::uint8_t a) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << kShiftG) |
           (static_cast<std::uint32_t>(b) << kShiftB) | (static_cast<std::uint32_t>(a) << kShiftA);
}

inline constexpr std::uint32_t kModColorWhite = PackModRgba32(255U, 255U, 255U, 255U);

class IModCanvas
{
public:
    IModCanvas() = default;
    virtual ~IModCanvas() = default;

    IModCanvas(const IModCanvas&) = delete;
    IModCanvas& operator=(const IModCanvas&) = delete;
    IModCanvas(IModCanvas&&) = delete;
    IModCanvas& operator=(IModCanvas&&) = delete;

    [[nodiscard]] virtual ModCanvasFrame CanvasFrame() const = 0;
    virtual void Text(core::math::Vec2 pos, float size, std::uint32_t col, std::string_view text,
                      bool bold = false, bool outline = false) const = 0;
    virtual void Fill(const core::math::Rect& r, std::uint32_t col,
                      float rounding = 0.0F) const = 0;
    virtual void FillMultiColor(const core::math::Rect& r, std::uint32_t tl, std::uint32_t tr,
                                std::uint32_t br, std::uint32_t bl) const = 0;
    virtual void Border(const core::math::Rect& r, std::uint32_t col, float thickness,
                        float rounding = 0.0F) const = 0;
    virtual void Line(core::math::Vec2 a, core::math::Vec2 b, std::uint32_t col,
                      float thickness = 1.0F) const = 0;
    virtual void TriangleFilled(core::math::Vec2 a, core::math::Vec2 b, core::math::Vec2 c,
                                std::uint32_t col) const = 0;
    virtual void CircleFilled(core::math::Vec2 center, float radius, std::uint32_t col) const = 0;
    virtual void PushClipRect(const core::math::Rect& r, bool intersect = true) const = 0;
    virtual void PopClipRect() const = 0;
};

struct ModUiOps
{
    bool (*validate_outline)(std::span<const std::uint8_t>) = nullptr;
    bool (*validate_mod_theme)(std::string_view toml) = nullptr;
    bool (*apply_mod_theme)(std::string_view toml) = nullptr;
    bool (*validate_mod_catalog)(std::string_view data, std::string_view font,
                                 std::span<const std::string> extra_tables) = nullptr;
    bool (*valid_localization_entry)(std::string_view id, std::string_view value) = nullptr;
};

[[nodiscard]] ModUiOps& ActiveModUiOps() noexcept;

[[nodiscard]] inline bool ValidateModThemeUi(std::string_view toml)
{
    const auto fn = ActiveModUiOps().validate_mod_theme;
    return fn != nullptr && fn(toml);
}

[[nodiscard]] inline bool ApplyModThemeUi(std::string_view toml)
{
    const auto fn = ActiveModUiOps().apply_mod_theme;
    return fn != nullptr ? fn(toml) : toml.empty();
}

[[nodiscard]] inline bool ValidateModCatalogUi(std::string_view data, std::string_view font = {},
                                               std::span<const std::string> extra_tables = {})
{
    const auto fn = ActiveModUiOps().validate_mod_catalog;
    return fn != nullptr && fn(data, font, extra_tables);
}

[[nodiscard]] inline bool ValidLocalizationEntryUi(std::string_view id, std::string_view value)
{
    const auto fn = ActiveModUiOps().valid_localization_entry;
    return fn != nullptr && fn(id, value);
}

} // namespace runtime
