#include "platform/video/weather_particles.h"

#include "base/strings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <string>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace platform
{
namespace
{
constexpr float kPi2 = 6.283185307179586F;
constexpr float kMaxDtSec = 0.1F;
constexpr float kMinLifeSec = 0.05F;
constexpr float kMaxIntensity = 2.0F;
constexpr float kInv255 = 1.0F / 255.0F;
constexpr float kSplashGroundMinY = 0.62F;
constexpr float kSplashGroundMaxY = 0.96F;
constexpr float kMinEmissiveForLight = 0.35F;
constexpr std::uint32_t kDefaultSeed = 0x9E3779B9U;

struct ParticleSOA
{
    std::array<float, kMaxWeatherParticles> pos_x{};
    std::array<float, kMaxWeatherParticles> pos_y{};
    std::array<float, kMaxWeatherParticles> vel_x{};
    std::array<float, kMaxWeatherParticles> vel_y{};
    std::array<float, kMaxWeatherParticles> size_x{};
    std::array<float, kMaxWeatherParticles> size_y{};
    std::array<float, kMaxWeatherParticles> life{};
    std::array<float, kMaxWeatherParticles> max_life{};
    std::array<float, kMaxWeatherParticles> phase{};
    std::array<float, kMaxWeatherParticles> r{};
    std::array<float, kMaxWeatherParticles> g{};
    std::array<float, kMaxWeatherParticles> b{};
    std::array<float, kMaxWeatherParticles> a{};
    std::array<float, kMaxWeatherParticles> emissive{};
    std::array<std::uint8_t, kMaxWeatherParticles> kind{};
    std::array<std::uint8_t, kMaxWeatherParticles> layer{};
    std::size_t count = 0U;
    std::uint32_t rng = kDefaultSeed;
    float spawn_accum = 0.0F;

    void Reset() noexcept
    {
        count = 0U;
        spawn_accum = 0.0F;
    }

    [[nodiscard]] float NextFloat01() noexcept
    {
        std::uint32_t x = rng;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        rng = x != 0U ? x : kDefaultSeed;
        return static_cast<float>(rng & 0x00FFFFFFU) * (1.0F / 16777216.0F);
    }

    [[nodiscard]] float NextRange(float lo, float hi) noexcept
    {
        return lo + ((hi - lo) * NextFloat01());
    }

    void RemoveAt(std::size_t idx) noexcept
    {
        if (idx >= count)
        {
            return;
        }
        const std::size_t last = count - 1U;
        if (idx != last)
        {
            pos_x[idx] = pos_x[last];
            pos_y[idx] = pos_y[last];
            vel_x[idx] = vel_x[last];
            vel_y[idx] = vel_y[last];
            size_x[idx] = size_x[last];
            size_y[idx] = size_y[last];
            life[idx] = life[last];
            max_life[idx] = max_life[last];
            phase[idx] = phase[last];
            r[idx] = r[last];
            g[idx] = g[last];
            b[idx] = b[last];
            a[idx] = a[last];
            emissive[idx] = emissive[last];
            kind[idx] = kind[last];
            layer[idx] = layer[last];
        }
        --count;
    }
};

struct WeatherState
{
    std::mutex mutex;
    bool vanilla_disabled = false;
    bool has_global_override = false;
    WeatherConfig global_override{};
    WeatherPresetTable pack_table{};
    std::array<std::optional<WeatherConfig>, 512> area_overrides{};
    ParticleSOA pool{};
    std::array<std::size_t, kMaxWeatherParticles> light_candidates{};
    std::uint32_t next_light_id = 0x70000000U;
};

WeatherState& State() noexcept
{
    static WeatherState s_state;
    return s_state;
}

void UnpackRGB(std::uint32_t rgb, float& r, float& g, float& b) noexcept
{
    r = static_cast<float>((rgb >> 16U) & 0xFFU) * kInv255;
    g = static_cast<float>((rgb >> 8U) & 0xFFU) * kInv255;
    b = static_cast<float>(rgb & 0xFFU) * kInv255;
}

WeatherConfig ResolveConfigLocked(const WeatherState& st, std::uint16_t area_id) noexcept
{
    if (st.vanilla_disabled)
    {
        return {};
    }
    if (area_id < st.area_overrides.size() && st.area_overrides[area_id].has_value())
    {
        return *st.area_overrides[area_id];
    }
    if (st.has_global_override)
    {
        return st.global_override;
    }
    if (area_id < st.pack_table.area_overrides.size() &&
        st.pack_table.area_overrides[area_id].has_value())
    {
        return *st.pack_table.area_overrides[area_id];
    }
    return st.pack_table.global;
}

void PushOneLocked(ParticleSOA& pool, ParticleKind kind, ParticleLayer layer, float px, float py,
                   float vx, float vy, float sx, float sy, float life_sec, float r, float g,
                   float b, float a, float emissive) noexcept
{
    if (pool.count >= kMaxWeatherParticles)
    {
        return;
    }
    const std::size_t i = pool.count++;
    pool.pos_x[i] = px;
    pool.pos_y[i] = py;
    pool.vel_x[i] = vx;
    pool.vel_y[i] = vy;
    pool.size_x[i] = sx;
    pool.size_y[i] = sy;
    pool.life[i] = 0.0F;
    pool.max_life[i] = std::max(kMinLifeSec, life_sec);
    pool.phase[i] = pool.NextRange(0.0F, kPi2);
    pool.r[i] = r;
    pool.g[i] = g;
    pool.b[i] = b;
    pool.a[i] = a;
    pool.emissive[i] = emissive;
    pool.kind[i] = static_cast<std::uint8_t>(kind);
    pool.layer[i] = static_cast<std::uint8_t>(layer);
}

void SpawnAmbientParticleLocked(ParticleSOA& pool, const WeatherConfig& cfg) noexcept
{
    float tr = 1.0F;
    float tg = 1.0F;
    float tb = 1.0F;
    UnpackRGB(cfg.tint_rgb, tr, tg, tb);
    const ParticleLayer layer =
        pool.NextFloat01() < 0.35F ? ParticleLayer::EffectFront : ParticleLayer::Effect;

    switch (cfg.preset)
    {
    case WeatherPreset::Rain:
    case WeatherPreset::Storm:
    {
        const bool storm = cfg.preset == WeatherPreset::Storm;
        const float wind = cfg.wind_x + (storm ? -0.32F : -0.10F);
        const float vy = storm ? pool.NextRange(1.45F, 1.85F) : pool.NextRange(1.05F, 1.40F);
        PushOneLocked(pool, ParticleKind::Rain, layer, pool.NextRange(-0.08F, 1.18F), -0.06F, wind,
                      vy, storm ? 2.6F : 2.0F, storm ? 24.0F : 18.0F, pool.NextRange(0.65F, 0.95F),
                      0.72F * tr, 0.84F * tg, 1.0F * tb, storm ? 0.56F : 0.44F, 0.0F);
        break;
    }
    case WeatherPreset::Snow:
    case WeatherPreset::Blizzard:
    {
        const bool bliz = cfg.preset == WeatherPreset::Blizzard;
        const float sz = bliz ? pool.NextRange(3.0F, 6.2F) : pool.NextRange(2.4F, 5.2F);
        PushOneLocked(pool, ParticleKind::Snow, layer, pool.NextRange(-0.10F, 1.15F), -0.04F,
                      cfg.wind_x + (bliz ? -0.45F : -0.04F),
                      bliz ? pool.NextRange(0.32F, 0.52F) : pool.NextRange(0.11F, 0.22F), sz, sz,
                      pool.NextRange(3.2F, 5.8F), 0.96F * tr, 0.98F * tg, 1.0F * tb,
                      bliz ? 0.72F : 0.62F, 0.0F);
        break;
    }
    case WeatherPreset::Fireflies:
    {
        const float sz = pool.NextRange(6.0F, 10.5F);
        PushOneLocked(pool, ParticleKind::Firefly, layer, pool.NextRange(0.05F, 0.95F),
                      pool.NextRange(0.15F, 0.88F), pool.NextRange(-0.03F, 0.03F),
                      pool.NextRange(-0.03F, 0.02F), sz, sz, pool.NextRange(3.5F, 6.5F), 1.0F * tr,
                      0.92F * tg, 0.42F * tb, 0.85F, 0.95F * cfg.light_gain);
        break;
    }
    case WeatherPreset::Embers:
    {
        const float sz = pool.NextRange(3.5F, 7.2F);
        PushOneLocked(pool, ParticleKind::Ember, layer, pool.NextRange(0.02F, 0.98F),
                      pool.NextRange(0.75F, 1.05F), cfg.wind_x + pool.NextRange(-0.08F, 0.10F),
                      pool.NextRange(-0.34F, -0.14F), sz, sz, pool.NextRange(1.8F, 3.6F), 1.0F * tr,
                      0.48F * tg, 0.16F * tb, 0.90F, 1.0F * cfg.light_gain);
        break;
    }
    case WeatherPreset::Sandstorm:
    case WeatherPreset::Dust:
    {
        const bool sand = cfg.preset == WeatherPreset::Sandstorm;
        PushOneLocked(pool, ParticleKind::DesertSand, layer,
                      sand ? -0.06F : pool.NextRange(0.0F, 1.0F), pool.NextRange(0.05F, 0.95F),
                      sand ? pool.NextRange(0.85F, 1.45F) + cfg.wind_x
                           : pool.NextRange(0.05F, 0.14F),
                      sand ? pool.NextRange(-0.04F, 0.09F) : pool.NextRange(-0.02F, 0.03F),
                      sand ? 22.0F : 7.0F, sand ? 2.8F : 3.2F,
                      sand ? pool.NextRange(0.85F, 1.35F) : pool.NextRange(2.8F, 5.2F),
                      (sand ? 0.86F : 0.84F) * tr, (sand ? 0.69F : 0.78F) * tg,
                      (sand ? 0.42F : 0.64F) * tb, sand ? 0.42F : 0.28F, 0.0F);
        break;
    }
    case WeatherPreset::Chrysm:
    {
        const float sz = pool.NextRange(5.5F, 10.0F);
        const bool cyan = pool.NextFloat01() < 0.65F;
        PushOneLocked(pool, ParticleKind::ChrysmSparkle, layer, pool.NextRange(0.06F, 0.94F),
                      pool.NextRange(0.10F, 0.90F), pool.NextRange(-0.02F, 0.02F),
                      pool.NextRange(-0.07F, -0.02F), sz, sz, pool.NextRange(1.8F, 3.8F),
                      (cyan ? 0.45F : 1.0F) * tr, (cyan ? 0.95F : 0.86F) * tg,
                      (cyan ? 1.0F : 0.48F) * tb, 0.92F, 0.90F * cfg.light_gain);
        break;
    }
    case WeatherPreset::Leaves:
    {
        const float sz = pool.NextRange(5.5F, 9.0F);
        const bool petal = pool.NextFloat01() < 0.45F;
        PushOneLocked(pool, ParticleKind::LeafPetal, layer, pool.NextRange(-0.05F, 1.05F), -0.04F,
                      cfg.wind_x + pool.NextRange(-0.06F, 0.08F), pool.NextRange(0.11F, 0.20F),
                      sz * 0.75F, sz, pool.NextRange(3.5F, 6.2F), (petal ? 0.96F : 0.62F) * tr,
                      (petal ? 0.68F : 0.80F) * tg, (petal ? 0.74F : 0.36F) * tb, 0.78F, 0.0F);
        break;
    }
    case WeatherPreset::Clear:
        break;
    }
}

float SpawnRateFor(const WeatherConfig& cfg) noexcept
{
    if (!cfg.enabled || cfg.intensity <= 0.0F)
    {
        return 0.0F;
    }
    const float k = std::clamp(cfg.intensity, 0.0F, kMaxIntensity);
    switch (cfg.preset)
    {
    case WeatherPreset::Rain:
        return 140.0F * k;
    case WeatherPreset::Storm:
        return 260.0F * k;
    case WeatherPreset::Snow:
        return 42.0F * k;
    case WeatherPreset::Blizzard:
        return 125.0F * k;
    case WeatherPreset::Dust:
        return 16.0F * k;
    case WeatherPreset::Fireflies:
        return 10.0F * k;
    case WeatherPreset::Embers:
        return 36.0F * k;
    case WeatherPreset::Sandstorm:
        return 165.0F * k;
    case WeatherPreset::Chrysm:
        return 24.0F * k;
    case WeatherPreset::Leaves:
        return 14.0F * k;
    case WeatherPreset::Clear:
        return 0.0F;
    }
    return 0.0F;
}

float EffectiveAlpha(const ParticleSOA& pool, std::size_t i) noexcept
{
    const float t = std::clamp(pool.life[i] / pool.max_life[i], 0.0F, 1.0F);
    const auto kind = static_cast<ParticleKind>(pool.kind[i]);
    if (kind == ParticleKind::Firefly || kind == ParticleKind::ChrysmSparkle)
    {
        const float env = std::sin(t * 3.14159265F);
        const float twinkle = 0.55F + (0.45F * std::sin((pool.life[i] * 7.5F) + pool.phase[i]));
        return pool.a[i] * env * twinkle;
    }
    if (kind == ParticleKind::RainSplash)
    {
        return pool.a[i] * (1.0F - t);
    }
    const float fade_in = std::min(1.0F, t * 5.0F);
    const float fade_out = std::min(1.0F, (1.0F - t) * 3.5F);
    return pool.a[i] * fade_in * fade_out;
}

void EmitQuad(WeatherParticleVertex* out, std::size_t& written, float cx, float cy, float hw,
              float hh, float r, float g, float b, float a, float kind, float emissive) noexcept
{
    const float x0 = cx - hw;
    const float x1 = cx + hw;
    const float y0 = cy - hh;
    const float y1 = cy + hh;
    out[written++] = {x0, y0, 0.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {x1, y0, 1.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {x1, y1, 1.0F, 1.0F, r, g, b, a, kind, emissive};
    out[written++] = {x0, y0, 0.0F, 0.0F, r, g, b, a, kind, emissive};
    out[written++] = {x1, y1, 1.0F, 1.0F, r, g, b, a, kind, emissive};
    out[written++] = {x0, y1, 0.0F, 1.0F, r, g, b, a, kind, emissive};
}

void ParseConfigSection(const toml::table& tbl, WeatherConfig& out) noexcept
{
    if (auto preset_str = tbl["preset"].value<std::string_view>())
    {
        if (auto p = FindWeatherPreset(*preset_str))
        {
            out = MakeDefaultWeatherConfig(*p, out.intensity > 0.0F ? out.intensity : 1.0F);
        }
    }
    if (auto intensity = tbl["intensity"].value<double>())
    {
        out.intensity =
            static_cast<float>(std::clamp(*intensity, 0.0, static_cast<double>(kMaxIntensity)));
    }
    if (auto wx = tbl["wind_x"].value<double>())
    {
        out.wind_x = static_cast<float>(*wx);
    }
    if (auto wy = tbl["wind_y"].value<double>())
    {
        out.wind_y = static_cast<float>(*wy);
    }
    if (auto tint = tbl["tint"].value<std::int64_t>())
    {
        out.tint_rgb = static_cast<std::uint32_t>(*tint) & 0xFFFFFFU;
    }
    else if (auto tint_rgb = tbl["tint_rgb"].value<std::int64_t>())
    {
        out.tint_rgb = static_cast<std::uint32_t>(*tint_rgb) & 0xFFFFFFU;
    }
    if (auto lg = tbl["light_gain"].value<double>())
    {
        out.light_gain = static_cast<float>(std::clamp(*lg, 0.0, 4.0));
    }
    if (auto en = tbl["enabled"].value<bool>())
    {
        out.enabled = *en;
    }
    else
    {
        out.enabled = out.preset != WeatherPreset::Clear && out.intensity > 0.0F;
    }
}
} // namespace

std::optional<WeatherPreset> FindWeatherPreset(std::string_view name) noexcept
{
    const std::string lower = core::LowerAscii(name);
    if (lower == "clear" || lower == "none" || lower == "off")
    {
        return WeatherPreset::Clear;
    }
    if (lower == "rain")
    {
        return WeatherPreset::Rain;
    }
    if (lower == "storm")
    {
        return WeatherPreset::Storm;
    }
    if (lower == "snow")
    {
        return WeatherPreset::Snow;
    }
    if (lower == "blizzard")
    {
        return WeatherPreset::Blizzard;
    }
    if (lower == "dust")
    {
        return WeatherPreset::Dust;
    }
    if (lower == "fireflies" || lower == "firefly")
    {
        return WeatherPreset::Fireflies;
    }
    if (lower == "embers" || lower == "ember" || lower == "ash")
    {
        return WeatherPreset::Embers;
    }
    if (lower == "sandstorm" || lower == "sand")
    {
        return WeatherPreset::Sandstorm;
    }
    if (lower == "chrysm" || lower == "sparkles")
    {
        return WeatherPreset::Chrysm;
    }
    if (lower == "leaves" || lower == "petals")
    {
        return WeatherPreset::Leaves;
    }
    return std::nullopt;
}

std::string_view WeatherPresetName(WeatherPreset preset) noexcept
{
    switch (preset)
    {
    case WeatherPreset::Clear:
        return "clear";
    case WeatherPreset::Rain:
        return "rain";
    case WeatherPreset::Storm:
        return "storm";
    case WeatherPreset::Snow:
        return "snow";
    case WeatherPreset::Blizzard:
        return "blizzard";
    case WeatherPreset::Dust:
        return "dust";
    case WeatherPreset::Fireflies:
        return "fireflies";
    case WeatherPreset::Embers:
        return "embers";
    case WeatherPreset::Sandstorm:
        return "sandstorm";
    case WeatherPreset::Chrysm:
        return "chrysm";
    case WeatherPreset::Leaves:
        return "leaves";
    }
    return "clear";
}

std::optional<ParticleKind> FindParticleKind(std::string_view name) noexcept
{
    const std::string lower = core::LowerAscii(name);
    if (lower == "rain")
    {
        return ParticleKind::Rain;
    }
    if (lower == "splash" || lower == "rain_splash")
    {
        return ParticleKind::RainSplash;
    }
    if (lower == "snow")
    {
        return ParticleKind::Snow;
    }
    if (lower == "firefly" || lower == "fireflies")
    {
        return ParticleKind::Firefly;
    }
    if (lower == "ember" || lower == "embers")
    {
        return ParticleKind::Ember;
    }
    if (lower == "sand" || lower == "desert_sand")
    {
        return ParticleKind::DesertSand;
    }
    if (lower == "chrysm" || lower == "chrysm_sparkle" || lower == "sparkle")
    {
        return ParticleKind::ChrysmSparkle;
    }
    if (lower == "leaf" || lower == "petal" || lower == "leaf_petal")
    {
        return ParticleKind::LeafPetal;
    }
    return std::nullopt;
}

std::string_view ParticleKindName(ParticleKind kind) noexcept
{
    switch (kind)
    {
    case ParticleKind::Rain:
        return "rain";
    case ParticleKind::RainSplash:
        return "rain_splash";
    case ParticleKind::Snow:
        return "snow";
    case ParticleKind::Firefly:
        return "firefly";
    case ParticleKind::Ember:
        return "ember";
    case ParticleKind::DesertSand:
        return "desert_sand";
    case ParticleKind::ChrysmSparkle:
        return "chrysm_sparkle";
    case ParticleKind::LeafPetal:
        return "leaf_petal";
    }
    return "ember";
}

WeatherConfig MakeDefaultWeatherConfig(WeatherPreset preset, float intensity) noexcept
{
    WeatherConfig cfg{};
    cfg.preset = preset;
    cfg.intensity = std::clamp(intensity, 0.0F, kMaxIntensity);
    cfg.enabled = preset != WeatherPreset::Clear && cfg.intensity > 0.0F;
    return cfg;
}

bool ParseWeatherPresetsTOML(std::string_view text, WeatherPresetTable& out)
{
    toml::parse_result res = toml::parse(text);
    if (!res)
    {
        return false;
    }
    const toml::table& root = res.table();
    if (auto schema = root["schema"].value<std::int64_t>())
    {
        if (*schema != 1)
        {
            return false;
        }
        out.schema = 1U;
    }
    if (const auto* w = root["weather"].as_table())
    {
        ParseConfigSection(*w, out.global);
    }
    if (const auto* areas = root["area"].as_table())
    {
        for (const auto& [key, val] : *areas)
        {
            const auto* tbl = val.as_table();
            if (tbl == nullptr)
            {
                continue;
            }
            const std::string_view sv = key.str();
            std::uint32_t area_id = 0U;
            bool ok = !sv.empty();
            for (char ch : sv)
            {
                if (ch < '0' || ch > '9')
                {
                    ok = false;
                    break;
                }
                area_id = (area_id * 10U) + static_cast<std::uint32_t>(ch - '0');
            }
            if (!ok || area_id >= out.area_overrides.size())
            {
                continue;
            }
            WeatherConfig cfg{};
            ParseConfigSection(*tbl, cfg);
            out.area_overrides[area_id] = cfg;
        }
    }
    return true;
}

void SetWeatherVanillaDisabled(bool disabled) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.vanilla_disabled = disabled;
    if (disabled)
    {
        st.pool.Reset();
    }
}

bool IsWeatherVanillaDisabled() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    return st.vanilla_disabled;
}

void SetWeatherOverride(const WeatherConfig& config) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.has_global_override = true;
    st.global_override = config;
}

void ClearWeatherOverride() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.has_global_override = false;
    st.global_override = {};
}

void SetAreaWeatherOverride(std::uint16_t area_id, const WeatherConfig& config) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (area_id < st.area_overrides.size())
    {
        st.area_overrides[area_id] = config;
    }
}

void ClearAreaWeatherOverride(std::uint16_t area_id) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (area_id < st.area_overrides.size())
    {
        st.area_overrides[area_id].reset();
    }
}

void SetPackWeatherTable(const WeatherPresetTable& table) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.pack_table = table;
}

void ClearWeatherModOverrides() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.has_global_override = false;
    st.global_override = {};
    st.pack_table = {};
    for (auto& slot : st.area_overrides)
    {
        slot.reset();
    }
    st.pool.Reset();
}

WeatherConfig GetEffectiveWeather(std::uint16_t area_id) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    return ResolveConfigLocked(st, area_id);
}

void SeedWeatherParticles(std::uint32_t seed) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.pool.rng = seed != 0U ? seed : kDefaultSeed;
}

void ClearParticles() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    st.pool.Reset();
}

std::size_t ActiveParticleCount() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    return st.vanilla_disabled ? 0U : st.pool.count;
}

bool HasActiveWeatherParticles() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    return !st.vanilla_disabled && st.pool.count > 0U;
}

std::size_t EmitParticles(const ParticleEmitParams& params) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (st.vanilla_disabled || params.count == 0U)
    {
        return 0U;
    }
    float cr = 1.0F;
    float cg = 1.0F;
    float cb = 1.0F;
    UnpackRGB(params.color_rgb, cr, cg, cb);
    const std::size_t to_emit = std::min(params.count, kMaxWeatherParticles - st.pool.count);
    for (std::size_t n = 0; n < to_emit; ++n)
    {
        const float px = params.origin_x + st.pool.NextRange(-params.spread_x, params.spread_x);
        const float py = params.origin_y + st.pool.NextRange(-params.spread_y, params.spread_y);
        const float ang = st.pool.NextRange(0.0F, kPi2);
        const float spd = params.speed * st.pool.NextRange(0.45F, 1.15F);
        float vx = std::cos(ang) * spd;
        float vy = std::sin(ang) * spd;
        float sx = 6.0F * std::max(0.25F, params.size);
        float sy = sx;
        if (params.kind == ParticleKind::Rain)
        {
            vx = -0.10F;
            vy = std::max(0.9F, params.speed);
            sx = 2.2F * std::max(0.25F, params.size);
            sy = 20.0F * std::max(0.25F, params.size);
        }
        else if (params.kind == ParticleKind::DesertSand)
        {
            vx = std::max(0.6F, params.speed);
            vy = st.pool.NextRange(-0.04F, 0.06F);
            sx = 18.0F * std::max(0.25F, params.size);
            sy = 2.5F * std::max(0.25F, params.size);
        }
        else if (params.kind == ParticleKind::RainSplash)
        {
            vx = 0.0F;
            vy = 0.0F;
            sx = 12.0F * std::max(0.25F, params.size);
            sy = 6.0F * std::max(0.25F, params.size);
        }
        PushOneLocked(st.pool, params.kind, params.layer, px, py, vx, vy, sx, sy, params.life_sec,
                      cr, cg, cb, 0.88F, params.emissive);
    }
    return to_emit;
}

void StepWeatherParticles(float dt_sec, std::uint16_t area_id) noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (st.vanilla_disabled || dt_sec <= 0.0F)
    {
        return;
    }
    const float dt = std::min(dt_sec, kMaxDtSec);
    const WeatherConfig cfg = ResolveConfigLocked(st, area_id);
    const float rate = SpawnRateFor(cfg);
    if (rate > 0.0F)
    {
        st.pool.spawn_accum += rate * dt;
        while (st.pool.spawn_accum >= 1.0F && st.pool.count < kMaxWeatherParticles)
        {
            st.pool.spawn_accum -= 1.0F;
            SpawnAmbientParticleLocked(st.pool, cfg);
        }
        if (st.pool.count >= kMaxWeatherParticles)
        {
            st.pool.spawn_accum = 0.0F;
        }
    }

    std::size_t i = 0U;
    while (i < st.pool.count)
    {
        st.pool.life[i] += dt;
        if (st.pool.life[i] >= st.pool.max_life[i])
        {
            st.pool.RemoveAt(i);
            continue;
        }
        const auto kind = static_cast<ParticleKind>(st.pool.kind[i]);
        float vx = st.pool.vel_x[i];
        float vy = st.pool.vel_y[i];
        if (kind == ParticleKind::Snow || kind == ParticleKind::LeafPetal)
        {
            vx += std::sin((st.pool.life[i] * 2.4F) + st.pool.phase[i]) * 0.08F * dt;
        }
        else if (kind == ParticleKind::Firefly)
        {
            vx += std::cos((st.pool.life[i] * 1.8F) + st.pool.phase[i]) * 0.05F * dt;
            vy += std::sin((st.pool.life[i] * 2.2F) + st.pool.phase[i]) * 0.05F * dt;
        }
        st.pool.pos_x[i] += vx * dt;
        st.pool.pos_y[i] += vy * dt;
        st.pool.vel_x[i] = vx;
        st.pool.vel_y[i] = vy;

        if (kind == ParticleKind::Rain && st.pool.pos_y[i] >= kSplashGroundMinY &&
            st.pool.pos_y[i] <= kSplashGroundMaxY && st.pool.NextFloat01() < (dt * 4.5F))
        {
            PushOneLocked(st.pool, ParticleKind::RainSplash, ParticleLayer::Effect,
                          st.pool.pos_x[i], st.pool.pos_y[i], 0.0F, 0.0F, 10.0F, 5.0F, 0.24F, 0.82F,
                          0.91F, 1.0F, 0.55F, 0.0F);
        }
        if (kind == ParticleKind::RainSplash)
        {
            st.pool.size_x[i] += 26.0F * dt;
            st.pool.size_y[i] += 13.0F * dt;
        }
        if (st.pool.pos_y[i] > 1.2F || st.pool.pos_y[i] < -0.25F || st.pool.pos_x[i] > 1.25F ||
            st.pool.pos_x[i] < -0.25F)
        {
            st.pool.RemoveAt(i);
            continue;
        }
        ++i;
    }
}

std::size_t FillParticleVertices(WeatherParticleVertex* out, std::size_t capacity, float view_w,
                                 float view_h) noexcept
{
    if (out == nullptr || capacity < kVerticesPerWeatherParticle || view_w <= 0.0F ||
        view_h <= 0.0F)
    {
        return 0U;
    }
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (st.vanilla_disabled || st.pool.count == 0U)
    {
        return 0U;
    }
    std::size_t written = 0U;
    // Depth-sorted two-pass emit: Effect (ot[3]) first, then EffectFront (ot[2]).
    for (std::uint8_t pass = 0U; pass <= 1U; ++pass)
    {
        for (std::size_t i = 0U; i < st.pool.count; ++i)
        {
            if (st.pool.layer[i] != pass)
            {
                continue;
            }
            if (written + kVerticesPerWeatherParticle > capacity)
            {
                return written;
            }
            const float alpha = EffectiveAlpha(st.pool, i);
            if (alpha <= 0.004F)
            {
                continue;
            }
            EmitQuad(out, written, st.pool.pos_x[i] * view_w, st.pool.pos_y[i] * view_h,
                     st.pool.size_x[i] * 0.5F, st.pool.size_y[i] * 0.5F, st.pool.r[i], st.pool.g[i],
                     st.pool.b[i], alpha, static_cast<float>(st.pool.kind[i]), st.pool.emissive[i]);
        }
    }
    return written;
}

std::size_t FillParticleLights(RenderDynamicLight* out, std::size_t capacity) noexcept
{
    if (out == nullptr || capacity == 0U)
    {
        return 0U;
    }
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (st.vanilla_disabled || st.pool.count == 0U)
    {
        return 0U;
    }
    const std::size_t limit = std::min(capacity, kMaxWeatherParticleLights);
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < st.pool.count && n < limit; ++i)
    {
        if (st.pool.emissive[i] < kMinEmissiveForLight)
        {
            continue;
        }
        const float alpha = EffectiveAlpha(st.pool, i);
        const float intensity = std::clamp(alpha * st.pool.emissive[i] * 0.28F, 0.0F, 0.65F);
        if (intensity <= 0.02F)
        {
            continue;
        }
        const auto cr = static_cast<std::uint32_t>(std::clamp(st.pool.r[i], 0.0F, 1.0F) * 255.0F);
        const auto cg = static_cast<std::uint32_t>(std::clamp(st.pool.g[i], 0.0F, 1.0F) * 255.0F);
        const auto cb = static_cast<std::uint32_t>(std::clamp(st.pool.b[i], 0.0F, 1.0F) * 255.0F);
        out[n++] = RenderDynamicLight{
            .id = st.next_light_id + static_cast<std::uint32_t>(n),
            .space = LightSpace::Screen,
            .x = st.pool.pos_x[i] * 320.0F,
            .y = st.pool.pos_y[i] * 240.0F,
            .radius = 28.0F + (st.pool.size_x[i] * 2.5F),
            .intensity = intensity,
            .color_rgb = (cr << 16U) | (cg << 8U) | cb,
            .flicker_amp = 0.0F,
            .flicker_hz = 0.0F,
            .enabled = true,
        };
    }
    return n;
}

bool HasActiveParticleLights() noexcept
{
    auto& st = State();
    const std::scoped_lock lock(st.mutex);
    if (st.vanilla_disabled)
    {
        return false;
    }
    for (std::size_t i = 0U; i < st.pool.count; ++i)
    {
        if (st.pool.emissive[i] >= kMinEmissiveForLight)
        {
            return true;
        }
    }
    return false;
}

} // namespace platform
