#pragma once

#include "engine/platform/video/sdl/internal.h"

#include <cstddef>
#include <cstdint>

namespace platform::gfx::detail
{

static_assert(kPostSlotCount <= 64U, "PostSlot bitmask fits in uint64_t");

[[nodiscard]] constexpr std::uint64_t PostSlotBit(PostSlot slot) noexcept
{
    return std::uint64_t{1U} << static_cast<unsigned>(slot);
}

[[nodiscard]] inline std::uint64_t ComputeWantedLightSlotMask(const GPUContext& g) noexcept
{
    const bool battle_reveal_active =
        g.present.BattleRevealActiveFor(g.present.pages[0].environment.region) ||
        g.present.BattleRevealActiveFor(g.present.pages[1].environment.region);
    const bool want_light = g.LightingEnabled() || battle_reveal_active;
    const bool interp = g.motion_state.motion_interpolation_mode > 0;
    const bool want_depth = want_light;
    const bool want_mat = g.LightingEnabled() && (g.present.pages[0].material_normal ||
                                                  g.present.pages[1].material_normal);
    const bool keep_dedicated = g.res.headless_mode;
    const bool want_cascade = g.present.radiance_cascades != 0 || g.present.render_overrides_scene;

    std::uint64_t mask = 0U;
    auto set = [&](PostSlot slot, bool on) noexcept
    {
        if (on)
        {
            mask |= PostSlotBit(slot);
        }
    };
    set(PostSlot::LightMask, want_light);
    set(PostSlot::LightMidpoint, want_light && interp);
    set(PostSlot::SurfaceAux, want_light);
    set(PostSlot::SurfaceAuxMidpoint, want_light && interp);
    set(PostSlot::SceneDepth, want_depth);
    set(PostSlot::SceneDepthMidpoint, want_depth && interp);
    set(PostSlot::MaterialNormal, want_mat);
    set(PostSlot::MaterialNormalMidpoint, want_mat && interp);
    set(PostSlot::BattleActor, battle_reveal_active);
    set(PostSlot::BattleActorMidpoint, battle_reveal_active && interp);
    set(PostSlot::BattleReveal, battle_reveal_active);
    set(PostSlot::LightAo, g.SceneEffectsEnabled());
    set(PostSlot::LightVis, g.SceneEffectsEnabled());
    set(PostSlot::SoleContactH, g.SceneEffectsEnabled());
    set(PostSlot::SoleContactV, g.SceneEffectsEnabled());
    const bool want_aura = g.SceneEffectsEnabled() && g.present.field_effects.status_aura_fx > 0 &&
                           g.present.feature_caps.supports_hdr_float;
    set(PostSlot::AuraSeed, want_aura);
    set(PostSlot::AuraFieldH, want_aura);
    set(PostSlot::AuraFieldV, want_aura);
    set(PostSlot::LightComposite, keep_dedicated && g.SceneEffectsEnabled());
    set(PostSlot::BloomExcess, g.SceneEffectsEnabled() && g.present.post_effects.bloom != 0);
    set(PostSlot::FieldEffects,
        keep_dedicated && (g.present.field_effects.Enabled() || g.present.render_overrides_scene));
    for (const auto slot : {PostSlot::LightScene, PostSlot::LightEven, PostSlot::LightOdd})
    {
        set(slot, want_cascade);
    }
    return mask;
}

[[nodiscard]] inline std::uint64_t ComputeWantedPostSlotMask(const GPUContext& g) noexcept
{
    const bool want_smaa = (g.present.post_aa_mode == PostAaMode::Smaa);
    const bool want_cmaa2 = (g.present.post_aa_mode == PostAaMode::Cmaa2);
    const bool want_fsr = (g.present.present_shader == static_cast<int>(OutputFilter::Fsr1));
    const bool keep_dedicated = g.res.headless_mode;
    const auto effect = g.present.display_effect;
    const bool screen = effect != DisplayEffect::None && !IsWorldStylisticDisplayEffect(effect);
    const bool want_bloom = g.present.post_effects.bloom != 0;

    std::uint64_t mask = ComputeWantedLightSlotMask(g);
    auto set = [&](PostSlot slot, bool on) noexcept
    {
        if (on)
        {
            mask |= PostSlotBit(slot);
        }
    };
    set(PostSlot::Downsample, keep_dedicated && (g.present.aa_mode == AntiAliasMode::Ssaa2x));
    set(PostSlot::Chroma, g.present.chroma_smooth);
    set(PostSlot::Deband, keep_dedicated && g.present.FilterPaint());
    set(PostSlot::Fxaa, keep_dedicated && (g.present.post_aa_mode == PostAaMode::Fxaa));
    set(PostSlot::SmaaEdge, want_smaa);
    set(PostSlot::SmaaWeight, want_smaa);
    set(PostSlot::SmaaBlend, keep_dedicated && want_smaa);
    set(PostSlot::Cmaa2Edge, want_cmaa2);
    set(PostSlot::Cmaa2Blend, keep_dedicated && want_cmaa2);
    for (const auto slot :
         {PostSlot::BloomDown0, PostSlot::BloomDown1, PostSlot::BloomDown2, PostSlot::BloomDown3,
          PostSlot::BloomUp2, PostSlot::BloomUp1, PostSlot::BloomUp0})
    {
        set(slot, want_bloom);
    }
    set(PostSlot::BloomUp, keep_dedicated && want_bloom);
    set(PostSlot::Dof, keep_dedicated && (g.present.post_effects.depth_of_field != 0));
    set(PostSlot::FsrEasu, want_fsr);
    set(PostSlot::DisplayPre, screen);
    set(PostSlot::DisplayCoolShadows, keep_dedicated && (effect == DisplayEffect::CoolShadows));
    set(PostSlot::DisplaySelectiveGlow, keep_dedicated && (effect == DisplayEffect::SelectiveGlow));
    set(PostSlot::DisplayMid,
        effect == DisplayEffect::NtscCrt || effect == DisplayEffect::NtscCrtHeavy);
    set(PostSlot::GameUIPage0, g.present.pages[0].HasGameUI());
    set(PostSlot::GameUIPage1, g.present.pages[1].HasGameUI());
    set(PostSlot::TopFadePage0, g.present.pages[0].HasTopFade());
    set(PostSlot::TopFadePage1, g.present.pages[1].HasTopFade());
    set(PostSlot::LayerComposite, g.present.pages[0].HasOverlayLayers() ||
                                      g.present.pages[1].HasOverlayLayers() ||
                                      g.present.LayerIsolationEligible(g.display_rgb24, true));
    set(PostSlot::FacetComposite, g.present.light_controls.modern_lighting);
    set(PostSlot::WeatherParticle,
        !g.present.light_controls.reduced_motion && HasActiveWeatherParticles());
    set(PostSlot::DisplayHdrOut,
        (g.present.HdrActive() || g.present.hdr.tonemap != TonemapMode::None) &&
            (want_fsr || screen));
    const bool want_live_pool =
        !g.res.headless_mode &&
        (g.SceneEffectsEnabled() || want_bloom || g.present.post_effects.depth_of_field != 0 ||
         g.present.post_aa_mode != PostAaMode::None || g.present.FilterPaint());
    set(PostSlot::PingPongA, want_live_pool);
    set(PostSlot::PingPongB, want_live_pool);
    return mask;
}

} // namespace platform::gfx::detail
