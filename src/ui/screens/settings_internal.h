#pragma once

#include "engine/localization.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"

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
void ResetSettingsPage(OverlayState& ov, SettingPage page, std::string_view toast);
[[nodiscard]] std::string SlotDetail(const OverlayState& ov, int slot);
[[nodiscard]] bool HasRealChoice(const SettingSpec& spec, const Settings& st,
                                 const DynamicChoicesRegistry* choices = nullptr);
[[nodiscard]] ui::Row RowForSetting(const SettingSpec& spec, Settings& st,
                                    const DynamicChoicesRegistry* choices = nullptr);
[[nodiscard]] std::string SettingTextId(std::string_view setting_id);
void LocalizeSettingRows(const ui::Localization& localization, std::span<ui::Row> rows);
void AppendSettingRows(std::vector<ui::Row>& rows, Settings& st, SettingPage page, SettingTier tier,
                       bool vanilla, bool skip_cheats = false,
                       const DynamicChoicesRegistry* choices = nullptr);
void AppendSectionRows(std::vector<ui::Row>& rows, Settings& st, std::string_view section,
                       bool vanilla = false, const DynamicChoicesRegistry* choices = nullptr);
bool AppendSettingById(std::vector<ui::Row>& rows, Settings& st, std::string_view id, bool vanilla,
                       const DynamicChoicesRegistry* choices = nullptr);
bool AppendSettingsById(std::vector<ui::Row>& rows, Settings& st,
                        std::initializer_list<std::string_view> ids, bool vanilla,
                        const DynamicChoicesRegistry* choices = nullptr);
[[nodiscard]] ui::Row MakeCommandRow(OverlayState& ov, const CmdRowSpec& spec);
[[nodiscard]] std::string SubViewTextId(ui::SubViewKind kind);
[[nodiscard]] ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id,
                                     ui::Row row);
[[nodiscard]] ui::Row MakeSubRow(OverlayState& ov, const char* label, ui::SubViewKind kind,
                                 std::function<std::string()> detail, const char* help);
void OpenConfigFolder(OverlayState& ov);

void AddCategory(OverlayState& ov, Settings& st, ui::Tab& tab, ui::SubViewKind kind,
                 const char* label, const char* help);
void AddPlayTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddGameplayTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddDisplayTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddSoundTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddControlsTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddDeveloperTab(OverlayState& ov, Settings& st, ui::Tab& tab);
void AddStickSliders(OverlayState& ov, std::vector<ui::Row>& rows);

void BuildMemoryCardsSubView(OverlayState& ov, Settings& st, ui::Model& model);
void BuildSaveStatesSubView(OverlayState& ov, ui::Model& model);
void BuildBindingsSubView(OverlayState& ov, bool pad, ui::Model& model);
void BuildSearchSubView(OverlayState& ov, Settings& st, ui::Model& model);
[[nodiscard]] bool EditingSearch(const OverlayState& ov) noexcept;
[[nodiscard]] bool UpdateSearchText(OverlayState& ov, bool clicked_cancel);
[[nodiscard]] bool HasPartyEditor(const OverlayState& ov) noexcept;
void BuildPartyEditorSubView(OverlayState& ov, ui::Model& model);
void BuildBoostersSubView(OverlayState& ov, Settings& st, ui::Model& model);
void BuildCategorySubView(OverlayState& ov, Settings& st, ui::Model& model);
[[nodiscard]] bool CanManageMods(const OverlayState& ov) noexcept;
void BuildModsSubView(OverlayState& ov, ui::Model& model);
void BuildModStoreSubView(OverlayState& ov, ui::Model& model);
void PollModStore(OverlayState& ov);

}
