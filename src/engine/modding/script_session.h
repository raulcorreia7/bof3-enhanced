#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
class IModCanvas;
class IModLocalization;
struct DevRoomExtension;
struct DevRoomWorldExtension;
} // namespace runtime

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

class IScriptRenderHost
{
public:
    IScriptRenderHost() = default;
    virtual ~IScriptRenderHost() = default;
    IScriptRenderHost(const IScriptRenderHost&) = delete;
    IScriptRenderHost& operator=(const IScriptRenderHost&) = delete;
    IScriptRenderHost(IScriptRenderHost&&) = delete;
    IScriptRenderHost& operator=(IScriptRenderHost&&) = delete;

    virtual void SetSpellRule(std::uint16_t module_id, const RenderSpellRuleSpec& spec) = 0;
    virtual void ClearSpellRule(std::uint16_t module_id) = 0;
    virtual void ClearSpellRules() = 0;
    virtual void SetGlowColors(const std::array<int, 4>& colors) = 0;
    [[nodiscard]] virtual RenderAtmosphereSpec GetAtmosphere() const = 0;
    virtual void SetAtmosphere(const RenderAtmosphereSpec& spec) = 0;
    virtual void ClearAtmosphere() = 0;
    virtual void SetAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereSpec& spec) = 0;
    virtual void ClearAreaAtmosphere(std::uint16_t area_id) = 0;
    [[nodiscard]] virtual std::uint32_t UpsertLight(const RenderDynamicLightSpec& spec) = 0;
    [[nodiscard]] virtual bool RemoveLight(std::uint32_t id) = 0;
    virtual void ClearLights() = 0;
    [[nodiscard]] virtual std::uint32_t AddVRAMLightRule(const RenderVRAMLightRuleSpec& spec) = 0;
    virtual void ClearVRAMLightRules() = 0;
    virtual void SetMaterial(std::string_view key, const RenderMaterialSpec& spec) = 0;
    virtual void ClearMaterial(std::string_view key) = 0;
    virtual void ClearMaterials() = 0;
    virtual void ReloadRenderOverrides() = 0;
    virtual void ClearAllRenderOverrides() = 0;
    virtual void SetWeather(const WeatherSpec& spec) = 0;
    virtual void ClearWeather() = 0;
    [[nodiscard]] virtual WeatherSpec GetWeather(std::uint16_t area_id) const = 0;
    virtual void SetAreaWeather(std::uint16_t area_id, const WeatherSpec& spec) = 0;
    virtual void ClearAreaWeather(std::uint16_t area_id) = 0;
    virtual void ClearAllWeatherOverrides() = 0;
    [[nodiscard]] virtual std::size_t EmitParticles(const ParticleEmitSpec& spec) = 0;
    virtual void ClearParticles() = 0;
    [[nodiscard]] virtual std::size_t ParticleCount() const = 0;
};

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
    IScriptRenderHost* render_host = nullptr;
};

class ScriptSession final
{
public:
    explicit ScriptSession(const modding::ScriptBridge& bridge,
                           std::shared_ptr<runtime::IModLocalization> localization = nullptr);
    ~ScriptSession();
    ScriptSession(const ScriptSession&) = delete;
    ScriptSession& operator=(const ScriptSession&) = delete;
    ScriptSession(ScriptSession&&) = delete;
    ScriptSession& operator=(ScriptSession&&) = delete;

    void SetHostCallbacks(ScriptHostCallbacks callbacks);
    void Load(ModManager& manager, std::uint32_t seed);
    void Step(ModManager& manager, std::uint16_t buttons, bool watch, std::uint32_t seed);
    void Action(std::string_view id, std::size_t setting);
    void Render(const runtime::IModCanvas& canvas) const;
    void SaveStorage();
    [[nodiscard]] std::vector<std::byte> SerializeModStorage() const;
    bool RestoreModStorage(std::span<const std::byte> blob);
    [[nodiscard]] std::string PrototypeDigestSha256() const;
    [[nodiscard]] std::vector<std::uint8_t> SerializePrototypeLiveDiff() const;
    bool RestorePrototypeLiveDiff(std::span<const std::uint8_t> blob);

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
