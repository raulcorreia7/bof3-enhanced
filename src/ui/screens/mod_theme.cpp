#include "ui/screens/mod_theme.h"

#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
std::mutex s_theme_mutex;
std::shared_ptr<const theme::UiTheme> s_mod_theme;

struct PaletteField
{
    std::string_view key;
    ui::Color4 theme::UiTheme::* color;
};

constexpr std::array kFields{
    PaletteField{"backdrop", &theme::UiTheme::backdrop},
    PaletteField{"rail", &theme::UiTheme::rail},
    PaletteField{"card", &theme::UiTheme::card},
    PaletteField{"card_active", &theme::UiTheme::card_active},
    PaletteField{"border", &theme::UiTheme::border},
    PaletteField{"accent", &theme::UiTheme::accent},
    PaletteField{"text_primary", &theme::UiTheme::text_primary},
    PaletteField{"text_secondary", &theme::UiTheme::text_secondary},
    PaletteField{"text_muted", &theme::UiTheme::text_muted},
    PaletteField{"danger", &theme::UiTheme::danger},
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

bool ParsePalette(std::string_view text, theme::UiTheme& out)
{
    const auto parsed = toml::parse(text);
    if (!parsed || parsed.table().size() != 1U)
    {
        return false;
    }
    const auto* palette = parsed["ui"].as_table();
    if (palette == nullptr ||
        palette->size() !=
            kFields.size() + 1U + static_cast<unsigned>(palette->contains("emblem")) ||
        (*palette)["style"].value<std::string_view>() != "modern")
    {
        return false;
    }
    if (palette->contains("emblem"))
    {
        const auto pattern = (*palette)["emblem"].value_or(std::string_view{});
        if (pattern.size() != out.emblem.size() ||
            pattern.find_first_not_of("0123") != std::string_view::npos)
        {
            return false;
        }
        std::ranges::copy(pattern, out.emblem.begin());
    }
    constexpr int kMaxRgb24 = 0xFFFFFF;
    for (const auto& field : kFields)
    {
        const auto* value = (*palette)[field.key].as_integer();
        if (value == nullptr || value->get() < 0 || value->get() > kMaxRgb24)
        {
            return false;
        }
        auto& color = out.*field.color;
        color = FromRgb(static_cast<std::uint32_t>(value->get()), color.a);
    }
    out.accent_tint = {out.accent.r, out.accent.g, out.accent.b, out.accent_tint.a};
    return true;
}
}

bool ValidateModTheme(std::string_view toml)
{
    theme::UiTheme candidate;
    return ParsePalette(toml, candidate);
}

bool ApplyModTheme(std::string_view toml)
{
    std::shared_ptr<const theme::UiTheme> next;
    if (!toml.empty())
    {
        auto candidate = std::make_shared<theme::UiTheme>();
        if (!ParsePalette(toml, *candidate))
        {
            return false;
        }
        next = std::move(candidate);
    }
    const std::scoped_lock lock(s_theme_mutex);
    s_mod_theme.swap(next);
    return true;
}

std::shared_ptr<const theme::UiTheme> theme::ActiveModTheme()
{
    const std::scoped_lock lock(s_theme_mutex);
    return s_mod_theme;
}
}
