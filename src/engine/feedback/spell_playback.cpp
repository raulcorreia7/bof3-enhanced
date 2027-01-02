#include "engine/feedback/spell_playback.h"

#include "engine/core/clock.h"
#include "engine/feedback/feedback.h"
#include "engine/media/spell_recipe.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"

#include <algorithm>
#include <cmath>

namespace runtime
{
namespace
{
constexpr std::uint64_t kSecondMs = 1000U;

std::uint64_t SpellTime(std::uint64_t tick, bool pal) noexcept
{
    using core::clock::VideoStandard;
    const auto rate = core::clock::TickRateFor(pal ? VideoStandard::Pal : VideoStandard::Ntsc);
    return tick * kSecondMs * static_cast<std::uint64_t>(rate.den) /
           static_cast<std::uint64_t>(rate.num);
}

std::uint32_t PulseRgb(const SpellAbi::Parameters& phase) noexcept
{
    constexpr auto channel = [](float c)
    { return static_cast<std::uint32_t>(std::lround(c * 255.0F)); };
    return channel(phase.light_color_rgb[0]) << 16U | channel(phase.light_color_rgb[1]) << 8U |
           channel(phase.light_color_rgb[2]);
}

void EmitBurst(const SpellPhase& phase, const platform::gfx::VisualViewportCoord& at, float seconds,
               std::uint32_t rgb)
{
    const auto& p = phase.params;
    (void)platform::gfx::EmitParticles({
        .kind = phase.particle_kind,
        .count = p.particle_count,
        .origin_x = at.norm_x,
        .origin_y = at.norm_y,
        .spread_x = 0.015F,
        .spread_y = 0.015F,
        .speed = 0.075F,
        .size = 0.7F,
        .life_sec = seconds,
        .color_rgb = rgb ? rgb : 0xFFFFFFU,
        .alpha_scale = 0.24F,
        .animated_lifetime = true,
        .authored = true,
    });
}
} // namespace

void SpellPlayback::FlashWindow::Emit(std::uint64_t now_ms,
                                      platform::gfx::RenderLightImpulse impulse)
{
    static_assert(std::tuple_size_v<decltype(m_available)> == SpellAbi::kFlashesPerSecond);
    if (now_ms < m_available[m_next] || !platform::gfx::TriggerRenderLightImpulse(impulse))
    {
        return;
    }
    m_available[m_next] = now_ms + kSecondMs;
    m_next = (m_next + 1U) % m_available.size();
}

void SpellPlayback::Reset() noexcept
{
    if (Active())
    {
        platform::gfx::HoldBattlePose(0U, 0U);
    }
    m_pending.clear();
    m_cast.reset();
    m_cast_recipe.reset();
    m_source = {};
}

void SpellPlayback::Begin(std::uint64_t tick, const platform::gfx::SpellSource& source)
{
    if (!source.battle)
    {
        if (Active())
        {
            Reset();
        }
        return;
    }
    const auto elapsed = SpellTime(tick, source.pal);
    const bool rewound = elapsed < m_elapsed;
    if (rewound)
    {
        m_capture_flashes = {};
    }
    if (m_source.revision != source.revision || m_source.area != source.area || rewound)
    {
        Reset();
    }
    const bool loaded = m_source.ability != source.ability || m_source.module != source.module;
    m_source = source;
    m_elapsed = elapsed;
    // The battle queues its cast before loading the effect module. Only pair
    // them when the live ability tag agrees, even if an earlier module persists.
    if (loaded && m_cast && !m_cast_recipe && source.module && source.ability == m_cast->spell_id)
    {
        m_cast_recipe = platform::gfx::ActiveSpellRecipe(source.ability, source.module);
        if (m_cast_recipe)
        {
            Schedule(*m_cast, m_cast_recipe);
        }
    }
}

void SpellPlayback::ObserveImpact(const FeedbackEvent& event) noexcept
{
    if (!m_cast || !event.combo_step)
    {
        return;
    }
    // The guest supplies the action serial on contact. All targets share it.
    if (m_cast->combo_step && m_cast->combo_step != event.combo_step)
    {
        m_cast.reset();
        m_cast_recipe.reset();
    }
    else if (m_cast->spell_id == event.spell_id)
    {
        m_cast->combo_step = event.combo_step;
    }
}

bool SpellPlayback::Trigger(const FeedbackEvent& event)
{
    if (!Active() || !event.spell_id)
    {
        return false;
    }
    const bool cast = event.cue == FeedbackCueID::SpellCast;
    if (cast)
    {
        // Step drains the entire cue batch in order, including hits already due.
        std::erase_if(m_pending, [this](const Action& action)
                      { return action.due > m_elapsed && action.owner->cancel_on_next_cast; });
        m_cast = event;
    }
    else
    {
        ObserveImpact(event);
    }
    const auto module = event.spell_id == m_source.ability ? m_source.module : std::uint16_t{};
    const auto recipe = !cast && m_cast && m_cast->spell_id == event.spell_id && m_cast_recipe
                            ? m_cast_recipe
                            : platform::gfx::ActiveSpellRecipe(event.spell_id, module);
    if (cast)
    {
        m_cast_recipe = recipe;
    }
    if (!recipe)
    {
        return false;
    }
    Schedule(event, recipe);
    return recipe->replace_base;
}

void SpellPlayback::Schedule(const FeedbackEvent& event, const Recipe& recipe)
{
    const bool impact = event.cue != FeedbackCueID::SpellCast;
    for (const auto& phase : recipe->phases)
    {
        const auto& p = phase.params;
        const bool at_impact = p.trigger == SpellAbi::kImpact || p.trigger == SpellAbi::kAftermath;
        if (impact != at_impact)
        {
            continue;
        }
        const bool origin = !impact && p.trigger != SpellAbi::kProjectile &&
                            event.origin_x != kFeedbackCoordUnset &&
                            event.origin_y != kFeedbackCoordUnset;
        m_pending.push_back({recipe, &phase, m_elapsed + p.start_ms,
                             origin ? event.origin_x : event.screen_x,
                             origin ? event.origin_y : event.screen_y, event.actor_slot});
    }
}

void SpellPlayback::Dispatch(const Action& action, const SpellOutput& output)
{
    const auto& p = action.phase->params;
    const auto at =
        platform::gfx::MapOptionalScreenToVisualCoord(action.x, action.y, kFeedbackCoordUnset);
    const auto rgb = PulseRgb(p);
    const auto seconds = static_cast<float>(p.duration_ms) / static_cast<float>(kSecondMs);
    if (output.particles && p.particle_count > 0U && at.in_view)
    {
        EmitBurst(*action.phase, at, seconds, rgb);
    }
    if (output.lights && p.light_intensity > 0.0F && at.in_view)
    {
        // Interactive fast-forward uses real time, captures use the guest clock.
        auto& flashes = output.mixer ? m_live_flashes : m_capture_flashes;
        flashes.Emit(output.mixer ? output.now_ms : m_elapsed,
                     {
                         .x = at.screen_x,
                         .y = at.screen_y,
                         .radius = p.light_radius,
                         .peak_intensity = p.light_intensity,
                         .color_rgb = rgb,
                         .duration_sec = seconds,
                     });
    }
    if (output.hitstop && p.hitstop_ms)
    {
        platform::gfx::HoldBattlePose(action.slot, p.hitstop_ms);
    }
    if (output.mixer)
    {
        (void)output.mixer->TriggerSpell({.camera_trauma = p.camera_trauma,
                                          .rumble_low = p.rumble_low,
                                          .rumble_high = p.rumble_high,
                                          .rumble_ms = p.rumble_ms,
                                          .audio_duck_db = p.audio_duck_db,
                                          .duration_ms = p.duration_ms},
                                         output.now_ms);
    }
}

void SpellPlayback::Step(const SpellOutput& output)
{
    std::erase_if(m_pending,
                  [&](const Action& action)
                  {
                      if (action.due > m_elapsed)
                      {
                          return false;
                      }
                      Dispatch(action, output);
                      return true;
                  });
}
} // namespace runtime
