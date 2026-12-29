#pragma once

#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace runtime
{
struct PartyEditor;
enum class SettingPage : std::uint8_t;
struct Settings;
} // namespace runtime

namespace ui
{
enum class ViewState : std::uint8_t
{
    Idle = 0,
    Loading,
    Ready,
    Empty,
    Error,
};

[[nodiscard]] constexpr std::string_view ViewStateName(ViewState state) noexcept
{
    switch (state)
    {
    case ViewState::Idle:
        return "Idle";
    case ViewState::Loading:
        return "Loading";
    case ViewState::Ready:
        return "Ready";
    case ViewState::Empty:
        return "Empty";
    case ViewState::Error:
        return "Error";
    }
    return "Idle";
}
} // namespace ui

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

[[nodiscard]] bool HasGameSession(const OverlayState& ov) noexcept;
[[nodiscard]] ui::MenuContext MakeNavigationContext(OverlayState& ov, runtime::Settings& fallback);
void ResetBindings(ui::OverlayState& ov);
void ResetAllSettings(ui::OverlayState& ov);
void ResetSettingsGroup(ui::OverlayState& ov, std::string_view group_id, std::string_view toast);
void ResetSettingsSection(ui::OverlayState& ov, std::string_view group_id,
                          std::string_view section_name, std::string_view toast);
[[nodiscard]] std::string SlotDetail(const ui::OverlayState& ov, int slot);
[[nodiscard]] ui::Row MakeCommandRow(ui::OverlayState& ov, const CmdRowSpec& spec);
[[nodiscard]] ui::Row LocalizeAction(const ui::Localization& localization, std::string_view id,
                                     ui::Row row);
void OpenConfigFolder(ui::OverlayState& ov);

void BuildBindingsPage(ui::PageBuilder& builder, ui::MenuContext& context, bool pad);
void BuildMemoryCardsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildSaveStatesPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildPartyEditorPage(ui::PageBuilder& builder, ui::MenuContext& context);
[[nodiscard]] std::string ModKey(const OverlayState& ov, std::size_t index);
[[nodiscard]] PackSwitch DescribeMod(const OverlayState& ov, std::size_t index);
[[nodiscard]] Row ModToggle(OverlayState& ov, std::size_t index);
void BuildModsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildModStorePage(ui::PageBuilder& builder, ui::MenuContext& context);
void OpenSettingsSearch(OverlayState& ov);
void BuildSearchPage(ui::PageBuilder& builder, ui::MenuContext& context);

void LinkIfVisible(ui::PageBuilder& builder, ui::MenuContext& context, std::string_view page_id,
                   std::string label = {}, std::function<std::string()> detail = {});
void LinkWithModifiedSummary(ui::PageBuilder& builder, ui::MenuContext& context,
                             std::string_view page_id, bool cheat_only = false);
void AppendSchemaSettings(ui::PageBuilder& builder, ui::MenuContext& context,
                          std::string_view page_id);
void AppendGpuCapabilityRow(ui::PageBuilder& builder);
void BuildGuidesPage(ui::PageBuilder& builder, ui::MenuContext& context);

void BuildSystemPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildAccessibilityPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildAchievementsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildUpdatesPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildLanguagesPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildDiagnosticsPage(ui::PageBuilder& builder, ui::MenuContext& context);
void BuildDeveloperPage(ui::PageBuilder& builder, ui::MenuContext& context);

[[nodiscard]] bool HasPartyEditor(const ui::OverlayState& ov) noexcept;

struct MasterGrowthPreview
{
    std::string stat_deltas;
    std::string next_skill;
};

[[nodiscard]] MasterGrowthPreview FormatMasterGrowthPreview(const runtime::PartyEditor& pe,
                                                            int master_id, int current_level,
                                                            int master_since_level);
[[nodiscard]] std::string ActivePresetSummaryLabel(std::string_view setting_id,
                                                   const runtime::Settings& settings);
[[nodiscard]] bool CanManageMods(const ui::OverlayState& ov) noexcept;
void PollModStore(ui::OverlayState& ov);
[[nodiscard]] ::ui::ViewState ResolveModStoreState(const ui::OverlayState& ov) noexcept;

[[nodiscard]] bool EditingSearch(const ui::OverlayState& ov) noexcept;
[[nodiscard]] bool UpdateSearchText(ui::OverlayState& ov, bool clicked_cancel);
[[nodiscard]] ui::PageRegistry BuildOverlayPageRegistry(ui::OverlayState& ov,
                                                        ui::MenuContext& context);
void NavigateMenuPage(ui::OverlayState& ov, std::string_view page_id,
                      std::string_view focus_row = {});

} // namespace ui::detail
