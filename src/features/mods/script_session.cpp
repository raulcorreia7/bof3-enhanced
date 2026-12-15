#include "features/mods/script_session.h"

#include "base/hash.h"
#include "base/log.h"
#include "engine/localization.h"
#include "features/mods/mod_catalog.h"
#include "features/mods/mod_manager.h"
#include "features/mods/v1/manifest.h"
#include "features/mods/v1/records.h"
#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
using namespace modding::v1;

std::string Source(const ModPack& pack, const char* file)
{
    const auto it = pack.scripts.find(file);
    return it == pack.scripts.end() ? std::string{} : it->second;
}

MenuBindings BindMenu(ModManager& manager, std::size_t index)
{
    return {[&manager, index]() -> std::span<const Setting>
            { return manager.Items()[index].pack.mod.value().settings; },
            [&manager, index](std::size_t s) { return manager.SettingValue(index, s); },
            [&manager, index](std::size_t s, int value)
            { (void)manager.SetSetting(index, s, value); }, [&manager, index](std::string_view row)
            { return AppendSetting(manager.Items()[index].pack.mod.value(), row); }};
}

void Paint(const ui::Canvas& canvas, const DrawCommand& command)
{
    constexpr float kWidth = 1280.0F;
    constexpr float kHeight = 720.0F;
    constexpr unsigned kRed = 16;
    constexpr unsigned kGreen = 8;
    constexpr float kMaxFont = 96.0F;
    const auto safe = canvas.Frame().Safe();
    const float scale = std::min(safe.W() / kWidth, safe.H() / kHeight);
    const float x =
        safe.x0 + ((safe.W() - (kWidth * scale)) / 2.0F) + (static_cast<float>(command.x) * scale);
    const float y =
        safe.y0 + ((safe.H() - (kHeight * scale)) / 2.0F) + (static_cast<float>(command.y) * scale);
    const auto color = ui::Rgba32(static_cast<std::uint8_t>(command.color >> kRed),
                                  static_cast<std::uint8_t>(command.color >> kGreen),
                                  static_cast<std::uint8_t>(command.color), ui::kFullByte);
    const auto height = static_cast<float>(command.height);
    if (command.text.empty())
    {
        canvas.Fill({x, y, x + (static_cast<float>(command.width) * scale), y + (height * scale)},
                    color);
    }
    else
    {
        canvas.Text({x, y}, std::min(height, kMaxFont) * scale, color, command.text, false, true);
    }
}

std::uint32_t FallbackToastColor(std::string_view style) noexcept
{
    constexpr std::uint32_t kDangerRgb = 0xE06C75U;
    constexpr std::uint32_t kWarnRgb = 0xE5C07BU;
    constexpr std::uint32_t kSuccessRgb = 0x98C379U;
    if (style == "danger" || style == "error")
    {
        return kDangerRgb;
    }
    if (style == "warn" || style == "warning")
    {
        return kWarnRgb;
    }
    if (style == "success")
    {
        return kSuccessRgb;
    }
    return ui::kWhite;
}
}

RumbleOutput ScaleRumbleIntensity(float low, float high, std::uint32_t ms, int strength_percent,
                                  bool blocked) noexcept
{
    constexpr int kMaxStrength = 100;
    constexpr std::uint32_t kMaxDurationMs = 5000U;
    constexpr float kFullMotor = 65535.0F;
    if (blocked || strength_percent <= 0 || ms == 0U || !std::isfinite(low) || !std::isfinite(high))
    {
        return {};
    }
    const float scale = static_cast<float>(std::min(strength_percent, kMaxStrength)) /
                        static_cast<float>(kMaxStrength);
    const float clamped_low = std::clamp(low, 0.0F, 1.0F) * scale;
    const float clamped_high = std::clamp(high, 0.0F, 1.0F) * scale;
    const auto out_low = static_cast<std::uint16_t>(std::lround(clamped_low * kFullMotor));
    const auto out_high = static_cast<std::uint16_t>(std::lround(clamped_high * kFullMotor));
    return {out_low, out_high, std::min(ms, kMaxDurationMs)};
}

void ScriptSession::SetHostCallbacks(ScriptHostCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

ScriptSession::ScriptSession(const ScriptBridge& bridge,
                             std::shared_ptr<ui::LocalizationLayers> localization)
    : m_bridge(bridge), m_localization(std::move(localization)), m_specs(bridge.specs())
{
    for (const char* event :
         {"frame", "input", "shop.open", "damage", "steal", "settings.change", "menu.action"})
    {
        m_specs.push_back({.api = event, .kind = HookKind::Event});
    }
}

ScriptSession::~ScriptSession()
{
    if (m_localization != nullptr)
    {
        m_localization->SetScriptCatalog({});
    }
    m_bridge.bind(nullptr);
}

bool ScriptSession::Add(CModRuntime& next, ModManager& manager, std::size_t index,
                        std::uint32_t seed)
{
    auto& item = manager.Items()[index];
    const auto& pack = item.pack;
    if (!item.pack.mod)
    {
        return false;
    }
    auto& mod = *item.pack.mod;
    mod.settings.resize(mod.declared);
    const std::vector<std::string_view> grants(mod.grants.begin(), mod.grants.end());
    const std::vector<std::string_view> paths(mod.internals.begin(), mod.internals.end());
    const auto* old = m_runtime.FindVm(pack.id);
    const auto storage = old ? old->SerializeStorage() : std::string{};
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(pack.id.data());
    constexpr std::size_t kMiB = 1024UZ * 1024;
    const VmConfig config{
        .limits = {static_cast<std::size_t>(mod.heap_mb) * kMiB,
                   static_cast<std::uint32_t>(mod.interrupts)},
        .grants = {grants, !paths.empty() && !manager.NeedsConsent(index), paths},
        .specs = m_specs,
        .actions = this,
        .rng_seed = old ? old->RngState() : core::Fnv1a64({bytes, pack.id.size()}) ^ seed,
        .records = &m_bridge.records,
        .scripts = &pack.scripts,
        .storage = storage,
        .id = pack.id,
        .menu = BindMenu(manager, index),
        .lookup = [layers = m_localization](std::string_view key)
        { return layers != nullptr ? layers->Text(key, "") : std::string_view{}; },
        .valid_text = &ui::Localization::ValidEntry,
    };
    auto loaded = next.ReloadMod({pack.id, mod.version.value_or("0"), Source(pack, "control.luau"),
                                  Source(pack, "data.luau"), config});
    item.started = loaded.has_value() || next.FindVm(pack.id) != nullptr;
    if (!loaded)
    {
        mod.settings.resize(mod.declared);
        core::Log::Error("mods", "pack={} {} error={}", pack.id,
                         item.started ? "reload rejected" : "disabled on load", loaded.error());
        return false;
    }
    core::Log::Info("mods", "pack={} api=1 scripts={} status={}", pack.id, pack.scripts.size(),
                    old ? "reloaded" : "started");
    return true;
}

void ScriptSession::Load(ModManager& manager, std::uint32_t seed)
{
    m_bridge.bind(nullptr);
    if (AssistsLocked())
    {
        m_runtime.Clear();
        return;
    }
    CModRuntime next;
    for (const auto index : manager.LoadOrder())
    {
        Add(next, manager, index, seed);
    }
    m_runtime = std::move(next);
    PublishText(manager);
    if (m_runtime.ModCount() != 0 && !m_bridge.bind(&m_runtime))
    {
        core::Log::Error("mods", "could not install game script callbacks");
        m_runtime.Clear();
    }
}

void ScriptSession::Action(std::string_view id, std::size_t setting)
{
    if (auto* vm = m_runtime.FindVm(id))
    {
        if (!vm->Notify("menu.action", std::array{static_cast<std::int64_t>(setting)}, false))
        {
            core::Log::Warn("mods", "pack={} action rejected", id);
        }
    }
}

void ScriptSession::PublishText(const ModManager& manager) const
{
    ui::Localization::Catalog catalog;
    for (const auto index : manager.LoadOrder())
    {
        if (auto* vm = m_runtime.FindVm(manager.Items()[index].pack.id))
        {
            for (const auto& [key, value] : vm->Translations())
            {
                catalog[key] = value;
            }
        }
    }
    if (m_localization != nullptr)
    {
        m_localization->SetScriptCatalog(std::move(catalog));
    }
}

void ScriptSession::Changes(ModManager& manager)
{
    for (const auto& [index, s] : manager.TakeChanges())
    {
        if (auto* vm = m_runtime.FindVm(manager.Items()[index].pack.id))
        {
            if (!vm->Notify("settings.change", std::array{static_cast<std::int64_t>(s)}, false))
            {
                core::Log::Warn("mods", "setting change rejected");
            }
        }
    }
}

void ScriptSession::Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed)
{
    constexpr int kCheckInterval = 60;
    constexpr int kShop = 7;
    m_draw.clear();
    if (AssistsLocked())
    {
        return;
    }
    if (watch && m_tick % kCheckInterval == 0 &&
        manager.RefreshScripts([&](std::size_t index)
                               { return Add(m_runtime, manager, index, seed); }))
    {
        m_bridge.bind(&m_runtime);
        PublishText(manager);
    }
    Changes(manager);
    const std::int64_t pressed = buttons & ~m_buttons;
    const std::int64_t released = m_buttons & ~buttons;
    m_buttons = buttons;
    const int mode = m_bridge.records.command("mode", 0, 0, 0, 0, 0);
    if (mode == kShop && m_mode != mode)
    {
        (void)m_runtime.Notify("shop.open", {}, false);
    }
    m_mode = mode;
    (void)m_runtime.Notify(
        "frame", std::array{++m_tick, static_cast<std::int64_t>(buttons), pressed, released},
        false);
    if (pressed != 0 || released != 0)
    {
        (void)m_runtime.Notify(
            "input", std::array{static_cast<std::int64_t>(buttons), pressed, released}, false);
    }
}

void ScriptSession::Draw(const DrawCommand& command)
{
    constexpr std::size_t kDrawLimit = 256;
    if (m_draw.size() < kDrawLimit)
    {
        m_draw.push_back(command);
    }
}

void ScriptSession::Render(const ui::Canvas& canvas) const
{
    canvas.PushClipRect(canvas.Frame().Safe());
    for (const auto& command : m_draw)
    {
        Paint(canvas, command);
    }
    if (m_toast_until > m_tick)
    {
        constexpr int kX = 40;
        constexpr int kY = 630;
        constexpr int kSize = 22;
        Paint(canvas, {kX, kY, 0, kSize, m_toast_color, m_toast});
    }
    canvas.PopClipRect();
}

void ScriptSession::Message(std::string_view text)
{
    constexpr int kToastTicks = 180;
    m_toast = text;
    m_toast_color = ui::kWhite;
    m_toast_until = m_tick + kToastTicks;
}

void ScriptSession::Rumble(float low, float high, std::uint32_t ms)
{
    const int strength = m_callbacks.rumble_strength ? m_callbacks.rumble_strength() : 0;
    const RumbleOutput out = ScaleRumbleIntensity(low, high, ms, strength, AssistsLocked());
    if (m_callbacks.rumble && out.ms > 0U && (out.low > 0U || out.high > 0U))
    {
        m_callbacks.rumble(out.low, out.high, out.ms);
    }
}

void ScriptSession::PlaySe(int id)
{
    constexpr int kMaxSeId = 65535;
    if (!AssistsLocked() && id >= 0 && id <= kMaxSeId)
    {
        m_bridge.records.command("sfx", id, 0, 0, 0, 1);
    }
}

void ScriptSession::Toast(std::string_view text, std::string_view style)
{
    if (AssistsLocked())
    {
        return;
    }
    if (m_callbacks.toast)
    {
        m_callbacks.toast(text, style);
        return;
    }
    constexpr int kToastTicks = 180;
    m_toast = text;
    m_toast_color = FallbackToastColor(style);
    m_toast_until = m_tick + kToastTicks;
}

bool ScriptSession::AssistsLocked() const
{
    return m_callbacks.assists_locked && m_callbacks.assists_locked();
}

void ScriptSession::Log(modding::v1::LogSeverity severity, std::string_view message)
{
    switch (severity)
    {
    case modding::v1::LogSeverity::Error:
        core::Log::Error("mods", "{}", message);
        break;
    case modding::v1::LogSeverity::Warn:
        core::Log::Warn("mods", "{}", message);
        break;
    case modding::v1::LogSeverity::Info:
        core::Log::Info("mods", "{}", message);
        break;
    case modding::v1::LogSeverity::Debug:
        core::Log::Debug("mods", "{}", message);
        break;
    case modding::v1::LogSeverity::Trace:
        core::Log::Trace("mods", "{}", message);
        break;
    }
}

void ScriptSession::Cue(std::string_view id)
{
    constexpr int kConfirm = 5;
    constexpr int kCancel = 6;
    m_bridge.records.command("sfx", id == "cancel" ? kCancel : kConfirm, 0, 0, 0, 1);
}

bool ScriptSession::LevelLocked(int character) const
{
    return m_bridge.records.command("lock", character, 0, 0, 0, 0) != 0;
}

void ScriptSession::SetLevelLocked(int character, bool locked)
{
    m_bridge.records.command("lock", character, locked ? 1 : 0, 0, 0, 1);
}

void ScriptSession::RestoreParty(int hp_percent, int ap_percent)
{
    m_bridge.records.command("restore", hp_percent, ap_percent, 0, 0, 1);
}

void ScriptSession::GrantItem(int category, int item, int count)
{
    constexpr int kStack = 99;
    const int old = m_bridge.records.inventory(category, item, -1);
    if (old >= 0 && count > 0 && count <= kStack - old)
    {
        m_bridge.records.inventory(category, item, old + count);
    }
}

void ScriptSession::SetFlag(int flag, bool value)
{
    m_bridge.records.command("flag", flag, value ? 1 : 0, 0, 0, 1);
}

VictoryFacts ScriptSession::Victory() const
{
    return m_bridge.victory();
}
}
