#include "ui/toolkit/mod_theme.h"

#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace ui
{
namespace
{
std::mutex s_theme_mutex;
std::shared_ptr<const ui::UITheme> s_mod_theme;
std::atomic<bool> s_has_mod_theme{false};
std::atomic<std::uint64_t> s_theme_revision{1U};

struct PaletteField
{
    std::string_view key;
    ui::Color4 ui::UITheme::* color;
};

constexpr std::array kFields{
    PaletteField{"backdrop", &ui::UITheme::backdrop},
    PaletteField{"rail", &ui::UITheme::rail},
    PaletteField{"card", &ui::UITheme::card},
    PaletteField{"card_active", &ui::UITheme::card_active},
    PaletteField{"border", &ui::UITheme::border},
    PaletteField{"accent", &ui::UITheme::accent},
    PaletteField{"text_primary", &ui::UITheme::text_primary},
    PaletteField{"text_secondary", &ui::UITheme::text_secondary},
    PaletteField{"text_muted", &ui::UITheme::text_muted},
    PaletteField{"danger", &ui::UITheme::danger},
};

constexpr std::array kOptionalColorFields{
    PaletteField{"surface_elevated", &ui::UITheme::surface_elevated},
    PaletteField{"shadow", &ui::UITheme::shadow},
    PaletteField{"surface_top", &ui::UITheme::surface_top},
    PaletteField{"surface_bottom", &ui::UITheme::surface_bottom},
    PaletteField{"info", &ui::UITheme::info},
    PaletteField{"success", &ui::UITheme::success},
    PaletteField{"warning", &ui::UITheme::warning},
    PaletteField{"error", &ui::UITheme::error},
    PaletteField{"code_bg", &ui::UITheme::code_bg},
    PaletteField{"code_text", &ui::UITheme::code_text},
    PaletteField{"quote_rail", &ui::UITheme::quote_rail},
    PaletteField{"table_stripe", &ui::UITheme::table_stripe},
};

struct FloatField
{
    std::string_view key;
    float ui::UITheme::* value;
    float min_val;
    float max_val;
};

constexpr std::array kFloatFields{
    FloatField{"radius_sm", &ui::UITheme::radius_sm, 0.0F, 64.0F},
    FloatField{"radius_md", &ui::UITheme::radius_md, 0.0F, 64.0F},
    FloatField{"radius_lg", &ui::UITheme::radius_lg, 0.0F, 64.0F},
    FloatField{"space_xs", &ui::UITheme::space_xs, 0.0F, 128.0F},
    FloatField{"space_sm", &ui::UITheme::space_sm, 0.0F, 128.0F},
    FloatField{"space_md", &ui::UITheme::space_md, 0.0F, 128.0F},
    FloatField{"space_lg", &ui::UITheme::space_lg, 0.0F, 128.0F},
};

ui::Color4 FromRgb(std::uint32_t rgb, float alpha)
{
    constexpr auto kByte = 0xFFU;
    constexpr auto kRedShift = 16U;
    constexpr auto kGreenShift = 8U;
    constexpr float kScale = 255.0F;
    return {static_cast<float>(rgb >> kRedShift) / kScale,
            static_cast<float>((rgb >> kGreenShift) & kByte) / kScale,
            static_cast<float>(rgb & kByte) / kScale, alpha};
}

bool ParseRgbField(const toml::table& table, std::string_view key, ui::Color4& out)
{
    constexpr int kMaxRgb24 = 0xFFFFFF;
    const auto* value = table[key].as_integer();
    if (value == nullptr || value->get() < 0 || value->get() > kMaxRgb24)
    {
        return false;
    }
    out = FromRgb(static_cast<std::uint32_t>(value->get()), out.a);
    return true;
}

bool ParseEmblem(const toml::table& palette, ui::UITheme& out)
{
    if (!palette.contains("emblem"))
    {
        return true;
    }
    const auto pattern = palette["emblem"].value_or(std::string_view{});
    if (pattern.size() != out.emblem.size() ||
        pattern.find_first_not_of("0123") != std::string_view::npos)
    {
        return false;
    }
    std::ranges::copy(pattern, out.emblem.begin());
    return true;
}

bool ParseOptionalFloat(const toml::table& table, const FloatField& field, ui::UITheme& out)
{
    if (!table.contains(field.key))
    {
        return true;
    }
    const auto val = table[field.key].value<double>();
    if (!val || !std::isfinite(*val))
    {
        return false;
    }
    const auto f = static_cast<float>(*val);
    if (f < field.min_val || f > field.max_val)
    {
        return false;
    }
    out.*field.value = f;
    return true;
}

bool ParseOptionalColorGroup(const toml::table& root, std::string_view table_name, ui::UITheme& out)
{
    if (!root.contains(table_name))
    {
        return true;
    }
    const auto* tbl = root[table_name].as_table();
    if (tbl == nullptr)
    {
        return false;
    }
    const std::span color_fields(kOptionalColorFields);
    for (const auto& [k, node] : *tbl)
    {
        const auto match = std::ranges::find(color_fields, k.str(), &PaletteField::key);
        if (match == color_fields.end())
        {
            return false;
        }
        (void)node;
        if (!ParseRgbField(*tbl, match->key, out.*match->color))
        {
            return false;
        }
    }
    return true;
}

bool ParseOptionalTokens(const toml::table& root, ui::UITheme& out)
{
    if (!root.contains("tokens"))
    {
        return true;
    }
    const auto* tbl = root["tokens"].as_table();
    if (tbl == nullptr)
    {
        return false;
    }
    const std::span float_fields(kFloatFields);
    const std::span color_fields(kOptionalColorFields);
    for (const auto& [k, node] : *tbl)
    {
        (void)node;
        const auto f_it = std::ranges::find(float_fields, k.str(), &FloatField::key);
        if (f_it != float_fields.end())
        {
            if (!ParseOptionalFloat(*tbl, *f_it, out))
            {
                return false;
            }
            continue;
        }
        const auto c_it = std::ranges::find(color_fields, k.str(), &PaletteField::key);
        if (c_it == color_fields.end() || !ParseRgbField(*tbl, c_it->key, out.*c_it->color))
        {
            return false;
        }
    }
    return true;
}

bool ParseTextureEntry(const toml::table& tbl, std::string_view key, std::string& out_name,
                       float* out_border)
{
    if (!tbl.contains(key))
    {
        return true;
    }
    if (const auto s = tbl[key].value<std::string>())
    {
        if (s->empty())
        {
            return false;
        }
        out_name = *s;
        return true;
    }
    const auto* entry = tbl[key].as_table();
    if (entry == nullptr)
    {
        return false;
    }
    const auto sprite = (*entry)["sprite"].value<std::string>();
    if (!sprite || sprite->empty())
    {
        return false;
    }
    out_name = *sprite;
    constexpr double kMaxNineSliceBorderPx = 256.0;
    if (out_border != nullptr && entry->contains("border"))
    {
        const auto border = (*entry)["border"].value<double>();
        if (!border || !std::isfinite(*border) || *border < 0.0 || *border > kMaxNineSliceBorderPx)
        {
            return false;
        }
        *out_border = static_cast<float>(*border);
    }
    return true;
}

struct TextureFieldSpec
{
    std::string_view key;
    std::string ui::ThemeSpriteOverrides::* sprite;
    float ui::ThemeSpriteOverrides::* border;
};

constexpr std::array kTextureFields{
    TextureFieldSpec{"panel", &ui::ThemeSpriteOverrides::panel,
                     &ui::ThemeSpriteOverrides::panel_border},
    TextureFieldSpec{"card", &ui::ThemeSpriteOverrides::card,
                     &ui::ThemeSpriteOverrides::card_border},
    TextureFieldSpec{"button", &ui::ThemeSpriteOverrides::button,
                     &ui::ThemeSpriteOverrides::button_border},
    TextureFieldSpec{"badge", &ui::ThemeSpriteOverrides::badge,
                     &ui::ThemeSpriteOverrides::badge_border},
    TextureFieldSpec{"banner", &ui::ThemeSpriteOverrides::banner, nullptr},
};

bool ParseOptionalTextures(const toml::table& root, ui::UITheme& out)
{
    if (!root.contains("textures"))
    {
        return true;
    }
    const auto* tbl = root["textures"].as_table();
    if (tbl == nullptr)
    {
        return false;
    }
    auto overrides = std::make_shared<ui::ThemeSpriteOverrides>();
    const std::span texture_fields(kTextureFields);
    for (const auto& [k, node] : *tbl)
    {
        (void)node;
        const auto spec = std::ranges::find(texture_fields, k.str(), &TextureFieldSpec::key);
        if (spec == texture_fields.end())
        {
            return false;
        }
        float* border = spec->border != nullptr ? &(overrides.get()->*(spec->border)) : nullptr;
        if (!ParseTextureEntry(*tbl, spec->key, overrides.get()->*(spec->sprite), border))
        {
            return false;
        }
    }
    out.sprite_overrides = std::move(overrides);
    return true;
}

bool ParseModernPaletteFields(const toml::table& palette, ui::UITheme& out)
{
    const auto style = palette["style"].value<std::string_view>();
    if ((style != "modern" && style != "game") || !ParseEmblem(palette, out))
    {
        return false;
    }
    if (style == "game")
    {
        out.game_style = true;
    }
    if (palette.contains("font"))
    {
        const auto font = palette["font"].value<std::string_view>();
        if (font == "game")
        {
            out.ui_font = ui::UIFontMode::Game;
        }
        else if (font == "pixel")
        {
            out.ui_font = ui::UIFontMode::Pixel;
        }
        else if (font == "modern")
        {
            out.ui_font = ui::UIFontMode::Modern;
        }
        else if (font == "game_hq")
        {
            out.ui_font = ui::UIFontMode::GameHQ;
        }
        else
        {
            return false;
        }
    }
    for (const auto& field : kFields)
    {
        if (!ParseRgbField(palette, field.key, out.*field.color))
        {
            return false;
        }
    }
    out.accent_tint = {out.accent.r, out.accent.g, out.accent.b, out.accent_tint.a};
    return true;
}

bool ParseLegacyPalette(const toml::table& root, ui::UITheme& out)
{
    if (root.size() != 1U)
    {
        return false;
    }
    const auto* palette = root["ui"].as_table();
    if (palette == nullptr ||
        palette->size() != kFields.size() + 1U + static_cast<unsigned>(palette->contains("emblem")))
    {
        return false;
    }
    return ParseModernPaletteFields(*palette, out);
}

bool HasAllowedSchema1Keys(const toml::table& root) noexcept
{
    constexpr std::array<std::string_view, 5> kAllowed = {
        "schema", "ui", "tokens", "tones", "textures",
    };
    return std::ranges::all_of(
        root, [&](const auto& kv)
        { return std::ranges::find(kAllowed, kv.first.str()) != kAllowed.end(); });
}

bool ParseSchema1Theme(const toml::table& root, ui::UITheme& out)
{
    const auto schema = root["schema"].value<std::int64_t>();
    if (!schema || *schema != 1 || !HasAllowedSchema1Keys(root))
    {
        return false;
    }
    const auto* palette = root["ui"].as_table();
    if (palette == nullptr || !ParseModernPaletteFields(*palette, out))
    {
        return false;
    }
    out.surface_top = out.card;
    out.surface_bottom = out.rail;
    out.quote_rail = {out.accent.r, out.accent.g, out.accent.b, out.quote_rail.a};
    return ParseOptionalTokens(root, out) && ParseOptionalColorGroup(root, "tones", out) &&
           ParseOptionalTextures(root, out);
}

bool ParsePalette(std::string_view text, ui::UITheme& out)
{
    const auto parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    const toml::table& root = parsed.table();
    if (root.contains("schema"))
    {
        return ParseSchema1Theme(root, out);
    }
    return ParseLegacyPalette(root, out);
}
}

bool ValidateModTheme(std::string_view toml)
{
    ui::UITheme candidate;
    return ParsePalette(toml, candidate);
}

bool ApplyModTheme(std::string_view toml)
{
    std::shared_ptr<const ui::UITheme> next;
    if (!toml.empty())
    {
        auto candidate = std::make_shared<ui::UITheme>();
        if (!ParsePalette(toml, *candidate))
        {
            return false;
        }
        next = std::move(candidate);
    }
    const std::scoped_lock lock(s_theme_mutex);
    s_mod_theme.swap(next);
    s_has_mod_theme.store(s_mod_theme != nullptr, std::memory_order_release);
    s_theme_revision.fetch_add(1U, std::memory_order_release);
    return true;
}

std::uint64_t ThemeRevision() noexcept
{
    return s_theme_revision.load(std::memory_order_acquire);
}

namespace
{
bool RegisterOneThemeSprite(ui::Backend* backend, ui::UITextureBank& bank,
                            const TextureFieldSpec& spec, const ui::ThemeSpriteOverrides& overrides,
                            const ThemeAssetReader& read_asset)
{
    const std::string& path = overrides.*(spec.sprite);
    if (path.empty())
    {
        return true;
    }
    const auto bytes = read_asset(path);
    if (!bytes || bytes->empty())
    {
        return false;
    }
    const float border_px = spec.border != nullptr ? overrides.*(spec.border) : 0.0F;
    const std::optional<ui::BorderInsets> slice =
        border_px > 0.0F ? std::optional<ui::BorderInsets>(ui::BorderInsets::All(border_px))
                         : std::nullopt;
    const std::span<const std::uint8_t> encoded(
        reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size());
    return bank.RegisterEncoded(backend, path, encoded, ui::SpriteFilter::Nearest, slice);
}
} // namespace

bool RegisterThemeSprites(ui::Backend* backend, ui::UITextureBank& bank,
                          const ui::ThemeSpriteOverrides& overrides,
                          const ThemeAssetReader& read_asset)
{
    if (!read_asset)
    {
        return false;
    }
    bool all_ok = true;
    for (const auto& spec : kTextureFields)
    {
        if (!RegisterOneThemeSprite(backend, bank, spec, overrides, read_asset))
        {
            all_ok = false;
        }
    }
    return all_ok;
}

std::shared_ptr<const UITheme> ActiveModTheme()
{
    if (!s_has_mod_theme.load(std::memory_order_acquire))
    {
        return {};
    }
    const std::scoped_lock lock(s_theme_mutex);
    return s_mod_theme;
}
} // namespace ui
