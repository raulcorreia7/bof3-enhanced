#include "engine/modding/script_session.h"

#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/text/strings.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/mod_manager.h"
#include "engine/modding/script/manifest.h"
#include "engine/modding/script/records.h"
#include "engine/modding/script/runtime.h"
#include "engine/modding/script/vm.h"
#include "engine/settings/video_settings.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/mod_ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding
{
using namespace runtime;

namespace
{
using namespace modding;

std::string Source(const ModPack& pack, const char* file)
{
    const auto it = pack.scripts.find(file);
    return it == pack.scripts.end() ? std::string{} : it->second;
}

std::string ControlSource(const ModPack& pack)
{
    std::string source = Source(pack, "control.luau");
    if (source.empty())
    {
        source = Source(pack, "mod.luau");
    }
    return source;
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

std::uint32_t PackRgb(std::uint32_t rgb, std::uint8_t alpha) noexcept
{
    constexpr unsigned kRed = 16U;
    constexpr unsigned kGreen = 8U;
    return runtime::PackModRgba32(static_cast<std::uint8_t>(rgb >> kRed),
                                  static_cast<std::uint8_t>(rgb >> kGreen),
                                  static_cast<std::uint8_t>(rgb), alpha);
}

void PaintRect(const runtime::IModCanvas& canvas, const DrawCommand& command, float x, float y,
               float w, float h, float scale, std::uint32_t color)
{
    constexpr float kMaxFont = 96.0F;
    if (command.text.empty())
    {
        canvas.Fill({x, y, x + w, y + h}, color, std::max(0.0F, command.rounding * scale));
        return;
    }
    canvas.Text({x, y}, std::min(static_cast<float>(command.height), kMaxFont) * scale, color,
                command.text, command.bold, command.outline);
}

void PaintShape(const runtime::IModCanvas& canvas, const DrawCommand& command, float x, float y,
                float w, float h, float x2, float y2, float x3, float y3, float scale,
                std::uint32_t color, int& clip_depth)
{
    constexpr float kMaxFont = 96.0F;
    switch (command.kind)
    {
    case DrawKind::Rect:
        PaintRect(canvas, command, x, y, w, h, scale, color);
        break;
    case DrawKind::Text:
        canvas.Text({x, y}, std::min(static_cast<float>(command.height), kMaxFont) * scale, color,
                    command.text, command.bold, command.outline);
        break;
    case DrawKind::Border:
        canvas.Border({x, y, x + w, y + h}, color, std::max(1.0F, command.thickness * scale),
                      std::max(0.0F, command.rounding * scale));
        break;
    case DrawKind::Gradient:
        canvas.FillMultiColor({x, y, x + w, y + h}, color, PackRgb(command.color2, command.alpha),
                              PackRgb(command.color3, command.alpha),
                              PackRgb(command.color4, command.alpha));
        break;
    case DrawKind::Line:
        canvas.Line({x, y}, {x2, y2}, color, std::max(1.0F, command.thickness * scale));
        break;
    case DrawKind::Circle:
        canvas.CircleFilled({x, y}, std::max(1.0F, static_cast<float>(command.width) * scale),
                            color);
        break;
    case DrawKind::Triangle:
        canvas.TriangleFilled({x, y}, {x2, y2}, {x3, y3}, color);
        break;
    case DrawKind::ClipPush:
        canvas.PushClipRect({x, y, x + w, y + h}, true);
        ++clip_depth;
        break;
    case DrawKind::ClipPop:
        if (clip_depth > 0)
        {
            canvas.PopClipRect();
            --clip_depth;
        }
        break;
    }
}

void Paint(const runtime::IModCanvas& canvas, const DrawCommand& command, int& clip_depth)
{
    constexpr float kWidth = 1280.0F;
    constexpr float kHeight = 720.0F;
    const auto safe = canvas.CanvasFrame().safe;
    const float scale = std::min(safe.W() / kWidth, safe.H() / kHeight);
    const float ox = safe.x0 + ((safe.W() - (kWidth * scale)) / 2.0F);
    const float oy = safe.y0 + ((safe.H() - (kHeight * scale)) / 2.0F);
    const float x = ox + (static_cast<float>(command.x) * scale);
    const float y = oy + (static_cast<float>(command.y) * scale);
    const float w = static_cast<float>(command.width) * scale;
    const float h = static_cast<float>(command.height) * scale;
    const float x2 = ox + (static_cast<float>(command.x2) * scale);
    const float y2 = oy + (static_cast<float>(command.y2) * scale);
    const float x3 = ox + (static_cast<float>(command.x3) * scale);
    const float y3 = oy + (static_cast<float>(command.y3) * scale);
    PaintShape(canvas, command, x, y, w, h, x2, y2, x3, y3, scale,
               PackRgb(command.color, command.alpha), clip_depth);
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
    return runtime::kModColorWhite;
}

void CopyResultText(std::string_view text, char* out, std::size_t cap) noexcept
{
    if (out == nullptr || cap == 0U)
    {
        return;
    }
    const std::size_t count = std::min(text.size(), cap - 1U);
    if (count > 0U)
    {
        std::memcpy(out, text.data(), count);
    }
    out[count] = '\0';
}

bool HasUnrestrictedCap(const Manifest& mod) noexcept
{
    return (mod.capabilities & static_cast<std::uint32_t>(Capability::Unrestricted)) != 0U;
}

std::filesystem::path StorageFilePath(const std::filesystem::path& dir, std::string_view id)
{
    if (dir.empty() || !ValidModID(id))
    {
        return {};
    }
    return dir / (std::string(id) + ".dat");
}

} // namespace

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

struct ScriptSession::Impl final : public modding::IModActions
{
    struct PackAssetSource
    {
        std::filesystem::path source_path;
        bool from_archive = false;
    };

    struct RegisteredDevRecord
    {
        std::string mod_id;
        int callback_id = 0;
        int tab = 0;
        std::string id;
        std::string label;
        std::string summary;
        std::string detail;
        std::string action_label;
    };

    struct RegisteredDevStation
    {
        ScriptSession::Impl* owner = nullptr;
        std::string mod_id;
        int callback_id = 0;
        int room = 0;
        int x = 0;
        int y = 0;
        std::string id;
        std::string label;
        std::string detail;
    };

    struct RegisteredConsoleCmd
    {
        std::string name;
        std::string help;
        std::string mod_id;
        int callback_id = 0;
    };

    struct KeyedToast
    {
        std::string key;
        std::string text;
        std::uint32_t color = 0xFFFFFFU;
        std::int64_t until = 0;
    };

    struct RetainedLayer
    {
        std::string mod_id;
        std::string layer_id;
        int z_order = 0;
        std::vector<modding::DrawCommand> commands;
    };

    struct ModExtensionSnapshot
    {
        std::vector<RegisteredDevRecord> records;
        std::vector<RegisteredDevStation> stations;
        std::vector<RegisteredConsoleCmd> cmds;
        std::vector<RetainedLayer> layers;
    };

    explicit Impl(const modding::ScriptBridge& bridge,
                  std::shared_ptr<runtime::IModLocalization> localization = nullptr);
    ~Impl() override;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void SetHostCallbacks(ScriptHostCallbacks callbacks);
    void Load(ModManager& manager, std::uint32_t seed);
    void Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed);
    void Action(std::string_view id, std::size_t setting);
    void Render(const runtime::IModCanvas& canvas) const;
    void SaveStorage() override;
    [[nodiscard]] std::vector<std::byte> SerializeModStorage() const;
    bool RestoreModStorage(std::span<const std::byte> blob);

    [[nodiscard]] PrototypeGraph* Prototypes() noexcept { return m_runtime.Prototypes(); }

    [[nodiscard]] const PrototypeGraph* Prototypes() const noexcept
    {
        return m_runtime.Prototypes();
    }

    [[nodiscard]] bool Visible() const
    {
        return !m_draw.empty() || !m_retained_layers.empty() || !m_toasts.empty();
    }

    [[nodiscard]] std::uint16_t ApplyInputOverrides(std::uint16_t raw_buttons) const noexcept;
    [[nodiscard]] std::optional<std::string> ExecuteConsoleCommand(std::string_view name,
                                                                   std::string_view args);
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> ConsoleCommands() const;
    [[nodiscard]] std::expected<std::string, std::string> EvalRepl(std::string_view code,
                                                                   bool developer_mode);

    [[nodiscard]] std::vector<modding::ModInfo> LoadedMods() const
    {
        return m_runtime.LoadedMods();
    }

    bool LevelLocked(int character) const override;
    void SetLevelLocked(int character, bool locked) override;
    void RestoreParty(int hp_percent, int ap_percent) override;
    void GrantItem(int category, int item, int count) override;
    void SetFlag(int flag, bool value) override;
    [[nodiscard]] modding::VictoryFacts Victory() const override;
    void Message(std::string_view text) override;
    void Log(modding::LogSeverity severity, std::string_view message) override;
    void Cue(std::string_view id) override;
    void Draw(const modding::DrawCommand& command) override;
    void Rumble(float low, float high, std::uint32_t ms) override;
    void PlaySe(int id) override;
    void Toast(std::string_view text, std::string_view style) override;
    void UpsertToast(std::string_view key, std::string_view text, std::string_view style,
                     int duration_ticks) override;
    void DismissToast(std::string_view key) override;
    void SetOverlayLayer(std::string_view mod_id, std::string_view layer_id, int z_order,
                         std::vector<modding::DrawCommand> commands) override;
    void ClearOverlayLayer(std::string_view mod_id, std::string_view layer_id) override;
    void ClearOverlayLayers(std::string_view mod_id) override;
    [[nodiscard]] bool AssistsLocked() const override;
    [[nodiscard]] modding::ViewportInfo Viewport() const override;
    [[nodiscard]] std::pair<float, float> MeasureText(std::string_view text, float size,
                                                      bool bold) const override;
    [[nodiscard]] std::optional<std::string> ReadAsset(std::string_view mod_id,
                                                       std::string_view path) const override;
    [[nodiscard]] std::optional<std::string> ReadAssetRange(std::string_view mod_id,
                                                            std::string_view path,
                                                            std::uint64_t offset,
                                                            std::size_t length) const override;
    [[nodiscard]] std::vector<std::string> ListAssets(std::string_view mod_id,
                                                      std::string_view prefix) const override;
    [[nodiscard]] std::optional<std::string> HostSettingGet(std::string_view id) const override;
    bool HostSettingSet(std::string_view id, std::string_view value) override;
    [[nodiscard]] std::vector<std::string> HostSettingList() const override;
    [[nodiscard]] modding::HostInfo GetHostInfo() const override;
    void SuppressInput(std::uint16_t mask) override;
    void InjectInput(std::uint16_t mask) override;
    bool RegisterDevRoomRecord(std::string_view mod_id, const modding::DevRoomRecordSpec& spec,
                               int callback_id) override;
    bool RegisterDevRoomStation(std::string_view mod_id, const modding::DevRoomStationSpec& spec,
                                int callback_id) override;
    bool RegisterConsoleCommand(std::string_view mod_id, std::string_view name,
                                std::string_view help, int callback_id) override;
    void RenderSetSpellRule(std::uint16_t module_id,
                            const modding::RenderSpellRuleSpec& rule) override;
    void RenderClearSpellRule(std::uint16_t module_id) override;
    void RenderClearSpellRules() override;
    void RenderSetGlowColors(const std::array<int, 4>& colors) override;
    [[nodiscard]] modding::RenderAtmosphereSpec RenderGetAtmosphere() const override;
    void RenderSetAtmosphereOverride(const modding::RenderAtmosphereSpec& patch) override;
    void RenderClearAtmosphereOverride() override;
    void RenderSetAreaAtmosphere(std::uint16_t area_id,
                                 const modding::RenderAtmosphereSpec& patch) override;
    void RenderClearAreaAtmosphere(std::uint16_t area_id) override;
    std::uint32_t RenderUpsertLight(const modding::RenderDynamicLightSpec& light) override;
    bool RenderRemoveLight(std::uint32_t id) override;
    void RenderClearLights() override;
    std::uint32_t RenderAddVRAMLightRule(const modding::RenderVRAMLightRuleSpec& rule) override;
    void RenderClearVRAMLightRules() override;
    void RenderSetMaterialProfile(std::string_view key,
                                  const modding::RenderMaterialSpec& mat) override;
    void RenderClearMaterialProfile(std::string_view key) override;
    void RenderClearMaterialProfiles() override;
    void RenderReloadOverrides() override;
    void WeatherSet(const modding::WeatherSpec& spec) override;
    void WeatherClear() override;
    [[nodiscard]] modding::WeatherSpec WeatherGet(std::uint16_t area_id) const override;
    void WeatherSetArea(std::uint16_t area_id, const modding::WeatherSpec& spec) override;
    void WeatherClearArea(std::uint16_t area_id) override;
    std::size_t ParticlesEmit(const modding::ParticleEmitSpec& spec) override;
    void ParticlesClear() override;
    [[nodiscard]] std::size_t ParticlesCount() const override;

    static int DevRecordCount(void* context);
    static bool DevRecordAt(void* context, int index, runtime::DevRoomExtensionRecord& out);
    static bool DevRecordInvoke(void* context, int record_index, char* result,
                                std::size_t result_cap);
    static int DevStationCount(void* context);
    static bool DevStationAt(void* context, int index, runtime::DevRoomWorldStation& out);
    static bool DevStationInvoke(void* context, char* result, std::size_t result_cap);

    void ClearExtensions();
    [[nodiscard]] ModExtensionSnapshot TakeModExtensions(std::string_view mod_id);
    void RestoreModExtensions(ModExtensionSnapshot snapshot);
    void ClearModExtensions(std::string_view mod_id);
    [[nodiscard]] std::string LoadStoredData(std::string_view id) const;
    void PublishText(const ModManager& manager) const;
    void Changes(ModManager& manager);
    bool Add(modding::ModScriptRuntime& next, ModManager& manager, std::size_t index,
             std::uint32_t seed);

    const modding::ScriptBridge& m_bridge;
    std::shared_ptr<runtime::IModLocalization> m_localization;
    ScriptHostCallbacks m_callbacks;
    std::vector<modding::HookSpec> m_specs;
    modding::ModScriptRuntime m_runtime;
    std::unique_ptr<modding::Vm> m_repl_vm;
    std::filesystem::path m_storage_dir;
    std::map<std::string, std::string, std::less<>> m_slot_storage;
    bool m_has_slot_storage = false;
    bool m_needs_full_reload = false;
    std::map<std::string, PackAssetSource, std::less<>> m_pack_assets;
    std::vector<RegisteredDevRecord> m_ext_records;
    std::deque<RegisteredDevStation> m_ext_stations;
    std::vector<RegisteredConsoleCmd> m_console_cmds;
    std::vector<RetainedLayer> m_retained_layers;
    runtime::DevRoomExtension m_dev_ext{};
    runtime::DevRoomWorldExtension m_dev_world_ext{};
    bool m_dev_ext_registered = false;
    bool m_dev_world_ext_registered = false;
    std::vector<modding::DrawCommand> m_draw;
    mutable modding::ViewportInfo m_last_viewport{};
    static constexpr std::uint32_t kDefaultToastRgb = 0xFFFFFFU;
    std::vector<KeyedToast> m_toasts;
    std::int64_t m_tick = 0;
    std::uint16_t m_buttons = 0;
    std::uint16_t m_suppress_mask = 0;
    std::uint16_t m_inject_mask = 0;
    int m_mode = -1;
};

void ScriptSession::Impl::SetHostCallbacks(ScriptHostCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

ScriptSession::Impl::Impl(const ScriptBridge& bridge,
                          std::shared_ptr<runtime::IModLocalization> localization)
    : m_bridge(bridge), m_localization(std::move(localization)), m_specs(bridge.specs())
{
    for (const char* event :
         {"frame", "input", "shop.open", "damage", "steal", "settings.change", "menu.action"})
    {
        m_specs.push_back({.api = event, .kind = HookKind::Event});
    }
    m_dev_ext = {
        .name = "Script Mods",
        .context = this,
        .count = &ScriptSession::Impl::DevRecordCount,
        .record = &ScriptSession::Impl::DevRecordAt,
    };
    m_dev_world_ext = {
        .name = "Script Mods",
        .context = this,
        .count = &ScriptSession::Impl::DevStationCount,
        .station = &ScriptSession::Impl::DevStationAt,
    };
}

ScriptSession::Impl::~Impl()
{
    SaveStorage();
    ClearExtensions();
    m_repl_vm.reset();
    if (m_localization != nullptr)
    {
        m_localization->SetScriptCatalog({});
    }
    m_bridge.bind(nullptr);
}

void ScriptSession::Impl::ClearExtensions()
{
    if (m_dev_ext_registered && m_callbacks.dev_room_unregister_ext)
    {
        m_callbacks.dev_room_unregister_ext(&m_dev_ext);
    }
    m_dev_ext_registered = false;
    if (m_dev_world_ext_registered && m_callbacks.dev_room_unregister_world_ext)
    {
        m_callbacks.dev_room_unregister_world_ext(&m_dev_world_ext);
    }
    m_dev_world_ext_registered = false;
    m_ext_records.clear();
    m_ext_stations.clear();
    m_console_cmds.clear();
    m_retained_layers.clear();
    m_toasts.clear();
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearAllRenderOverrides();
        m_callbacks.render_host->ClearAllWeatherOverrides();
    }
}

ScriptSession::Impl::ModExtensionSnapshot
ScriptSession::Impl::TakeModExtensions(std::string_view mod_id)
{
    ModExtensionSnapshot snap;
    for (auto& rec : m_ext_records)
    {
        if (rec.mod_id == mod_id)
        {
            snap.records.push_back(std::move(rec));
        }
    }
    std::erase_if(m_ext_records,
                  [mod_id](const RegisteredDevRecord& rec) { return rec.mod_id == mod_id; });

    for (auto& st : m_ext_stations)
    {
        if (st.mod_id == mod_id)
        {
            snap.stations.push_back(std::move(st));
        }
    }
    std::erase_if(m_ext_stations,
                  [mod_id](const RegisteredDevStation& st) { return st.mod_id == mod_id; });

    for (auto& cmd : m_console_cmds)
    {
        if (cmd.mod_id == mod_id)
        {
            snap.cmds.push_back(std::move(cmd));
        }
    }
    std::erase_if(m_console_cmds,
                  [mod_id](const RegisteredConsoleCmd& cmd) { return cmd.mod_id == mod_id; });

    for (auto& layer : m_retained_layers)
    {
        if (layer.mod_id == mod_id)
        {
            snap.layers.push_back(std::move(layer));
        }
    }
    std::erase_if(m_retained_layers,
                  [mod_id](const RetainedLayer& layer) { return layer.mod_id == mod_id; });
    return snap;
}

void ScriptSession::Impl::ClearModExtensions(std::string_view mod_id)
{
    (void)TakeModExtensions(mod_id);
}

void ScriptSession::Impl::RestoreModExtensions(ModExtensionSnapshot snapshot)
{
    for (auto& rec : snapshot.records)
    {
        m_ext_records.push_back(std::move(rec));
    }
    for (auto& st : snapshot.stations)
    {
        st.owner = this;
        m_ext_stations.push_back(std::move(st));
    }
    for (auto& cmd : snapshot.cmds)
    {
        m_console_cmds.push_back(std::move(cmd));
    }
    for (auto& layer : snapshot.layers)
    {
        m_retained_layers.push_back(std::move(layer));
    }
    std::ranges::stable_sort(m_retained_layers, {}, &RetainedLayer::z_order);
}

std::string ScriptSession::Impl::LoadStoredData(std::string_view id) const
{
    if (m_has_slot_storage)
    {
        const auto it = m_slot_storage.find(id);
        return it == m_slot_storage.end() ? std::string{} : it->second;
    }
    const auto path = StorageFilePath(m_storage_dir, id);
    if (path.empty())
    {
        return {};
    }
    const auto bytes = core::fs::ReadFileBytes(path);
    if (!bytes)
    {
        return {};
    }
    return {reinterpret_cast<const char*>(bytes->data()), bytes->size()};
}

namespace
{
constexpr std::array<std::byte, 4> kSlotStorageMagic{std::byte{'M'}, std::byte{'S'}, std::byte{'T'},
                                                     std::byte{'R'}};
constexpr std::uint32_t kSlotStorageVersion = 1U;

void AppendBytes(std::vector<std::byte>& out, std::string_view text)
{
    core::endian::AppendLe(out, static_cast<std::uint32_t>(text.size()));
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    out.insert(out.end(), raw, raw + text.size());
}
} // namespace

std::vector<std::byte> ScriptSession::Impl::SerializeModStorage() const
{
    std::map<std::string, std::string, std::less<>> entries;
    for (const auto& info : m_runtime.LoadedMods())
    {
        const auto* vm = m_runtime.FindVm(info.id);
        if (vm == nullptr)
        {
            continue;
        }
        std::string encoded = vm->SerializeStorage();
        if (!encoded.empty())
        {
            entries.insert_or_assign(info.id, std::move(encoded));
        }
    }
    // Slot storage v1 uses 32-bit entry counts and string lengths.
    if (!std::in_range<std::uint32_t>(entries.size()))
    {
        return {};
    }
    std::vector<std::byte> out(kSlotStorageMagic.begin(), kSlotStorageMagic.end());
    core::endian::AppendLe(out, kSlotStorageVersion);
    core::endian::AppendLe(out, static_cast<std::uint32_t>(entries.size()));
    for (const auto& [id, data] : entries)
    {
        if (!std::in_range<std::uint32_t>(id.size()) || !std::in_range<std::uint32_t>(data.size()))
        {
            return {};
        }
        AppendBytes(out, id);
        AppendBytes(out, data);
    }
    return out;
}

bool ScriptSession::Impl::RestoreModStorage(std::span<const std::byte> blob)
{
    if (blob.empty())
    {
        m_has_slot_storage = false;
        m_slot_storage.clear();
        return true;
    }
    if (blob.size() < 12UZ ||
        std::memcmp(blob.data(), kSlotStorageMagic.data(), kSlotStorageMagic.size()) != 0)
    {
        return false;
    }
    core::endian::ByteReader reader(blob.subspan(kSlotStorageMagic.size()));
    std::uint32_t version = 0U;
    std::uint32_t count = 0U;
    if (!reader.ReadLe(version) || version != kSlotStorageVersion || !reader.ReadLe(count))
    {
        return false;
    }
    std::map<std::string, std::string, std::less<>> parsed;
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        std::string id;
        std::string data;
        if (!reader.ReadStringLe32(id) || !reader.ReadStringLe32(data))
        {
            return false;
        }
        parsed.insert_or_assign(std::move(id), std::move(data));
    }
    if (!reader.Empty())
    {
        return false;
    }
    m_has_slot_storage = true;
    m_slot_storage = std::move(parsed);
    for (const auto& info : m_runtime.LoadedMods())
    {
        auto* vm = m_runtime.FindVm(info.id);
        if (vm == nullptr)
        {
            continue;
        }
        const auto it = m_slot_storage.find(info.id);
        (void)vm->RestoreStorage(it == m_slot_storage.end() ? std::string_view{}
                                                            : std::string_view(it->second));
    }
    return true;
}

void ScriptSession::Impl::SaveStorage()
{
    if (m_has_slot_storage)
    {
        for (const auto& info : m_runtime.LoadedMods())
        {
            const auto* vm = m_runtime.FindVm(info.id);
            if (vm == nullptr)
            {
                continue;
            }
            const std::string encoded = vm->SerializeStorage();
            if (encoded.empty())
            {
                m_slot_storage.erase(info.id);
            }
            else
            {
                m_slot_storage.insert_or_assign(info.id, encoded);
            }
        }
        return;
    }
    if (m_storage_dir.empty())
    {
        return;
    }
    for (const auto& info : m_runtime.LoadedMods())
    {
        const auto* vm = m_runtime.FindVm(info.id);
        if (vm == nullptr)
        {
            continue;
        }
        const std::string encoded = vm->SerializeStorage();
        if (encoded.empty())
        {
            continue;
        }
        const auto path = StorageFilePath(m_storage_dir, info.id);
        if (path.empty())
        {
            continue;
        }
        std::string error;
        if (!core::fs::WriteFileAtomic(path, core::hash::AsBytes(encoded), &error))
        {
            core::Log::Warn("mods", "pack={} failed to save storage: {}", info.id, error);
        }
    }
}

struct GrantBacking
{
    std::vector<std::string_view> grants;
    std::vector<std::string_view> paths;
    std::string storage;
};

VmConfig MakeModVmConfig(const ModPack& pack, const Manifest& mod, const GrantBacking& stored,
                         bool allow_internals, std::uint64_t rng_seed,
                         const std::vector<HookSpec>& specs, IModActions* actions,
                         const ScriptBridge& bridge,
                         const std::shared_ptr<runtime::IModLocalization>& localization,
                         MenuBindings menu)
{
    constexpr std::size_t kMiB = 1024UZ * 1024;
    const auto heap =
        mod.heap_mb == 0 ? Limits::kUnlimited : static_cast<std::size_t>(mod.heap_mb) * kMiB;
    const bool unrestricted = allow_internals && HasUnrestrictedCap(mod);
    const int failure_limit = unrestricted ? 0 : Vm::kMaxFailures;
    const Limits limits =
        unrestricted
            ? Limits::Unblocked(heap, static_cast<std::uint32_t>(mod.interrupts), failure_limit)
            : Limits{
                  .heap_bytes = heap,
                  .interrupts = static_cast<std::uint32_t>(mod.interrupts),
                  .max_failures = failure_limit,
              };
    return VmConfig{
        .limits = limits,
        .grants = {stored.grants, !stored.paths.empty() && allow_internals, stored.paths},
        .specs = specs,
        .actions = actions,
        .rng_seed = rng_seed,
        .records = &bridge.records,
        .extended = bridge.extended,
        .scripts = &pack.scripts,
        .storage = stored.storage,
        .id = pack.id,
        .menu = std::move(menu),
        .lookup = [layers = localization](std::string_view key)
        { return layers != nullptr ? layers->Text(key, "") : std::string_view{}; },
        .valid_text = &runtime::ValidLocalizationEntryUi,
    };
}

ModLoadRequest MakeModLoadRequest(const ModPack& pack, const Manifest& mod, const VmConfig& config)
{
    return ModLoadRequest{
        .id = pack.id,
        .version = mod.version.value_or("0"),
        .control_source = ControlSource(pack),
        .settings_source = Source(pack, "settings.luau"),
        .data_source = Source(pack, "data.luau"),
        .data_updates_source = Source(pack, "data-updates.luau"),
        .data_final_fixes_source = Source(pack, "data-final-fixes.luau"),
        .config = config,
    };
}

bool ScriptSession::Impl::Add(ModScriptRuntime& next, ModManager& manager, std::size_t index,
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
    m_pack_assets[pack.id] = PackAssetSource{
        .source_path = pack.source_path,
        .from_archive = pack.from_archive,
    };
    const auto* old = m_runtime.FindVm(pack.id);
    const GrantBacking stored{
        .grants = {mod.grants.begin(), mod.grants.end()},
        .paths = {mod.internals.begin(), mod.internals.end()},
        .storage = old != nullptr ? old->SerializeStorage() : LoadStoredData(pack.id),
    };
    const std::uint64_t rng_seed =
        old != nullptr ? old->RngState() : core::hash::Fnv1a64(pack.id) ^ seed;
    const bool allow_internals = manager.UnrestrictedMods() || !manager.NeedsConsent(index);
    auto config = MakeModVmConfig(pack, mod, stored, allow_internals, rng_seed, m_specs, this,
                                  m_bridge, m_localization, BindMenu(manager, index));
    auto request = MakeModLoadRequest(pack, mod, config);
    if (next.NeedsFullReload(request))
    {
        m_needs_full_reload = true;
        return true;
    }
    ModExtensionSnapshot prev_extensions = TakeModExtensions(pack.id);
    auto loaded = next.ReloadMod(std::move(request));
    item.started = loaded.has_value() || next.FindVm(pack.id) != nullptr;
    if (!loaded)
    {
        ClearModExtensions(pack.id);
        if (item.started)
        {
            RestoreModExtensions(std::move(prev_extensions));
        }
        mod.settings.resize(mod.declared);
        core::Log::Error("mods", "pack={} {} error={}", pack.id,
                         item.started ? "reload rejected" : "disabled on load", loaded.error());
        return false;
    }
    core::Log::Info("mods", "pack={} api={} scripts={} status={}", pack.id, mod.api,
                    pack.scripts.size(), old != nullptr ? "reloaded" : "started");
    return true;
}

void MarkLoadedMods(ModManager& manager, const std::vector<std::size_t>& indices,
                    const ModScriptRuntime& next)
{
    for (const auto index : indices)
    {
        auto& item = manager.Items()[index];
        if (!item.pack.mod)
        {
            continue;
        }
        auto& mod = *item.pack.mod;
        item.started = next.FindVm(item.pack.id) != nullptr;
        if (!item.started)
        {
            mod.settings.resize(mod.declared);
            continue;
        }
        core::Log::Info("mods", "pack={} api={} scripts={} status=started", item.pack.id, mod.api,
                        item.pack.scripts.size());
    }
}

template <typename StorageFn, typename RegisterAssetFn>
void StageLoadRequests(ModManager& manager, const std::vector<std::size_t>& order,
                       std::uint32_t seed, const std::vector<HookSpec>& specs, IModActions* actions,
                       const ScriptBridge& bridge,
                       const std::shared_ptr<runtime::IModLocalization>& localization,
                       StorageFn&& load_storage, RegisterAssetFn&& register_asset,
                       std::vector<std::size_t>& indices, std::vector<GrantBacking>& backings,
                       std::vector<ModLoadRequest>& requests)
{
    for (const auto index : order)
    {
        auto& item = manager.Items()[index];
        if (!item.pack.mod)
        {
            continue;
        }
        auto& mod = *item.pack.mod;
        mod.settings.resize(mod.declared);
        register_asset(item.pack);
        backings.push_back(GrantBacking{
            .grants = {mod.grants.begin(), mod.grants.end()},
            .paths = {mod.internals.begin(), mod.internals.end()},
            .storage = load_storage(item.pack.id),
        });
        const bool allow_internals = manager.UnrestrictedMods() || !manager.NeedsConsent(index);
        const auto rng_seed = core::hash::Fnv1a64(item.pack.id) ^ seed;
        auto config =
            MakeModVmConfig(item.pack, mod, backings.back(), allow_internals, rng_seed, specs,
                            actions, bridge, localization, BindMenu(manager, index));
        indices.push_back(index);
        requests.push_back(MakeModLoadRequest(item.pack, mod, config));
    }
}

void ScriptSession::Impl::Load(ModManager& manager, std::uint32_t seed)
{
    SaveStorage();
    ClearExtensions();
    m_pack_assets.clear();
    m_storage_dir = manager.StorageDir();
    m_bridge.bind(nullptr);
    if (AssistsLocked())
    {
        m_runtime.Clear();
        return;
    }
    const auto order = manager.LoadOrder();
    std::vector<std::size_t> indices;
    std::vector<GrantBacking> backings;
    std::vector<ModLoadRequest> requests;
    indices.reserve(order.size());
    backings.reserve(order.size());
    requests.reserve(order.size());
    StageLoadRequests(
        manager, order, seed, m_specs, this, m_bridge, m_localization,
        [this](std::string_view id) { return LoadStoredData(id); },
        [this](const ModPack& pack)
        {
            m_pack_assets[pack.id] = PackAssetSource{
                .source_path = pack.source_path,
                .from_archive = pack.from_archive,
            };
        },
        indices, backings, requests);
    ModScriptRuntime next;
    for (const auto& err : next.LoadAll(std::move(requests)))
    {
        core::Log::Error("mods", "pack={} stage={} error={}", err.id, err.stage, err.message);
    }
    MarkLoadedMods(manager, indices, next);
    m_runtime = std::move(next);
    PublishText(manager);
    if (m_runtime.ModCount() != 0 && !m_bridge.bind(&m_runtime))
    {
        core::Log::Error("mods", "could not install game script callbacks");
        m_runtime.Clear();
    }
}

void ScriptSession::Impl::Action(std::string_view id, std::size_t setting)
{
    if (auto* vm = m_runtime.FindVm(id))
    {
        if (!vm->Notify("menu.action", std::array{static_cast<std::int64_t>(setting)}, false))
        {
            core::Log::Warn("mods", "pack={} action rejected", id);
        }
    }
}

void ScriptSession::Impl::PublishText(const ModManager& manager) const
{
    runtime::LocalizationCatalog catalog;
    for (const auto index : manager.LoadOrder())
    {
        if (auto* vm = m_runtime.FindVm(manager.Items()[index].pack.id))
        {
            for (const auto& [key, value] : vm->Translations())
            {
                catalog.emplace_back(key, value);
            }
        }
    }
    if (m_localization != nullptr)
    {
        m_localization->SetScriptCatalog(std::move(catalog));
    }
}

void ScriptSession::Impl::Changes(ModManager& manager)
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

void ScriptSession::Impl::Step(ModManager& manager, std::uint16_t buttons, bool watch,
                               std::uint32_t seed)
{
    constexpr int kCheckInterval = 60;
    constexpr int kShop = 7;
    m_draw.clear();
    m_suppress_mask = 0U;
    m_inject_mask = 0U;
    std::erase_if(m_toasts,
                  [tick = m_tick](const KeyedToast& toast) { return toast.until <= tick; });
    if (AssistsLocked())
    {
        return;
    }
    if (watch && m_tick % kCheckInterval == 0 &&
        manager.RefreshScripts([&](std::size_t index)
                               { return Add(m_runtime, manager, index, seed); }))
    {
        if (std::exchange(m_needs_full_reload, false))
        {
            Load(manager, seed);
        }
        else
        {
            m_bridge.bind(&m_runtime);
            PublishText(manager);
        }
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

std::uint16_t ScriptSession::Impl::ApplyInputOverrides(std::uint16_t raw_buttons) const noexcept
{
    if (AssistsLocked())
    {
        return raw_buttons;
    }
    return static_cast<std::uint16_t>((raw_buttons & ~m_suppress_mask) | m_inject_mask);
}

void ScriptSession::Impl::Draw(const DrawCommand& command)
{
    m_draw.push_back(command);
}

void ScriptSession::Impl::Render(const runtime::IModCanvas& canvas) const
{
    const auto fr = canvas.CanvasFrame();
    const auto safe = fr.safe;
    m_last_viewport = {
        .width = fr.size.x,
        .height = fr.size.y,
        .safe_x = safe.x0,
        .safe_y = safe.y0,
        .safe_w = safe.W(),
        .safe_h = safe.H(),
        .dpi = fr.dpi,
    };
    canvas.PushClipRect(safe);
    for (const auto& layer : m_retained_layers)
    {
        int layer_clip = 0;
        for (const auto& command : layer.commands)
        {
            Paint(canvas, command, layer_clip);
        }
        while (layer_clip > 0)
        {
            canvas.PopClipRect();
            --layer_clip;
        }
    }
    int clip_depth = 0;
    for (const auto& command : m_draw)
    {
        Paint(canvas, command, clip_depth);
    }
    while (clip_depth > 0)
    {
        canvas.PopClipRect();
        --clip_depth;
    }
    constexpr int kToastX = 40;
    constexpr int kToastBaseY = 630;
    constexpr int kToastStepY = 28;
    constexpr int kToastSize = 22;
    int toast_slot = 0;
    for (const auto& toast : m_toasts)
    {
        if (toast.until <= m_tick)
        {
            continue;
        }
        int toast_clip = 0;
        Paint(canvas,
              DrawCommand{.x = kToastX,
                          .y = kToastBaseY - (toast_slot * kToastStepY),
                          .width = 0,
                          .height = kToastSize,
                          .color = toast.color,
                          .text = toast.text,
                          .kind = DrawKind::Text},
              toast_clip);
        ++toast_slot;
    }
    canvas.PopClipRect();
}

void ScriptSession::Impl::Message(std::string_view text)
{
    constexpr int kToastTicks = 180;
    UpsertToast("__message__", text, "info", kToastTicks);
}

void ScriptSession::Impl::Rumble(float low, float high, std::uint32_t ms)
{
    const int strength = m_callbacks.rumble_strength ? m_callbacks.rumble_strength() : 0;
    const RumbleOutput out = ScaleRumbleIntensity(low, high, ms, strength, AssistsLocked());
    if (m_callbacks.rumble && out.ms > 0U && (out.low > 0U || out.high > 0U))
    {
        m_callbacks.rumble(out.low, out.high, out.ms);
    }
}

void ScriptSession::Impl::PlaySe(int id)
{
    constexpr int kMaxSeID = 65535;
    if (!AssistsLocked() && id >= 0 && id <= kMaxSeID)
    {
        m_bridge.records.command("se", id, 0, 0, 0, 1);
    }
}

void ScriptSession::Impl::Toast(std::string_view text, std::string_view style)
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
    UpsertToast("__toast__", text, style, kToastTicks);
}

void ScriptSession::Impl::UpsertToast(std::string_view key, std::string_view text,
                                      std::string_view style, int duration_ticks)
{
    if (AssistsLocked() || key.empty())
    {
        return;
    }
    constexpr int kDefaultToastTicks = 180;
    const int ttl = duration_ticks > 0 ? duration_ticks : kDefaultToastTicks;
    const std::uint32_t color = FallbackToastColor(style);
    const std::int64_t until = m_tick + ttl;
    for (auto& existing : m_toasts)
    {
        if (existing.key == key)
        {
            existing.text.assign(text);
            existing.color = color;
            existing.until = until;
            return;
        }
    }
    m_toasts.push_back(KeyedToast{
        .key = std::string(key),
        .text = std::string(text),
        .color = color,
        .until = until,
    });
}

void ScriptSession::Impl::DismissToast(std::string_view key)
{
    std::erase_if(m_toasts, [key](const KeyedToast& toast) { return toast.key == key; });
}

void ScriptSession::Impl::SetOverlayLayer(std::string_view mod_id, std::string_view layer_id,
                                          int z_order, std::vector<modding::DrawCommand> commands)
{
    if (AssistsLocked() || layer_id.empty())
    {
        return;
    }
    for (auto& existing : m_retained_layers)
    {
        if (existing.mod_id == mod_id && existing.layer_id == layer_id)
        {
            existing.z_order = z_order;
            existing.commands = std::move(commands);
            std::ranges::stable_sort(m_retained_layers, {}, &RetainedLayer::z_order);
            return;
        }
    }
    m_retained_layers.push_back(RetainedLayer{
        .mod_id = std::string(mod_id),
        .layer_id = std::string(layer_id),
        .z_order = z_order,
        .commands = std::move(commands),
    });
    std::ranges::stable_sort(m_retained_layers, {}, &RetainedLayer::z_order);
}

void ScriptSession::Impl::ClearOverlayLayer(std::string_view mod_id, std::string_view layer_id)
{
    std::erase_if(m_retained_layers, [mod_id, layer_id](const RetainedLayer& layer)
                  { return layer.mod_id == mod_id && layer.layer_id == layer_id; });
}

void ScriptSession::Impl::ClearOverlayLayers(std::string_view mod_id)
{
    std::erase_if(m_retained_layers,
                  [mod_id](const RetainedLayer& layer) { return layer.mod_id == mod_id; });
}

bool ScriptSession::Impl::AssistsLocked() const
{
    return m_callbacks.assists_locked && m_callbacks.assists_locked();
}

ViewportInfo ScriptSession::Impl::Viewport() const
{
    if (m_callbacks.viewport)
    {
        return m_callbacks.viewport();
    }
    return m_last_viewport;
}

std::pair<float, float> ScriptSession::Impl::MeasureText(std::string_view text, float size,
                                                         bool bold) const
{
    if (m_callbacks.measure_text)
    {
        return m_callbacks.measure_text(text, size, bold);
    }
    constexpr float kApproxGlyphRatio = 0.55F;
    return {static_cast<float>(text.size()) * size * kApproxGlyphRatio, size};
}

std::optional<std::string> ScriptSession::Impl::ReadAsset(std::string_view mod_id,
                                                          std::string_view path) const
{
    return ReadAssetRange(mod_id, path, 0, Limits::kUnlimited);
}

std::optional<std::string> ScriptSession::Impl::ReadAssetRange(std::string_view mod_id,
                                                               std::string_view path,
                                                               std::uint64_t offset,
                                                               std::size_t length) const
{
    const auto it = m_pack_assets.find(mod_id);
    if (it == m_pack_assets.end())
    {
        return std::nullopt;
    }
    ModPack pack;
    pack.source_path = it->second.source_path;
    pack.from_archive = it->second.from_archive;
    const auto size = PackAssetSize(pack, path);
    if (!size || offset > *size)
    {
        return std::nullopt;
    }
    const auto count = std::min<std::uint64_t>(*size - offset, length);
    if (count > std::string{}.max_size())
    {
        return std::nullopt;
    }
    std::string data(static_cast<std::size_t>(count), '\0');
    if (ReadPackAssetAt(pack, path, offset, std::as_writable_bytes(std::span(data))) != count)
    {
        return std::nullopt;
    }
    return data;
}

std::vector<std::string> ScriptSession::Impl::ListAssets(std::string_view mod_id,
                                                         std::string_view prefix) const
{
    const auto it = m_pack_assets.find(mod_id);
    if (it == m_pack_assets.end())
    {
        return {};
    }
    ModPack stub;
    stub.source_path = it->second.source_path;
    stub.from_archive = it->second.from_archive;
    return ListPackAssets(stub, prefix);
}

std::optional<std::string> ScriptSession::Impl::HostSettingGet(std::string_view id) const
{
    return m_callbacks.host_setting_get ? m_callbacks.host_setting_get(id) : std::nullopt;
}

bool ScriptSession::Impl::HostSettingSet(std::string_view id, std::string_view value)
{
    if (AssistsLocked() || !m_callbacks.host_setting_set)
    {
        return false;
    }
    return m_callbacks.host_setting_set(id, value);
}

std::vector<std::string> ScriptSession::Impl::HostSettingList() const
{
    return m_callbacks.host_setting_list ? m_callbacks.host_setting_list()
                                         : std::vector<std::string>{};
}

HostInfo ScriptSession::Impl::GetHostInfo() const
{
    return m_callbacks.host_info ? m_callbacks.host_info() : HostInfo{};
}

void ScriptSession::Impl::SuppressInput(std::uint16_t mask)
{
    if (!AssistsLocked())
    {
        m_suppress_mask |= mask;
    }
}

void ScriptSession::Impl::InjectInput(std::uint16_t mask)
{
    if (!AssistsLocked())
    {
        m_inject_mask |= mask;
    }
}

int ScriptSession::Impl::DevRecordCount(void* context)
{
    const auto* self = static_cast<const ScriptSession::Impl*>(context);
    return self != nullptr ? static_cast<int>(self->m_ext_records.size()) : 0;
}

bool ScriptSession::Impl::DevRecordAt(void* context, int index,
                                      runtime::DevRoomExtensionRecord& out)
{
    auto* self = static_cast<ScriptSession::Impl*>(context);
    if (self == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= self->m_ext_records.size())
    {
        return false;
    }
    const auto& rec = self->m_ext_records[static_cast<std::size_t>(index)];
    out = {
        .id = rec.id.c_str(),
        .tab = rec.tab,
        .label = rec.label.c_str(),
        .summary = rec.summary.c_str(),
        .detail = rec.detail.c_str(),
        .action_label = rec.action_label.c_str(),
        .context = self,
        .invoke = rec.callback_id > 0 ? &ScriptSession::Impl::DevRecordInvoke : nullptr,
    };
    return true;
}

bool ScriptSession::Impl::DevRecordInvoke(void* context, int record_index, char* result,
                                          std::size_t result_cap)
{
    auto* self = static_cast<ScriptSession::Impl*>(context);
    if (self == nullptr || record_index < 0 ||
        static_cast<std::size_t>(record_index) >= self->m_ext_records.size())
    {
        CopyResultText("invalid record", result, result_cap);
        return false;
    }
    const auto& rec = self->m_ext_records[static_cast<std::size_t>(record_index)];
    auto* vm = self->m_runtime.FindVm(rec.mod_id);
    if (vm == nullptr)
    {
        CopyResultText("mod unavailable", result, result_cap);
        return false;
    }
    const auto res =
        vm->InvokeCallback(rec.callback_id, std::array{static_cast<std::int64_t>(record_index)});
    if (!res)
    {
        CopyResultText(res.error(), result, result_cap);
        return false;
    }
    CopyResultText("ok", result, result_cap);
    return true;
}

int ScriptSession::Impl::DevStationCount(void* context)
{
    const auto* self = static_cast<const ScriptSession::Impl*>(context);
    return self != nullptr ? static_cast<int>(self->m_ext_stations.size()) : 0;
}

bool ScriptSession::Impl::DevStationAt(void* context, int index, runtime::DevRoomWorldStation& out)
{
    auto* self = static_cast<ScriptSession::Impl*>(context);
    if (self == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= self->m_ext_stations.size())
    {
        return false;
    }
    const auto& st = self->m_ext_stations[static_cast<std::size_t>(index)];
    out = {
        .id = st.id.c_str(),
        .room = st.room,
        .x = st.x,
        .y = st.y,
        .label = st.label.c_str(),
        .detail = st.detail.c_str(),
        .context = &self->m_ext_stations[static_cast<std::size_t>(index)],
        .invoke = st.callback_id > 0 ? &ScriptSession::Impl::DevStationInvoke : nullptr,
    };
    return true;
}

bool ScriptSession::Impl::DevStationInvoke(void* context, char* result, std::size_t result_cap)
{
    const auto* st = static_cast<const RegisteredDevStation*>(context);
    if (st == nullptr || st->owner == nullptr)
    {
        CopyResultText("no station", result, result_cap);
        return false;
    }
    auto* vm = st->owner->m_runtime.FindVm(st->mod_id);
    if (vm == nullptr)
    {
        CopyResultText("mod unavailable", result, result_cap);
        return false;
    }
    const auto res = vm->InvokeCallback(st->callback_id);
    if (!res)
    {
        CopyResultText(res.error(), result, result_cap);
        return false;
    }
    CopyResultText("ok", result, result_cap);
    return true;
}

bool ScriptSession::Impl::RegisterDevRoomRecord(std::string_view mod_id,
                                                const DevRoomRecordSpec& spec, int callback_id)
{
    if (AssistsLocked() || spec.id.empty() || spec.label.empty())
    {
        return false;
    }
    m_ext_records.push_back(RegisteredDevRecord{
        .mod_id = std::string(mod_id),
        .callback_id = callback_id,
        .tab = spec.tab,
        .id = spec.id,
        .label = spec.label,
        .summary = spec.summary,
        .detail = spec.detail,
        .action_label = spec.action_label,
    });
    if (!m_dev_ext_registered && m_callbacks.dev_room_register_ext)
    {
        m_dev_ext_registered = m_callbacks.dev_room_register_ext(&m_dev_ext);
    }
    return true;
}

bool ScriptSession::Impl::RegisterDevRoomStation(std::string_view mod_id,
                                                 const DevRoomStationSpec& spec, int callback_id)
{
    if (AssistsLocked() || spec.id.empty() || spec.label.empty())
    {
        return false;
    }
    m_ext_stations.push_back(RegisteredDevStation{
        .owner = this,
        .mod_id = std::string(mod_id),
        .callback_id = callback_id,
        .room = spec.room,
        .x = spec.x,
        .y = spec.y,
        .id = spec.id,
        .label = spec.label,
        .detail = spec.detail,
    });
    if (!m_dev_world_ext_registered && m_callbacks.dev_room_register_world_ext)
    {
        m_dev_world_ext_registered = m_callbacks.dev_room_register_world_ext(&m_dev_world_ext);
    }
    return true;
}

bool ScriptSession::Impl::RegisterConsoleCommand(std::string_view mod_id, std::string_view name,
                                                 std::string_view help, int callback_id)
{
    if (AssistsLocked() || name.empty() || callback_id <= 0)
    {
        return false;
    }
    const std::string lower = core::string::LowerAscii(name);
    for (auto& existing : m_console_cmds)
    {
        if (existing.name == lower)
        {
            existing.help = std::string(help);
            existing.mod_id = std::string(mod_id);
            existing.callback_id = callback_id;
            return true;
        }
    }
    m_console_cmds.push_back(RegisteredConsoleCmd{
        .name = lower,
        .help = std::string(help),
        .mod_id = std::string(mod_id),
        .callback_id = callback_id,
    });
    return true;
}

void ScriptSession::Impl::RenderSetSpellRule(std::uint16_t module_id,
                                             const modding::RenderSpellRuleSpec& rule)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetSpellRule(module_id, rule);
    }
}

void ScriptSession::Impl::RenderClearSpellRule(std::uint16_t module_id)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearSpellRule(module_id);
    }
}

void ScriptSession::Impl::RenderClearSpellRules()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearSpellRules();
    }
}

void ScriptSession::Impl::RenderSetGlowColors(const std::array<int, kGlowColorCount>& colors)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetGlowColors(colors);
    }
}

modding::RenderAtmosphereSpec ScriptSession::Impl::RenderGetAtmosphere() const
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->GetAtmosphere()
                                              : modding::RenderAtmosphereSpec{};
}

void ScriptSession::Impl::RenderSetAtmosphereOverride(const modding::RenderAtmosphereSpec& patch)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetAtmosphere(patch);
    }
}

void ScriptSession::Impl::RenderClearAtmosphereOverride()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearAtmosphere();
    }
}

void ScriptSession::Impl::RenderSetAreaAtmosphere(std::uint16_t area_id,
                                                  const modding::RenderAtmosphereSpec& patch)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetAreaAtmosphere(area_id, patch);
    }
}

void ScriptSession::Impl::RenderClearAreaAtmosphere(std::uint16_t area_id)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearAreaAtmosphere(area_id);
    }
}

std::uint32_t ScriptSession::Impl::RenderUpsertLight(const modding::RenderDynamicLightSpec& light)
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->UpsertLight(light) : 0U;
}

bool ScriptSession::Impl::RenderRemoveLight(std::uint32_t id)
{
    return m_callbacks.render_host != nullptr && m_callbacks.render_host->RemoveLight(id);
}

void ScriptSession::Impl::RenderClearLights()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearLights();
    }
}

std::uint32_t
ScriptSession::Impl::RenderAddVRAMLightRule(const modding::RenderVRAMLightRuleSpec& rule)
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->AddVRAMLightRule(rule)
                                              : 0U;
}

void ScriptSession::Impl::RenderClearVRAMLightRules()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearVRAMLightRules();
    }
}

void ScriptSession::Impl::RenderSetMaterialProfile(std::string_view key,
                                                   const modding::RenderMaterialSpec& mat)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetMaterial(key, mat);
    }
}

void ScriptSession::Impl::RenderClearMaterialProfile(std::string_view key)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearMaterial(key);
    }
}

void ScriptSession::Impl::RenderClearMaterialProfiles()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearMaterials();
    }
}

void ScriptSession::Impl::RenderReloadOverrides()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ReloadRenderOverrides();
    }
}

void ScriptSession::Impl::WeatherSet(const modding::WeatherSpec& spec)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetWeather(spec);
    }
}

void ScriptSession::Impl::WeatherClear()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearWeather();
    }
}

modding::WeatherSpec ScriptSession::Impl::WeatherGet(std::uint16_t area_id) const
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->GetWeather(area_id)
                                              : modding::WeatherSpec{};
}

void ScriptSession::Impl::WeatherSetArea(std::uint16_t area_id, const modding::WeatherSpec& spec)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->SetAreaWeather(area_id, spec);
    }
}

void ScriptSession::Impl::WeatherClearArea(std::uint16_t area_id)
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearAreaWeather(area_id);
    }
}

std::size_t ScriptSession::Impl::ParticlesEmit(const modding::ParticleEmitSpec& spec)
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->EmitParticles(spec) : 0U;
}

void ScriptSession::Impl::ParticlesClear()
{
    if (m_callbacks.render_host != nullptr)
    {
        m_callbacks.render_host->ClearParticles();
    }
}

std::size_t ScriptSession::Impl::ParticlesCount() const
{
    return m_callbacks.render_host != nullptr ? m_callbacks.render_host->ParticleCount() : 0U;
}

std::optional<std::string> ScriptSession::Impl::ExecuteConsoleCommand(std::string_view name,
                                                                      std::string_view args)
{
    const std::string lower = core::string::LowerAscii(name);
    for (const auto& cmd : m_console_cmds)
    {
        if (cmd.name != lower)
        {
            continue;
        }
        auto* vm = m_runtime.FindVm(cmd.mod_id);
        if (vm == nullptr)
        {
            return std::string("mod unavailable: ") + cmd.mod_id;
        }
        const auto res = vm->InvokeConsoleCommand(cmd.callback_id, args);
        return res ? *res : ("error: " + res.error());
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>> ScriptSession::Impl::ConsoleCommands() const
{
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(m_console_cmds.size());
    for (const auto& cmd : m_console_cmds)
    {
        out.emplace_back(cmd.name, cmd.help);
    }
    return out;
}

std::expected<std::string, std::string> ScriptSession::Impl::EvalRepl(std::string_view code,
                                                                      bool developer_mode)
{
    if (!developer_mode)
    {
        return std::unexpected("Developer mode required for Luau REPL");
    }
    if (AssistsLocked())
    {
        return std::unexpected("Luau REPL disabled in vanilla/hardcore mode");
    }
    if (!m_repl_vm)
    {
        static constexpr std::array<std::string_view, 1> kUnrestricted = {"unrestricted"};
        static const std::map<std::string, std::string> s_empty_scripts{};
        const VmConfig config{
            .limits = Limits::Unblocked(),
            .grants = {kUnrestricted, true, kUnrestricted},
            .specs = m_specs,
            .actions = this,
            .rng_seed = 0x5245504CULL,
            .records = &m_bridge.records,
            .extended = m_bridge.extended,
            .scripts = &s_empty_scripts,
            .id = "repl",
            .lookup = [layers = m_localization](std::string_view key)
            { return layers != nullptr ? layers->Text(key, "") : std::string_view{}; },
            .valid_text = &runtime::ValidLocalizationEntryUi,
        };
        auto created = Vm::Create(config);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        m_repl_vm = std::move(*created);
        m_repl_vm->SetRuntimeQueriesCallback([this]() { return m_runtime.LoadedMods(); });
        m_repl_vm->SetExportCallCallback(
            [this](std::string_view target, std::string_view name, std::string_view payload)
            { return m_runtime.CallModExport(target, name, payload); });
        m_repl_vm->SetExportQueryCallback([this](std::string_view target, std::string_view name)
                                          { return m_runtime.HasModExport(target, name); });
        m_repl_vm->SetExportListCallback([this](std::string_view target)
                                         { return m_runtime.ListModExports(target); });
    }
    return m_repl_vm->Eval(code);
}

void ScriptSession::Impl::Log(modding::LogSeverity severity, std::string_view message)
{
    switch (severity)
    {
    case modding::LogSeverity::Error:
        core::Log::Error("mods", "{}", message);
        break;
    case modding::LogSeverity::Warn:
        core::Log::Warn("mods", "{}", message);
        break;
    case modding::LogSeverity::Info:
        core::Log::Info("mods", "{}", message);
        break;
    case modding::LogSeverity::Debug:
        core::Log::Debug("mods", "{}", message);
        break;
    case modding::LogSeverity::Trace:
        core::Log::Trace("mods", "{}", message);
        break;
    }
}

void ScriptSession::Impl::Cue(std::string_view id)
{
    constexpr int kConfirm = 5;
    constexpr int kCancel = 6;
    m_bridge.records.command("sfx", id == "cancel" ? kCancel : kConfirm, 0, 0, 0, 1);
}

bool ScriptSession::Impl::LevelLocked(int character) const
{
    return m_bridge.records.command("lock", character, 0, 0, 0, 0) != 0;
}

void ScriptSession::Impl::SetLevelLocked(int character, bool locked)
{
    m_bridge.records.command("lock", character, locked ? 1 : 0, 0, 0, 1);
}

void ScriptSession::Impl::RestoreParty(int hp_percent, int ap_percent)
{
    m_bridge.records.command("restore", hp_percent, ap_percent, 0, 0, 1);
}

void ScriptSession::Impl::GrantItem(int category, int item, int count)
{
    constexpr int kStack = 99;
    const int old = m_bridge.records.inventory(category, item, -1);
    if (old >= 0 && count > 0 && count <= kStack - old)
    {
        m_bridge.records.inventory(category, item, old + count);
    }
}

void ScriptSession::Impl::SetFlag(int flag, bool value)
{
    m_bridge.records.command("flag", flag, value ? 1 : 0, 0, 0, 1);
}

VictoryFacts ScriptSession::Impl::Victory() const
{
    return m_bridge.victory();
}

ScriptSession::ScriptSession(const modding::ScriptBridge& bridge,
                             std::shared_ptr<runtime::IModLocalization> localization)
    : m_impl(std::make_unique<Impl>(bridge, std::move(localization)))
{
}

ScriptSession::~ScriptSession() = default;

void ScriptSession::SetHostCallbacks(ScriptHostCallbacks callbacks)
{
    m_impl->SetHostCallbacks(std::move(callbacks));
}

void ScriptSession::Load(ModManager& manager, std::uint32_t seed)
{
    m_impl->Load(manager, seed);
}

void ScriptSession::Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed)
{
    m_impl->Step(manager, buttons, watch, seed);
}

void ScriptSession::Action(std::string_view id, std::size_t setting)
{
    m_impl->Action(id, setting);
}

void ScriptSession::Render(const runtime::IModCanvas& canvas) const
{
    m_impl->Render(canvas);
}

void ScriptSession::SaveStorage()
{
    m_impl->SaveStorage();
}

std::vector<std::byte> ScriptSession::SerializeModStorage() const
{
    return m_impl->SerializeModStorage();
}

bool ScriptSession::RestoreModStorage(std::span<const std::byte> blob)
{
    return m_impl->RestoreModStorage(blob);
}

std::string ScriptSession::PrototypeDigestSha256() const
{
    const PrototypeGraph* g = m_impl->Prototypes();
    return g != nullptr ? g->ComputeCanonicalSha256() : std::string{};
}

std::vector<std::uint8_t> ScriptSession::SerializePrototypeLiveDiff() const
{
    const PrototypeGraph* g = m_impl->Prototypes();
    return g != nullptr ? g->SerializeLiveDiff() : std::vector<std::uint8_t>{};
}

bool ScriptSession::RestorePrototypeLiveDiff(std::span<const std::uint8_t> blob)
{
    PrototypeGraph* g = m_impl->Prototypes();
    return blob.empty() || (g != nullptr && g->ApplyLiveDiff(blob).has_value());
}

bool ScriptSession::Visible() const
{
    return m_impl->Visible();
}

std::uint16_t ScriptSession::ApplyInputOverrides(std::uint16_t raw_buttons) const noexcept
{
    return m_impl->ApplyInputOverrides(raw_buttons);
}

std::optional<std::string> ScriptSession::ExecuteConsoleCommand(std::string_view name,
                                                                std::string_view args)
{
    return m_impl->ExecuteConsoleCommand(name, args);
}

std::vector<std::pair<std::string, std::string>> ScriptSession::ConsoleCommands() const
{
    return m_impl->ConsoleCommands();
}

std::expected<std::string, std::string> ScriptSession::EvalRepl(std::string_view code,
                                                                bool developer_mode)
{
    return m_impl->EvalRepl(code, developer_mode);
}

std::vector<modding::ModInfo> ScriptSession::LoadedMods() const
{
    return m_impl->LoadedMods();
}

} // namespace modding
