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

namespace ui::detail
{

inline constexpr float kMinVisibleAlpha = 0.01F;
inline constexpr float kPercentF = 100.0F;
inline constexpr std::string_view kSearchPageID = "ui.search";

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

void ResetBindings(ui::OverlayState& ov);
void ResetAllSettings(ui::OverlayState& ov);
void ResetSettingsGroup(ui::OverlayState& ov, std::string_view group_id, std::string_view toast);
void ResetSettingsSection(ui::OverlayState& ov, std::string_view group_id,
                          std::string_view section_name, std::string_view toast);
void ResetSettingsPage(ui::OverlayState& ov, runtime::SettingPage page, std::string_view toast);
[[nodiscard]] std::string SlotDetail(const ui::OverlayState& ov, int slot);
[[nodiscard]] ui::Row MakeCommandRow(ui::OverlayState& ov, const CmdRowSpec& spec);
[[nodiscard]] ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id,
                                     ui::Row row);
void OpenConfigFolder(ui::OverlayState& ov);

void BuildBindingsPage(ui::PageBuilder& builder, ui::MenuContext& context, bool pad);
void BuildMemoryCardsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildSaveStatesPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildPartyEditorPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildModStorePage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildSearchPage(ui::PageBuilder& builder, ui::MenuContext& context);

[[nodiscard]] bool HasPartyEditor(const ui::OverlayState& ov) noexcept;

struct MasterGrowthPreview
{
    std::string stat_deltas;
    std::string next_skill;
};

[[nodiscard]] MasterGrowthPreview FormatMasterGrowthPreview(int master_id, int current_level,
                                                            int master_since_level);
[[nodiscard]] std::string ActivePresetSummaryLabel(std::string_view setting_id,
                                                   const runtime::Settings& settings);
[[nodiscard]] bool CanManageMods(const ui::OverlayState& ov) noexcept;
void PollModStore(ui::OverlayState& ov);
[[nodiscard]] ::ui::ViewState ResolveModStoreState(const ui::OverlayState& ov) noexcept;
[[nodiscard]] ::ui::UINode BuildModDetailCardNode(const ui::ModStoreItem& item,
                                                  ::ui::ViewState state);
void DrawModDetailCard(const ui::Canvas& c, const ui::Rect& bounds, const ui::ModStoreItem& item,
                       ::ui::ViewState state, const ui::UITheme& ui_theme,
                       const ::ui::UITextureBank* textures = nullptr,
                       ::ui::MarkdownLayoutCache* md_cache = nullptr);

[[nodiscard]] bool EditingSearch(const ui::OverlayState& ov) noexcept;
[[nodiscard]] bool UpdateSearchText(ui::OverlayState& ov, bool clicked_cancel);
[[nodiscard]] ui::PageRegistry BuildOverlayPageRegistry(ui::OverlayState& ov,
                                                        ui::MenuContext& context);
void NavigateMenuPage(ui::OverlayState& ov, std::string_view page_id,
                      std::string_view focus_row = {});
[[nodiscard]] std::string_view CurrentMenuPage(const ui::OverlayState& ov) noexcept;

} // namespace ui::detail
