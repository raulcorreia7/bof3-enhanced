#include "engine/media/spell_recipe.h"

#include "engine/core/text/strings.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr std::int64_t kSchema = 1;
constexpr std::uint32_t kSecondMs = 1000U;
constexpr std::uint32_t kMaxDurationMs = 10000U;
constexpr std::uint32_t kMaxRumbleMs = 2000U;
constexpr std::uint32_t kMaxEmitterCount = 64U;
constexpr double kMinRadiusPx = 12.0;
constexpr double kMaxRadiusPx = 240.0;
constexpr double kMinDuckDb = -20.0;
constexpr double kMaxAccent = static_cast<double>(SpellAbi::kMaxSpellAccent);

struct Trigger
{
    std::string_view name;
    SpellAbi::Trigger value;
};

constexpr auto kTriggers = std::to_array<Trigger>({
    {"cast_start", SpellAbi::kCastStart},
    {"start", SpellAbi::kCastStart},
    {"charge", SpellAbi::kCharge},
    {"projectile", SpellAbi::kProjectile},
    {"impact", SpellAbi::kImpact},
    {"aftermath", SpellAbi::kAftermath},
    {"aura", SpellAbi::kAura},
});

// Consume each supported field once. Unknown keys and conflicting flat/nested
// spellings leave unconsumed values and invalidate the layer.
class Fields
{
public:
    explicit Fields(const toml::table& table) : m_table(&table) {}

    explicit Fields(const toml::node* group)
    {
        if (!group)
        {
            return;
        }
        m_table = group->as_table();
        m_valid = m_table && !m_table->empty();
    }

    [[nodiscard]] const toml::node* Take(std::string_view key)
    {
        const auto* node = m_table ? m_table->get(key) : nullptr;
        if (node)
        {
            ++m_read;
        }
        return node;
    }

    [[nodiscard]] const toml::node* Take(std::string_view key, Fields& group,
                                         std::string_view nested)
    {
        if (const auto* node = Take(key))
        {
            return node;
        }
        return group.Take(nested);
    }

    // The SDK phase holds one light and one emitter. Never drop extra rows.
    [[nodiscard]] const toml::node* TakeSingle(std::string_view key)
    {
        const auto* node = Take(key);
        const auto* rows = node ? node->as_array() : nullptr;
        return rows && rows->size() == 1U ? rows->get(0) : node;
    }

    [[nodiscard]] bool Complete() const
    {
        return m_valid && (!m_table || m_read == m_table->size());
    }

private:
    const toml::table* m_table{};
    std::size_t m_read{};
    bool m_valid = true;
};

bool ReadBool(const toml::node* node, bool& out)
{
    if (!node)
    {
        return true;
    }
    const auto value = node->value_exact<bool>();
    if (!value)
    {
        return false;
    }
    out = *value;
    return true;
}

bool ReadCount(const toml::node* node, std::uint32_t& out, std::uint32_t min, std::uint32_t max)
{
    if (!node)
    {
        return true;
    }
    const auto value = node->value_exact<std::int64_t>();
    if (!value || *value < min || *value > max)
    {
        return false;
    }
    out = static_cast<std::uint32_t>(*value);
    return true;
}

bool ReadLevel(const toml::node* node, float& out, double min = 0.0, double max = 1.0)
{
    if (!node)
    {
        return true;
    }
    const auto value = node->value<double>();
    if (!node->is_number() || !value || !std::isfinite(*value) || *value < min || *value > max)
    {
        return false;
    }
    out = static_cast<float>(*value);
    return true;
}

bool ReadColor(const toml::node* node, SpellAbi::Parameters& phase)
{
    if (!node)
    {
        return true;
    }
    const auto* color = node->as_array();
    if (!color || color->size() != std::size(phase.light_color_rgb))
    {
        return false;
    }
    for (std::size_t i = 0; i < color->size(); ++i)
    {
        if (!ReadLevel(color->get(i), phase.light_color_rgb[i]))
        {
            return false;
        }
    }
    return true;
}

bool ReadTrigger(const toml::node* node, SpellAbi::Parameters& phase)
{
    if (!node)
    {
        return true;
    }
    const auto name = node->value_exact<std::string_view>().value_or("");
    const auto it = std::ranges::find(kTriggers, name, &Trigger::name);
    if (it == kTriggers.end())
    {
        return false;
    }
    phase.trigger = it->value;
    return true;
}

bool ReadTiming(Fields& fields, SpellAbi::Parameters& p, std::uint32_t duration)
{
    if (!ReadTrigger(fields.Take("trigger"), p) ||
        !ReadCount(fields.Take("start_ms"), p.start_ms, 0, kMaxDurationMs))
    {
        return false;
    }
    if (const auto* end = fields.Take("end_ms"))
    {
        std::uint32_t stop{};
        if (!ReadCount(end, stop, p.start_ms + 1U, kMaxDurationMs))
        {
            return false;
        }
        p.duration_ms = stop - p.start_ms;
    }
    else if (!ReadCount(fields.Take("duration_ms"), p.duration_ms, 1, kMaxDurationMs))
    {
        return false;
    }
    if (p.duration_ms == 0U && duration > p.start_ms)
    {
        p.duration_ms = duration - p.start_ms;
    }
    return p.duration_ms > 0U && p.duration_ms <= kMaxDurationMs - p.start_ms;
}

bool ReadLight(Fields& fields, SpellAbi::Parameters& p)
{
    const auto* single = fields.Take("light");
    Fields light(single ? single : fields.TakeSingle("lights"));
    if (!ReadColor(fields.Take("light_color_rgb", light, "color"), p) ||
        !ReadLevel(fields.Take("light_intensity", light, "intensity"), p.light_intensity, 0.0,
                   kMaxAccent) ||
        !ReadLevel(fields.Take("light_radius", light, "radius"), p.light_radius, kMinRadiusPx,
                   kMaxRadiusPx))
    {
        return false;
    }
    return light.Complete() &&
           (p.light_intensity == 0.0F ||
            (p.light_radius > 0.0F && std::ranges::max(p.light_color_rgb) > 0.0F));
}

bool ReadFeedback(Fields& fields, SpellAbi::Parameters& p)
{
    Fields camera(fields.Take("camera"));
    Fields feedback(fields.Take("feedback"));
    return ReadLevel(fields.Take("camera_trauma", camera, "trauma"), p.camera_trauma) &&
           ReadCount(fields.Take("hitstop_ms", feedback, "hitstop_ms"), p.hitstop_ms, 0,
                     SpellAbi::kMaxHitstopMs) &&
           ReadLevel(fields.Take("rumble_low", feedback, "rumble_low"), p.rumble_low) &&
           ReadLevel(fields.Take("rumble_high", feedback, "rumble_high"), p.rumble_high) &&
           ReadCount(fields.Take("rumble_ms", feedback, "rumble_ms"), p.rumble_ms, 0,
                     kMaxRumbleMs) &&
           ReadLevel(fields.Take("audio_duck_db", feedback, "audio_duck_db"), p.audio_duck_db,
                     kMinDuckDb, 0.0) &&
           ((p.rumble_low > 0.0F || p.rumble_high > 0.0F) == (p.rumble_ms > 0U)) &&
           camera.Complete() && feedback.Complete();
}

bool ReadParticles(Fields& fields, SpellPhase& phase)
{
    Fields particles(fields.TakeSingle("particles"));
    const auto* kind = fields.Take("particle_kind", particles, "preset");
    const auto* emitter = fields.Take("emitter_kind");
    auto& p = phase.params;
    if (emitter && emitter->value_exact<std::string_view>() != "sdf")
    {
        return false;
    }
    if (kind)
    {
        const auto preset =
            platform::gfx::FindParticleKind(kind->value_exact<std::string_view>().value_or(""));
        if (!preset)
        {
            return false;
        }
        phase.particle_kind = *preset;
        p.emitter_kind = SpellAbi::kSdf;
    }
    if (!ReadCount(fields.Take("particle_count", particles, "count"), p.particle_count, 1,
                   kMaxEmitterCount) ||
        !particles.Complete())
    {
        return false;
    }
    return p.particle_count ? p.emitter_kind == SpellAbi::kSdf
                            : !emitter && p.emitter_kind == SpellAbi::kNoEmitter;
}

bool IsPhaseId(std::string_view id)
{
    return !id.empty() &&
           std::ranges::all_of(id, [](char c)
                               { return core::string::IsAsciiAlnum(c) || c == '_' || c == '-'; });
}

bool MergePhases(const toml::array& rows, SpellRecipe& recipe)
{
    struct Slot
    {
        std::size_t index;
        bool seen = false;
    };

    // Index views point into the reserved phase storage or the parsed document.
    recipe.phases.reserve(recipe.phases.size() + rows.size());
    std::map<std::string_view, Slot> slots;
    for (std::size_t i = 0; i < recipe.phases.size(); ++i)
    {
        slots.emplace(recipe.phases[i].id, Slot{i});
    }
    for (const auto& row : rows)
    {
        const auto* table = row.as_table();
        if (!table)
        {
            return false;
        }
        Fields fields(*table);
        const auto* name = fields.Take("id");
        const auto id = name ? name->value_exact<std::string_view>().value_or("") : "";
        if (!IsPhaseId(id))
        {
            return false;
        }
        auto [it, added] = slots.try_emplace(id, Slot{recipe.phases.size()});
        if (std::exchange(it->second.seen, true))
        {
            return false;
        }
        if (added)
        {
            recipe.phases.push_back(SpellPhase{.id = std::string(id)});
        }
        auto& phase = recipe.phases[it->second.index];
        if (!ReadTiming(fields, phase.params, recipe.duration_ms) ||
            !ReadParticles(fields, phase) || !ReadLight(fields, phase.params) ||
            !ReadFeedback(fields, phase.params) || !fields.Complete())
        {
            return false;
        }
    }
    return !rows.empty();
}

bool ValidateLightPulses(const SpellRecipe& recipe)
{
    constexpr std::size_t kLimit = SpellAbi::kFlashesPerSecond;
    if (recipe.phases.size() <= kLimit)
    {
        return true;
    }
    // Trigger offsets are independent. The live governor handles coincident events.
    std::vector<std::pair<SpellAbi::Trigger, std::uint32_t>> pulses;
    for (const auto& phase : recipe.phases)
    {
        if (phase.params.light_intensity > 0.0F)
        {
            pulses.emplace_back(phase.params.trigger, phase.params.start_ms);
        }
    }
    std::ranges::sort(pulses);
    for (std::size_t i = kLimit; i < pulses.size(); ++i)
    {
        const auto [trigger, time] = pulses[i];
        const auto [first_trigger, start] = pulses[i - kLimit];
        if (trigger == first_trigger && time - start < kSecondMs)
        {
            return false;
        }
    }
    return true;
}

bool ValidateRecipe(SpellRecipe& recipe)
{
    std::uint32_t remaining = SpellAbi::kMaxParticles;
    std::uint32_t end{};
    for (const auto& phase : recipe.phases)
    {
        const auto& p = phase.params;
        if (p.particle_count > remaining)
        {
            return false;
        }
        remaining -= p.particle_count;
        end = std::max(end, p.start_ms + p.duration_ms);
    }
    if (recipe.duration_ms == 0U)
    {
        recipe.duration_ms = end;
    }
    return end > 0U && end <= recipe.duration_ms && ValidateLightPulses(recipe);
}

std::optional<SpellRecipe> ReadHeader(Fields& root, std::string_view id, const SpellRecipe& base)
{
    const auto* schema = root.Take("schema");
    const auto* doc_id = root.Take("id");
    bool inherit = true;
    if (!schema || schema->value_exact<std::int64_t>() != kSchema ||
        (doc_id && doc_id->value_exact<std::string_view>() != id) ||
        !ReadBool(root.Take("inherit"), inherit))
    {
        return std::nullopt;
    }
    SpellRecipe recipe = inherit ? base : SpellRecipe{};
    if (!ReadBool(root.Take("cancel_on_next_cast"), recipe.cancel_on_next_cast) ||
        !ReadBool(root.Take("replace_base"), recipe.replace_base) ||
        !ReadCount(root.Take("duration_ms"), recipe.duration_ms, 1, kMaxDurationMs))
    {
        return std::nullopt;
    }
    return recipe;
}
} // namespace

std::optional<SpellKey> ParseSpellKey(std::string_view id) noexcept
{
    constexpr std::string_view kAbility = "ability_";
    constexpr std::string_view kModule = "bmagic_";
    const bool ability = id.starts_with(kAbility);
    if (!ability && !id.starts_with(kModule))
    {
        return std::nullopt;
    }
    id.remove_prefix(ability ? kAbility.size() : kModule.size());
    const auto number = core::string::ParseInt<std::uint16_t>(id);
    // Both selectors use zero when no spell is active.
    if (!number || *number == 0U)
    {
        return std::nullopt;
    }
    return SpellKey{*number, ability};
}

bool MergeSpellRecipe(std::string_view id, std::string_view text, SpellRecipe& out)
{
    if (!ParseSpellKey(id))
    {
        return false;
    }
    const auto parsed = toml::parse(text);
    if (!parsed)
    {
        return false;
    }
    Fields root(parsed.table());
    auto recipe = ReadHeader(root, id, out);
    if (!recipe)
    {
        return false;
    }
    if (const auto* phases = root.Take("phases"))
    {
        const auto* rows = phases->as_array();
        if (!rows || !MergePhases(*rows, *recipe))
        {
            return false;
        }
    }
    if (!root.Complete() || !ValidateRecipe(*recipe))
    {
        return false;
    }
    out = std::move(*recipe);
    return true;
}

} // namespace runtime
