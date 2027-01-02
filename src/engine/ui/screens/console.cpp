#include "engine/ui/screens/console.h"

#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/dev/console_registry.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/platform/video/video.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/dev_hud.h"
#include "engine/ui/screens/dev_room_internal.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{

constexpr float kFontPx = 14.0F;
constexpr float kConsoleHalf = 0.5F;
constexpr float kConsoleDouble = 2.0F;
constexpr float kConsoleMarginPx = 14.0F;
constexpr float kPadPx = 12.0F;
constexpr float kConsoleRadiusFrac = 0.4F;
constexpr float kConsoleHeightFrac = 0.62F;
constexpr float kLineStepFrac = 1.35F;
constexpr float kInputHeightFrac = 2.0F;
constexpr float kQuickBarHeightFrac = 1.9F;
constexpr float kHeaderHeightFrac = 1.8F;
constexpr float kConsoleFooterHeightFrac = 1.5F;
constexpr float kScrimAlpha = 0.55F;
constexpr float kConsolePanelAlpha = 0.96F;
constexpr float kGameQuickGapPx = 4.0F;
constexpr float kGameQuickPadPx = 6.0F;
constexpr float kConsoleGameGlyphBaseH = 12.0F;
constexpr std::size_t kLogTailBytes = 8192U;
constexpr std::size_t kMaxOutputLines = 64U;
constexpr std::size_t kQuickCmdCount = 6U;
constexpr std::size_t kMaxSearchResults = 24U;
constexpr std::size_t kMaxHintCandidates = 8U;
constexpr int kDecimalBase = 10;

constexpr Color4 kSuccessColor{0.48F, 0.85F, 0.54F, 1.0F};
constexpr Color4 kConsoleWarnColor{0.96F, 0.74F, 0.32F, 1.0F};

constexpr std::array<const char*, kQuickCmdCount> kQuickCmds = {
    "help", "status", "reload", "profiler", "clear", "close",
};

constexpr std::array<HintSpec, 4> kConsoleHints = {{
    {"Run", {NavKey::Confirm, NavKey::Count}},
    {"Close", {NavKey::Back, NavKey::Count}},
    {"Quick Cmd", {NavKey::Left, NavKey::Right}},
    {"Scroll", {NavKey::Up, NavKey::Down}},
}};

void PushEntry(ConsoleState& st, ConsoleSeverity severity, std::string text)
{
    st.entries.push_back(ConsoleLine{.severity = severity, .text = text});
    st.output.push_back(std::move(text));
    if (st.entries.size() > kMaxOutputLines)
    {
        st.entries.erase(st.entries.begin());
    }
    if (st.output.size() > kMaxOutputLines)
    {
        st.output.erase(st.output.begin());
    }
}

void FlushLines(ConsoleState& st, const std::vector<ConsoleLine>& lines)
{
    for (const ConsoleLine& line : lines)
    {
        PushEntry(st, line.severity, line.text);
    }
}

void ClearConsoleOutput(ConsoleState& st)
{
    st.entries.clear();
    st.output.clear();
    st.completion_hint.clear();
}

void AddLine(ConsoleCommandContext& ctx, ConsoleSeverity severity, std::string text)
{
    if (ctx.out != nullptr)
    {
        ctx.out->push_back(ConsoleLine{.severity = severity, .text = std::move(text)});
    }
}

[[nodiscard]] bool IsDevEnabled(const OverlayState& ov) noexcept
{
    return ov.cfg.host.settings != nullptr && ov.cfg.host.settings->developer_mode;
}

[[nodiscard]] std::vector<std::string> CompleteSettingPrefix(std::string_view prefix)
{
    const auto ids = MatchingSettingIds(prefix);
    std::vector<std::string> out;
    out.reserve(ids.size());
    for (const std::string_view id : ids)
    {
        out.emplace_back(id);
    }
    return out;
}

[[nodiscard]] std::vector<std::string> CompleteReloadCategory(std::string_view prefix)
{
    constexpr std::array<std::string_view, 6> kCats = {
        "all", "mods", "locales", "shaders", "textures", "game",
    };
    std::vector<std::string> out;
    for (const std::string_view cat : kCats)
    {
        if (prefix.empty() || core::string::StartsWithIgnoreCaseAscii(cat, prefix))
        {
            out.emplace_back(cat);
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::string> CompleteChoiceList(std::span<const std::string_view> items,
                                                          std::string_view prefix)
{
    std::vector<std::string> out;
    for (const std::string_view item : items)
    {
        if (prefix.empty() || core::string::StartsWithIgnoreCaseAscii(item, prefix))
        {
            out.emplace_back(item);
        }
    }
    return out;
}

void CmdGetSet(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr || ctx.args.size() < 2U)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "usage: get <id> | set <id> <value>");
        return;
    }
    const std::string_view id = ctx.args[1];
    const SettingSpec* spec = FindSetting(id);
    if (spec == nullptr)
    {
        AddLine(ctx, ConsoleSeverity::Error, std::format("unknown setting: {}", id));
        return;
    }
    if (core::string::EqualsIgnoreCaseAscii(ctx.args[0], "get"))
    {
        AddLine(
            ctx, ConsoleSeverity::Info,
            std::format("{} = {}", spec->id, FormatSettingValue(*ov.cfg.host.settings, spec->id)));
        return;
    }
    if (ui::detail::AssistsLocked(ov) && spec->vanilla_off)
    {
        AddLine(ctx, ConsoleSeverity::Warn,
                std::format("disabled in vanilla/hardcore mode: {}", spec->id));
        return;
    }
    constexpr std::size_t kSetMinArgs = 3U;
    std::string err;
    if (ctx.args.size() < kSetMinArgs ||
        !ApplySettingText(*ov.cfg.host.settings, spec->id, ctx.args[2], err))
    {
        AddLine(ctx, ConsoleSeverity::Error,
                err.empty() ? std::format("invalid value for {}", spec->id) : std::move(err));
        return;
    }
    ui::detail::SaveCurrentSettings(ov);
    AddLine(ctx, ConsoleSeverity::Success,
            std::format("{} = {}", spec->id, FormatSettingValue(*ov.cfg.host.settings, spec->id)));
}

void CmdFind(ConsoleCommandContext& ctx, OverlayState& ov)
{
    const auto matches = SearchSettingIds(ctx.raw_args);
    if (matches.empty())
    {
        AddLine(ctx, ConsoleSeverity::Info, "no matching settings");
        return;
    }
    const std::size_t shown = std::min(matches.size(), kMaxSearchResults);
    for (std::size_t i = 0U; i < shown; ++i)
    {
        const std::string_view id = matches[i];
        const std::string val = ov.cfg.host.settings != nullptr
                                    ? FormatSettingValue(*ov.cfg.host.settings, id)
                                    : std::string{};
        AddLine(ctx, ConsoleSeverity::Info,
                val.empty() ? std::string(id) : std::format("{} = {}", id, val));
    }
    if (matches.size() > shown)
    {
        AddLine(ctx, ConsoleSeverity::Info,
                std::format("... {} more (narrow query)", matches.size() - shown));
    }
}

std::optional<int> ParseDecimalInt(std::string_view text) noexcept
{
    int value = 0;
    const auto [ptr, ec] =
        std::from_chars(text.data(), text.data() + text.size(), value, kDecimalBase);
    if (ec != std::errc{} || ptr != text.data() + text.size())
    {
        return std::nullopt;
    }
    return value;
}

void CmdHUD(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    Settings& s = *ov.cfg.host.settings;
    if (ctx.args.size() < 2U)
    {
        ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::CycleMetricsHUD);
    }
    else
    {
        constexpr int kHUDModes = 3;
        const std::optional<int> mode = ParseDecimalInt(ctx.args[1]);
        if (!mode)
        {
            AddLine(ctx, ConsoleSeverity::Error, std::format("invalid hud mode: {}", ctx.args[1]));
            return;
        }
        s.metrics_hud_mode = core::math::Clamp(*mode, 0, kHUDModes - 1);
        ui::detail::SaveCurrentSettings(ov);
    }
    AddLine(ctx, ConsoleSeverity::Success,
            std::format("metrics_hud_mode = {}", s.metrics_hud_mode));
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
}

void CmdVRAM(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ov.cfg.host.settings == nullptr)
    {
        return;
    }
    ov.cfg.host.settings->debug_vram = !ov.cfg.host.settings->debug_vram;
    ui::detail::SaveCurrentSettings(ov);
    AddLine(ctx, ConsoleSeverity::Success,
            std::string("debug_vram = ") + (ov.cfg.host.settings->debug_vram ? "true" : "false"));
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
}

std::string_view LayerDebugModeName(platform::gfx::LayerIsolationDebugMode m) noexcept
{
    switch (m)
    {
    case platform::gfx::LayerIsolationDebugMode::Composite:
        return "composite";
    case platform::gfx::LayerIsolationDebugMode::WorldOnly:
        return "world";
    case platform::gfx::LayerIsolationDebugMode::GameUIOnly:
        return "ui";
    case platform::gfx::LayerIsolationDebugMode::TopFadeOnly:
        return "top";
    case platform::gfx::LayerIsolationDebugMode::Disabled:
        return "off";
    }
    return "composite";
}

std::optional<platform::gfx::LayerIsolationDebugMode>
ParseLayerDebugMode(std::string_view arg) noexcept
{
    if (arg == "composite")
    {
        return platform::gfx::LayerIsolationDebugMode::Composite;
    }
    if (arg == "world")
    {
        return platform::gfx::LayerIsolationDebugMode::WorldOnly;
    }
    if (arg == "ui")
    {
        return platform::gfx::LayerIsolationDebugMode::GameUIOnly;
    }
    if (arg == "top")
    {
        return platform::gfx::LayerIsolationDebugMode::TopFadeOnly;
    }
    if (arg == "off")
    {
        return platform::gfx::LayerIsolationDebugMode::Disabled;
    }
    return std::nullopt;
}

void CmdLayer(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ctx.args.size() < 2U)
    {
        AddLine(ctx, ConsoleSeverity::Info,
                std::format("layer = {}",
                            LayerDebugModeName(platform::gfx::GetLayerIsolationDebugMode())));
        return;
    }
    const auto next = ParseLayerDebugMode(core::string::LowerAscii(ctx.args[1]));
    if (!next)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "usage: layer [composite|world|ui|top|off]");
        return;
    }
    platform::gfx::SetLayerIsolationDebugMode(*next);
    AddLine(ctx, ConsoleSeverity::Success, std::format("layer = {}", LayerDebugModeName(*next)));
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Confirm);
}

void CmdStatus(ConsoleCommandContext& ctx, OverlayState& ov)
{
    const Settings* s = ov.cfg.host.settings;
    AddLine(ctx, ConsoleSeverity::Info,
            std::format("skin={} slot={} hud={} profiler={} inspector={}",
                        ov.skin_atlas.Loaded() ? "loaded" : "none", ov.active_slot,
                        s != nullptr ? s->metrics_hud_mode : 0,
                        ov.dev_hud.profiler_visible ? "on" : "off",
                        ov.dev_hud.inspector_visible ? "on" : "off"));
}

void CmdLog(ConsoleCommandContext& ctx, OverlayState& ov)
{
    const auto lvl = ctx.args.size() >= 2U ? core::Log::ParseLevel(ctx.args[1]) : std::nullopt;
    if (!lvl)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "log levels: error, warn, info, debug");
        return;
    }
    core::Log::SetLevel(*lvl);
    const std::string lower = core::string::LowerAscii(ctx.args[1]);
    if (ov.cfg.host.settings != nullptr)
    {
        ov.cfg.host.settings->log_level = lower;
        ui::detail::SaveCurrentSettings(ov);
    }
    AddLine(ctx, ConsoleSeverity::Success, "log.level = " + lower);
}

bool TryEnterDevRoomHall(const runtime::DevRoom& svc, OverlayState& ov)
{
    if (svc.enter_world_room != nullptr && svc.enter_world_room())
    {
        ui::detail::CloseAllMenus(ov);
        return true;
    }
    return false;
}

bool TryHandleDevRoomRoom(ConsoleCommandContext& ctx, const runtime::DevRoom& svc, OverlayState& ov)
{
    constexpr std::size_t kRoomArgIndex = 2U;
    if (ctx.args.size() <= kRoomArgIndex)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "usage: devroom room <id>");
        return true;
    }
    if (const std::optional<int> room_id = ParseDecimalInt(ctx.args[kRoomArgIndex]);
        room_id && svc.enter_room != nullptr && svc.enter_room(*room_id))
    {
        ui::detail::CloseAllMenus(ov);
        return true;
    }
    AddLine(ctx, ConsoleSeverity::Error, "Invalid or unavailable content room ID");
    return true;
}

bool TryHandleDevRoomHall(ConsoleCommandContext& ctx, const runtime::DevRoom& svc, OverlayState& ov)
{
    constexpr std::size_t kHallArgIndex = 2U;
    if (ctx.args.size() > kHallArgIndex)
    {
        if (const std::optional<int> room = ParseDecimalInt(ctx.args[kHallArgIndex]))
        {
            ui::detail::OpenDevRoom(ov, *room);
            return true;
        }
        AddLine(ctx, ConsoleSeverity::Error, "Invalid hall index");
        return true;
    }
    if (svc.return_to_hall != nullptr && svc.return_to_hall())
    {
        ui::detail::CloseAllMenus(ov);
        return true;
    }
    AddLine(ctx, ConsoleSeverity::Warn, "Already in Grand Hall or outside Dev Room");
    return true;
}

bool TryHandleDevRoomSub(ConsoleCommandContext& ctx, const runtime::DevRoom& svc, OverlayState& ov)
{
    const std::string sub =
        ctx.args.size() > 1U ? core::string::LowerAscii(ctx.args[1]) : std::string{};
    if (sub == "stage" || sub == "formation" || sub == "boss" || sub == "spell" || sub == "aura")
    {
        const auto stage = detail::ParseSandboxStage(ctx.raw_args);
        if (!stage || !detail::StageSandbox(ov, *stage))
        {
            AddLine(
                ctx, ConsoleSeverity::Error,
                stage
                    ? ov.dev_room.result
                    : "Use stage <scene>, boss <id>, spell|aura <id> [caster] [encounter] [loop]");
        }
        return true;
    }
    if (sub == "return" || sub == "compare" || sub == "capture" || sub == "refill")
    {
        const auto* api = Sandbox(svc);
        const bool ok = sub == "capture"
                            ? ctx.args.size() == 3 && detail::CaptureSandbox(ov, ctx.args[2])
                            : ctx.args.size() == 2 &&
                                  (sub == "return"    ? detail::ReturnSandbox(ov)
                                   : sub == "compare" ? detail::CompareSandbox(ov)
                                                      : api && api->refill && api->refill());
        AddLine(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error,
                ok ? "Sandbox action complete." : "Check arguments and active stage.");
        return true;
    }
    if (sub == "menu" || sub == "overlay")
    {
        ui::detail::OpenDevRoom(ov);
        return true;
    }
    if (sub == "exit" || sub == "leave")
    {
        if (svc.exit_world_room != nullptr && svc.exit_world_room())
        {
            ui::detail::CloseAllMenus(ov);
            return true;
        }
        AddLine(ctx, ConsoleSeverity::Warn, "Not inside the Dev Room hall");
        return true;
    }
    if (sub == "room")
    {
        return TryHandleDevRoomRoom(ctx, svc, ov);
    }
    if (sub == "hall")
    {
        return TryHandleDevRoomHall(ctx, svc, ov);
    }
    return false;
}

void CmdDevRoom(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (!IsDevEnabled(ov) || detail::AssistsLocked(ov) || ov.cfg.host.game == nullptr ||
        ov.cfg.host.game->dev_room.area_count == nullptr)
    {
        AddLine(ctx, ConsoleSeverity::Error, "Developer mode required");
        return;
    }
    const runtime::DevRoom& svc = ov.cfg.host.game->dev_room;
    if (TryHandleDevRoomSub(ctx, svc, ov))
    {
        return;
    }
    if (ctx.args.size() > 1)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "Unknown Dev Room command.");
        return;
    }
    if (TryEnterDevRoomHall(svc, ov))
    {
        return;
    }
    ui::detail::OpenDevRoom(ov);
}

void CmdMods(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ctx.args.size() >= 2U && core::string::LowerAscii(ctx.args[1]) == "reload")
    {
        if (ui::detail::AssistsLocked(ov))
        {
            AddLine(ctx, ConsoleSeverity::Warn, "disabled in vanilla/hardcore mode");
            return;
        }
        AddLine(ctx,
                ov.cfg.dev.console_mods_reload ? ConsoleSeverity::Success : ConsoleSeverity::Warn,
                ov.cfg.dev.console_mods_reload ? ov.cfg.dev.console_mods_reload()
                                               : std::string("mods reload unavailable"));
        return;
    }
    AddLine(ctx, ConsoleSeverity::Info,
            ov.cfg.dev.console_mods_list ? ov.cfg.dev.console_mods_list()
                                         : std::string("no script mods loaded"));
}

void CmdReload(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ui::detail::AssistsLocked(ov))
    {
        AddLine(ctx, ConsoleSeverity::Warn, "disabled in vanilla/hardcore mode");
        return;
    }
    const std::string_view target = ctx.args.size() >= 2U ? std::string_view(ctx.args[1]) : "all";
    if (!ov.cfg.dev.reload)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "hot reload unavailable");
        return;
    }
    const auto [ok, msg] = ov.cfg.dev.reload(target);
    AddLine(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error, msg);
    ui::detail::PlayUISfx(ov, ok ? runtime::SkinSfxID::Confirm : runtime::SkinSfxID::Error);
}

void CmdWatch(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (!ov.cfg.dev.watch_cmd)
    {
        AddLine(ctx, ConsoleSeverity::Warn, "watch controller unavailable");
        return;
    }
    AddLine(ctx, ConsoleSeverity::Info, ov.cfg.dev.watch_cmd(ctx.raw_args));
}

void CmdProfiler(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ctx.args.size() >= 2U)
    {
        const std::string sub = core::string::LowerAscii(ctx.args[1]);
        ov.dev_hud.profiler_visible = (sub == "on" || sub == "1" || sub == "true");
    }
    else
    {
        ov.dev_hud.profiler_visible = !ov.dev_hud.profiler_visible;
    }
    AddLine(ctx, ConsoleSeverity::Success,
            std::format("profiler = {}", ov.dev_hud.profiler_visible ? "on" : "off"));
}

bool TrySetInspectorTab(DevHUDState& hud, std::string_view arg) noexcept
{
    const std::string lower = core::string::LowerAscii(arg);
    if (lower == "frame")
    {
        hud.inspector_tab = DevInspectorTab::Frame;
    }
    else if (lower == "profiler")
    {
        hud.inspector_tab = DevInspectorTab::Profiler;
    }
    else if (lower == "entities")
    {
        hud.inspector_tab = DevInspectorTab::Entities;
    }
    else if (lower == "reloads")
    {
        hud.inspector_tab = DevInspectorTab::Reloads;
    }
    else
    {
        return false;
    }
    hud.inspector_visible = true;
    return true;
}

void CmdInspector(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ctx.args.size() >= 2U)
    {
        const std::string sub = core::string::LowerAscii(ctx.args[1]);
        if (sub == "on" || sub == "1" || sub == "true")
        {
            ov.dev_hud.inspector_visible = true;
        }
        else if (sub == "off" || sub == "0" || sub == "false")
        {
            ov.dev_hud.inspector_visible = false;
        }
        else if (!TrySetInspectorTab(ov.dev_hud, sub))
        {
            AddLine(ctx, ConsoleSeverity::Warn,
                    "usage: inspector [on|off|frame|profiler|entities|reloads]");
            return;
        }
    }
    else
    {
        ov.dev_hud.inspector_visible = !ov.dev_hud.inspector_visible;
    }
    AddLine(ctx, ConsoleSeverity::Success,
            std::format("inspector = {}", ov.dev_hud.inspector_visible ? "on" : "off"));
}

void CmdMetrics(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (ctx.args.size() >= 2U && core::string::LowerAscii(ctx.args[1]) == "reset")
    {
        if (ov.cfg.dev.metrics_reset)
        {
            ov.cfg.dev.metrics_reset();
            AddLine(ctx, ConsoleSeverity::Success, "metrics reset");
        }
        else
        {
            AddLine(ctx, ConsoleSeverity::Warn, "metrics reset unavailable");
        }
        return;
    }
    const MetricsSummary& s = ov.metrics.summary;
    AddLine(ctx, ConsoleSeverity::Info,
            std::format("fps={:.1f} avg={:.2f}ms p95={:.2f}ms p99={:.2f}ms max={:.2f}ms",
                        s.display_fps, s.avg_ms, s.p95_ms, s.p99_ms, s.max_ms));
}

void CmdLua(ConsoleCommandContext& ctx, OverlayState& ov)
{
    if (!IsDevEnabled(ov))
    {
        AddLine(ctx, ConsoleSeverity::Error, "Developer mode required");
        return;
    }
    if (ui::detail::AssistsLocked(ov))
    {
        AddLine(ctx, ConsoleSeverity::Warn, "disabled in vanilla/hardcore mode");
        return;
    }
    if (ctx.raw_args.empty())
    {
        AddLine(ctx, ConsoleSeverity::Warn, "usage: lua <code>");
        return;
    }
    if (!ov.cfg.dev.console_eval_lua)
    {
        AddLine(ctx, ConsoleSeverity::Error, "Luau REPL unavailable");
        return;
    }
    const auto [ok, text] = ov.cfg.dev.console_eval_lua(ctx.raw_args);
    AddLine(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error,
            ok ? text : ("error: " + text));
    ui::detail::PlayUISfx(ov, ok ? runtime::SkinSfxID::Decide : runtime::SkinSfxID::Error);
}

void CmdHelp(ConsoleCommandContext& ctx, const ConsoleRegistry& reg, OverlayState& ov)
{
    const auto help_lines =
        reg.FormatHelp(ctx.raw_args, IsDevEnabled(ov), ui::detail::AssistsLocked(ov));
    for (const ConsoleLine& line : help_lines)
    {
        AddLine(ctx, line.severity, line.text);
    }
    if (!ctx.raw_args.empty())
    {
        return;
    }
    std::string actions = "actions:";
    for (const ui::detail::OverlayCommandInfo& info : ui::detail::OverlayCommandCatalog())
    {
        if (info.radial_assignable || info.id == ui::detail::OverlayCommand::SoftReset)
        {
            actions += ' ';
            actions += info.name;
            actions += ',';
        }
    }
    if (actions.ends_with(','))
    {
        actions.pop_back();
    }
    AddLine(ctx, ConsoleSeverity::Info, std::move(actions));
}

void RegisterSettingCommands(ConsoleRegistry& reg, OverlayState& ov)
{
    reg.Register({"get", "get <id>", "Read a setting value", "settings", false, false,
                  CompleteSettingPrefix,
                  [&ov](ConsoleCommandContext& ctx) { CmdGetSet(ctx, ov); }});
    reg.Register({"set", "set <id> <value>", "Write a setting value", "settings", false, false,
                  CompleteSettingPrefix,
                  [&ov](ConsoleCommandContext& ctx) { CmdGetSet(ctx, ov); }});
    reg.Register({"find",
                  "find <query>",
                  "Search settings",
                  "settings",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdFind(ctx, ov); }});
}

void RegisterSettingAndHUDCommands(ConsoleRegistry& reg, OverlayState& ov)
{
    static constexpr std::array<std::string_view, 4> kLvls = {"error", "warn", "info", "debug"};
    reg.Register({"status",
                  "status",
                  "Print runtime status",
                  "core",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdStatus(ctx, ov); }});
    reg.Register({"hud",
                  "hud [0..2]",
                  "Cycle or set metrics HUD mode",
                  "core",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdHUD(ctx, ov); }});
    reg.Register({"vram",
                  "vram",
                  "Toggle debug VRAM overlay",
                  "core",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdVRAM(ctx, ov); }});
    static constexpr std::array<std::string_view, 5> kLayerModes = {
        "composite", "world", "ui", "top", "off",
    };
    reg.Register({"layer", "layer [composite|world|ui|top|off]",
                  "Inspect or disable Z-layer isolation", "core", false, false,
                  [](std::string_view p) { return CompleteChoiceList(kLayerModes, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdLayer(ctx, ov); }});
    reg.Register({"log", "log <error|warn|info|debug>", "Set log verbosity", "core", false, false,
                  [](std::string_view p) { return CompleteChoiceList(kLvls, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdLog(ctx, ov); }});
    RegisterSettingCommands(reg, ov);
    detail::RegisterSaveSharing(reg, ov);
}

void RegisterDevReloadAndHUDCommands(ConsoleRegistry& reg, OverlayState& ov)
{
    static constexpr std::array<std::string_view, 2> kOnOff = {"on", "off"};
    static constexpr std::array<std::string_view, 6> kInsp = {"on",       "off",      "frame",
                                                              "profiler", "entities", "reloads"};
    static constexpr std::array<std::string_view, 1> kReset = {"reset"};
    reg.Register({"reload", "reload [category]", "Trigger live hot reload", "dev", true, false,
                  CompleteReloadCategory,
                  [&ov](ConsoleCommandContext& ctx) { CmdReload(ctx, ov); }});
    reg.Register({"watch",
                  "watch [args]",
                  "Control file watch mode",
                  "dev",
                  true,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdWatch(ctx, ov); }});
    reg.Register({"profiler", "profiler [on|off]", "Toggle Profiler HUD", "dev", true, false,
                  [](std::string_view p) { return CompleteChoiceList(kOnOff, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdProfiler(ctx, ov); }});
    reg.Register({"inspector", "inspector [on|off|tab]", "Toggle Developer Inspector", "dev", true,
                  false, [](std::string_view p) { return CompleteChoiceList(kInsp, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdInspector(ctx, ov); }});
    reg.Register({"metrics", "metrics [reset]", "Print or reset metrics", "dev", true, false,
                  [](std::string_view p) { return CompleteChoiceList(kReset, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdMetrics(ctx, ov); }});
}

void RegisterDevAndModCommands(ConsoleRegistry& reg, OverlayState& ov)
{
    static constexpr std::array<std::string_view, 1> kModSub = {"reload"};
    reg.Register(
        {"devroom",
         "devroom [menu|exit|room|hall|stage|boss|spell|aura|compare|capture|refill|return]",
         "Open or warp to Dev Room",
         "dev",
         false,
         false,
         {},
         [&ov](ConsoleCommandContext& ctx) { CmdDevRoom(ctx, ov); }});
    reg.Register({"mods", "mods [reload]", "List or reload script mods", "mods", false, false,
                  [](std::string_view p) { return CompleteChoiceList(kModSub, p); },
                  [&ov](ConsoleCommandContext& ctx) { CmdMods(ctx, ov); }});
    reg.Register({"lua",
                  "lua <code>",
                  "Evaluate Luau REPL snippet",
                  "dev",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdLua(ctx, ov); }});
    reg.Register({"luau",
                  "luau <code>",
                  "Evaluate Luau REPL snippet",
                  "dev",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext& ctx) { CmdLua(ctx, ov); }});
    RegisterDevReloadAndHUDCommands(reg, ov);
}

void RegisterDynamicScriptCommands(ConsoleRegistry& reg, OverlayState& ov)
{
    if (!ov.cfg.dev.console_script_cmds)
    {
        return;
    }
    for (const auto& [name, help] : ov.cfg.dev.console_script_cmds())
    {
        if (reg.Find(name) != nullptr)
        {
            continue;
        }
        std::string cmd_name = name;
        reg.Register({name,
                      name,
                      help,
                      "mod",
                      false,
                      true,
                      {},
                      [&ov, cmd_name = std::move(cmd_name)](ConsoleCommandContext& ctx)
                      {
                          if (!ov.cfg.dev.console_script_cmd)
                          {
                              return;
                          }
                          const auto res = ov.cfg.dev.console_script_cmd(cmd_name, ctx.raw_args);
                          if (res && !res->empty())
                          {
                              AddLine(ctx, ConsoleSeverity::Info, *res);
                          }
                          ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Decide);
                      }});
    }
}

ConsoleRegistry BuildConsoleRegistry(ConsoleState& st, OverlayState& ov)
{
    ConsoleRegistry reg;
    reg.Register({"clear",
                  "clear",
                  "Clear console output",
                  "core",
                  false,
                  false,
                  {},
                  [&st](ConsoleCommandContext&) { ClearConsoleOutput(st); }});
    reg.Register({"close",
                  "close",
                  "Close developer console",
                  "core",
                  false,
                  false,
                  {},
                  [&ov](ConsoleCommandContext&)
                  { ui::detail::DispatchCommand(ov, ui::detail::OverlayCommand::Resume); }});
    RegisterSettingAndHUDCommands(reg, ov);
    RegisterDevAndModCommands(reg, ov);
    RegisterDynamicScriptCommands(reg, ov);
    reg.Register({"help",
                  "help [topic]",
                  "List commands and actions",
                  "core",
                  false,
                  false,
                  {},
                  [&reg, &ov](ConsoleCommandContext& ctx) { CmdHelp(ctx, reg, ov); }});
    return reg;
}

std::vector<ConsoleLine> CollectLines(const ConsoleState& st)
{
    std::vector<ConsoleLine> lines;
    std::string tail(kLogTailBytes, '\0');
    tail.resize(core::Log::CopyTailUnsafe(tail));
    for (std::size_t pos = 0U; pos < tail.size();)
    {
        const std::size_t nl = tail.find('\n', pos);
        const std::size_t end = nl == std::string::npos ? tail.size() : nl;
        if (end > pos)
        {
            lines.push_back(ConsoleLine{.severity = ConsoleSeverity::Info,
                                        .text = tail.substr(pos, end - pos)});
        }
        pos = nl == std::string::npos ? tail.size() : nl + 1U;
    }
    lines.insert(lines.end(), st.entries.begin(), st.entries.end());
    return lines;
}

Color4 SeverityColor(ConsoleSeverity severity, const ui::UITheme& ui_theme) noexcept
{
    switch (severity)
    {
    case ConsoleSeverity::Success:
        return kSuccessColor;
    case ConsoleSeverity::Warn:
        return kConsoleWarnColor;
    case ConsoleSeverity::Error:
        return ui_theme.danger;
    default:
        return ui_theme.text_primary;
    }
}

void HandleHistoryNav(ConsoleState& st, int dir)
{
    if (st.history.empty())
    {
        return;
    }
    const int n = static_cast<int>(st.history.size());
    const int initial = dir < 0 ? n - 1 : -1;
    st.history_cursor =
        st.history_cursor < 0 ? initial : core::math::Clamp(st.history_cursor + dir, 0, n);
    st.input = (st.history_cursor >= 0 && st.history_cursor < n)
                   ? st.history[static_cast<std::size_t>(st.history_cursor)]
                   : std::string{};
    st.completion_hint.clear();
}

void HandleTabComplete(ConsoleState& st, OverlayState& ov)
{
    const ConsoleRegistry reg = BuildConsoleRegistry(st, ov);
    const CompletionResult res =
        reg.Complete(st.input, IsDevEnabled(ov), ui::detail::AssistsLocked(ov));
    if (!res.completed.empty())
    {
        st.input = res.completed;
    }
    if (res.candidates.size() <= 1U)
    {
        st.completion_hint.clear();
        return;
    }
    std::string list;
    const std::size_t shown = std::min(res.candidates.size(), kMaxHintCandidates);
    for (std::size_t i = 0U; i < shown; ++i)
    {
        if (i > 0U)
        {
            list += "  ";
        }
        list += res.candidates[i];
    }
    if (res.candidates.size() > shown)
    {
        list += std::format("  (+{})", res.candidates.size() - shown);
    }
    st.completion_hint = list;
    PushEntry(st, ConsoleSeverity::Info, "matches: " + list);
}

void StepQuickFocus(ConsoleState& st, NavMask nav_fired, OverlayState& ov)
{
    const int h_dir = ((nav_fired & Bit(NavKey::Right)) != 0U ? 1 : 0) -
                      ((nav_fired & Bit(NavKey::Left)) != 0U ? 1 : 0);
    if (h_dir == 0)
    {
        return;
    }
    const int next =
        core::math::Clamp(st.quick_focus + h_dir, 0, static_cast<int>(kQuickCmdCount) - 1);
    if (next != st.quick_focus)
    {
        st.quick_focus = next;
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Move);
    }
}

void HandleConsoleNav(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                      OverlayState& ov)
{
    if (text_ev.up || text_ev.down)
    {
        HandleHistoryNav(st, text_ev.up ? -1 : 1);
    }
    if (text_ev.page_up || (nav_fired & Bit(NavKey::Up)) != 0U)
    {
        st.scroll += 1;
    }
    if (text_ev.page_down || (nav_fired & Bit(NavKey::Down)) != 0U)
    {
        st.scroll = std::max(0, st.scroll - 1);
    }
    StepQuickFocus(st, nav_fired, ov);
}

bool DrawConsoleLog(const Canvas& c, const ConsoleState& st, const Rect& log_box, float f,
                    const ui::UITheme& ui_theme)
{
    const std::vector<ConsoleLine> lines = CollectLines(st);
    const bool gs = ui_theme.HasGameStyle();
    const float line_f =
        gs ? (static_cast<float>(std::max(1, GamePixelScale(c))) * kConsoleGameGlyphBaseH) : f;
    const float step = line_f * (gs ? 1.15F : kLineStepFrac);
    const int vis = std::max(1, static_cast<int>(log_box.H() / step));
    const int end_idx =
        static_cast<int>(lines.size()) -
        core::math::Clamp(st.scroll, 0, std::max(0, static_cast<int>(lines.size()) - vis));
    c.PushClipRect(log_box, true);
    float y = log_box.y0;
    for (int i = std::max(0, end_idx - vis); i < end_idx; ++i)
    {
        const ConsoleLine& entry = lines[static_cast<std::size_t>(i)];
        const std::string fit = FitUIText(c, entry.text, line_f, log_box.W(), ui_theme);
        DrawUIText(c, {log_box.x0, y}, line_f, SeverityColor(entry.severity, ui_theme), 1.0F, fit,
                   ui_theme);
        y += step;
    }
    c.PopClipRect();
    return std::cmp_greater(lines.size(), vis);
}

float DrawQuickCmdGameItem(const Canvas& c, const Rect& quick_bar, float qx, float sf,
                           const char* label, bool sel, const ui::UITheme& ui_theme)
{
    const float cf = kConsoleGameGlyphBaseH * sf;
    const Vec2 sz = MeasureUIText(c, label, cf, ui_theme, true);
    const float pad_x = sf * kGameQuickPadPx;
    const Rect box{qx, quick_bar.y0, qx + sz.x + (pad_x * kConsoleDouble), quick_bar.y1};
    if (box.x1 > quick_bar.x1)
    {
        return quick_bar.x1 + 1.0F;
    }
    DrawGameSubBox(c, box, ui_theme, kConsolePanelAlpha, sel, false);
    DrawUIText(c, {box.x0 + pad_x, box.y0 + ((box.H() - sz.y) * kConsoleHalf)}, cf,
               sel ? ui_theme.accent : ui_theme.text_secondary, 1.0F, label, ui_theme, true, sel);
    if (sel)
    {
        c.Note(ProbeKind::Region, "focus", box);
    }
    return box.x1 + (sf * kGameQuickGapPx);
}

void DrawQuickCmdBar(const Canvas& c, const ConsoleState& st, const Rect& quick_bar, float f,
                     const ui::UITheme& ui_theme)
{
    constexpr float kQuickBorderPx = 1.5F;
    constexpr float kQuickConsoleRadiusFrac = 0.35F;
    const bool gs = ui_theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(c));
    float qx = quick_bar.x0;
    for (std::size_t i = 0U; i < kQuickCmdCount && qx <= quick_bar.x1; ++i)
    {
        const bool sel = std::cmp_equal(i, st.quick_focus);
        if (gs)
        {
            qx = DrawQuickCmdGameItem(c, quick_bar, qx, sf, kQuickCmds[i], sel, ui_theme);
            continue;
        }
        const Rect pill = DrawPillBadge(c, {qx, quick_bar.y0}, kQuickCmds[i], f,
                                        sel ? ui_theme.card_active : ui_theme.card,
                                        sel ? ui_theme.accent : ui_theme.text_secondary, 1.0F);
        if (sel)
        {
            c.Border(pill, Color(ui_theme.accent), kQuickBorderPx, f * kQuickConsoleRadiusFrac);
            c.Note(ProbeKind::Region, "focus", pill);
        }
        qx = pill.x1 + (f * kConsoleHalf);
    }
}

bool AppendTypedChars(ConsoleState& st, std::string_view text)
{
    constexpr unsigned char kAsciiPrintableMin = 0x20U;
    for (const char ch : text)
    {
        if (ch == '`' || ch == '~')
        {
            return true;
        }
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            st.input.push_back(ch);
            st.completion_hint.clear();
        }
    }
    return false;
}

void DrawConsoleInputBox(const Canvas& c, const ConsoleState& st, const Rect& input_box, float f,
                         float radius, const ui::UITheme& ui_theme)
{
    DrawUIBox(c, input_box, ui_theme, kConsolePanelAlpha, radius * kConsoleHalf, true);
    const std::string prompt = "> " + st.input + "_";
    const float inner_w = input_box.W() - f;
    const std::string fit_p = FitUIText(c, prompt, f, inner_w, ui_theme);
    const float py =
        input_box.y0 + ((input_box.H() - MeasureUIText(c, fit_p, f, ui_theme).y) * kConsoleHalf);
    DrawUIText(c, {input_box.x0 + (f * kConsoleHalf), py}, f, ui_theme.text_primary, 1.0F, fit_p,
               ui_theme);
    if (!st.completion_hint.empty())
    {
        const float used = MeasureUIText(c, fit_p, f, ui_theme).x + f;
        const float rem = inner_w - used;
        constexpr float kMinHintWidthEm = 4.0F;
        if (rem > f * kMinHintWidthEm)
        {
            const std::string hint = FitUIText(c, "[" + st.completion_hint + "]", f, rem, ui_theme);
            DrawUIText(c, {input_box.x0 + (f * kConsoleHalf) + used, py}, f, ui_theme.text_muted,
                       1.0F, hint, ui_theme);
        }
    }
}

std::optional<SandboxStage> NamedSandboxStage(std::string_view name)
{
    for (const auto& scene : detail::kScenes)
    {
        if (core::string::EqualsIgnoreCaseAscii(name, scene.key))
        {
            return scene.stage;
        }
    }
    for (const auto& caster : detail::kCasters)
    {
        if (caster.id >= 0 && core::string::EqualsIgnoreCaseAscii(name, caster.name))
        {
            return SandboxStage{SandboxKind::Field, 13, -1, -1, caster.id};
        }
    }
    return {};
}

std::optional<SandboxStage> ParseSandboxEffect(std::string_view action, int id,
                                               std::span<const std::string_view> args)
{
    const bool loop = action == "spell" && args.back() == "loop";
    if (loop)
    {
        args = args.first(args.size() - 1);
    }
    if (args.size() > 4)
    {
        return {};
    }
    SandboxStage stage{action == "spell" ? SandboxKind::Ability : SandboxKind::Aura,
                       -1,
                       47,
                       -1,
                       kSandboxParty,
                       id,
                       loop};
    if (args.size() == 4 && action == "spell" &&
        core::string::EqualsIgnoreCaseAscii(args[3], detail::kDummy.key))
    {
        stage.kind = SandboxKind::Dummy;
        stage.encounter = -1;
    }
    else if (args.size() == 4)
    {
        const std::string_view arena = args[3];
        const auto separator = arena.find(':');
        const auto index = ParseDecimalInt(arena.substr(0, separator));
        if (!index || *index < 0)
        {
            return {};
        }
        if (separator == std::string_view::npos)
        {
            stage.encounter = *index;
        }
        else
        {
            stage.encounter = -1;
            stage.area = *index;
            stage.formation = ParseDecimalInt(arena.substr(separator + 1)).value_or(-1);
        }
    }
    const auto name = args.size() > 2 ? args[2] : "Leader";
    for (const auto& caster : detail::kCasters)
    {
        if (core::string::EqualsIgnoreCaseAscii(name, caster.name))
        {
            stage.caster = caster.id;
            return stage;
        }
    }
    return {};
}

} // namespace

std::optional<SandboxStage> detail::ParseSandboxStage(std::string_view text)
{
    auto args = core::string::SplitTrimmed(text, ' ');
    if (args.size() < 2)
    {
        return {};
    }
    const auto action = core::string::LowerAscii(args.front());
    if (action == "stage" && args.size() == 2)
    {
        return NamedSandboxStage(args[1]);
    }
    const auto id = ParseDecimalInt(args[1]);
    if (!id || *id < 0)
    {
        return {};
    }
    if (action == "boss" && args.size() == 2 && *id > 0)
    {
        return SandboxStage{SandboxKind::Battle, -1, *id};
    }
    if (action == "formation" && args.size() == 3)
    {
        return SandboxStage{SandboxKind::Battle, *id, -1, ParseDecimalInt(args[2]).value_or(-1)};
    }
    if (action != "spell" && action != "aura")
    {
        return {};
    }
    return ParseSandboxEffect(action, *id, args);
}

void ExecuteConsoleCommand(ConsoleState& st, std::string_view raw_line, OverlayState& ov)
{
    const auto tokens = ConsoleRegistry::Tokenize(raw_line);
    if (tokens.empty())
    {
        return;
    }
    PushEntry(st, ConsoleSeverity::Info, "> " + std::string(raw_line));
    ConsoleRegistry reg = BuildConsoleRegistry(st, ov);
    const std::string cmd = core::string::LowerAscii(tokens[0]);
    if (reg.Find(cmd) != nullptr)
    {
        std::vector<ConsoleLine> out;
        ConsoleCommandContext ctx{
            .args = {},
            .raw_args = {},
            .out = &out,
            .developer_mode = IsDevEnabled(ov),
            .vanilla = ui::detail::AssistsLocked(ov),
            .hardcore =
                ov.cfg.host.ra_hardcore || (ov.cfg.host.is_hardcore && ov.cfg.host.is_hardcore()),
        };
        (void)reg.Execute(raw_line, ctx);
        FlushLines(st, out);
        return;
    }
    if (const ui::detail::OverlayCommandInfo* info = ui::detail::FindOverlayCommand(cmd);
        info != nullptr)
    {
        if (ui::detail::AssistsLocked(ov) && info->vanilla_disabled)
        {
            PushEntry(st, ConsoleSeverity::Warn, "disabled in vanilla/hardcore mode: " + cmd);
        }
        else
        {
            ui::detail::DispatchCommand(ov, info->id);
            PushEntry(st, ConsoleSeverity::Success, "ran: " + std::string(info->label));
        }
        ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Decide);
        return;
    }
    PushEntry(st, ConsoleSeverity::Error, "unknown command: " + cmd + " (try 'help')");
    ui::detail::PlayUISfx(ov, runtime::SkinSfxID::Error);
}

bool UpdateConsole(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov)
{
    if (text_ev.escape || (nav_fired & Bit(NavKey::Back)) != 0U ||
        AppendTypedChars(st, text_ev.text))
    {
        st.completion_hint.clear();
        return true;
    }
    if (text_ev.backspace && !st.input.empty())
    {
        st.input.pop_back();
        st.completion_hint.clear();
    }
    if (text_ev.tab)
    {
        HandleTabComplete(st, ov);
    }
    HandleConsoleNav(st, text_ev, nav_fired, ov);
    if (text_ev.enter)
    {
        const std::string cmd = std::exchange(st.input, {});
        st.history_cursor = -1;
        st.completion_hint.clear();
        if (!cmd.empty())
        {
            st.history.push_back(cmd);
            ExecuteConsoleCommand(st, cmd, ov);
        }
    }
    else if ((nav_fired & Bit(NavKey::Confirm)) != 0U)
    {
        ExecuteConsoleCommand(st, kQuickCmds[static_cast<std::size_t>(st.quick_focus)], ov);
    }
    return false;
}

void DrawConsoleFooter(const Canvas& c, const Rect& footer, float f, Device device, bool scrollable,
                       bool can_run, const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    const auto hints = std::span(kConsoleHints)
                           .first(scrollable ? kConsoleHints.size() : kConsoleHints.size() - 1U);
    const FooterHintBarSpec spec{.area = footer,
                                 .font = f,
                                 .hint_font = f,
                                 .status_font = f,
                                 .alpha = 1.0F,
                                 .pad = 0.0F,
                                 .hints = hints.subspan(can_run ? 0U : 1U),
                                 .status = {},
                                 .probe_name = {},
                                 .draw_box = false};
    DrawFooterHintBar(c, spec, device, bindings, ui_theme);
}

void DrawConsole(const Canvas& c, const ConsoleState& st, Device device,
                 const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    constexpr float kMinConsoleEm = 14.0F;
    constexpr float kGameTitleInsetPx = 16.0F;
    const UIFrame& fr = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float f = gs ? std::max(kConsoleGameGlyphBaseH, c.FontPx(kConsoleGameGlyphBaseH * 2.0F))
                       : c.FontPx(kFontPx);
    const float m = c.PxX(kConsoleMarginPx);
    const float pad = gs ? (sf * 10.0F) : c.PxY(kPadPx);
    const float radius = f * kConsoleRadiusFrac;
    const Rect safe = fr.Safe();
    const float h = std::max(f * kMinConsoleEm, safe.H() * kConsoleHeightFrac);
    const Rect panel{safe.x0 + m, safe.y0 + m, safe.x1 - m, std::min(safe.y1 - m, safe.y0 + m + h)};
    c.Fill(fr.Window(), Color(Color4{0.0F, 0.0F, 0.0F, kScrimAlpha}));
    DrawThemedPanel(c, panel, ui_theme, kConsolePanelAlpha, radius);
    c.Note(ProbeKind::Region, "console", panel);

    const float header_h = f * (gs ? 1.4F : kHeaderHeightFrac);
    const Rect header_rect{panel.x0 + pad, panel.y0 + pad, panel.x1 - pad,
                           panel.y0 + pad + header_h};
    DrawSectionHeader(c, header_rect, "Developer Console", f,
                      gs ? std::max(0.0F, (sf * kGameTitleInsetPx) - pad) : 0.0F, 1.0F, ui_theme,
                      true, false);

    const Rect footer{panel.x0 + pad, panel.y1 - pad - (f * kConsoleFooterHeightFrac),
                      panel.x1 - pad, panel.y1 - pad};
    const Rect quick_bar{panel.x0 + pad, footer.y0 - (f * kQuickBarHeightFrac), panel.x1 - pad,
                         footer.y0 - (pad * kConsoleHalf)};
    const Rect input_box{panel.x0 + pad,
                         quick_bar.y0 - (f * kInputHeightFrac) - (pad * kConsoleHalf),
                         panel.x1 - pad, quick_bar.y0 - (pad * kConsoleHalf)};
    const Rect log_box{panel.x0 + pad, panel.y0 + pad + header_h + (pad * kConsoleHalf),
                       panel.x1 - pad, input_box.y0 - (pad * kConsoleHalf)};

    const bool scrollable = DrawConsoleLog(c, st, log_box, f, ui_theme);
    DrawConsoleInputBox(c, st, input_box, f, radius, ui_theme);
    DrawQuickCmdBar(c, st, quick_bar, f, ui_theme);
    DrawConsoleFooter(c, footer, f, device, scrollable,
                      device != Device::Keyboard || !st.input.empty(), bindings, ui_theme);
}

} // namespace ui
