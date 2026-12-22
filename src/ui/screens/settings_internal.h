#pragma once

#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/toolkit/ui_node.h"
#include "ui/toolkit/ui_state.h"

#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::overlay_detail
{

inline constexpr float kMinVisibleAlpha = 0.01F;
inline constexpr float kPercentF = 100.0F;
inline constexpr std::string_view kSearchPageId = "ui.search";

struct CmdRowSpec
{
    const char* label;
    OverlayCommand cmd;
    const char* confirm;
    const char* help;
};

inline constexpr CmdRowSpec kCardSave{
    "Save to Card", OverlayCommand::CardSave, "",
    "Open the game's save menu while standing still in the field."};

void ResetBindings(OverlayState& ov);
void ResetAllSettings(OverlayState& ov);
void ResetSettingsGroup(OverlayState& ov, std::string_view group_id, std::string_view toast);
void ResetSettingsPage(OverlayState& ov, SettingPage page, std::string_view toast);
[[nodiscard]] std::string SlotDetail(const OverlayState& ov, int slot);
[[nodiscard]] ui::Row MakeCommandRow(OverlayState& ov, const CmdRowSpec& spec);
[[nodiscard]] ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id,
                                     ui::Row row);
void OpenConfigFolder(OverlayState& ov);

void BuildBindingsPage(ui::PageBuilder& builder, ui::MenuContext& context, bool pad);
void BuildMemoryCardsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildSaveStatesPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildPartyEditorPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildModStorePage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildSearchPage(ui::PageBuilder& builder, ui::MenuContext& context);

[[nodiscard]] bool HasPartyEditor(const OverlayState& ov) noexcept;
[[nodiscard]] bool CanManageMods(const OverlayState& ov) noexcept;
void PollModStore(OverlayState& ov);
[[nodiscard]] ::ui::ViewState ResolveModStoreState(const OverlayState& ov) noexcept;
[[nodiscard]] ::ui::UINode BuildModDetailCardNode(const ModStoreItem& item, ::ui::ViewState state);
void DrawModDetailCard(const ui::Canvas& c, const ui::Rect& bounds, const ModStoreItem& item,
                       ::ui::ViewState state, const theme::UITheme& ui_theme,
                       const ::ui::UITextureBank* textures = nullptr,
                       ::ui::MarkdownLayoutCache* md_cache = nullptr);

[[nodiscard]] bool EditingSearch(const OverlayState& ov) noexcept;
[[nodiscard]] bool UpdateSearchText(OverlayState& ov, bool clicked_cancel);
[[nodiscard]] ui::PageRegistry BuildOverlayPageRegistry(OverlayState& ov, ui::MenuContext& context);
void NavigateMenuPage(OverlayState& ov, std::string_view page_id, std::string_view focus_row = {});
[[nodiscard]] std::string_view CurrentMenuPage(const OverlayState& ov) noexcept;

} // namespace engine::overlay_detail
