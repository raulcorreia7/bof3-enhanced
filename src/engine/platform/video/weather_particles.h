#pragma once

#include "compat/psx/gpu/scene.h"
#include "engine/platform/video/quad_geometry.h"
#include "engine/platform/video/render_overrides.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace platform::gfx
{

inline constexpr std::size_t kMaxWeatherParticles = 1024U;
inline constexpr std::size_t kMaxWeatherParticleLights = 8U;
inline constexpr std::size_t kVerticesPerWeatherParticle = kQuadVertices;
inline constexpr std::size_t kIndicesPerWeatherParticle = kQuadIndices;
static_assert(kMaxWeatherParticles * kVerticesPerWeatherParticle <=
                  std::numeric_limits<std::uint16_t>::max(),
              "Weather particle vertex indices must fit in uint16_t");

// The atmospheric settings have their own saved order, independent of pack particle presets.
inline constexpr int kShowersMode = 11;

[[nodiscard]] constexpr std::uint32_t OutdoorClockTick(const FieldEnvironment& field) noexcept
{
    return (field.flags & SceneEnvFlagHasClock) != 0U ? field.clock_tick : field.frame;
}

[[nodiscard]] float WeatherStrength(const FieldEnvironment& field, int mode) noexcept;

enum class WeatherPreset : std::uint8_t
{
    Clear = 0,
    Rain = 1,
    Storm = 2,
    Snow = 3,
    Blizzard = 4,
    Dust = 5,
    Fireflies = 6,
    Embers = 7,
    Sandstorm = 8,
    Chrysm = 9,
    Leaves = 10,
};

enum class ParticleKind : std::uint8_t
{
    Rain = 0,
    RainSplash = 1,
    Snow = 2,
    Firefly = 3,
    Ember = 4,
    DesertSand = 5,
    ChrysmSparkle = 6,
    LeafPetal = 7,
    FlameCinder = 8,
    FrostShard = 9,
    ArcaneSpark = 10,
    HolyMote = 11,
    AuraMote = 12,
    ShimmerGlint = 13,
    LightBeam = 14,
    StarGlimmer = 15,
    SlashArc = 16,
    ImpactRing = 17,
    ClawRend = 18,
    LightningBolt = 19,
    VenomBubble = 20,
    VoidWisp = 21,
    RockDebris = 22,
    WaterDroplet = 23,
    SacredSigil = 24,
    StatusSpiral = 25,
    SoundWave = 26,
    ShieldHex = 27,
    DustMote = 28,
};

inline constexpr std::size_t kParticleKindCount = 29U;

enum class ParticleLayer : std::uint8_t
{
    Effect = 0, // ot[3] - behind foreground effects and strictly behind GameUI
    EffectFront = 1, // ot[2] - foreground weather, still strictly behind GameUI
};

struct WeatherConfig
{
    WeatherPreset preset = WeatherPreset::Clear;
    float intensity = 0.0F; // [0.0, 2.0]
    float wind_x = 0.0F; // normalized screen units/sec
    float wind_y = 0.0F;
    std::uint32_t tint_rgb = 0xFFFFFFU;
    float light_gain = 1.0F; // Radiance Cascades emissive spark multiplier
    bool enabled = false;

    bool operator==(const WeatherConfig&) const = default;
};

struct ParticleEmitParams
{
    ParticleKind kind = ParticleKind::Ember;
    ParticleLayer layer = ParticleLayer::Effect;
    std::size_t count = 8U;
    float origin_x = 0.5F; // [0.0, 1.0] normalized viewport space
    float origin_y = 0.5F;
    float spread_x = 0.12F;
    float spread_y = 0.08F;
    float speed = 0.25F;
    float size = 1.0F;
    float life_sec = 1.2F;
    float emissive = 0.0F;
    std::uint32_t color_rgb = 0xFFFFFFU;
    std::uint32_t end_color_rgb = 0U; // 0 keeps color_rgb; nonzero blends in Oklab
    float alpha_scale = 1.0F; // [0.1, 1.5] opacity multiplier
    float dir_angle_rad = 0.0F;
    float cone_half_angle_rad = 3.14159265F; // < pi emits directional cone around dir_angle_rad
    float gravity = 0.0F; // normalized screen-Y accel/sec^2 (+down, -up)
    float drag = 0.0F; // exponential velocity damping (1/sec)
    bool velocity_aligned = false; // rotates/stretches quad along (vx, vy)
    bool world_anchored = false; // shifts opposite camera pan on field
    bool animated_lifetime = false; // encodes normalized age in fractional vertex kind
    bool authored = false; // independent stream so optional bursts cannot shift later scene effects
};

struct WeatherParticleVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    float r = 1.0F;
    float g = 1.0F;
    float b = 1.0F;
    float a = 1.0F;
    float kind = 0.0F;
    float emissive = 0.0F;
};

[[nodiscard]] std::optional<WeatherPreset> FindWeatherPreset(std::string_view name) noexcept;
[[nodiscard]] std::string_view WeatherPresetName(WeatherPreset preset) noexcept;
[[nodiscard]] std::optional<ParticleKind> FindParticleKind(std::string_view name) noexcept;
[[nodiscard]] std::string_view ParticleKindName(ParticleKind kind) noexcept;
[[nodiscard]] WeatherConfig MakeDefaultWeatherConfig(WeatherPreset preset,
                                                     float intensity = 1.0F) noexcept;

// Runtime state API (zero heap allocation in steady state; hard-disabled in --vanilla).
void SetWeatherVanillaDisabled(bool disabled) noexcept;
[[nodiscard]] bool IsWeatherVanillaDisabled() noexcept;

void SetWeatherOverride(const WeatherConfig& config) noexcept;
void ClearWeatherOverride() noexcept;
void SetAreaWeatherOverride(std::uint16_t area_id, const WeatherConfig& config) noexcept;
void ClearAreaWeatherOverride(std::uint16_t area_id) noexcept;
void ClearWeatherModOverrides() noexcept;

[[nodiscard]] WeatherConfig GetEffectiveWeather(std::uint16_t area_id = 0U) noexcept;

// The field shader can project the built-in sky. Mod overrides always use the CPU pool.
[[nodiscard]] bool UsesWeatherParticlePool(std::uint16_t area_id) noexcept;
void SetBuiltinWeather(const FieldEnvironment& field, int weather_mode, int ambient_particles_level,
                       bool projected = false) noexcept;

// Pre-allocated SOA particle pool operations (zero heap allocations per frame).
void SeedWeatherParticles(std::uint32_t seed) noexcept;
void ClearParticles() noexcept;
[[nodiscard]] std::size_t ActiveParticleCount() noexcept;
[[nodiscard]] bool HasActiveWeatherParticles(std::uint16_t area_id = 0U) noexcept;

// Updates active logical viewport width used to align widescreen particle light coordinates.
void SetWeatherLogicalViewWidth(float width) noexcept;

// Returns number of particles actually emitted into the fixed-capacity pool.
std::size_t EmitParticles(const ParticleEmitParams& params) noexcept;

// Steps active weather spawner and particle physics by dt_sec for the active area.
void StepWeatherParticles(float dt_sec, std::uint16_t area_id = 0U, float cam_dx_norm = 0.0F,
                          float cam_dy_norm = 0.0F) noexcept;

// Writes depth-sorted billboard quad vertices (Effect first, then EffectFront) into out.
// Returns vertex count (always a multiple of 4). Pair with FillQuadIndices for drawing.
// Zero allocations.
std::size_t FillParticleVertices(WeatherParticleVertex* out, std::size_t capacity, float view_w,
                                 float view_h) noexcept;

// Extracts up to kMaxWeatherParticleLights brightest emissive sparks for Radiance Cascades.
std::size_t FillParticleLights(RenderDynamicLight* out, std::size_t capacity,
                               float logical_view_w = 0.0F) noexcept;
[[nodiscard]] bool HasActiveParticleLights() noexcept;

// Coalesces multiple weather particle queries/updates on the calling thread into one lock acquire.
class ScopedWeatherLock final
{
public:
    ScopedWeatherLock() noexcept;
    ~ScopedWeatherLock() noexcept;
    ScopedWeatherLock(const ScopedWeatherLock&) = delete;
    ScopedWeatherLock& operator=(const ScopedWeatherLock&) = delete;
};

} // namespace platform::gfx
