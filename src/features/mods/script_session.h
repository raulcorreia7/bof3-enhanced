#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
struct DevRoomExtension;
struct DevRoomWorldExtension;
} // namespace runtime

namespace ui
{
class Canvas;
class LocalizationLayers;
} // namespace ui

namespace modding
{
class ModManager;
struct HostInfo;
struct ModInfo;
struct ParticleEmitSpec;
struct RenderAtmosphereSpec;
struct RenderDynamicLightSpec;
struct RenderMaterialSpec;
struct RenderSpellRuleSpec;
struct RenderVRAMLightRuleSpec;
struct ScriptBridge;
struct ViewportInfo;
struct WeatherSpec;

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

class ScriptSession final
{
public:
    explicit ScriptSession(const modding::ScriptBridge& bridge,
                           std::shared_ptr<ui::LocalizationLayers> localization = nullptr);
    ~ScriptSession();
    ScriptSession(const ScriptSession&) = delete;
    ScriptSession& operator=(const ScriptSession&) = delete;
    ScriptSession(ScriptSession&&) = delete;
    ScriptSession& operator=(ScriptSession&&) = delete;

    void SetHostCallbacks(ScriptHostCallbacks callbacks);
    void Load(ModManager& manager, std::uint32_t seed);
    void Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed);
    void Action(std::string_view id, std::size_t setting);
    void Render(const ui::Canvas& canvas) const;
    void SaveStorage();

    [[nodiscard]] bool Visible() const;
    [[nodiscard]] std::uint16_t ApplyInputOverrides(std::uint16_t raw_buttons) const noexcept;
    [[nodiscard]] std::optional<std::string> ExecuteConsoleCommand(std::string_view name,
                                                                   std::string_view args);
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> ConsoleCommands() const;
    [[nodiscard]] std::expected<std::string, std::string> EvalRepl(std::string_view code,
                                                                   bool developer_mode);
    [[nodiscard]] std::vector<modding::ModInfo> LoadedMods() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace modding
