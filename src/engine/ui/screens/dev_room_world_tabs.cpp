#include "compat/psx/state/snapshot.h"
#include "engine/core/build_info.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/raii.h"
#include "engine/core/text/strings.h"
#include "engine/diagnostics/crash.h"
#ifdef ENHANCED_PK4
  #include "engine/modding/mod_catalog.h"
#endif
#include "engine/platform/audio/null_audio.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/dev_room_internal.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/toolkit/localization.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{
constexpr std::array kControls{
    "video.scene_preset",   "video.modern_lighting", "video.radiance_cascades",
    "video.modern_shadows", "video.soft_shadows",    "display.battle_occlusion_reveal",
    "video.water_effects",  "video.weather",         "video.widescreen",
    "video.ui_font",        "video.look_preset"};

bool NextSetting(OverlayState& ov, std::size_t index)
{
    auto* settings = ov.cfg.host.settings;
    const auto* spec = FindSetting(kControls[index]);
    if (!settings || !spec)
    {
        return false;
    }
    if (spec->get_bool && spec->set_bool)
    {
        spec->set_bool(*settings, !spec->get_bool(*settings));
    }
    else if (spec->get_int && spec->set_int && !spec->choices.empty())
    {
        const auto next =
            static_cast<std::size_t>(ChoiceIndexForValue(*spec, spec->get_int(*settings)) + 1);
        const auto& choice = spec->choices[next % spec->choices.size()];
        spec->set_int(*settings,
                      choice.config_name == "custom" ? spec->choices.front().value : choice.value);
    }
    else
    {
        return false;
    }
    ApplyOverlayRuntimeSettings(ov);
    return true;
}

std::string EffectCommand(const SandboxStage& stage, std::string_view name)
{
    const auto verb = stage.kind == SandboxKind::Aura           ? "aura"
                      : stage.kind == SandboxKind::EffectModule ? "bmagic"
                                                                : "spell";
    const auto arena = stage.kind == SandboxKind::Dummy ? std::string(kDummy.key)
                       : stage.encounter > 0 ? std::to_string(stage.encounter)
                                             : std::format("{}:{}", stage.area, stage.formation);
    return std::format("{} {} {} {}{}", verb, stage.effect, name, arena, stage.loop ? " loop" : "");
}

std::string StageCommand(const SandboxStage& stage)
{
    const auto* actor = std::ranges::find(kCasters, stage.caster, &SandboxCaster::id);
    const auto* name = actor == std::end(kCasters) ? "Leader" : actor->name;
    if (stage.kind == SandboxKind::Dummy && stage.effect < 0)
    {
        return std::format("stage {}", kDummy.key);
    }
    if (stage.dragon >= 0)
    {
        for (const auto& scene : kScenes)
        {
            if (scene.stage.dragon == stage.dragon)
            {
                return std::format("stage {}", scene.key);
            }
        }
    }
    if (stage.effect >= 0)
    {
        return EffectCommand(stage, name);
    }
    if (stage.encounter > 0)
    {
        return std::format("boss {}", stage.encounter);
    }
    if (stage.formation >= 0)
    {
        return std::format("formation {} {}", stage.area, stage.formation);
    }
    if (stage.caster >= 0)
    {
        return std::format("stage {}", name);
    }
    for (const auto& scene : kScenes)
    {
        if (stage.kind == scene.stage.kind && stage.area == scene.stage.area)
        {
            return std::format("stage {}", scene.key);
        }
    }
    return {};
}

std::string PreviewSetup(const SandboxStage& stage)
{
    if (stage.kind == SandboxKind::Dummy)
    {
        return "preview_area = 190";
    }
    if (stage.kind == SandboxKind::EffectModule)
    {
        return std::format("preview_bmagic = {}", stage.effect);
    }
    if (stage.kind == SandboxKind::Aura)
    {
        return std::format("preview_aura = {}", stage.effect);
    }
    if (stage.kind == SandboxKind::Ability && stage.effect > 0 && stage.effect != 151)
    {
        return std::format("preview_ability = {}", stage.effect);
    }
    if (stage.encounter > 0)
    {
        return std::format("preview_encounter = {}", stage.encounter);
    }
    if (stage.area >= 0)
    {
        return std::format("preview_area = {}", stage.area);
    }
    return stage.kind == SandboxKind::Menu ? "menu = 1" : "preview_room = 4";
}

std::string StageSetup(const SandboxStage& stage, std::uint64_t elapsed)
{
    // Simulator preview keys are mutually exclusive. Preserve the exact turn in the replay.
    const auto command = StageCommand(stage);
    return std::format("# devroom {}\n# --offscreen --mute --ui-open \"dev_room.{}@{}\"\n{}\n",
                       command, command, elapsed, PreviewSetup(stage));
}

std::string SimulationSuite(const SandboxStage& stage, std::uint64_t now)
{
    // The suite runner accepts save mutations and requests. The live turn
    // and its exact timing belong to the offscreen replay in setup.toml.
    std::string suite = "[[cases]]\nid = \"devroom\"\nsuite = \"devroom\"\nstart = \"snapshot\"\n"
                        "needs = [\"disc\", \"snapshot\"]\nunthrottled = true\n";
    // The limit counts from boot, including the wait for a compatible restore boundary.
    suite += std::format("frames = {}\n", std::max<std::uint64_t>(5000, now + 480));
    if (stage.encounter > 0)
    {
        suite += std::format("battle_group = {}\n", stage.encounter);
    }
    else if (stage.area >= 0)
    {
        suite += std::format("area = {}\n", stage.area);
    }
    else if (stage.kind == SandboxKind::Menu)
    {
        suite += "menu = 1\n";
    }
    if (stage.kind == SandboxKind::Ability && stage.effect > 0)
    {
        suite += std::format("magic = {}\n", stage.effect);
    }
    return suite;
}

bool CaptureLook(OverlayState& ov, const std::filesystem::path& path)
{
    constexpr int width = 1280;
    constexpr int height = 720;
    ApplyOverlayRuntimeSettings(ov);
    const core::memory::UniqueMalloc<unsigned char> pixels(
        platform::gfx::AllocCapturedPresentFrame(width, height));
    return pixels && platform::SaveRgb24PNG(path, {pixels.get(), width * height * 3}, width, 0, 0,
                                            width, height);
}
}

bool StageSandbox(OverlayState& ov, SandboxStage stage)
{
    auto& preview = ov.dev_room.preview;
    auto* machine = ov.cfg.host.machine;
    const auto* api = Sandbox(ov.cfg.host.game->dev_room);
    if (!api || !api->stage || !api->active || api->active() || !machine || AssistsLocked(ov))
    {
        ov.dev_room.result = "Return from the current stage first.";
        return false;
    }
    std::vector<std::uint8_t> bookmark;
    if (machine->Snapshot(bookmark) != psx::SnapshotError::Ok)
    {
        ov.dev_room.result = "No safe snapshot yet. Resume the field and retry.";
        return false;
    }
    if (!api->stage(stage))
    {
        ov.dev_room.result = "Check the actor, action and field state.";
        return false;
    }
    preview.started = machine->VSync();
    preview.stage = stage;
    preview.bookmark = std::move(bookmark);
    CloseAllMenus(ov);
    return true;
}

bool ReturnSandbox(OverlayState& ov)
{
    const auto* api = Sandbox(ov.cfg.host.game->dev_room);
    auto& preview = ov.dev_room.preview;
    auto* machine = ov.cfg.host.machine;
    if (!api || !api->active || !api->active() || !api->finish || !machine ||
        preview.bookmark.empty() ||
        machine->Restore(preview.bookmark, /*preserve_memcards=*/true) != psx::SnapshotError::Ok)
    {
        ov.dev_room.result = "No restorable bookmark at this frame.";
        return false;
    }
    api->finish();
    const auto& room = ov.cfg.host.game->dev_room;
    DevRoomHUDSnapshot hud{};
    if (room.hud_snapshot && room.hud_snapshot(hud))
    {
        core::Log::Info("dev", "Sandbox restored room {} cell {},{} at {}", hud.active_room_id,
                        hud.player_x, hud.player_y, machine->VSync());
    }
    DevRoomDiagnostics diagnostics{};
    if (room.diagnostics && room.diagnostics(diagnostics))
    {
        core::Log::Info("dev", "Sandbox restored actors={} party={}", diagnostics.actors_active,
                        diagnostics.party_size);
    }
    std::vector<std::uint8_t>{}.swap(preview.bookmark);
    preview.stage = {};
    ov.dev_room.actors.clear();
    ov.dev_room.enemies.clear();
    SyncRestoredRng(*machine, ov.cfg.host.settings, ov.cfg.host.vanilla);
    ClearRewindHistory(ov, machine->VSync());
    if (auto* reporter = ov.cfg.host.crash_reporter ? ov.cfg.host.crash_reporter() : nullptr)
    {
        reporter->MarkRestoredTimeline();
    }
    if (preview.comparison)
    {
        (void)CompareSandbox(ov);
    }
    else
    {
        ApplyOverlayRuntimeSettings(ov);
    }
    if (ov.cfg.host.audio)
    {
        ov.cfg.host.audio->Flush();
        ov.cfg.host.audio->ArmSmoothRamp();
    }
    CloseAllMenus(ov);
    return true;
}

bool CompareSandbox(OverlayState& ov)
{
    auto* settings = ov.cfg.host.settings;
    const auto* scene = FindSetting("video.scene_preset");
    if (!settings || !scene || !scene->set_int || AssistsLocked(ov))
    {
        return false;
    }
    auto& saved = ov.dev_room.preview.comparison;
    if (saved)
    {
        static_cast<VideoSettings&>(*settings) = *saved;
        saved.reset();
    }
    else
    {
        saved = *settings;
        scene->set_int(*settings, scene->get_int && scene->get_int(*settings) == 0 ? 3 : 0);
    }
    ApplyOverlayRuntimeSettings(ov);
    return true;
}

bool CaptureSandbox(OverlayState& ov, std::string_view name)
{
    auto* settings = ov.cfg.host.settings;
    const auto* scene = FindSetting("video.scene_preset");
    const auto& preview = ov.dev_room.preview;
    const auto* api = Sandbox(ov.cfg.host.game->dev_room);
    if (!settings || !ov.cfg.host.machine || !api || !api->active || !api->active() ||
        preview.bookmark.empty() || !scene || !scene->set_int || AssistsLocked(ov) ||
        OverlayDataDir(ov).empty() || !core::fs::IsSafeRelativePath(name) ||
        name.find_first_of("/\\") != std::string_view::npos)
    {
        return false;
    }
    const auto folder = OverlayDataDir(ov) / "screenshots" / name;
    const auto now = ov.cfg.host.machine->VSync();
    const auto spec = StageSetup(preview.stage, now > preview.started ? now - preview.started : 1);
    const auto write = [&folder](const char* file, const std::string& body)
    {
        const auto path = folder / file;
        return core::fs::EnsureParentDir(path) &&
               core::fs::WriteFileAtomic(
                   path, {reinterpret_cast<const std::uint8_t*>(body.data()), body.size()});
    };
    if (!write("setup.toml", spec) || !write("suite.toml", SimulationSuite(preview.stage, now)))
    {
        return false;
    }
    // Both presents sample the same game tick. Never toggle the process-wide vanilla lock.
    VideoSettings& video = *settings;
    const auto original = video;
    scene->set_int(*settings, 0);
    const bool reference = CaptureLook(ov, folder / "vanilla.png");
    video = preview.comparison.value_or(original);
    if (scene->get_int && scene->get_int(*settings) == 0)
    {
        scene->set_int(*settings, 3);
    }
    const bool enhanced = CaptureLook(ov, folder / "enhanced.png");
    video = original;
    ApplyOverlayRuntimeSettings(ov);
    return reference && enhanced;
}

void ReadSandboxControls(OverlayState& ov)
{
    auto& st = ov.dev_room;
    const auto* api = Sandbox(ov.cfg.host.game->dev_room);
    if (!api || !api->active || !api->active())
    {
        st.preview.bookmark.clear();
    }
    st.render_controls.clear();
    if (const auto* settings = ov.cfg.host.settings)
    {
        for (const auto* key : kControls)
        {
            const auto* spec = FindSetting(key);
            st.render_controls.push_back(std::format("{}   {}", spec ? spec->label : key,
                                                     FormatSettingValue(*settings, key)));
        }
    }
    st.sprite_packs.clear();
    st.active_extensions = 0;
#ifdef ENHANCED_PK4
    const auto& mods = ov.cfg.mods;
    if (!mods.count || !mods.lookup || !mods.enabled)
    {
        return;
    }
    const auto count = mods.count();
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto* pack = mods.lookup(i).pack;
        if (pack && (pack->textures || pack->media) && !pack->native && pack->scripts.empty() &&
            !modding::ListPackAssets(*pack, "media/sprite_extensions/").empty())
        {
            st.active_extensions += mods.enabled(i) ? 1U : 0U;
            st.sprite_packs.emplace_back(
                i, std::format("{}   {}", pack->name, mods.enabled(i) ? "Extended" : "Original"));
        }
    }
#endif
}

namespace
{
enum SandboxRow
{
    Session,
    Showcase,
    ActorStage,
    Render,
    Pack
};

void RefreshSandboxRows(DevRoomState& st, const DevRoom& svc)
{
    AppendRow(st, {.category = Session, .label = "Live session"});
    for (int id = 0; id < static_cast<int>(std::size(kScenes)); ++id)
    {
        const auto& scene = kScenes[id];
        if (scene.stage.kind == SandboxKind::Dummy && !CanStageDummy(svc))
        {
            continue;
        }
        AppendRow(st, {.id = id, .category = Showcase, .label = scene.label, .search = scene.key});
    }
    for (const auto& caster : kCasters)
    {
        if (caster.id >= 0)
        {
            AppendRow(st, {.id = caster.id,
                           .category = ActorStage,
                           .label = std::format("Character   {}", caster.name)});
        }
    }
    int id = 0;
    for (const auto& label : st.render_controls)
    {
        AppendRow(st, {.id = id++, .category = Render, .label = label});
    }
    for (const auto& [index, label] : st.sprite_packs)
    {
        AppendRow(st, {.id = static_cast<int>(index), .category = Pack, .label = label});
    }
}

void SelectSandboxRow(DevRoomState& st, const DevRoom& svc, const DevRoomRow& row)
{
    const bool active = !st.preview.bookmark.empty();
    st.details.push_back(row.label);
    switch (row.category)
    {
    case Session:
    {
        DevRoomDiagnostics diagnostics{};
        if (svc.diagnostics && svc.diagnostics(diagnostics))
        {
            st.details.push_back(std::format("Area {:03}   {} actors   BGM {}", diagnostics.area,
                                             diagnostics.actors_active, diagnostics.bgm));
        }
        const auto stats = platform::gfx::GetVideoStats();
        st.details.push_back(std::format("{:.2f} ms   {:.2f} ms draw   {}x", stats.frame_time_ms,
                                         stats.draw_time_ms, stats.internal_res));
        st.details.push_back(
            std::format("{} batches   {} triangles", stats.gpu_batches, stats.gpu_triangles));
        st.details.push_back(std::format("{} of {} sprite packs enabled", st.active_extensions,
                                         st.sprite_packs.size()));
        st.details.emplace_back("Training > Abilities for casts and attacks");
        st.details.emplace_back("Bestiary > Bosses or Enemies for fights");
        AddAction(st, kActReturn, "Return to bookmark", false, !active);
        AddAction(st, kActCompare,
                  st.preview.comparison ? "Restore scene" : "Compare Vanilla and HD");
        AddAction(st, kActRefill, "Refill battle HP and AP", false, !active);
        AddAction(st, kActCapture, "Capture pair and setup", false, !active);
        break;
    }
    case Render:
        AddAction(st, kActRender, "Next setting");
        break;
    case Pack:
        st.details.emplace_back("Changes the whole texture pack.");
        AddAction(st, kActPack, "Toggle sprite pack");
        break;
    default:
        st.details.emplace_back(active ? "Return to the bookmark before staging again."
                                       : "F10 opens the return and capture controls.");
        AddAction(st, kActStage, "Stage on disc", false, active);
        break;
    }
}

SandboxStage SelectedStage(const DevRoomState& st, const DevRoomRow& row)
{
    switch (static_cast<DevRoomTab>(st.tab))
    {
    case DevRoomTab::Battle:
        return kDummy.stage;
    case DevRoomTab::Bosses:
        return {SandboxKind::Battle, row.area, row.id};
    case DevRoomTab::Enemies:
        return {SandboxKind::Battle, row.area, -1, row.formation};
    case DevRoomTab::Abilities:
        return {row.module      ? SandboxKind::EffectModule
                : row.synthetic ? SandboxKind::Aura
                                : SandboxKind::Ability,
                st.preview.area,
                st.preview.formation >= 0 || st.encounters.empty()
                    ? -1
                    : st.encounters[static_cast<std::size_t>(st.preview.encounter)].id,
                st.preview.formation,
                kCasters[st.preview.caster].id,
                row.id,
                !row.synthetic && st.preview.loop};
    default:
        return row.category == ActorStage ? SandboxStage{SandboxKind::Field, 13, -1, -1, row.id}
                                          : kScenes[row.id].stage;
    }
}
}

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
    static constexpr std::array<std::pair<DevRoomTab, DevRoomRoom>, 17> kTabRooms{{
        {DevRoomTab::Sandbox, DevRoomRoom::Arena},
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
        return {static_cast<int>(DevRoomTab::Sandbox), static_cast<int>(DevRoomTab::Battle),
                static_cast<int>(DevRoomTab::Actors), static_cast<int>(DevRoomTab::Sprites),
                static_cast<int>(DevRoomTab::Flags)};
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
    row.search = row.search.empty() ? Lower(row.label) : Lower(row.label) + " " + row.search;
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
    constexpr int kDefaultEncounterSteps = 100;
    constexpr int kLabZennyPreset = 10000;
    constexpr int kHallHubArea = 190;
    constexpr int kHallHubX = 50;
    constexpr int kHallHubY = 40;
    runtime::DevRoomDiagnostics diag{};
    switch (id)
    {
    case kActBgmPrev:
    case kActBgmNext:
        ok = svc.diagnostics && svc.diagnostics(diag) && svc.set_bgm &&
             svc.set_bgm(runtime::CycleDevBgm(diag.bgm, id == kActBgmPrev ? -1 : 1));
        return true;
    case kActBgmStop:
        ok = svc.set_bgm != nullptr && svc.set_bgm(runtime::kDevBgmStop);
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
    static constexpr std::array<std::pair<DevRoomTab, RefreshTabRowsFn>, 16> kBuilders{{
        {DevRoomTab::Sandbox, RefreshSandboxRows},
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
    static constexpr std::array<std::pair<DevRoomTab, SelectTabRowFn>, 16> kSelectors{{
        {DevRoomTab::Sandbox, SelectSandboxRow},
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
    if (action.id == kActCaster)
    {
        constexpr int count = static_cast<int>(std::size(kCasters));
        st.preview.caster = (st.preview.caster + delta + count) % count;
    }
    else if (action.id == kActArena && !st.encounters.empty())
    {
        const int count = static_cast<int>(st.encounters.size());
        st.preview.area = -1;
        st.preview.formation = -1;
        st.preview.encounter = (st.preview.encounter + delta + count) % count;
    }
    else if (action.id == kActLoop)
    {
        st.preview.loop = !st.preview.loop;
    }
    else if (action.id == kActChoiceFormation)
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

ActionResult ExecuteAction(DevRoomState& st, const runtime::DevRoom& svc, const DevRoomRow& row,
                           const DevRoomActionView& action, OverlayState& ov)
{
    const int id = action.id;
    if (id == kActCastHere)
    {
        st.preview.area = row.area;
        st.preview.formation = row.formation;
        DevRoomOpenRoomAtTab(st, 0, static_cast<int>(DevRoomTab::Abilities), svc);
        return ActionResult::Done;
    }
    if (id == kActPreviewEffect || id == kActStage)
    {
        return StageSandbox(ov, SelectedStage(st, row)) ? ActionResult::Close
                                                        : ActionResult::Failed;
    }
    if (id == kActReturn)
    {
        return ReturnSandbox(ov) ? ActionResult::Close : ActionResult::Failed;
    }
    if (id == kActCompare || id == kActCapture || id == kActRefill || id == kActRender ||
        id == kActPack)
    {
        bool changed = false;
        const auto* api = Sandbox(svc);
        const auto index = static_cast<std::size_t>(row.id);
        switch (id)
        {
        case kActCompare:
            changed = CompareSandbox(ov);
            break;
        case kActCapture:
            changed = CaptureSandbox(ov, "devroom");
            break;
        case kActRefill:
            changed = api && api->refill && api->refill();
            break;
        case kActRender:
            changed = NextSetting(ov, index);
            break;
        case kActPack:
            changed = ov.cfg.mods.toggle && ov.cfg.mods.count && index < ov.cfg.mods.count() &&
                      ov.cfg.mods.toggle(index);
            break;
        default:
            break;
        }
        st.result = changed ? (id == kActCapture ? "Saved screenshots/devroom" : "Applied.")
                            : "Unavailable in this scene.";
        ReadSandboxControls(ov);
        RefreshAll(st, svc);
        return changed ? ActionResult::Done : ActionResult::Failed;
    }
    if (id == kActExtension)
    {
        return ExecuteExtensionAction(st, svc, row, ov);
    }
    if (id == kActCycleBattleReveal || id == kActLighting || id == kActLookPreset)
    {
        auto* settings = ov.cfg.host.settings;
        if (settings == nullptr)
        {
            st.result = "Settings unavailable.";
            ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
            return ActionResult::Failed;
        }
        if (id == kActLighting)
        {
            settings->modern_lighting = !settings->modern_lighting;
            st.result = settings->modern_lighting ? "Lighting on" : "Lighting off";
        }
        else
        {
            const bool look = id == kActLookPreset;
            const auto* spec =
                FindSetting(look ? "video.look_preset" : "display.battle_occlusion_reveal");
            if (!spec || spec->choices.empty())
            {
                st.result = "Settings unavailable.";
                ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
                return ActionResult::Failed;
            }
            const int current =
                look ? DetectLookPreset(*settings) : settings->battle_occlusion_reveal;
            const auto next = static_cast<std::size_t>(ChoiceIndexForValue(*spec, current) + 1);
            const auto count =
                look ? std::min(spec->choices.size(), static_cast<std::size_t>(LookPreset::Custom))
                     : spec->choices.size();
            const auto& choice = spec->choices[next % count];
            if (look)
            {
                ApplyLookPreset(*settings, choice.value);
            }
            else
            {
                settings->battle_occlusion_reveal = choice.value;
            }
            st.result =
                std::format("{}  {}", look ? "Preset" : "Battle occlusion reveal", choice.label);
        }
        ApplyOverlayRuntimeSettings(ov);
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
