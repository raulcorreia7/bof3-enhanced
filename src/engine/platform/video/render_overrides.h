#pragma once

#include "compat/psx/gpu/scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::gfx
{

inline constexpr std::size_t kMaxDynamicLights = 16U;
inline constexpr std::size_t kMaxVRAMLightRules = 16U;
inline constexpr std::size_t kMaxActiveLightImpulses = 32U;

enum class LightImpulsePreset : std::uint8_t
{
    Custom = 0,
    Fire = 1,
    Thunder = 2,
    Frost = 3,
    Holy = 4,
    Earth = 5,
    Dragon = 6,
    Wind = 7,
    Heal = 8,
};

struct RenderImpulseProfile
{
    LightImpulsePreset preset = LightImpulsePreset::Custom;
    std::uint32_t color_rgb = 0xFFFFFFU;
    float radius = 64.0F;
    float peak_intensity = 1.0F;
    float duration_sec = 0.35F;
    float attack_sec = 0.03F;
    float decay_power = 2.0F;
    float flicker_amp = 0.0F;
    float flicker_hz = 0.0F;
};

struct RenderSpellRule
{
    std::optional<bool> suppress = std::nullopt;
    float gain = 1.0F;
    std::optional<std::uint32_t> color_tint = std::nullopt;
};

struct RenderAtmosphereOverride
{
    std::optional<SceneEnvironment> region = std::nullopt;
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
    std::optional<std::uint32_t> ambient_color = std::nullopt;
    std::optional<std::uint32_t> key_color = std::nullopt;
    std::optional<int> weather = std::nullopt;
    std::optional<int> color_grade = std::nullopt;
    std::optional<bool> ambient_particles = std::nullopt;
    std::optional<bool> water_effects = std::nullopt;
    std::optional<bool> scene_detail = std::nullopt;
    std::optional<std::array<int, 4>> glow_colors = std::nullopt;
    bool builtin_only = false;

    [[nodiscard]] bool Empty() const noexcept;
    void MergeFrom(const RenderAtmosphereOverride& patch) noexcept;
};

enum class LightSpace : std::uint8_t
{
    Screen = 0,
    World = 1,
    Actor = 2,
};

struct RenderDynamicLight
{
    std::uint32_t id = 0U;
    LightSpace space = LightSpace::Screen;
    float x = 0.0F;
    float y = 0.0F;
    float view_z = 0.0F;
    float radius = 32.0F;
    float intensity = 1.0F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    float flicker_amp = 0.0F;
    float flicker_hz = 0.0F;
    bool enabled = true;
    bool spell_derived = false;
    // Only a canonical position triplet in world space holds signed field Z in view_z.
    bool position_triplet = false;
};

struct RenderLightImpulse
{
    std::uint32_t id = 0U;
    LightSpace space = LightSpace::Screen;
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
    float elapsed_sec = 0.0F;
    bool active = false;
};

struct RenderVRAMLightRule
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

enum class MaterialSurfaceClass : std::uint8_t
{
    Global = 0,
    Ground = 1,
    Actor = 2,
    Raised = 3,
};

struct RenderMaterialProfile
{
    float roughness = 0.82F;
    float metallic = 0.0F;
    float normal_strength = 0.0F;
    float specular_strength = 0.0F;
    float emissive_gain = 1.0F;
    float rim_gain = 1.0F;
    float ao_gain = 1.0F;
    std::uint32_t albedo_tint = 0xFFFFFFU;
    bool active = false;
};

struct RenderAreaLights
{
    std::vector<RenderDynamicLight> dynamic_lights;
    std::vector<RenderVRAMLightRule> vram_light_rules;
    // At publication only fields authored by the area override the final global layer.
    std::map<std::uint32_t, std::uint16_t> light_fields;
};

struct RenderOverrides
{
    std::vector<std::pair<std::uint16_t, RenderSpellRule>> spell_rules;
    RenderAtmosphereOverride global_atmosphere;
    std::vector<std::pair<std::uint16_t, RenderAtmosphereOverride>> area_atmosphere;
    std::vector<RenderDynamicLight> dynamic_lights;
    std::vector<RenderVRAMLightRule> vram_light_rules;
    std::map<std::uint16_t, RenderAreaLights> area_lights;
    // Keep names out of the per-frame light records. Distinct names never alias a numeric ID.
    std::map<std::uint32_t, std::string> light_names;
    std::array<RenderMaterialProfile, 4> surface_materials{};
    std::array<RenderImpulseProfile, 9> impulse_profiles{};
    std::array<bool, 9> has_impulse_override{};

    [[nodiscard]] bool HasAnyActive() const noexcept;
    [[nodiscard]] bool HasDynamicLights() const noexcept;
    [[nodiscard]] bool HasMaterialOverrides() const noexcept;
    void Clear() noexcept;
};

namespace detail
{
// The file parser and live script bindings use the same value limits and defaults.
inline constexpr float kMaxLightIntensity = 4.0F;
inline constexpr float kMinImpulseDecayPower = 0.5F;
extern const std::array<RenderImpulseProfile, 9> kDefaultImpulseProfiles;

[[nodiscard]] float ClampFinite(float value, float lo, float hi, float fallback) noexcept;
[[nodiscard]] std::optional<MaterialSurfaceClass> ParseSurfaceClass(std::string_view key) noexcept;
void SanitizeSpellRule(RenderSpellRule& rule) noexcept;
void SanitizeAtmosphere(RenderAtmosphereOverride& atmosphere) noexcept;
void SanitizeDynamicLight(RenderDynamicLight& light) noexcept;
void SanitizeVRAMRule(RenderVRAMLightRule& rule) noexcept;
void SanitizeMaterial(RenderMaterialProfile& material) noexcept;
void SanitizeImpulse(RenderLightImpulse& impulse) noexcept;
void InheritLight(RenderDynamicLight& light, const RenderDynamicLight& base,
                  std::uint16_t fields) noexcept;
} // namespace detail

void SetRenderSpellRule(std::uint16_t module_id, const RenderSpellRule& rule);
void ClearRenderSpellRule(std::uint16_t module_id);
void ClearRenderSpellRules();

void SetRenderAtmosphereOverride(const RenderAtmosphereOverride& patch);
void ClearRenderAtmosphereOverride();
void SetRenderAreaAtmosphere(std::uint16_t area_id, const RenderAtmosphereOverride& patch);
void ClearRenderAreaAtmosphere(std::uint16_t area_id);
[[nodiscard]] RenderAtmosphereOverride GetEffectiveRenderAtmosphere() noexcept;
[[nodiscard]] RenderAtmosphereOverride ResolveAtmosphereForArea(std::uint16_t area_id) noexcept;

[[nodiscard]] std::uint32_t UpsertRenderDynamicLight(RenderDynamicLight light);
bool RemoveRenderDynamicLight(std::uint32_t id);
void ClearRenderDynamicLights();

[[nodiscard]] std::uint32_t AddRenderVRAMLightRule(RenderVRAMLightRule rule);
void ClearRenderVRAMLightRules();

void SetRenderMaterialProfile(std::string_view key, const RenderMaterialProfile& profile);
void ClearRenderMaterialProfile(std::string_view key);
void ClearRenderMaterialProfiles();

void SetPackRenderOverrides(const RenderOverrides& pack_overrides);
void ClearRenderModOverrides();
bool ReloadRenderOverrides();

[[nodiscard]] std::optional<RenderSpellRule> ResolveRenderSpellRule(std::uint16_t module_id);
[[nodiscard]] RenderMaterialProfile
ResolveRenderMaterialForClass(MaterialSurfaceClass surface_class) noexcept;
[[nodiscard]] bool HasAnyRenderOverrides() noexcept;
[[nodiscard]] bool HasRenderMaterialOverrides() noexcept;
[[nodiscard]] std::size_t
FillEffectiveVRAMLightRules(RenderVRAMLightRule* out, std::size_t capacity,
                            std::optional<std::uint16_t> area = {}) noexcept;

void SetRenderImpulsesEnabled(bool enabled) noexcept;
[[nodiscard]] std::optional<LightImpulsePreset>
FindLightImpulsePreset(std::string_view name) noexcept;
[[nodiscard]] float EvaluateLightImpulseIntensity(const RenderLightImpulse& impulse) noexcept;
[[nodiscard]] std::uint32_t TriggerRenderLightImpulse(RenderLightImpulse impulse);
[[nodiscard]] std::uint32_t TriggerRenderLightImpulsePreset(std::string_view preset_name, float x,
                                                            float y,
                                                            LightSpace space = LightSpace::Screen,
                                                            float scale = 1.0F);
void StepRenderLightImpulses(float dt_sec) noexcept;
void ClearRenderLightImpulses() noexcept;
[[nodiscard]] std::size_t ActiveRenderLightImpulseCount() noexcept;

[[nodiscard]] bool ParseRenderOverridesTOML(std::string_view text, RenderOverrides& out);
[[nodiscard]] bool MergeRenderOverridesTOML(std::string_view text, RenderOverrides& out);
[[nodiscard]] bool MergeLightingDocument(std::string_view id, std::string_view text,
                                         RenderOverrides& out);

} // namespace platform::gfx
