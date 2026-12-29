#include "engine/core/build_info.h"
#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/dev_room_internal.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/localization.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

// ---- Shared UI helpers --------------------------------------------------------

std::string Lower(std::string_view text)
{
    return core::string::LowerAscii(text);
}

int PaletteBitDepth(int palette_mode)
{
    return palette_mode != 0 ? kPaletteBits8 : kPaletteBits4;
}

int BytesToKiB(int bytes)
{
    return (bytes + kBytesPerKiB - 1) / kBytesPerKiB;
}

int RoomForTab(int tab)
{
    static constexpr std::array<std::pair<DevRoomTab, DevRoomRoom>, 16> kTabRooms{{
        {DevRoomTab::Battle, DevRoomRoom::Arena},
        {DevRoomTab::Actors, DevRoomRoom::Arena},
        {DevRoomTab::Sprites, DevRoomRoom::Arena},
        {DevRoomTab::Flags, DevRoomRoom::Arena},
        {DevRoomTab::Areas, DevRoomRoom::World},
        {DevRoomTab::Battles, DevRoomRoom::World},
        {DevRoomTab::Assets, DevRoomRoom::World},
        {DevRoomTab::Diagnostics, DevRoomRoom::World},
        {DevRoomTab::Extensions, DevRoomRoom::World},
        {DevRoomTab::Bosses, DevRoomRoom::Bestiary},
        {DevRoomTab::Enemies, DevRoomRoom::Bestiary},
        {DevRoomTab::Items, DevRoomRoom::Inventory},
        {DevRoomTab::Shops, DevRoomRoom::Inventory},
        {DevRoomTab::Abilities, DevRoomRoom::Training},
        {DevRoomTab::Masters, DevRoomRoom::Training},
        {DevRoomTab::Party, DevRoomRoom::Training},
    }};
    const auto target = static_cast<DevRoomTab>(tab);
    for (const auto& [entry_tab, room] : kTabRooms)
    {
        if (entry_tab == target)
        {
            return static_cast<int>(room);
        }
    }
    return static_cast<int>(DevRoomRoom::Arena);
}

std::array<int, static_cast<std::size_t>(kRoomSubCapacity)> TabsForRoom(int room)
{
    switch (static_cast<DevRoomRoom>(room))
    {
    case DevRoomRoom::World:
        return {static_cast<int>(DevRoomTab::Areas), static_cast<int>(DevRoomTab::Battles),
                static_cast<int>(DevRoomTab::Assets), static_cast<int>(DevRoomTab::Diagnostics),
                static_cast<int>(DevRoomTab::Extensions)};
    case DevRoomRoom::Bestiary:
        return {static_cast<int>(DevRoomTab::Bosses), static_cast<int>(DevRoomTab::Enemies), -1, -1,
                -1};
    case DevRoomRoom::Inventory:
        return {static_cast<int>(DevRoomTab::Items), static_cast<int>(DevRoomTab::Shops), -1, -1,
                -1};
    case DevRoomRoom::Training:
        return {static_cast<int>(DevRoomTab::Abilities), static_cast<int>(DevRoomTab::Masters),
                static_cast<int>(DevRoomTab::Party), -1, -1};
    case DevRoomRoom::Arena:
    default:
        return {static_cast<int>(DevRoomTab::Battle), static_cast<int>(DevRoomTab::Actors),
                static_cast<int>(DevRoomTab::Sprites), static_cast<int>(DevRoomTab::Flags), -1};
    }
}

int CountRoomTabs(const std::array<int, static_cast<std::size_t>(kRoomSubCapacity)>& tabs)
{
    int count = 0;
    for (const int tab : tabs)
    {
        if (tab < 0)
        {
            break;
        }
        ++count;
    }
    return count;
}

int FirstTabForRoom(int room)
{
    return TabsForRoom(room)[0];
}

int MoveMapRoom(int current, int dx, int dy)
{
    if (current < 0 || current >= static_cast<int>(DevRoomRoom::Count))
    {
        return 0;
    }
    const int nx = kRoomCol[static_cast<std::size_t>(current)] + dx;
    const int ny = kRoomRow[static_cast<std::size_t>(current)] + dy;
    for (int i = 0; i < static_cast<int>(DevRoomRoom::Count); ++i)
    {
        if (kRoomCol[static_cast<std::size_t>(i)] == nx &&
            kRoomRow[static_cast<std::size_t>(i)] == ny)
        {
            return i;
        }
    }
    return current;
}

const char* CategoryLabel(int category)
{
    switch (category)
    {
    case 0:
        return "Item";
    case 1:
        return "Weapon";
    case 2:
        return "Armor";
    case kItemCategoryAccessory:
        return "Accessory";
    case kItemCategoryVital:
        return "Vital";
    default:
        return "?";
    }
}

const char* TypeLabel(int type)
{
    switch (type & kAbilityTypeMask)
    {
    case 0:
        return "Heal";
    case 1:
        return "Assist";
    case 2:
        return "Attack";
    default:
        return "Skill";
    }
}

std::string AreaNameFor(const DevRoomState& st, int area)
{
    if (area >= 0 && std::cmp_less(area, st.areas.size()))
    {
        return st.areas[static_cast<std::size_t>(area)].name;
    }
    return "Unknown area";
}

std::string CharacterNameFor(const runtime::DevRoom& svc, int index)
{
    if (svc.character != nullptr)
    {
        runtime::DevRoomCharacter chr{};
        if (svc.character(index, chr) && chr.name[0] != '\0')
        {
            return chr.name;
        }
    }
    return std::format("Character {}", index + 1);
}

void AppendRow(DevRoomState& st, DevRoomRow row)
{
    row.search = Lower(row.label);
    st.rows.push_back(std::move(row));
}

void RebuildVisible(DevRoomState& st)
{
    const std::string query = Lower(st.search);
    st.visible.clear();
    for (int i = 0; std::cmp_less(i, st.rows.size()); ++i)
    {
        const DevRoomRow& row = st.rows[static_cast<std::size_t>(i)];
        if (query.empty() || row.search.find(query) != std::string::npos)
        {
            st.visible.push_back(i);
        }
    }
    if (st.visible.empty())
    {
        st.list_cursor = 0;
        st.list_scroll = 0;
        return;
    }
    st.list_cursor = core::math::Clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    const int max_scroll = std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows);
    st.list_scroll = core::math::Clamp(st.list_scroll, 0, max_scroll);
}

void KeepCursorVisible(DevRoomState& st)
{
    if (st.visible.empty())
    {
        st.list_scroll = 0;
        return;
    }
    st.list_cursor = core::math::Clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    if (st.list_cursor < st.list_scroll)
    {
        st.list_scroll = st.list_cursor;
    }
    else if (st.list_cursor >= st.list_scroll + kDevRoomVisibleRows)
    {
        st.list_scroll = st.list_cursor - kDevRoomVisibleRows + 1;
    }
    const int max_scroll = std::max(0, static_cast<int>(st.visible.size()) - kDevRoomVisibleRows);
    st.list_scroll = core::math::Clamp(st.list_scroll, 0, max_scroll);
}

bool ResolveExtension(const runtime::DevRoom& svc, int provider_index, int record_index,
                      runtime::DevRoomExtension& extension, runtime::DevRoomExtensionRecord& record)
{
    if (svc.extension == nullptr || provider_index < 0 || record_index < 0 ||
        !svc.extension(provider_index, extension) || extension.count == nullptr ||
        extension.record == nullptr || extension.count(extension.context) <= record_index)
    {
        return false;
    }
    record = {};
    return extension.record(extension.context, record_index, record);
}

void AppendDisabledRow(DevRoomState& st, std::string label)
{
    DevRoomRow row{};
    row.disabled = true;
    row.label = std::move(label);
    AppendRow(st, std::move(row));
}

std::string_view LocalizeDevRoomEntry(const DevRoomState& st, std::string_view prefix, int id,
                                      std::string_view fallback)
{
    if (st.localization == nullptr)
    {
        return fallback;
    }
    return st.localization->Text(std::format("{}.{}", prefix, id), fallback);
}

void AddAction(DevRoomState& st, int id, std::string label, bool choice, bool disabled)
{
    DevRoomActionView action{};
    action.id = id;
    action.choice = choice;
    action.disabled = disabled;
    action.label = std::move(label);
    st.actions.push_back(std::move(action));
}

// ---- Selection details and action rows ---------------------------------------

void AppendDetailLines(std::vector<std::string>& details, std::string_view text)
{
    while (!text.empty())
    {
        const std::size_t split = text.find('\n');
        const std::string_view line =
            split == std::string_view::npos ? text : text.substr(0, split);
        if (!line.empty())
        {
            details.emplace_back(line);
        }
        if (split == std::string_view::npos)
        {
            break;
        }
        text.remove_prefix(split + 1);
    }
}

namespace
{
DevRoomRow BuildExtensionRow(int provider, int index, const runtime::DevRoomExtension& extension,
                             const runtime::DevRoomExtensionRecord& record, bool show_all)
{
    DevRoomRow row{};
    row.id = index;
    row.extension = provider;
    row.extension_record = index;
    const bool has_name = extension.name != nullptr && extension.name[0] != '\0';
    row.label = (show_all && has_name) ? std::format("[{}] {}", extension.name, record.label)
                                       : std::string(record.label);
    row.search =
        Lower(std::format("{} {} {} {}", row.label, record.summary != nullptr ? record.summary : "",
                          record.detail != nullptr ? record.detail : "",
                          extension.name != nullptr ? extension.name : ""));
    return row;
}

void AppendProviderExtensionRows(DevRoomState& st, int provider,
                                 const runtime::DevRoomExtension& extension, bool show_all)
{
    if (extension.count == nullptr || extension.record == nullptr)
    {
        return;
    }
    const int records = std::max(0, extension.count(extension.context));
    for (int index = 0; index < records; ++index)
    {
        runtime::DevRoomExtensionRecord record{};
        if (!extension.record(extension.context, index, record) || record.label == nullptr ||
            record.label[0] == '\0' || (!show_all && record.tab != st.tab))
        {
            continue;
        }
        st.rows.push_back(BuildExtensionRow(provider, index, extension, record, show_all));
    }
}

void AppendExtensionRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    if (svc.extension_count == nullptr || svc.extension == nullptr)
    {
        return;
    }
    const bool show_all = st.tab == static_cast<int>(DevRoomTab::Extensions);
    const int providers = std::max(0, svc.extension_count());
    for (int provider = 0; provider < providers; ++provider)
    {
        runtime::DevRoomExtension extension{};
        if (svc.extension(provider, extension))
        {
            AppendProviderExtensionRows(st, provider, extension, show_all);
        }
    }
}

void RefreshAreaRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    for (const runtime::DevRoomArea& area : st.areas)
    {
        DevRoomRow row{};
        row.id = area.id;
        row.label = std::format("{:03d}  {}", area.id,
                                LocalizeDevRoomEntry(st, "area", area.id, area.name));
        AppendRow(st, std::move(row));
    }
}

void RefreshActorRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.actors.clear();
    const int count = svc.actor_count != nullptr ? svc.actor_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomActor actor{};
        if (svc.actor == nullptr || !svc.actor(i, actor) || actor.party || !actor.in_use)
        {
            continue;
        }
        st.actors.push_back(actor);
        DevRoomRow row{};
        row.id = actor.index;
        row.slot = actor.index;
        row.label =
            std::format("NPC {:02}  sheet {}:{}  dir {}  {}", actor.index, actor.sheet_page,
                        actor.sheet_row, actor.direction, actor.hidden ? "hidden" : "visible");
        row.search =
            Lower(std::format("actor npc {} flags {} script {} sheet {} {}", i, actor.flags,
                              actor.script_index, actor.sheet_page, actor.sheet_row));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No active field actors in this area");
    }
}

void RefreshSpriteRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.actors.clear();
    const int count = svc.actor_count != nullptr ? svc.actor_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomActor actor{};
        if (svc.actor == nullptr || !svc.actor(i, actor) || (!actor.party && !actor.in_use))
        {
            continue;
        }
        st.actors.push_back(actor);
        DevRoomRow row{};
        row.id = actor.index;
        row.slot = actor.index;
        row.party = actor.party;
        row.label = std::format("[{}] {}  sheet {}:{}  clut {}  {}-bit",
                                actor.party ? "Party" : "Field", actor.name, actor.sheet_page,
                                actor.sheet_row, actor.clut, PaletteBitDepth(actor.palette_mode));
        row.search = Lower(std::format("sprite actor party field {} sheet {} {} clut {}", i,
                                       actor.sheet_page, actor.sheet_row, actor.clut));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No sprites available in this area");
    }
}

void RefreshFlagRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    DevRoomRow synthetic{};
    synthetic.synthetic = true;
    synthetic.id = -1;
    synthetic.label = "Puzzle & scenario flags";
    AppendRow(st, std::move(synthetic));
    st.flags.clear();
    const int count = svc.flag_count != nullptr ? svc.flag_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomFlag flag{};
        if (svc.flag == nullptr || !svc.flag(i, flag))
        {
            continue;
        }
        st.flags.push_back(flag);
        DevRoomRow row{};
        row.id = i;
        row.slot = flag.group;
        row.category = flag.kind;
        row.label = std::format("{}  {}", flag.value ? "[x]" : "[ ]", flag.label);
        row.search = Lower(std::format("{} {} {} flag scenario puzzle chest search event game",
                                       flag.label, flag.group_name, flag.value ? "on" : "off"));
        st.rows.push_back(std::move(row));
    }
}

void RefreshAssetRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    st.assets.clear();
    const int count = svc.asset_count != nullptr ? svc.asset_count() : 0;
    for (int i = 0; i < count; ++i)
    {
        runtime::DevRoomAsset asset{};
        if (svc.asset == nullptr || !svc.asset(i, asset))
        {
            continue;
        }
        st.assets.push_back(asset);
        DevRoomRow row{};
        row.id = i;
        row.area = asset.area;
        row.label = std::format("{:03d}  {}  ·  {} entries  {} KiB", asset.area,
                                AreaNameFor(st, asset.area), asset.entries, BytesToKiB(asset.size));
        row.search = Lower(std::format("{} {} {} asset emi disc", asset.path,
                                       AreaNameFor(st, asset.area), asset.area));
        st.rows.push_back(std::move(row));
    }
    if (st.rows.empty())
    {
        AppendDisabledRow(st, "No disc assets scanned yet");
    }
}

void RefreshDiagnosticRows(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc)
{
    static constexpr std::array<const char*, 6> kDiagNames = {
        "Runtime state", "Scenario & camera",   "Current area & actors",
        "Disc & assets", "Dev Room world room", "Build & modules",
    };
    for (std::size_t i = 0; i < kDiagNames.size(); ++i)
    {
        DevRoomRow row{};
        row.id = static_cast<int>(i);
        row.synthetic = true;
        row.label = kDiagNames[i];
        AppendRow(st, std::move(row));
    }
}

using RefreshTabRowsFn = void (*)(DevRoomState&, const runtime::DevRoom&);

void SelectExtensionRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomExtension extension{};
    runtime::DevRoomExtensionRecord record{};
    if (!ResolveExtension(svc, row.extension, row.extension_record, extension, record))
    {
        st.details.emplace_back("Extension entry unavailable.");
        return;
    }
    if (extension.name != nullptr && extension.name[0] != '\0')
    {
        st.details.push_back(std::format("Extension: {}", extension.name));
    }
    if (record.summary != nullptr && record.summary[0] != '\0')
    {
        st.details.emplace_back(record.summary);
    }
    if (record.detail != nullptr)
    {
        AppendDetailLines(st.details, record.detail);
    }
    if (record.action_label != nullptr && record.action_label[0] != '\0' &&
        record.invoke != nullptr)
    {
        AddAction(st, kActExtension, record.action_label);
    }
}

void SelectAreaRow(DevRoomState& st, [[maybe_unused]] const runtime::DevRoom& svc,
                   const DevRoomRow& row)
{
    st.details.push_back(std::format("Area {:03d}", row.id));
    st.details.push_back(AreaNameFor(st, row.id));
    st.details.emplace_back("Warp places the party on a safe walkable cell.");
    AddAction(st, kActWarpArea, "Warp here");
    AddAction(st, kActChoiceFormation, std::format("Formation: {}", st.formation_choice), true);
    AddAction(st, kActFightAreaFormation, "Load area & fight formation");
}

void SelectActorRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomActor actor{};
    if (svc.actor == nullptr || !svc.actor(row.id, actor))
    {
        return;
    }
    st.details.emplace_back(actor.party ? "Party actor" : "Field actor");
    st.details.push_back(std::format("{}  slot {:02}", actor.name, actor.index));
    st.details.push_back(std::format("In use: {}  Hidden: {}", actor.in_use ? "yes" : "no",
                                     actor.hidden ? "yes" : "no"));
    st.details.push_back(std::format("Mode {}  Dir {}", actor.mode, actor.direction));
    st.details.push_back(std::format("Sprite {}:{}  Clut {}  {}-bit  Mirror {}", actor.sheet_page,
                                     actor.sheet_row, actor.clut,
                                     PaletteBitDepth(actor.palette_mode), actor.mirror));
    st.details.push_back(std::format("Pos ({}, {})  Z {}  Option {:02X}", actor.x, actor.y, actor.z,
                                     actor.option_flags));
    st.details.push_back(std::format("Script {}:{}  Rec {}  Callback {:02X}  Msg {:04X}",
                                     actor.script_section, actor.script_index, actor.script_record,
                                     actor.callback_index, actor.message_id));
    st.details.push_back(std::format("Flags {:02X}  Active {:02X}  Interact {:02X}  Action {:02X}",
                                     actor.flags, actor.active_flags, actor.interaction_flags,
                                     actor.action_index));
    AddAction(st, kActActorWarpParty, "Warp party here");
    if (!actor.party)
    {
        AddAction(st, kActActorBring, "Bring actor to party");
        AddAction(st, kActActorInteract, "Trigger interaction");
    }
    AddAction(st, kActActorToggleHidden, actor.hidden ? "Show actor" : "Hide actor");
}

void SelectSpriteRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomActor actor{};
    if (svc.actor == nullptr || !svc.actor(row.id, actor))
    {
        return;
    }
    st.details.emplace_back(actor.party ? "Party sprite" : "Field sprite");
    st.details.push_back(std::format("{}  slot {:02}", actor.name, actor.index));
    st.details.push_back(std::format("Sheet page {}  row {}  Frame {:04X}", actor.sheet_page,
                                     actor.sheet_row, actor.script_record));
    st.details.push_back(std::format("CLUT {}  Palette {}-bit  Mirror {}  Direction {}", actor.clut,
                                     PaletteBitDepth(actor.palette_mode), actor.mirror,
                                     actor.direction));
    st.details.push_back(std::format("Pos ({}, {})  Z {}  Script {:02X}/{:02X}", actor.x, actor.y,
                                     actor.z, actor.script_index, actor.script_section));
    AddAction(st, kActSpritePagePrev, "Page -");
    AddAction(st, kActSpritePageNext, "Page +");
    AddAction(st, kActSpriteRowPrev, "Row -");
    AddAction(st, kActSpriteRowNext, "Row +");
    AddAction(st, kActSpriteClutPrev, "Palette -");
    AddAction(st, kActSpriteClutNext, "Palette +");
    AddAction(st, kActSpritePalette,
              actor.palette_mode ? "Use 4-bit palette" : "Use 8-bit palette");
    AddAction(st, kActSpriteMirror, "Toggle mirror");
    AddAction(st, kActSpriteDirection, "Flip facing");
}

void SelectFlagRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    if (row.synthetic)
    {
        runtime::DevRoomScenarioState scenario{};
        if (svc.scenario_state != nullptr && svc.scenario_state(scenario))
        {
            st.details.emplace_back("Scenario & puzzle flags");
            st.details.push_back(
                std::format("Scenario S{:02}  id {}", scenario.scenario_id, scenario.scenario_id));
            st.details.push_back(std::format("Step {}  Substep {}  Mode {}", scenario.step,
                                             scenario.sub_step, scenario.mode));
            st.details.push_back(std::format("Flags {:02X}  Timer {}  Encounter steps {}",
                                             scenario.flags, scenario.timer,
                                             scenario.last_encounter_steps));
            st.details.emplace_back(
                "Toggle individual scenario, event, search or chest bits below.");
        }
        AddAction(st, kActScenarioReset, "Reset scenario step");
        AddAction(st, kActAllChestsOpen, "Open all chests");
        AddAction(st, kActAllChestsClear, "Clear all chests");
        AddAction(st, kActAllSpotsFound, "Find all search spots");
        AddAction(st, kActAllSpotsClear, "Clear search spots");
        return;
    }
    runtime::DevRoomFlag flag{};
    if (svc.flag != nullptr && svc.flag(row.id, flag))
    {
        static constexpr std::array<const char*, 5> kFlagKinds = {
            "Scenario flag", "Scene event flag", "Search spot", "Chest flag", "Game flag"};
        st.details.emplace_back(flag.group_name);
        st.details.emplace_back(flag.label);
        const int max_kind = static_cast<int>(kFlagKinds.size()) - 1;
        st.details.emplace_back(
            kFlagKinds[static_cast<std::size_t>(core::math::Clamp(flag.kind, 0, max_kind))]);
        st.details.push_back(std::format("Bit {}  State: {}  (flag {})", flag.bit,
                                         flag.value ? "set" : "clear", row.id));
    }
    AddAction(st, kActFlagSet, "Set flag");
    AddAction(st, kActFlagClear, "Clear flag");
    AddAction(st, kActFlagToggle, "Toggle flag");
}

void SelectAssetRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomAsset asset{};
    if (svc.asset == nullptr || !svc.asset(row.id, asset))
    {
        return;
    }
    st.details.push_back(std::format("Area {:03d}", asset.area));
    st.details.push_back(AreaNameFor(st, asset.area));
    st.details.push_back(std::format("Archive: {}", asset.path));
    st.details.push_back(
        std::format("Size {} bytes  ({} KiB)", asset.size, BytesToKiB(asset.size)));
    st.details.push_back(
        std::format("TOC entries {}  Enemy records {}", asset.entries, asset.enemies));
    AddAction(st, kActAssetWarp, "Warp to area");
}

const char* DevRoomPhaseText(runtime::DevRoomPhase phase) noexcept
{
    switch (phase)
    {
    case runtime::DevRoomPhase::Inactive:
        return "Inactive";
    case runtime::DevRoomPhase::GrandHall:
        return "Grand Hall";
    case runtime::DevRoomPhase::SubRoom:
        return "SubRoom";
    case runtime::DevRoomPhase::BattlePreview:
        return "Battle Preview";
    case runtime::DevRoomPhase::Transitioning:
        return "Transitioning";
    }
    return "Unknown";
}

void SelectDiagnosticWorldRoom(DevRoomState& st, const runtime::DevRoom& svc,
                               const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Dev Room world room");
    st.details.emplace_back("Walk-in 3x3 Grand Hall and specialized content rooms.");
    st.details.push_back(
        std::format("Party is {} the world room.", diag.in_world_room ? "inside" : "outside"));
    if (svc.phase != nullptr)
    {
        const runtime::DevRoomPhase phase = svc.phase();
        const int room_id = svc.active_room_id != nullptr ? svc.active_room_id() : 0;
        st.details.push_back(std::format("State: {}  (room {})", DevRoomPhaseText(phase), room_id));
    }
    if (svc.room_count != nullptr)
    {
        st.details.push_back(std::format("Registered content rooms: {}", svc.room_count()));
    }
    st.details.emplace_back("Step onto wing doorways to enter rooms; step on return doorway to "
                            "exit.");
    if (svc.phase != nullptr && svc.phase() == runtime::DevRoomPhase::SubRoom)
    {
        AddAction(st, kActReturnToHall, "Return to Grand Hall");
    }
    if (diag.in_world_room)
    {
        AddAction(st, kActExitWorldRoom, "Return to previous area");
    }
    AddAction(st, kActEnterWorldRoom, "Teleport into world room");
}

void SelectDiagnosticDiscAssets(DevRoomState& st, const runtime::DevRoom& svc,
                                const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Disc & assets");
    st.details.push_back(
        std::format("Serial: {}", diag.disc_serial[0] != '\0' ? diag.disc_serial : "unknown"));
    st.details.push_back(
        std::format("Disc: {}", diag.disc_text[0] != '\0' ? diag.disc_text : "not loaded"));
    const int assets = svc.asset_count != nullptr ? svc.asset_count() : 0;
    st.details.push_back(std::format("Scanned area assets: {}", assets));
    AddAction(st, kActGoAssets, "Open asset browser");
}

void SelectDiagnosticRuntime(DevRoomState& st, const runtime::DevRoomDiagnostics& diag)
{
    st.details.emplace_back("Runtime state");
    st.details.push_back(std::format("Mode {}  Request {}  Field {}", diag.mode, diag.request,
                                     diag.field ? "yes" : "no"));
    st.details.push_back(std::format("Area {:03d}  Party {}  Encounters {}", diag.area,
                                     diag.party_size, diag.encounter_steps));
    st.details.push_back(
        std::format("BGM {}  Map {}x{}", diag.bgm, diag.map_width, diag.map_height));
    AddAction(st, kActBgmPrev, "Previous BGM track");
    AddAction(st, kActBgmNext, "Next BGM track");
    AddAction(st, kActBgmStop, "Stop BGM");
    AddAction(st, kActEncountersZero, "Clear encounter steps");
    AddAction(st, kActEncountersNormal, "Set encounter steps (100)");
    AddAction(st, kActZennyZero, "Set zenny to 0");
    AddAction(st, kActZenny10k, "Set zenny to 10000");
    AddAction(st, kActPartyLowHp, "Set leader low HP (1 HP)");
    AddAction(st, kActWarpHub, "Warp to hall hub (50, 40)");
}

void SelectDiagnosticBuildInfo(DevRoomState& st)
{
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo mod = core::GetActiveGameModuleInfo();
    const core::ResolvedBuildCommits commits = core::ResolveBuildCommits(build, mod);
    st.details.emplace_back("Build & modules");
    st.details.push_back(std::format("Engine: {} ({})",
                                     core::FormatDisplayVersion(build.version, build.git_commit),
                                     build.build_type));
    st.details.push_back(std::format("Game module: {} {} ({}, ABI {})", mod.id, mod.version,
                                     commits.module_commit, mod.abi_version));
    st.details.push_back(std::format("Decomp: {}", commits.decomp_commit));
    if (!mod.path.empty())
    {
        st.details.push_back(std::format("Module path: {}", mod.path));
    }
}

void SelectDiagnosticRow(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row)
{
    runtime::DevRoomDiagnostics diag{};
    if (svc.diagnostics == nullptr || !svc.diagnostics(diag))
    {
        return;
    }
    if (row.id == kDiagRowRuntime)
    {
        SelectDiagnosticRuntime(st, diag);
    }
    else if (row.id == kDiagRowScenarioCamera)
    {
        st.details.emplace_back("Scenario & camera");
        st.details.push_back(std::format("Scenario S{:02}  Step {}  Substep {}", diag.scenario,
                                         diag.step, diag.sub_step));
        st.details.push_back(std::format("Camera ({}, {})  Angle Y {}", diag.camera_x,
                                         diag.camera_y, diag.camera_angle_y));
        st.details.push_back(std::format("Scroll target ({}, {})", diag.scroll_x, diag.scroll_y));
    }
    else if (row.id == kDiagRowAreaActors)
    {
        st.details.emplace_back("Current area & actors");
        st.details.push_back(std::format("Area {:03d}  {}", diag.area, AreaNameFor(st, diag.area)));
        st.details.push_back(
            std::format("Active actors {}  Party {}", diag.actors_active, diag.party_size));
        st.details.push_back(std::format("Map {}x{}  Encounters {}", diag.map_width,
                                         diag.map_height, diag.encounter_steps));
        AddAction(st, kActDiagRelocate, "Relocate party to safe cell");
    }
    else if (row.id == kDiagRowDiscAssets)
    {
        SelectDiagnosticDiscAssets(st, svc, diag);
    }
    else if (row.id == kDiagRowBuildInfo)
    {
        SelectDiagnosticBuildInfo(st);
    }
    else
    {
        SelectDiagnosticWorldRoom(st, svc, diag);
    }
}

using SelectTabRowFn = void (*)(DevRoomState&, const runtime::DevRoom&, const DevRoomRow&);

ActionResult ExecuteExtensionAction(DevRoomState& st, const runtime::DevRoom& svc,
                                    const DevRoomRow& row, OverlayState& ov)
{
    runtime::DevRoomExtension extension{};
    runtime::DevRoomExtensionRecord record{};
    if (!ResolveExtension(svc, row.extension, row.extension_record, extension, record) ||
        record.invoke == nullptr)
    {
        st.result = "Extension entry unavailable.";
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
        return ActionResult::Failed;
    }
    std::array<char, kDevRoomResultCap> message{};
    const bool ran =
        record.invoke(record.context, row.extension_record, message.data(), message.size());
    if (message[0] != '\0')
    {
        st.result = message.data();
    }
    else
    {
        st.result = ran ? "Extension action complete." : "Extension action failed.";
    }
    RefreshAll(st, svc);
    ui::detail::PlayUISfx(ov, ran ? runtime::SkinSfxID::Confirm : runtime::SkinSfxID::Error);
    return ran ? ActionResult::Done : ActionResult::Failed;
}

bool WarpToEncounterArea(const runtime::DevRoom& svc, int encounter_id)
{
    runtime::DevRoomEncounter enc{};
    return svc.scripted != nullptr && svc.scripted(encounter_id, enc) && svc.warp_area != nullptr &&
           svc.warp_area(enc.area);
}

bool RelocateViaDiagnostics(const runtime::DevRoom& svc)
{
    runtime::DevRoomDiagnostics diag{};
    return svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.warp_area != nullptr &&
           svc.warp_area(diag.area);
}

bool TryExecuteWarpAction(const DevRoomState& st, const runtime::DevRoom& svc,
                          const DevRoomRow& row, int id, bool& ok)
{
    if (TryExecuteFightAction(st, svc, row, id, ok))
    {
        return true;
    }
    switch (id)
    {
    case kActWarpArea:
        ok = svc.warp_area != nullptr && svc.warp_area(row.id);
        return true;
    case kActWarpEncounterArea:
        ok = WarpToEncounterArea(svc, row.id);
        return true;
    case kActWarpEnemyArea:
    case kActAssetWarp:
        ok = svc.warp_area != nullptr && svc.warp_area(row.area);
        return true;
    case kActDiagRelocate:
        ok = RelocateViaDiagnostics(svc);
        return true;
    default:
        return false;
    }
}

bool TryExecuteQueuedAction(const DevRoomState& st, const runtime::DevRoom& svc,
                            const DevRoomRow& row, int id, bool& ok)
{
    if (TryExecuteWarpAction(st, svc, row, id, ok))
    {
        return true;
    }
    if (id == kActJoinCharacter)
    {
        ok = svc.join_character != nullptr && svc.join_character(row.id);
        return true;
    }
    if (id == kActRemoveCharacter)
    {
        ok = svc.remove_character != nullptr && svc.remove_character(row.id);
        return true;
    }
    if (id == kActEnterWorldRoom)
    {
        ok = svc.enter_world_room != nullptr && svc.enter_world_room();
        return true;
    }
    if (id == kActExitWorldRoom)
    {
        ok = svc.exit_world_room != nullptr && svc.exit_world_room();
        return true;
    }
    return false;
}

bool TryExecuteSpritePartAction(const runtime::DevRoom& svc, int row_id, int id, bool& ok)
{
    struct SpriteCmd
    {
        int id;
        int part;
        int delta;
    };

    static constexpr std::array<SpriteCmd, 9> kSpriteCmds{{
        {kActSpritePagePrev, kSpritePartPage, -1},
        {kActSpritePageNext, kSpritePartPage, 1},
        {kActSpriteRowPrev, kSpritePartRow, -1},
        {kActSpriteRowNext, kSpritePartRow, 1},
        {kActSpriteClutPrev, kSpritePartClut, -1},
        {kActSpriteClutNext, kSpritePartClut, 1},
        {kActSpritePalette, kSpritePartPalette, 1},
        {kActSpriteMirror, kSpritePartMirror, 1},
        {kActSpriteDirection, kSpritePartDirection, 1},
    }};
    for (const SpriteCmd& cmd : kSpriteCmds)
    {
        if (cmd.id == id)
        {
            ok = svc.cycle_actor_sprite != nullptr &&
                 svc.cycle_actor_sprite(row_id, cmd.part, cmd.delta);
            return true;
        }
    }
    return false;
}

bool TryExecuteActorSpriteAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id,
                                 bool& ok)
{
    if (id == kActActorWarpParty)
    {
        ok = svc.warp_party_to_actor != nullptr && svc.warp_party_to_actor(row.id);
        return true;
    }
    if (id == kActActorBring)
    {
        ok = svc.bring_actor_to_party != nullptr && svc.bring_actor_to_party(row.id);
        return true;
    }
    if (id == kActActorInteract)
    {
        ok = svc.trigger_actor_interaction != nullptr && svc.trigger_actor_interaction(row.id);
        return true;
    }
    if (id == kActActorToggleHidden)
    {
        runtime::DevRoomActor actor{};
        ok = svc.actor != nullptr && svc.actor(row.id, actor) && svc.set_actor_hidden != nullptr &&
             svc.set_actor_hidden(row.id, !actor.hidden);
        return true;
    }
    return TryExecuteSpritePartAction(svc, row.id, id, ok);
}

bool ToggleSingleFlag(const runtime::DevRoom& svc, int flag_id)
{
    runtime::DevRoomFlag flag{};
    return svc.flag != nullptr && svc.flag(flag_id, flag) && svc.set_flag != nullptr &&
           svc.set_flag(flag_id, !flag.value);
}

bool TryExecuteFlagAction(const runtime::DevRoom& svc, const DevRoomRow& row, int id, bool& ok)
{
    switch (id)
    {
    case kActFlagSet:
    case kActFlagClear:
        ok = svc.set_flag != nullptr && svc.set_flag(row.id, id == kActFlagSet);
        return true;
    case kActFlagToggle:
        ok = ToggleSingleFlag(svc, row.id);
        return true;
    case kActScenarioReset:
        ok = svc.reset_scenario_step != nullptr && svc.reset_scenario_step();
        return true;
    case kActAllChestsOpen:
    case kActAllChestsClear:
        ok = svc.set_all_chests != nullptr && svc.set_all_chests(id == kActAllChestsOpen);
        return true;
    case kActAllSpotsFound:
    case kActAllSpotsClear:
        ok = svc.set_all_search_spots != nullptr &&
             svc.set_all_search_spots(id == kActAllSpotsFound);
        return true;
    default:
        return false;
    }
}

bool TryExecuteLabAction(const runtime::DevRoom& svc, int id, bool& ok)
{
    constexpr int kMaxBgmTrack = 255;
    constexpr int kDefaultEncounterSteps = 100;
    constexpr int kLabZennyPreset = 10000;
    constexpr int kHallHubArea = 190;
    constexpr int kHallHubX = 50;
    constexpr int kHallHubY = 40;
    runtime::DevRoomDiagnostics diag{};
    switch (id)
    {
    case kActBgmPrev:
        ok = svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.set_bgm != nullptr &&
             svc.set_bgm(std::max(0, diag.bgm - 1));
        return true;
    case kActBgmNext:
        ok = svc.diagnostics != nullptr && svc.diagnostics(diag) && svc.set_bgm != nullptr &&
             svc.set_bgm(std::min(kMaxBgmTrack, diag.bgm + 1));
        return true;
    case kActBgmStop:
        ok = svc.set_bgm != nullptr && svc.set_bgm(0);
        return true;
    case kActEncountersZero:
        ok = svc.set_encounter_steps != nullptr && svc.set_encounter_steps(0);
        return true;
    case kActEncountersNormal:
        ok = svc.set_encounter_steps != nullptr && svc.set_encounter_steps(kDefaultEncounterSteps);
        return true;
    case kActZennyZero:
        ok = svc.set_zenny != nullptr && svc.set_zenny(0);
        return true;
    case kActZenny10k:
        ok = svc.set_zenny != nullptr && svc.set_zenny(kLabZennyPreset);
        return true;
    case kActPartyLowHp:
        ok = svc.set_party_stats != nullptr && svc.set_party_stats(0, 1, -1);
        return true;
    case kActWarpHub:
        ok = svc.warp_area_at != nullptr && svc.warp_area_at(kHallHubArea, kHallHubX, kHallHubY);
        return true;
    case kActReturnToHall:
        ok = svc.return_to_hall != nullptr && svc.return_to_hall();
        return true;
    default:
        return false;
    }
}

bool ExecuteImmediateAction(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row,
                            int id)
{
    bool ok = false;
    if (TryExecuteItemAction(svc, row, id, ok) ||
        TryExecutePartyAndAbilityAction(st, svc, row, id, ok) ||
        TryExecutePartyStatAction(svc, row, id, ok) ||
        TryExecuteActorSpriteAction(svc, row, id, ok) || TryExecuteFlagAction(svc, row, id, ok) ||
        TryExecuteLabAction(svc, id, ok))
    {
        return ok;
    }
    if (id == kActAllEnemies1Hp || id == kActRestoreAllEnemies)
    {
        return SetAllEnemiesHp(svc, id == kActAllEnemies1Hp);
    }
    if (id == kActEnemyHp1 || id == kActEnemyHpMax)
    {
        return svc.set_enemy_hp != nullptr &&
               svc.set_enemy_hp(row.id, id == kActEnemyHp1 ? 1 : row.max_hp);
    }
    if (id == kActGoAssets)
    {
        st.tab = static_cast<int>(DevRoomTab::Assets);
        st.map_room = RoomForTab(st.tab);
        st.search.clear();
        st.list_cursor = 0;
        st.list_scroll = 0;
        return true;
    }
    return false;
}

} // namespace

void RefreshRows(DevRoomState& st, const runtime::DevRoom& svc)
{
    static constexpr std::array<std::pair<DevRoomTab, RefreshTabRowsFn>, 15> kBuilders{{
        {DevRoomTab::Areas, RefreshAreaRows},
        {DevRoomTab::Battles, RefreshBattleFormationRows},
        {DevRoomTab::Bosses, RefreshBossRows},
        {DevRoomTab::Enemies, RefreshEnemyRows},
        {DevRoomTab::Items, RefreshItemRows},
        {DevRoomTab::Shops, RefreshShopRows},
        {DevRoomTab::Abilities, RefreshAbilityRows},
        {DevRoomTab::Masters, RefreshMasterRows},
        {DevRoomTab::Party, RefreshPartyRows},
        {DevRoomTab::Battle, RefreshLiveBattleRows},
        {DevRoomTab::Actors, RefreshActorRows},
        {DevRoomTab::Sprites, RefreshSpriteRows},
        {DevRoomTab::Flags, RefreshFlagRows},
        {DevRoomTab::Assets, RefreshAssetRows},
        {DevRoomTab::Diagnostics, RefreshDiagnosticRows},
    }};
    st.rows.clear();
    const auto tab = static_cast<DevRoomTab>(st.tab);
    for (const auto& [entry_tab, builder] : kBuilders)
    {
        if (entry_tab == tab)
        {
            builder(st, svc);
            break;
        }
    }
    AppendExtensionRows(st, svc);
    if (st.rows.empty() && tab == DevRoomTab::Extensions)
    {
        AppendDisabledRow(st, "No mod extensions registered");
    }
    RebuildVisible(st);
}

void RefreshSelection(DevRoomState& st, const runtime::DevRoom& svc)
{
    static constexpr std::array<std::pair<DevRoomTab, SelectTabRowFn>, 15> kSelectors{{
        {DevRoomTab::Areas, SelectAreaRow},
        {DevRoomTab::Battles, SelectBattleFormationRow},
        {DevRoomTab::Bosses, SelectBossRow},
        {DevRoomTab::Enemies, SelectEnemyRow},
        {DevRoomTab::Items, SelectItemRow},
        {DevRoomTab::Shops, SelectShopRow},
        {DevRoomTab::Masters, SelectMasterRow},
        {DevRoomTab::Abilities, SelectAbilityRow},
        {DevRoomTab::Party, SelectPartyRow},
        {DevRoomTab::Battle, SelectLiveBattleRow},
        {DevRoomTab::Actors, SelectActorRow},
        {DevRoomTab::Sprites, SelectSpriteRow},
        {DevRoomTab::Flags, SelectFlagRow},
        {DevRoomTab::Assets, SelectAssetRow},
        {DevRoomTab::Diagnostics, SelectDiagnosticRow},
    }};
    st.details.clear();
    st.actions.clear();
    st.action_cursor = 0;
    if (st.visible.empty())
    {
        st.details.emplace_back(st.search.empty() ? "No entries." : "No matches.");
        return;
    }
    st.list_cursor = core::math::Clamp(st.list_cursor, 0, static_cast<int>(st.visible.size()) - 1);
    const DevRoomRow& row =
        st.rows[static_cast<std::size_t>(st.visible[static_cast<std::size_t>(st.list_cursor)])];
    if (row.extension >= 0)
    {
        SelectExtensionRow(st, svc, row);
        return;
    }
    const auto tab = static_cast<DevRoomTab>(st.tab);
    for (const auto& [entry_tab, selector] : kSelectors)
    {
        if (entry_tab == tab)
        {
            selector(st, svc, row);
            break;
        }
    }
    if (st.actions.empty())
    {
        st.EnterListPane();
    }
}

void RefreshAll(DevRoomState& st, const runtime::DevRoom& svc)
{
    RefreshRows(st, svc);
    RefreshSelection(st, svc);
}

void ChangeTab(DevRoomState& st, int delta, const runtime::DevRoom& svc)
{
    const int room = core::math::Clamp(st.map_room, 0, static_cast<int>(DevRoomRoom::Count) - 1);
    const auto tabs = TabsForRoom(room);
    const int count = CountRoomTabs(tabs);
    if (count <= 0)
    {
        return;
    }
    int current = 0;
    for (int i = 0; i < count; ++i)
    {
        if (tabs[static_cast<std::size_t>(i)] == st.tab)
        {
            current = i;
        }
    }
    const int next = ((current + delta) % count + count) % count;
    st.tab = tabs[static_cast<std::size_t>(next)];
    st.map_room = RoomForTab(st.tab);
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.EnterListPane();
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void EnterRoom(DevRoomState& st, int room, const runtime::DevRoom& svc)
{
    if (room < 0 || room >= static_cast<int>(DevRoomRoom::Count))
    {
        return;
    }
    st.EnterListPane();
    st.map_room = room;
    if (RoomForTab(st.tab) != room)
    {
        st.tab = FirstTabForRoom(room);
    }
    st.search.clear();
    st.list_cursor = 0;
    st.list_scroll = 0;
    st.action_cursor = 0;
    st.result.clear();
    RefreshAll(st, svc);
}

void CycleChoice(DevRoomState& st, const DevRoomActionView& action, int delta,
                 const runtime::DevRoom& svc)
{
    if (action.id == kActChoiceFormation)
    {
        st.formation_choice =
            (st.formation_choice + delta + kFormationSlotCount) % kFormationSlotCount;
    }
    else if (action.id == kActChoiceTarget)
    {
        int count = svc.character_count != nullptr ? svc.character_count() : kDefaultCharacterSlots;
        if (count <= 0)
        {
            count = kDefaultCharacterSlots;
        }
        st.target_character = (st.target_character + delta + count) % count;
    }
    else
    {
        return;
    }
    const int action_cursor = st.action_cursor;
    RefreshSelection(st, svc);
    st.action_cursor =
        core::math::Clamp(action_cursor, 0, std::max(0, static_cast<int>(st.actions.size()) - 1));
}

static ActionResult PreviewEffect(const runtime::DevRoom& svc, const DevRoomRow& row)
{
    constexpr int kLevel = 3;
    constexpr std::int16_t kOriginX = 102;
    constexpr std::int16_t kTargetX = 200;
    constexpr std::int16_t kStageY = 120;
    if (row.synthetic)
    {
        const auto& aura = kPreviewAuras[static_cast<std::size_t>(row.id)];
        FieldEnvironment field{};
        field.region = SceneBattle;
        field.combatant_count = 1U;
        field.combatants[0] = {.screen_x = kTargetX,
                               .screen_y = kStageY,
                               .status_flags = aura.status,
                               .aura_flags =
                                   static_cast<std::uint16_t>(SceneAuraActive | aura.flags),
                               .form_or_stat_hint = aura.hint,
                               .surface = {},
                               .view_z = 0.0F};
        EmitSustainedBattleAuras(field, kLevel, 0U);
        return ActionResult::Close;
    }
    runtime::DevRoomAbility ability{};
    if (svc.ability == nullptr || !svc.ability(row.id, ability))
    {
        return ActionResult::Failed;
    }
    FeedbackEvent ev{};
    ev.cue = FeedbackCueID::SpellCast;
    ev.spell_id = static_cast<std::uint16_t>(ability.id);
    ev.power = static_cast<std::uint8_t>(ability.power);
    ev.element_mask = static_cast<std::uint16_t>(ability.element);
    ev.origin_x = kOriginX;
    ev.origin_y = kStageY;
    ev.screen_x = kTargetX;
    ev.screen_y = kStageY;
    DispatchVisualFeedbackEvent(ev, kLevel, kLevel);
    ev.cue = FeedbackCueID::SpellImpact;
    DispatchVisualFeedbackEvent(ev, kLevel, kLevel);
    return ActionResult::Close;
}

ActionResult ExecuteAction(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row,
                           const DevRoomActionView& action, OverlayState& ov)
{
    const int id = action.id;
    if (id == kActPreviewEffect)
    {
        return PreviewEffect(svc, row);
    }
    if (id == kActExtension)
    {
        return ExecuteExtensionAction(st, svc, row, ov);
    }
    if (id == kActCycleBattleReveal)
    {
        const auto* reveal = FindSetting("display.battle_occlusion_reveal");
        if (ov.cfg.host.settings == nullptr || !reveal || reveal->choices.empty())
        {
            st.result = "Settings unavailable.";
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
            return ActionResult::Failed;
        }
        auto& mode = ov.cfg.host.settings->battle_occlusion_reveal;
        const auto next = static_cast<std::size_t>(ChoiceIndexForValue(*reveal, mode) + 1);
        const auto& choice = reveal->choices[next % reveal->choices.size()];
        mode = choice.value;
        st.result = std::format("Battle occlusion reveal: {}", choice.label);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
        return ActionResult::Done;
    }
    bool ok = false;
    if (TryExecuteQueuedAction(st, svc, row, id, ok))
    {
        if (ok)
        {
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
            ui::detail::CloseAllMenus(ov);
            return ActionResult::Close;
        }
        st.result = "Action rejected. Enter the field first.";
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
        return ActionResult::Failed;
    }
    ok = ExecuteImmediateAction(st, svc, row, id);
    if (ok)
    {
        st.result = ActionSuccessMessage(id, row, svc);
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
        RefreshAll(st, svc);
        return ActionResult::Done;
    }
    st.result = "Action failed.";
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
    return ActionResult::Failed;
}

} // namespace ui::detail
