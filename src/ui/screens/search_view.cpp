#include "base/strings.h"
#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine/utf8.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/prompts.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace engine::overlay_detail
{
namespace
{

[[nodiscard]] bool ContainsAsciiCaseInsensitive(std::string_view haystack, std::string_view needle)
{
    if (needle.empty())
    {
        return true;
    }
    const auto match = std::ranges::search(haystack, needle,
                                           [](char a, char b)
                                           {
                                               return std::tolower(static_cast<unsigned char>(a)) ==
                                                      std::tolower(static_cast<unsigned char>(b));
                                           });
    return !match.empty();
}

void BuildSearchControls(OverlayState& ov, ui::Model& m)
{
    const auto& text = ov.localization;
    m.sub_title = text.Text("search.title", "Search Settings");
    if (ov.menu.search_typing)
    {
        m.sub_title = ov.last_input_gamepad
                          ? text.Text("search.browse_gamepad", "Confirm to browse results")
                          : text.Text("search.browse_keyboard", "Enter to browse results");
    }
    m.sub_rows.push_back(ui::Action(
        std::string(text.Text("search.edit", "Edit Search")),
        [&ov] { ov.menu.search_typing = true; },
        [&ov]
        {
            return ov.menu.search_query.empty()
                       ? std::string(ov.localization.Text("search.all", "All"))
                       : ov.menu.search_query;
        },
        {},
        std::string(text.Text("search.edit_help",
                              "Find settings by name, description or configuration key."))));
    m.sub_rows.push_back(ui::Action(std::string(text.Text("search.clear", "Clear Search")),
                                    [&ov]
                                    {
                                        ov.menu.search_query.clear();
                                        ov.menu.ShowSubView(ui::SubViewKind::SearchSettings);
                                    }));
}

}

void BuildSearchSubView(OverlayState& ov, Settings& st, ui::Model& m)
{
    BuildSearchControls(ov, m);
    const auto words = core::SplitTrimmed(ov.menu.search_query, ' ');
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.menu_page == SettingPage::None ||
            (spec.menu_page == SettingPage::Developer && !st.developer_mode) ||
            (ov.cfg.vanilla && spec.vanilla_off) || !HasRealChoice(spec, st, &ov.dynamic_choices))
        {
            continue;
        }
        auto text =
            std::string(spec.label) + " " + std::string(spec.help) + " " + std::string(spec.id);
        if (ov.localization.HasTranslations())
        {
            const auto key = SettingTextId(spec.id);
            text.append(" ").append(ov.localization.Text(key + ".label", {}));
            text.append(" ").append(ov.localization.Text(key + ".help", {}));
        }
        if (std::ranges::all_of(words, [&text](std::string_view word)
                                { return ContainsAsciiCaseInsensitive(text, word); }))
        {
            m.sub_rows.push_back(RowForSetting(spec, st, &ov.dynamic_choices));
        }
    }
    if (m.sub_rows.size() == 2U)
    {
        m.sub_rows.push_back(
            ui::Header(std::string(ov.localization.Text("search.empty", "No matching settings"))));
    }
}

bool EditingSearch(const OverlayState& ov) noexcept
{
    return ov.menu.sub_view == ui::SubViewKind::SearchSettings && ov.menu.search_typing;
}

bool UpdateSearchText(OverlayState& ov, bool clicked_cancel)
{
    const ui::TextInputEvent input = ov.active_backend->ConsumeTextInput();
    constexpr std::size_t kMaxSearchBytes = 80U;
    std::size_t pos = 0U;
    while (pos < input.text.size())
    {
        const auto start = pos;
        const auto cp = ui::NextUtf8Codepoint(input.text, pos);
        if (cp >= U' ' && cp != ui::kReplacementCodepoint &&
            ov.menu.search_query.size() + pos - start <= kMaxSearchBytes)
        {
            ov.menu.search_query.append(input.text, start, pos - start);
        }
    }
    if (input.backspace && !ov.menu.search_query.empty())
    {
        std::string_view text = ov.menu.search_query;
        ui::RemoveLastUtf8Codepoint(text);
        ov.menu.search_query.resize(text.size());
    }
    const auto pad = ov.last_input_gamepad ? ov.nav_fired : 0U;
    const bool cancel = input.escape || clicked_cancel ||
                        ov.active_backend->Input().mouse_right_clicked ||
                        (pad & ui::Bit(ui::NavKey::Back)) != 0U;
    const bool submit = input.enter || (pad & ui::Bit(ui::NavKey::Confirm)) != 0U;
    ov.menu.search_typing = !submit && !cancel;
    return submit && !cancel;
}

}
