#pragma once

#include "features/mods/script/runtime.h"
#include "features/mods/script/vm.h"
#include "runtime/dev_room.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
class Canvas;
class LocalizationLayers;
} // namespace ui

namespace modding
{
class ModManager;

struct RumbleOutput
{
    std::uint16_t low = 0U;
    std::uint16_t high = 0U;
    std::uint32_t ms = 0U;
};

[[nodiscard]] RumbleOutput ScaleRumbleIntensity(float low, float high, std::uint32_t ms,
                                                int strength_percent, bool blocked) noexcept;

struct ScriptHostCallbacks
{
    std::function<void(std::uint16_t, std::uint16_t, std::uint32_t)> rumble;
    std::function<int()> rumble_strength;
    std::function<bool()> assists_locked;
    std::function<void(std::string_view, std::string_view)> toast;
    std::function<modding::ViewportInfo()> viewport;
    std::function<std::pair<float, float>(std::string_view, float, bool)> measure_text;
    std::function<std::optional<std::string>(std::string_view)> host_setting_get;
    std::function<bool(std::string_view, std::string_view)> host_setting_set;
    std::function<std::vector<std::string>()> host_setting_list;
    std::function<modding::HostInfo()> host_info;
    std::function<bool(const runtime::DevRoomExtension*)> dev_room_register_ext;
    std::function<void(const runtime::DevRoomExtension*)> dev_room_unregister_ext;
    std::function<bool(const runtime::DevRoomWorldExtension*)> dev_room_register_world_ext;
    std::function<void(const runtime::DevRoomWorldExtension*)> dev_room_unregister_world_ext;
    std::function<void(std::uint16_t, const modding::RenderSpellRuleSpec&)> render_set_spell_rule =
        {};
    std::function<void(std::uint16_t)> render_clear_spell_rule = {};
    std::function<void()> render_clear_spell_rules = {};
    std::function<void(const std::array<int, 4>&)> render_set_glow_colors = {};
    std::function<modding::RenderAtmosphereSpec()> render_get_atmosphere = {};
    std::function<void(const modding::RenderAtmosphereSpec&)> render_set_atmosphere = {};
    std::function<void()> render_clear_atmosphere = {};
    std::function<void(std::uint16_t, const modding::RenderAtmosphereSpec&)>
        render_set_area_atmosphere = {};
    std::function<void(std::uint16_t)> render_clear_area_atmosphere = {};
    std::function<std::uint32_t(const modding::RenderDynamicLightSpec&)> render_upsert_light = {};
    std::function<bool(std::uint32_t)> render_remove_light = {};
    std::function<void()> render_clear_lights = {};
    std::function<std::uint32_t(const modding::RenderVRAMLightRuleSpec&)> render_add_vram_rule = {};
    std::function<void()> render_clear_vram_rules = {};
    std::function<void(std::string_view, const modding::RenderMaterialSpec&)> render_set_material =
        {};
    std::function<void(std::string_view)> render_clear_material = {};
    std::function<void()> render_clear_materials = {};
    std::function<void()> render_reload = {};
    std::function<void()> render_clear_all = {};
    std::function<void(const modding::WeatherSpec&)> weather_set = {};
    std::function<void()> weather_clear = {};
    std::function<modding::WeatherSpec(std::uint16_t)> weather_get = {};
    std::function<void(std::uint16_t, const modding::WeatherSpec&)> weather_set_area = {};
    std::function<void(std::uint16_t)> weather_clear_area = {};
    std::function<std::size_t(const modding::ParticleEmitSpec&)> particles_emit = {};
    std::function<void()> particles_clear = {};
    std::function<std::size_t()> particles_count = {};
    std::function<void()> weather_clear_all = {};
};

class ScriptSession final : public modding::IModActions
{
public:
    explicit ScriptSession(const modding::ScriptBridge& bridge,
                           std::shared_ptr<ui::LocalizationLayers> localization = nullptr);
    ~ScriptSession() override;
    ScriptSession(const ScriptSession&) = delete;
    ScriptSession& operator=(const ScriptSession&) = delete;
    void SetHostCallbacks(ScriptHostCallbacks callbacks);
    void Load(ModManager& manager, std::uint32_t seed);
    void Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed);
    void Action(std::string_view id, std::size_t setting);
    void Render(const ui::Canvas& canvas) const;
    void SaveStorage() override;

    [[nodiscard]] bool Visible() const { return !m_draw.empty() || m_toast_until > m_tick; }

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

private:
    struct PackAssetSource
    {
        std::string id;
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
        ScriptSession* owner = nullptr;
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
    [[nodiscard]] bool AssistsLocked() const override;
    [[nodiscard]] modding::ViewportInfo Viewport() const override;
    [[nodiscard]] std::pair<float, float> MeasureText(std::string_view text, float size,
                                                      bool bold) const override;
    [[nodiscard]] std::optional<std::string> ReadAsset(std::string_view mod_id,
                                                       std::string_view path) const override;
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
    [[nodiscard]] std::string LoadStoredData(std::string_view id) const;
    void PublishText(const ModManager& manager) const;
    void Changes(ModManager& manager);
    bool Add(modding::ModScriptRuntime& next, ModManager& manager, std::size_t index,
             std::uint32_t seed);

    const modding::ScriptBridge& m_bridge;
    std::shared_ptr<ui::LocalizationLayers> m_localization;
    ScriptHostCallbacks m_callbacks;
    std::vector<modding::HookSpec> m_specs;
    modding::ModScriptRuntime m_runtime;
    std::unique_ptr<modding::Vm> m_repl_vm;
    std::filesystem::path m_storage_dir;
    std::map<std::string, PackAssetSource, std::less<>> m_pack_assets;
    std::vector<RegisteredDevRecord> m_ext_records;
    std::deque<RegisteredDevStation> m_ext_stations;
    std::vector<RegisteredConsoleCmd> m_console_cmds;
    runtime::DevRoomExtension m_dev_ext{};
    runtime::DevRoomWorldExtension m_dev_world_ext{};
    bool m_dev_ext_registered = false;
    bool m_dev_world_ext_registered = false;
    std::vector<modding::DrawCommand> m_draw;
    mutable modding::ViewportInfo m_last_viewport{};
    static constexpr std::uint32_t kDefaultToastRgb = 0xFFFFFFU;
    std::string m_toast;
    std::uint32_t m_toast_color = kDefaultToastRgb;
    std::int64_t m_toast_until = 0;
    std::int64_t m_tick = 0;
    std::uint16_t m_buttons = 0;
    std::uint16_t m_suppress_mask = 0;
    std::uint16_t m_inject_mask = 0;
    int m_mode = -1;
};
} // namespace modding
