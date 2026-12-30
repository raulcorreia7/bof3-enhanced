#pragma once

#include "engine/modding/script/live_types.h"
#include "engine/modding/script/manifest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

struct ModRecords;

namespace modding
{

inline constexpr std::string_view kInternalsCapability = "internals";
inline constexpr std::string_view kUnrestrictedCapability = "unrestricted";
inline constexpr int kAPIVersion = 1;

struct Limits
{
    static constexpr std::size_t kUnlimited = std::numeric_limits<std::size_t>::max();

    std::size_t heap_bytes = kUnlimited;
    std::uint32_t interrupts = 0;
    int max_failures = 3;
    std::size_t max_hooks_per_api = kUnlimited;
    std::size_t max_registered_funcs = kUnlimited;
    std::size_t max_actions = kUnlimited;
    std::size_t max_writes = kUnlimited;
    std::size_t max_transfer = kUnlimited;
    std::size_t max_text_bytes = kUnlimited;
    std::size_t max_storage_entries = kUnlimited;
    std::size_t max_storage_bytes = kUnlimited;
    std::size_t max_custom_payload_bytes = kUnlimited;
    std::size_t max_events_per_frame = kUnlimited;
    unsigned max_depth = 8U;
    unsigned max_custom_depth = 8U;
    bool allow_runtime_hooks = false;
    bool allow_runtime_data_override = false;

    [[nodiscard]] static constexpr Limits
    Unblocked(std::size_t heap = kUnlimited, std::uint32_t interp = 0U, int failures = 0) noexcept
    {
        return Limits{
            .heap_bytes = heap,
            .interrupts = interp,
            .max_failures = failures,
            .max_depth = 16U,
            .max_custom_depth = 16U,
            .allow_runtime_hooks = true,
            .allow_runtime_data_override = true,
        };
    }
};

struct Grants
{
    std::span<const std::string_view> capabilities{};
    bool internals_consent = false;
    std::span<const std::string_view> internals{};
};

enum class HookKind : std::uint8_t
{
    Value,
    Event,
    Fix,
    Feature,
    Func,
    Table,
};

struct HookSpec
{
    std::string_view api{};
    HookKind kind = HookKind::Value;
    bool cancel = false;
    std::size_t row_size = 0;
    std::uint32_t row_count = 0;
};

struct VictoryFacts
{
    int fallen = 0;
    int wounded = 0;
    int turns = 0;
    int battle_count = 0;
    int enemy_count = 0;
    int party_count = 0;
};

using SettingValue = std::variant<bool, std::int64_t, std::string>;
using SettingEntry = std::pair<std::string_view, SettingValue>;

enum class DrawKind : std::uint8_t
{
    Rect = 0,
    Text = 1,
    Border = 2,
    Gradient = 3,
    Line = 4,
    Circle = 5,
    Triangle = 6,
    ClipPush = 7,
    ClipPop = 8,
};

struct DrawCommand
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    std::uint32_t color = 0xFFFFFFU;
    std::string text;
    DrawKind kind = DrawKind::Rect;
    int x2 = 0;
    int y2 = 0;
    int x3 = 0;
    int y3 = 0;
    std::uint32_t color2 = 0U;
    std::uint32_t color3 = 0U;
    std::uint32_t color4 = 0U;
    std::uint8_t alpha = 255U;
    float thickness = 1.0F;
    float rounding = 0.0F;
    bool bold = false;
    bool outline = true;
};

struct DevRoomRecordSpec
{
    int tab = 0;
    std::string id;
    std::string label;
    std::string summary;
    std::string detail;
    std::string action_label;
};

struct DevRoomStationSpec
{
    int room = 0;
    int x = 0;
    int y = 0;
    std::string id;
    std::string label;
    std::string detail;
};

struct ViewportInfo
{
    float width = 1280.0F;
    float height = 720.0F;
    float safe_x = 0.0F;
    float safe_y = 0.0F;
    float safe_w = 1280.0F;
    float safe_h = 720.0F;
    float dpi = 1.0F;
};

struct HostInfo
{
    std::string version;
    std::string region;
    std::string serial;
    bool developer_mode = false;
    bool vanilla = false;
    bool hardcore = false;
};

struct HapticKeyframeSpec
{
    float low = 0.0F;
    float high = 0.0F;
    float trigger_left = 0.0F;
    float trigger_right = 0.0F;
    float shake_amp = 0.0F;
    std::uint32_t ms = 0U;
};

struct HapticEnvelopeSpec
{
    static constexpr std::size_t kMaxKeyframes = 8U;

    std::array<HapticKeyframeSpec, kMaxKeyframes> keyframes{};
    std::uint8_t keyframe_count = 0U;
    std::uint8_t priority = 4U;
    std::uint32_t cooldown_ms = 50U;
    float intensity = 1.0F;
    bool duck_background = false;
};

struct RenderLightImpulseSpec
{
    std::string preset;
    int space = 0;
    float x = 0.0F;
    float y = 0.0F;
    float radius = 64.0F;
    float peak_intensity = 1.0F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    float duration_sec = 0.35F;
    float attack_sec = 0.03F;
    float decay_power = 2.0F;
    float flicker_amp = 0.0F;
    float flicker_hz = 0.0F;
    float scale = 1.0F;
};

struct StructuredEvent
{
    std::string_view kind{};
    std::uint16_t cue = 0U;
    std::uint8_t category = 0U;
    std::uint8_t style = 0U;
    float intensity = 1.0F;
    std::uint16_t spell_id = 0U;
    std::uint16_t element_mask = 0U;
    std::uint8_t ability_category = 0U;
    std::uint8_t power = 0U;
    std::uint8_t combo_step = 0U;
    std::uint8_t actor_slot = 0xFFU;
    std::uint8_t surface_type = 0U;
    bool aoe = false;
    bool boss_flag = false;
    float damage_ratio = 0.0F;
};

struct RenderSpellRuleSpec
{
    std::optional<bool> suppress = std::nullopt;
    float gain = 1.0F;
    std::optional<std::uint32_t> color_tint = std::nullopt;
};

struct RenderAtmosphereSpec
{
    std::optional<int> region = std::nullopt;
    std::optional<float> day_phase = std::nullopt;
    std::optional<float> sun_azimuth = std::nullopt;
    std::optional<float> radiance_gain = std::nullopt;
    std::optional<float> radiance_reach = std::nullopt;
    std::optional<float> shadow_strength = std::nullopt;
    std::optional<float> shadow_softness = std::nullopt;
    std::optional<float> ao_strength = std::nullopt;
    std::optional<float> rim_strength = std::nullopt;
    std::optional<float> shaft_strength = std::nullopt;
    std::optional<float> reflection_strength = std::nullopt;
    std::optional<float> reflection_ripple = std::nullopt;
    std::optional<int> reflection_zone_mask = std::nullopt;
    std::optional<float> fog_density = std::nullopt;
    std::optional<std::uint32_t> fog_color = std::nullopt;
    std::optional<int> weather = std::nullopt;
    std::optional<int> color_grade = std::nullopt;
    std::optional<bool> ambient_particles = std::nullopt;
    std::optional<bool> water_effects = std::nullopt;
    std::optional<bool> scene_detail = std::nullopt;
    std::optional<std::array<int, 4>> glow_colors = std::nullopt;
};

struct RenderDynamicLightSpec
{
    std::uint32_t id = 0U;
    int space = 0;
    float x = 0.0F;
    float y = 0.0F;
    float radius = 32.0F;
    float intensity = 1.0F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    float flicker_amp = 0.0F;
    float flicker_hz = 0.0F;
    bool enabled = true;
};

struct RenderVRAMLightRuleSpec
{
    std::uint32_t id = 0U;
    std::uint16_t page = 0U;
    std::int32_t clut = -1;
    std::int16_t u0 = 0;
    std::int16_t v0 = 0;
    std::int16_t u1 = 255;
    std::int16_t v1 = 255;
    std::uint32_t color_rgb = 0xFFFFFFU;
    float gain = 1.0F;
    float threshold = 0.0F;
    bool battle_only = false;
    bool field_only = false;
};

struct RenderMaterialSpec
{
    float roughness = 0.82F;
    float metallic = 0.0F;
    float normal_strength = 0.0F;
    float specular_strength = 0.0F;
    float emissive_gain = 1.0F;
    float rim_gain = 1.0F;
    float ao_gain = 1.0F;
    std::uint32_t albedo_tint = 0xFFFFFFU;
};

struct WeatherSpec
{
    std::string preset = "clear";
    float intensity = 0.0F;
    float wind_x = 0.0F;
    float wind_y = 0.0F;
    std::uint32_t tint_rgb = 0xFFFFFFU;
    float light_gain = 1.0F;
    bool enabled = false;
};

struct ParticleEmitSpec
{
    std::string kind = "ember";
    std::string layer = "effect";
    std::size_t count = 8U;
    float origin_x = 0.5F, origin_y = 0.5F;
    float spread_x = 0.12F;
    float spread_y = 0.08F;
    float speed = 0.25F;
    float size = 1.0F;
    float life_sec = 1.2F;
    float emissive = 0.0F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    std::uint32_t end_color_rgb = 0U;
    float alpha_scale = 1.0F;
    float dir_angle_rad = 0.0F;
    float cone_half_angle_rad = 3.14159265F;
    float gravity = 0.0F;
    float drag = 0.0F;
    bool velocity_aligned = false;
    bool world_anchored = false;
    bool animated_lifetime = false;
};

struct ModInfo
{
    std::string id;
    std::string version;
};

enum class LogSeverity : std::uint8_t
{
    Error,
    Warn,
    Info,
    Debug,
    Trace,
};

struct RegisteredHookSummary
{
    std::vector<std::string_view> filters;
    std::vector<std::string_view> events;
    std::vector<std::string_view> func_pre;
    std::vector<std::string_view> func_replace;
    std::vector<std::string_view> func_post;
    std::vector<int> script_opcodes;
};

class IModActions
{
public:
    virtual ~IModActions() = default;
    [[nodiscard]] virtual bool LevelLocked(int character) const = 0;
    virtual void SetLevelLocked(int character, bool locked) = 0;
    virtual void RestoreParty(int hp_percent, int ap_percent) = 0;
    virtual void GrantItem(int category, int item, int count) = 0;
    virtual void Message(std::string_view text) = 0;
    virtual void Cue(std::string_view id) = 0;
    virtual void SetFlag(int flag, bool value) = 0;
    [[nodiscard]] virtual VictoryFacts Victory() const = 0;

    virtual void Draw(const DrawCommand&) {}

    virtual void Rumble(float /*low*/, float /*high*/, std::uint32_t /*ms*/) {}

    virtual void HapticsPlay(std::string_view /*profile*/, float /*intensity*/) {}

    virtual void HapticsPlayEnvelope(const HapticEnvelopeSpec& /*spec*/) {}

    virtual std::uint32_t RenderTriggerImpulse(const RenderLightImpulseSpec& /*spec*/)
    {
        return 0U;
    }

    virtual void PlaySe(int /*id*/) {}

    virtual void Toast(std::string_view text, std::string_view /*style*/) { Message(text); }

    virtual void UpsertToast(std::string_view /*key*/, std::string_view text,
                             std::string_view style, int /*duration_ticks*/)
    {
        Toast(text, style);
    }

    virtual void DismissToast(std::string_view /*key*/) {}

    virtual void SetOverlayLayer(std::string_view /*mod_id*/, std::string_view /*layer_id*/,
                                 int /*z_order*/, std::vector<DrawCommand> /*commands*/)
    {
    }

    virtual void ClearOverlayLayer(std::string_view /*mod_id*/, std::string_view /*layer_id*/) {}

    virtual void ClearOverlayLayers(std::string_view /*mod_id*/) {}

    [[nodiscard]] virtual bool AssistsLocked() const { return false; }

    virtual void Log(LogSeverity severity, std::string_view message) = 0;

    virtual void SaveStorage() {}

    [[nodiscard]] virtual ViewportInfo Viewport() const { return {}; }

    [[nodiscard]] virtual std::pair<float, float> MeasureText(std::string_view text, float size,
                                                              bool /*bold*/) const
    {
        return {static_cast<float>(text.size()) * size * 0.55F, size};
    }

    [[nodiscard]] virtual std::optional<std::string> ReadAsset(std::string_view /*mod_id*/,
                                                               std::string_view /*path*/) const
    {
        return std::nullopt;
    }

    [[nodiscard]] virtual std::optional<std::string>
    ReadAssetRange(std::string_view, std::string_view, std::uint64_t, std::size_t) const
    {
        return std::nullopt;
    }

    [[nodiscard]] virtual std::vector<std::string> ListAssets(std::string_view /*mod_id*/,
                                                              std::string_view /*prefix*/) const
    {
        return {};
    }

    [[nodiscard]] virtual std::optional<std::string> HostSettingGet(std::string_view /*id*/) const
    {
        return std::nullopt;
    }

    virtual bool HostSettingSet(std::string_view /*id*/, std::string_view /*value*/)
    {
        return false;
    }

    [[nodiscard]] virtual std::vector<std::string> HostSettingList() const { return {}; }

    [[nodiscard]] virtual HostInfo GetHostInfo() const { return {}; }

    virtual void SuppressInput(std::uint16_t /*mask*/) {}

    virtual void InjectInput(std::uint16_t /*mask*/) {}

    virtual bool RegisterDevRoomRecord(std::string_view /*mod_id*/,
                                       const DevRoomRecordSpec& /*spec*/, int /*callback_id*/)
    {
        return false;
    }

    virtual bool RegisterDevRoomStation(std::string_view /*mod_id*/,
                                        const DevRoomStationSpec& /*spec*/, int /*callback_id*/)
    {
        return false;
    }

    virtual bool RegisterConsoleCommand(std::string_view /*mod_id*/, std::string_view /*name*/,
                                        std::string_view /*help*/, int /*callback_id*/)
    {
        return false;
    }

    virtual void RenderSetSpellRule(std::uint16_t /*module_id*/,
                                    const RenderSpellRuleSpec& /*rule*/)
    {
    }

    virtual void RenderClearSpellRule(std::uint16_t /*module_id*/) {}

    virtual void RenderClearSpellRules() {}

    virtual void RenderSetGlowColors(const std::array<int, 4>& /*colors*/) {}

    [[nodiscard]] virtual RenderAtmosphereSpec RenderGetAtmosphere() const { return {}; }

    virtual void RenderSetAtmosphereOverride(const RenderAtmosphereSpec& /*patch*/) {}

    virtual void RenderClearAtmosphereOverride() {}

    virtual void RenderSetAreaAtmosphere(std::uint16_t /*area_id*/,
                                         const RenderAtmosphereSpec& /*patch*/)
    {
    }

    virtual void RenderClearAreaAtmosphere(std::uint16_t /*area_id*/) {}

    virtual std::uint32_t RenderUpsertLight(const RenderDynamicLightSpec& /*light*/) { return 0U; }

    virtual bool RenderRemoveLight(std::uint32_t /*id*/) { return false; }

    virtual void RenderClearLights() {}

    virtual std::uint32_t RenderAddVRAMLightRule(const RenderVRAMLightRuleSpec& /*rule*/)
    {
        return 0U;
    }

    virtual void RenderClearVRAMLightRules() {}

    virtual void RenderSetMaterialProfile(std::string_view /*key*/,
                                          const RenderMaterialSpec& /*mat*/)
    {
    }

    virtual void RenderClearMaterialProfile(std::string_view /*key*/) {}

    virtual void RenderClearMaterialProfiles() {}

    virtual void RenderReloadOverrides() {}

    virtual void WeatherSet(const WeatherSpec& /*spec*/) {}

    virtual void WeatherClear() {}

    [[nodiscard]] virtual WeatherSpec WeatherGet(std::uint16_t /*area_id*/) const { return {}; }

    virtual void WeatherSetArea(std::uint16_t /*area_id*/, const WeatherSpec& /*spec*/) {}

    virtual void WeatherClearArea(std::uint16_t /*area_id*/) {}

    virtual std::size_t ParticlesEmit(const ParticleEmitSpec& /*spec*/) { return 0U; }

    virtual void ParticlesClear() {}

    [[nodiscard]] virtual std::size_t ParticlesCount() const { return 0U; }
};

struct ExtendedStatScaleSpec
{
    double mult = 1.0;
    std::int64_t flat = 0;
    std::int64_t cap = 0;
};

struct ExtendedEnemyScaleSpec
{
    ExtendedStatScaleSpec level{};
    ExtendedStatScaleSpec hp{};
    ExtendedStatScaleSpec ap{};
    ExtendedStatScaleSpec power{};
    ExtendedStatScaleSpec defense{};
    ExtendedStatScaleSpec agility{};
    ExtendedStatScaleSpec intelligence{};
    double phys_out_mult = 1.0;
    double phys_in_mult = 1.0;
    double mag_out_mult = 1.0;
    double mag_in_mult = 1.0;
    double ability_power_mult = 1.0;
    double ap_cost_mult = 1.0;
    std::array<std::int16_t, 9> resistance_overrides{
        -32768, -32768, -32768, -32768, -32768, -32768, -32768, -32768, -32768,
    };
    std::int16_t hit_rate_delta = 0;
    std::int16_t evasion_rate_delta = 0;
    std::int16_t crit_rate_delta = 0;
    std::int16_t counter_rate_delta = 0;
    std::int32_t phase_override = -1;
    double exp_mult = 1.0;
    double zenny_mult = 1.0;
    std::int64_t exp_flat = 0;
    std::int64_t zenny_flat = 0;
    std::int32_t drop_item_id = -1;
    std::int32_t drop_rate = -1;
    std::int32_t steal_item_id = -1;
    std::int32_t steal_rate = -1;
};

struct ExtendedEntitySnapshot
{
    std::string_view id{};
    std::string_view kind{};
    bool active = true;
    std::int64_t hp = 0;
    std::int64_t max_hp = 0;
    std::int64_t ap = 0;
    std::int64_t max_ap = 0;
    std::int64_t exp = 0;
    std::int64_t zenny = 0;
    std::int64_t level = 0;
};

struct ExtendedSpawnSpec
{
    std::uint32_t enemy_id = 0U;
    std::int32_t slot = -1;
    std::int32_t x = 0;
    std::int32_t y = 0;
    bool has_scale = false;
    ExtendedEnemyScaleSpec scale{};
};

struct ExtendedSdkOps
{
    std::int64_t (*get_limit)(std::string_view name, std::int64_t default_val) = nullptr;
    void (*set_limit)(std::string_view name, std::int64_t value) = nullptr;
    void (*clear_limit)(std::string_view name) = nullptr;
    void (*visit_limits)(void* ctx, void (*cb)(void*, std::string_view, std::int64_t)) = nullptr;

    std::uint32_t (*table_count)(std::string_view name, std::uint32_t default_count) = nullptr;
    void (*set_table_count)(std::string_view name, std::uint32_t count) = nullptr;
    bool (*has_table_count)(std::string_view name) = nullptr;

    bool (*get_entity)(std::string_view id, ExtendedEntitySnapshot& out) = nullptr;
    void (*set_entity)(const ExtendedEntitySnapshot& spec) = nullptr;
    void (*set_entity_attr)(std::string_view id, std::string_view key, double value) = nullptr;
    void (*visit_entity_attrs)(std::string_view id, void* ctx,
                               void (*cb)(void*, std::string_view, double)) = nullptr;
    bool (*remove_entity)(std::string_view id) = nullptr;
    std::size_t (*entity_count)() = nullptr;
    void (*visit_entities)(void* ctx, void (*cb)(void*, const ExtendedEntitySnapshot&)) = nullptr;
    void (*clear_entities)() = nullptr;

    void (*set_enemy_scale)(std::int32_t enemy_id, const ExtendedEnemyScaleSpec& spec) = nullptr;
    bool (*get_enemy_scale)(std::int32_t enemy_id, ExtendedEnemyScaleSpec& out) = nullptr;
    bool (*clear_enemy_scale)(std::int32_t enemy_id) = nullptr;
    std::size_t (*queue_enemy_spawn)(const ExtendedSpawnSpec& spec) = nullptr;
    std::size_t (*pending_spawn_count)() = nullptr;
};

struct VmConfig
{
    Limits limits{};
    Grants grants{};
    std::span<const HookSpec> specs{};
    IModActions* actions = nullptr;
    std::uint64_t rng_seed = 1U;
    std::span<const SettingEntry> settings{};
    const ModRecords* records = nullptr;
    const ExtendedSdkOps* extended = nullptr;
    const std::map<std::string, std::string>* scripts = nullptr;
    std::string_view storage{};
    std::string_view id{};
    MenuBindings menu{};
    std::function<std::string_view(std::string_view)> lookup{};
    bool (*valid_text)(std::string_view, std::string_view) = nullptr;
};

class Vm final
{
public:
    static constexpr int kMaxFailures = 3;

    [[nodiscard]] static std::expected<std::unique_ptr<Vm>, std::string>
    Create(const VmConfig& config);
    ~Vm();

    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    std::expected<void, std::string> Load(std::string_view chunk, std::string_view source);
    std::expected<void, std::string> LoadPack(const std::string& id, std::string_view data,
                                              std::string_view control,
                                              std::string_view data_updates = {},
                                              std::string_view data_final_fixes = {});
    std::expected<void, std::string> LoadData(std::string_view chunk, std::string_view source);
    void SetDataStage(DataStageState* state, std::string_view stage);
    std::expected<void, std::string> RunStageChunk(std::string_view chunk, std::string_view source,
                                                   std::string_view stage);
    void ClearDataOverrides();
    void CopyDataOverridesFrom(const Vm& other);
    [[nodiscard]] const DataStageState& DataStage() const;
    [[nodiscard]] PrototypeGraph& Prototypes();
    [[nodiscard]] const PrototypeGraph& Prototypes() const;
    void SetRuleRegistry(RulePipelineRegistry* rules);
    void SetOwnerId(std::string_view owner_id);
    [[nodiscard]] RulePipelineRegistry& Rules();
    [[nodiscard]] const RulePipelineRegistry& Rules() const;

    std::expected<std::int64_t, std::string> Filter(std::string_view api, std::int64_t value,
                                                    std::span<const std::int64_t> args,
                                                    std::int64_t min, std::int64_t max);
    std::expected<std::int64_t, std::string> Filter(std::string_view function, std::int64_t value,
                                                    std::int64_t min, std::int64_t max);

    std::expected<bool, std::string> Notify(std::string_view api,
                                            std::span<const std::int64_t> args, bool allow_cancel);

    std::expected<FuncCallResult, std::string> CallFuncPre(std::string_view api,
                                                           std::span<const std::int64_t> args);
    std::expected<FuncCallResult, std::string> CallFuncReplace(std::string_view api,
                                                               std::span<const std::int64_t> args,
                                                               const OriginalFunc& original);
    std::expected<std::int32_t, std::string> CallFuncPost(std::string_view api, std::int32_t result,
                                                          std::span<const std::int64_t> args);

    [[nodiscard]] bool HasFilter(std::string_view api) const;
    [[nodiscard]] bool HasEvent(std::string_view api) const;
    [[nodiscard]] bool HasFuncPre(std::string_view api) const;
    [[nodiscard]] bool HasFuncReplace(std::string_view api) const;
    [[nodiscard]] bool HasFuncPost(std::string_view api) const;
    [[nodiscard]] RegisteredHookSummary RegisteredHooks() const;
    [[nodiscard]] std::optional<bool> Toggle(std::string_view api) const;
    [[nodiscard]] std::optional<std::int64_t> Cap(std::string_view name) const;
    std::expected<bool, std::string> CallScriptOpcode(int op, std::uint32_t ctx_addr);
    [[nodiscard]] std::span<const RowOverride> DataOverrides(std::string_view table_api) const;

    [[nodiscard]] std::expected<std::string, std::string> Eval(std::string_view code);
    std::expected<bool, std::string> InvokeCallback(int callback_id,
                                                    std::span<const std::int64_t> args = {});
    std::expected<std::string, std::string> InvokeConsoleCommand(int callback_id,
                                                                 std::string_view arg_line);
    [[nodiscard]] std::expected<std::string, std::string> CallExport(std::string_view name,
                                                                     std::string_view encoded_args);
    [[nodiscard]] bool HasExport(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> ListExports() const;

    using HooksChangedCallback = std::function<void()>;
    void SetHooksChangedCallback(HooksChangedCallback callback);

    using RuntimeQueriesCallback = std::function<std::vector<ModInfo>()>;
    void SetRuntimeQueriesCallback(RuntimeQueriesCallback callback);

    using ExportCallCallback = std::function<std::expected<std::string, std::string>(
        std::string_view, std::string_view, std::string_view)>;
    void SetExportCallCallback(ExportCallCallback callback);

    using ExportQueryCallback = std::function<bool(std::string_view, std::string_view)>;
    using ExportListCallback = std::function<std::vector<std::string>(std::string_view)>;
    void SetExportQueryCallback(ExportQueryCallback callback);
    void SetExportListCallback(ExportListCallback callback);
    void SetRemoteCallbacks(RemoteRegisterCallback reg, RemoteRemoveCallback rem,
                            RemoteCallCallback call, RemoteListCallback list);
    void SetCommandCallbacks(CommandRegisterCallback reg, CommandRemoveCallback rem,
                             CommandCallCallback call, CommandListCallback list);
    void SetReloadCallback(ReloadCallback callback);
    [[nodiscard]] std::expected<std::string, std::string>
    InvokeRemoteMethod(std::string_view interface_name, std::string_view fn_name,
                       std::string_view encoded_args);
    [[nodiscard]] std::expected<std::string, std::string> InvokeCommand(std::string_view name,
                                                                        std::string_view parameter);
    std::expected<void, std::string> InvokeOnInit();
    std::expected<void, std::string> InvokeOnLoad();
    std::expected<void, std::string>
    InvokeOnConfigurationChanged(const ConfigurationChangeEvent& event);
    void Tick(std::uint64_t tick);
    [[nodiscard]] bool HasNthTickListeners() const noexcept;
    void ClearLiveRegistrations();
    [[nodiscard]] std::uint64_t RngState() const;
    void SetRngState(std::uint64_t state);
    [[nodiscard]] std::string SerializeStorage() const;
    bool RestoreStorage(std::string_view encoded);

    using CustomEventCallback = std::function<void(std::string_view, std::string_view)>;
    void SetCustomEventCallback(CustomEventCallback callback);
    void DeliverCustom(std::string_view event, std::string_view payload);

    void BeginEventFrame() noexcept;
    std::size_t DispatchStructuredEvent(const StructuredEvent& event);
    [[nodiscard]] std::size_t StructuredListenerCount() const noexcept;

    using Catalog = std::map<std::string, std::string, std::less<>>;
    [[nodiscard]] const Catalog& Translations() const;
    [[nodiscard]] bool Disabled() const;
    [[nodiscard]] int Failures() const;
    void ResetFailures() noexcept;

private:
    struct Impl;
    explicit Vm(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}
