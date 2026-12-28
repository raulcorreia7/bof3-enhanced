#include "engine/core/text/utf8.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/nav_input.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{

std::string LocalizedText(const ui::MenuContext& context, std::string_view id,
                          std::string_view fallback)
{
    if (context.localization != nullptr)
    {
        return std::string(context.localization->Text(id, fallback));
    }
    return std::string(fallback);
}

} // namespace

void AppendSearchControlRows(ui::PageBuilder& builder, ui::MenuContext& context, OverlayState& ov)
{
    ui::Row edit = ui::Action(
        LocalizedText(context, "search.edit", "Edit Search"),
        [&ov]
        {
            const bool was_typing = ov.menu.search_typing;
            ov.menu.search_typing = true;
            if (!was_typing && ov.active_backend != nullptr)
            {
                ov.active_backend->SetTextInputActive(true);
            }
        },
        [&ov]
        {
            return ov.menu.SearchQuery().empty()
                       ? std::string(ov.localization.Text("search.all", "All"))
                       : ov.menu.SearchQuery();
        },
        {},
        LocalizedText(context, "search.edit_help",
                      "Find settings by name, description or configuration key."));
    edit.id = "search.edit";
    builder.Add(std::move(edit));
    ui::Row clear = ui::Action(LocalizedText(context, "search.clear", "Clear Search"),
                               [&ov]
                               {
                                   ov.menu.SearchQuery().clear();
                                   ov.menu.search_typing = false;
                                   if (ov.active_backend != nullptr)
                                   {
                                       ov.active_backend->SetTextInputActive(false);
                                   }
                               });
    clear.id = "search.clear";
    builder.Add(std::move(clear));
}

ui::Row MakeSearchResultRow(const ui::MenuContext& context, const ui::SearchHit& hit)
{
    ui::Row row =
        ui::LinkRow(hit.title, hit.page_id, [path = hit.path]() { return path; }, hit.help);
    row.id = "search.result:" + hit.page_id + ":" + hit.row_id;
    ui::IMenuHost* host = context.host;
    const auto navigate = context.navigate_page;
    const std::string target_page = hit.page_id;
    const std::string target_row = hit.row_id;
    row.run = [host, navigate, target_page, target_row]()
    {
        if (navigate)
        {
            navigate(target_page, target_row);
        }
        else if (host != nullptr)
        {
            host->Navigate(target_page, target_row);
        }
    };
    return row;
}

void AppendSearchResultRows(ui::PageBuilder& builder, ui::MenuContext& context,
                            std::string_view query)
{
    std::vector<ui::SearchHit> hits;
    if (const ui::PageRegistry* registry = builder.Registry(); registry != nullptr)
    {
        hits = registry->Search(query, context);
    }
    for (const ui::SearchHit& hit : hits)
    {
        builder.Add(MakeSearchResultRow(context, hit));
    }
    if (hits.empty())
    {
        builder.Empty(LocalizedText(context, "search.empty", "No matching settings"));
    }
}

void BuildSearchPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    const std::string query = ov.menu.SearchQuery();
    AppendSearchControlRows(builder, context, ov);
    AppendSearchResultRows(builder, context, query);
}

bool EditingSearch(const OverlayState& ov) noexcept
{
    return ov.menu.CurrentPageID() == kSearchPageID && ov.menu.search_typing;
}

bool UpdateSearchText(OverlayState& ov, bool clicked_cancel)
{
    const ui::TextInputEvent input = ov.active_backend->ConsumeTextInput();
    constexpr std::size_t kMaxSearchBytes = 80U;
    std::string& query = ov.menu.SearchQuery();
    std::size_t pos = 0U;
    while (pos < input.text.size())
    {
        const auto start = pos;
        const auto cp = core::string::NextUTF8Codepoint(input.text, pos);
        if (cp >= U' ' && cp != core::string::kReplacementCodepoint &&
            query.size() + pos - start <= kMaxSearchBytes)
        {
            query.append(input.text, start, pos - start);
        }
    }
    if (input.backspace && !query.empty())
    {
        std::string_view text = query;
        core::string::RemoveLastUTF8Codepoint(text);
        query.resize(text.size());
    }
    const auto pad = ov.last_input_gamepad ? ov.nav_fired : 0U;
    const bool cancel = input.escape || clicked_cancel ||
                        ov.active_backend->Input().mouse_right_clicked ||
                        (pad & ui::Bit(ui::NavKey::Back)) != 0U;
    const bool submit = input.enter || (pad & ui::Bit(ui::NavKey::Confirm)) != 0U;
    ov.menu.search_typing = !submit && !cancel;
    return submit && !cancel;
}

} // namespace ui::detail
