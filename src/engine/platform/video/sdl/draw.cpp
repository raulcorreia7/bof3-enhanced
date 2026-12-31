#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/profile.h"
#include "engine/core/math/bits.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/sdl/scene_lights.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "internal.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace platform::gfx::detail
{
namespace
{
std::uint32_t DitherOverrideBits() noexcept
{
    const int mode = ActiveGPU().present.dither_setting;
    if (mode == static_cast<int>(DitherMode::Off))
    {
        return 1U;
    }
    if (mode == static_cast<int>(DitherMode::On))
    {
        return 2U;
    }
    return 0U;
}

GlowColors PaletteKeys() noexcept
{
    const auto& gpu = ActiveGPU();
    GlowColors keys{-1, -1, -1, -1};
    const auto to_five_bits = [](unsigned channel)
    {
        constexpr unsigned kChannelMax = 31U;
        return (((channel & kByteMask) * kChannelMax) + (kByteMask / 2U)) / kByteMask;
    };
    constexpr unsigned kGreenShift = 5U;
    constexpr unsigned kBlueShift = 10U;
    for (std::size_t i = 0; i < keys.size() && gpu.present.glow_colors[i] >= 0; ++i)
    {
        const auto key = static_cast<unsigned>(gpu.present.glow_colors[i]);
        keys[i] = static_cast<int>(to_five_bits(key >> kHalfWordShift) |
                                   (to_five_bits(key >> kByteShift) << kGreenShift) |
                                   (to_five_bits(key) << kBlueShift));
    }
    return keys;
}

GlowColors BrightmapKeys(unsigned render_scale, int texture_scale, bool canonical) noexcept
{
    if (canonical || render_scale <= 1U || texture_scale <= 1 ||
        ActiveGPU().present.display_effect != DisplayEffect::SelectiveGlow)
    {
        return {-1, -1, -1, -1};
    }
    return PaletteKeys();
}

std::uint32_t AuthoredMaskFlags(bool authored, bool canonical, unsigned render_scale) noexcept
{
    constexpr std::uint32_t kPackedAlpha = 1U << 16U;
    constexpr std::uint32_t kSelectiveMask = 1U << 17U;
    if (!authored)
    {
        return 0U;
    }
    const auto& present = ActiveGPU().present;
    const bool selective = !canonical && render_scale > 1U &&
                           present.scene_layer == psx::SceneLayer::World &&
                           present.display_effect == DisplayEffect::SelectiveGlow;
    return kPackedAlpha | (selective ? kSelectiveMask : 0U);
}

void EncodeTexFilterAndSmooth(int raw_tex_filter, int pixel_art_smoothing,
                              std::uint32_t& encoded_filter,
                              std::uint32_t& pixel_smooth_bits) noexcept
{
    constexpr std::uint32_t kTex3dFilterMask = 3U;
    constexpr unsigned kPixelSmoothShift = 18U;
    const bool filter_is_smooth = raw_tex_filter == static_cast<int>(TextureFilter::PixelArtSmooth);
    encoded_filter = filter_is_smooth
                         ? static_cast<std::uint32_t>(TextureFilter::PixelArtAA)
                         : (static_cast<std::uint32_t>(raw_tex_filter) & kTex3dFilterMask);
    // Pixel Art Smooth keeps its stored filter ID. The intensity setting owns the
    // corner pass, including Off, independently of the fallback sampler.
    const int intensity = std::clamp(pixel_art_smoothing, 0, kMaxEffectIntensity);
    pixel_smooth_bits = (static_cast<std::uint32_t>(intensity) & kTwoBitMask) << kPixelSmoothShift;
}

// Composition artwork uses local coordinates beyond the limits of a PS1 texture page.
constexpr Uint32 kSpriteArt = 1U << 26U;

void PushFragUniforms(SDL_GPUCommandBuffer* cmd, unsigned dither_scale, bool canonical,
                      bool use_msaa, int offset_x_extra, bool hw_blend,
                      const BatchTexRun* run = nullptr, bool layer_pass = false)
{
    const int tex_scale = run ? run->scale : 0;
    const SDL_Rect texel_rect = run ? run->texel_rect : SDL_Rect{};
    constexpr std::uint32_t kTexScaleMask = 7U;
    constexpr unsigned kTexScaleShift = 3U;
    constexpr unsigned kDitherShift = 6U;
    constexpr std::uint32_t kMsaaFlagBit = 1U << 8U;
    constexpr unsigned kDitherOffShift = 9U;
    constexpr unsigned kTexPolicyShift = 11U;
    constexpr std::uint32_t kHwBlendFlagBit = 1U << 13U;
    constexpr std::uint32_t kOverlayLayerFlagBit = 1U << 15U;
    constexpr std::uint32_t kReducedFlashBit = 1U << 22U;
    constexpr std::uint32_t kGeneratedTextureBit = 1U << 23U;
    constexpr std::uint32_t kWorldCoverageBit = 1U << 24U;
    constexpr std::uint32_t kSpellWashBit = 1U << 25U;
    constexpr std::uint32_t kChrysmGlassBit = 1U << 27U;
    constexpr std::uint32_t kLayerPassFlagBit = 1U << 28U;
    const std::uint32_t dither_off_x = static_cast<std::uint32_t>(offset_x_extra) & kTwoBitMask;
    const std::uint32_t tex_policy =
        static_cast<std::uint32_t>(ActiveGPU().present.texture_policy) & kTwoBitMask;
    const bool is_overlay = ActiveGPU().present.scene_layer == psx::SceneLayer::Overlay;
    std::uint32_t encoded_filter = 0U;
    std::uint32_t pixel_smooth_bits = 0U;
    EncodeTexFilterAndSmooth(ActiveGPU().present.tex_3d_filter,
                             ActiveGPU().present.pixel_art_smoothing, encoded_filter,
                             pixel_smooth_bits);
    const auto tex_scale_u = static_cast<unsigned>(std::max(0, tex_scale));
    const std::uint32_t tex_scale_shift =
        tex_scale_u > 1U ? static_cast<std::uint32_t>(std::bit_width(tex_scale_u) - 1) : 0U;
    const auto& present = ActiveGPU().present;
    const bool world_coverage = present.scene_layer == psx::SceneLayer::World &&
                                (present.SceneEffectsEnabled() || present.field_effects.Enabled() ||
                                 present.PostNeedsCoverage());
    const bool spell_wash =
        present.scene_layer != psx::SceneLayer::Inactive &&
        (BattleNeedsShadowMask(ActiveGPU()) || present.light_controls.spell_impact_fx > 0 ||
         present.flash_reduction || present.field_effects.spell_particles > 0 ||
         present.light_controls.battle_modern_fx > 0);
    const std::uint32_t base_flags =
        canonical ? 0U
                  : ((ActiveGPU().present.color_24bit ? 1U : 0U) | (encoded_filter << 1U) |
                     ((tex_scale_shift & kTexScaleMask) << kTexScaleShift) |
                     (DitherOverrideBits() << kDitherShift) | (use_msaa ? kMsaaFlagBit : 0U) |
                     (dither_off_x << kDitherOffShift) | (tex_policy << kTexPolicyShift) |
                     (is_overlay ? kOverlayLayerFlagBit : 0U) | pixel_smooth_bits |
                     (world_coverage ? kWorldCoverageBit : 0U) | (spell_wash ? kSpellWashBit : 0U) |
                     (world_coverage && UsesChrysmGlass(ActiveGPU(), run) ? kChrysmGlassBit : 0U) |
                     (ActiveGPU().present.flash_reduction ? kReducedFlashBit : 0U) |
                     (run && run->generated ? kGeneratedTextureBit : 0U) | DioramaFragFlagBits());
    const std::uint32_t shader_flags =
        base_flags | (run && run->sprite ? kSpriteArt : 0U) | (hw_blend ? kHwBlendFlagBit : 0U) |
        (layer_pass ? kLayerPassFlagBit : 0U) |
        AuthoredMaskFlags(run && (run->parent_emission || !run->emission.empty()), canonical,
                          dither_scale);
    const FragUbo fubo{
        .set_mask = ActiveGPU().set_mask ? 1U : 0U,
        .check_mask = ActiveGPU().check_mask ? 1U : 0U,
        .flags = shader_flags,
        .dither_scale = dither_scale,
        .tex_origin_u = texel_rect.x,
        .tex_origin_v = texel_rect.y,
        .tex_width = texel_rect.w,
        .tex_height = texel_rect.h,
        .brightmap_keys = BrightmapKeys(dither_scale, tex_scale, canonical),
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
}

void PushVertexUniforms(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec, bool use_msaa)
{
    constexpr float kHalfPixel = 0.5F;
    const float grid_x = static_cast<float>(ActiveGPU().present.grid_dst_w) /
                         static_cast<float>(ActiveGPU().present.grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    const float half_x = kHalfPixel / (rscale * grid_x);
    const float half_y = kHalfPixel / rscale;
    const float units = spec.units_per_pixel;
    const VertexUbo vubo{
        .draw_offset_x =
            static_cast<float>(ActiveGPU().draw_offset_x + spec.offset_x_extra) * units,
        .draw_offset_y =
            static_cast<float>(ActiveGPU().draw_offset_y + spec.offset_y_extra) * units,
        .half_pixel_x = half_x,
        .half_pixel_y = half_y,
        .target_width = static_cast<float>(spec.target_w) * units,
        .target_height = static_cast<float>(spec.target_h) * units,
        .poly_shift_x = use_msaa ? 0.0F : half_x * units,
        .poly_shift_y = use_msaa ? 0.0F : half_y * units,
        .canonical = spec.canonical ? 1U : 0U,
        .sprite_cells = !spec.canonical &&
                                (psx::PrecisionEnabled() ||
                                 ActiveGPU().present.light_controls.diorama_details) &&
                                ActiveGPU().present.scene_layer != psx::SceneLayer::Overlay
                            ? 1U
                            : 0U,
        .motion_lag = 1.0F - spec.motion_alpha,
        .light_mask = spec.light_mask != nullptr ? 1U : 0U,
    };
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));
}

void BindFragmentTextures(SDL_GPURenderPass* pass, SDL_GPUTexture* dst_tex,
                          SDL_GPUTexture* upscaled_tex, bool multisampled_dst = false,
                          SDL_GPUTexture* parent_emission = nullptr)
{
    auto* vram = parent_emission ? parent_emission : ActiveGPU().targets.vram_sample.Get();
    auto* sampler = ActiveGPU().res.sampler.Get();
    auto* albedo = upscaled_tex != nullptr ? upscaled_tex : vram;
    const auto& gpu = ActiveGPU();
    const bool linear = upscaled_tex && gpu.present.scene_layer == psx::SceneLayer::World &&
                        gpu.present.tex_3d_filter == static_cast<int>(TextureFilter::Bilinear);
    auto* filtered = gpu.res.linear_aniso_sampler ? gpu.res.linear_aniso_sampler.Get()
                                                  : gpu.res.linear_sampler.Get();
    // Sample-exact PS1 blending loads the destination by sample index, without a sampler.
    if (multisampled_dst)
    {
        const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {
            {{vram, sampler}, {albedo, linear ? filtered : sampler}}};
        SDL_BindGPUFragmentSamplers(pass, 0, inputs.data(), static_cast<Uint32>(inputs.size()));
        SDL_BindGPUFragmentStorageTextures(pass, 0, &dst_tex, 1U);
        return;
    }
    const std::array<SDL_GPUTextureSamplerBinding, 3> samplers = {{
        {vram, sampler},
        {dst_tex, sampler},
        {albedo, linear ? filtered : sampler},
    }};
    SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<Uint32>(samplers.size()));
}

SDL_GPUGraphicsPipeline* PipelineForRun(PsxBlendMode blend, bool use_msaa,
                                        bool use_msaa_blend) noexcept
{
    if (blend == PsxBlendMode::Software)
    {
        if (use_msaa_blend)
        {
            return ActiveGPU().res.psx_msaa_blend_pipe.Get();
        }
        return use_msaa ? ActiveGPU().res.psx_msaa_pipes[0].Get()
                        : ActiveGPU().res.psx_pipes[0].Get();
    }
    const auto idx = static_cast<std::size_t>(blend);
    return use_msaa ? ActiveGPU().res.psx_msaa_pipes[idx].Get()
                    : ActiveGPU().res.psx_pipes[idx].Get();
}

std::pair<SDL_GPUTexture*, bool> DstTextureForRun(const BatchTargetSpec& spec, PsxBlendMode blend,
                                                  bool use_msaa_blend) noexcept
{
    const bool per_sample = blend == PsxBlendMode::Software && use_msaa_blend;
    return {per_sample ? spec.msaa_dst_tex : spec.dst_tex, per_sample};
}

void BindBlendPipeline(SDL_GPURenderPass* pass, SDL_GPUGraphicsPipeline* pipe, PsxBlendMode blend,
                       SDL_GPUGraphicsPipeline*& bound_pipe) noexcept
{
    if (pipe == bound_pipe)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    if (blend == PsxBlendMode::HwMix50)
    {
        constexpr SDL_FColor kHalfBlend{0.5F, 0.5F, 0.5F, 1.0F};
        SDL_SetGPUBlendConstants(pass, kHalfBlend);
    }
    bound_pipe = pipe;
}

// A replay can change from a generated cell to a replacement with identical
// bounds. Only generated textures may borrow the original palette at joins.
bool SameSamplerUniforms(const BatchTexRun* previous, const BatchTexRun& run) noexcept
{
    return previous && previous->scale == run.scale && previous->sprite == run.sprite &&
           previous->parent_emission == run.parent_emission &&
           previous->emission.data() == run.emission.data() &&
           previous->generated == run.generated &&
           SDL_RectsEqual(&previous->texel_rect, &run.texel_rect);
}

void EmitUpscaledBatchRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                           const BatchTargetSpec& spec, bool use_msaa, bool use_msaa_blend)
{
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    SDL_GPUTexture* bound_dst = nullptr;
    SDL_GPUTexture* bound_tex = nullptr;
    bool bound_any = false;
    bool pushed_hw = false;
    const BatchTexRun* pushed_run = nullptr;
    for (const BatchTexRun& run : ActiveGPU().batch.ActiveTexRuns())
    {
        SDL_GPUGraphicsPipeline* pipe = PipelineForRun(run.blend, use_msaa, use_msaa_blend);
        BindBlendPipeline(pass, pipe, run.blend, bound_pipe);
        const auto [dst, per_sample] = DstTextureForRun(spec, run.blend, use_msaa_blend);
        if (!bound_any || run.tex != bound_tex || dst != bound_dst ||
            pushed_run->parent_emission != run.parent_emission)
        {
            BindFragmentTextures(pass, dst, run.tex, per_sample, run.parent_emission);
            bound_dst = dst;
            bound_tex = run.tex;
            bound_any = true;
        }
        const bool hw = IsHwBlendMode(run.blend);
        if (hw != pushed_hw || !SameSamplerUniforms(pushed_run, run))
        {
            PushFragUniforms(cmd, spec.scale, spec.canonical, use_msaa, spec.offset_x_extra, hw,
                             &run);
            pushed_hw = hw;
            pushed_run = &run;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void EmitDrawRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec,
                  bool use_msaa, bool use_msaa_blend)
{
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    SDL_GPUTexture* bound_dst = nullptr;
    bool pushed_hw = false;
    bool has_pushed = false;
    for (const BatchDrawRun& run : ActiveGPU().batch.ActiveRuns())
    {
        SDL_GPUGraphicsPipeline* pipe = PipelineForRun(run.blend, use_msaa, use_msaa_blend);
        BindBlendPipeline(pass, pipe, run.blend, bound_pipe);
        const auto [dst, per_sample] = DstTextureForRun(spec, run.blend, use_msaa_blend);
        if (dst != bound_dst)
        {
            BindFragmentTextures(pass, dst, nullptr, per_sample);
            bound_dst = dst;
        }
        const bool hw = IsHwBlendMode(run.blend);
        if (!has_pushed || hw != pushed_hw)
        {
            PushFragUniforms(cmd, spec.scale, spec.canonical, use_msaa, spec.offset_x_extra, hw);
            pushed_hw = hw;
            has_pushed = true;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

SDL_GPUViewport MakeBatchViewport(const BatchTargetSpec& spec) noexcept
{
    const float grid_x = static_cast<float>(ActiveGPU().present.grid_dst_w) /
                         static_cast<float>(ActiveGPU().present.grid_src_w);
    const auto rscale = static_cast<float>(spec.scale);
    return {
        .x = static_cast<float>(ActiveGPU().draw_offset_x + spec.offset_x_extra) * rscale *
             (1.0F - grid_x),
        .y = 0.0F,
        .w = static_cast<float>(spec.target_w) * rscale * grid_x,
        .h = static_cast<float>(spec.target_h) * rscale,
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
}

void EmitLightRun(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, FragUbo ubo, Uint32 first,
                  Uint32 count, const BatchTexRun* run,
                  std::pair<SDL_GPUTexture*, SDL_GPUTexture*>& bound_tex)
{
    if (count == 0U)
    {
        return;
    }
    const auto& gpu = ActiveGPU();
    auto* vram = gpu.targets.vram_sample.Get();
    if (run)
    {
        // LightMask reuses the ordinary mask-control slots for the native page origin.
        ubo.set_mask = static_cast<Uint32>(run->texel_rect.x);
        ubo.check_mask = static_cast<Uint32>(run->texel_rect.y);
        ubo.tex_height = run->scale;
    }
    const bool sprite = run && run->sprite;
    if (sprite)
    {
        ubo.flags |= kSpriteArt;
        ubo.tex_height = run->parent_emission ? 1 : 0;
    }
    auto* slot0 = sprite ? run->tex : vram;
    auto* emission = sprite ? run->parent_emission : (run ? run->tex : nullptr);
    auto* slot1 = emission ? emission : vram;
    if (bound_tex.first != slot0 || bound_tex.second != slot1)
    {
        const std::array bindings{
            SDL_GPUTextureSamplerBinding{slot0, gpu.res.sampler.Get()},
            SDL_GPUTextureSamplerBinding{slot1, gpu.res.sampler.Get()},
        };
        SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<Uint32>(bindings.size()));
        bound_tex = {slot0, slot1};
    }
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUIndexedPrimitives(pass, count, 1, first, 0, 0);
}

FragUbo LightMaskUniforms(const FieldEnvironment& field, bool world, bool keyed, bool all_lighting,
                          bool battle_arena_sources = false) noexcept
{
    constexpr Uint32 kWorld = 1U << 0U;
    constexpr Uint32 kChrysm = 1U << 1U;
    constexpr Uint32 kAllLighting = 1U << 2U;
    constexpr Uint32 kBattleArenaSources = 1U << 3U;
    constexpr Uint32 kDioramaMaterialSources = 1U << 4U;
    constexpr Uint32 kModernShadowMask = 1U << 5U;
    constexpr Uint32 kModernLightingSources = 1U << 6U;
    constexpr Uint32 kIndoorScene = 1U << 7U;
    constexpr Uint32 kSpellImpact = 1U << 8U;
    const auto& present = ActiveGPU().present;
    const bool modern_shadows = present.light_controls.modern_shadows && present.soft_shadows != 0;
    const bool modern_lighting = present.light_controls.modern_lighting;
    const bool indoor_scene = !psx::ReceivesSunlight(field.region);
    Uint32 flags = 0U;
    if (world)
    {
        flags =
            kWorld | ((field.flags & SceneEnvFlagChrysm) != 0U ? kChrysm : 0U) |
            (all_lighting ? kAllLighting : 0U) | (battle_arena_sources ? kBattleArenaSources : 0U) |
            (present.light_controls.diorama_details ? kDioramaMaterialSources : 0U) |
            (present.light_controls.spell_impact_fx && !present.flash_reduction ? kSpellImpact
                                                                                : 0U) |
            (modern_shadows ? kModernShadowMask : 0U) |
            (modern_lighting ? kModernLightingSources : 0U) | (indoor_scene ? kIndoorScene : 0U);
    }
    return {
        .flags = flags,
        .dither_scale =
            present.flash_reduction || present.light_controls.reduced_motion ? 0U : field.frame,
        .tex_origin_u = field.region == SceneCamp ? static_cast<int>(SceneAtlasCamp)
                                                  : static_cast<int>(field.light_atlas),
        .tex_origin_v = field.region == SceneBattle || field.region == SceneOutdoorBattle ? 1 : 0,
        // The fishing gauge and world map panels have windows onto the lit scene.
        .tex_width = field.region == SceneMap || field.region == SceneWater ? 1 : 0,
        .brightmap_keys = keyed ? PaletteKeys() : GlowColors{-1, -1, -1, -1},
    };
}

// Splits authored brightmap runs out of the batch and returns the first index left to draw.
Uint32 EmitAuthoredBrightmapRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                                 const FragUbo& base, std::size_t page,
                                 std::pair<SDL_GPUTexture*, SDL_GPUTexture*>& bound_tex)
{
    auto& gpu = ActiveGPU();
    Uint32 first = 0;
    for (const auto& run : gpu.batch.ActiveTexRuns())
    {
        if (run.sprite || !run.emission.empty())
        {
            gpu.present.pages[page].light_sources |= run.parent_emission || !run.emission.empty();
            EmitLightRun(pass, cmd, base, first, run.first_index - first, nullptr, bound_tex);
            EmitLightRun(pass, cmd, base, run.first_index, run.index_count, &run, bound_tex);
            first = run.first_index + run.index_count;
        }
    }
    return first;
}

void EmitLightMask(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                   SDL_GPUGraphicsPipeline* pipe)
{
    const auto& gpu = ActiveGPU();
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    const auto page = static_cast<std::size_t>(gpu.batch.scissor.y / (kWideBaseHeight / 2));
    const auto& field = gpu.present.pages[page].environment;
    const bool world = gpu.present.scene_layer == psx::SceneLayer::World;
    const RadianceLightMode rad_mode = gpu.present.LightMode();
    const bool radiance = world && rad_mode != RadianceLightMode::Off;
    const bool all_lighting = world && rad_mode == RadianceLightMode::AllLighting;
    const bool battle_arena = world && IsBattleRegion(field.region) &&
                              gpu.present.light_controls.battle_modern_fx != 0 &&
                              rad_mode != RadianceLightMode::Off;
    const bool keyed = radiance && gpu.present.glow_colors.front() >= 0;
    std::array<RenderVRAMLightRule, kMaxVRAMLightRules> rules{};
    const auto count = gpu.present.render_overrides_any
                           ? FillEffectiveVRAMLightRules(rules.data(), rules.size())
                           : 0U;
    const auto active = std::span{rules}.first(count);
    if (world && gpu.batch.fixtures.count > 0U)
    {
        CollectFixtures(ActiveGPU(), active);
    }
    const LightMaskModUbo mod_ubo = BuildLightMaskModUbo(field, active);
    if (keyed || all_lighting || battle_arena || (world && !active.empty()) ||
        (world && radiance && HasModernWorldLights(gpu.present.light_controls)) ||
        (world && mod_ubo.rule_header[kRuleHeaderSpellState] > 0))
    {
        ActiveGPU().present.pages[page].light_sources = true;
    }
    const auto base = LightMaskUniforms(field, world, keyed, all_lighting, battle_arena);
    SDL_PushGPUFragmentUniformData(cmd, 1, &mod_ubo, sizeof(mod_ubo));
    std::pair<SDL_GPUTexture*, SDL_GPUTexture*> bound_tex{nullptr, nullptr};
    // Preserve occlusion order and keep adjacent unmasked triangles in one draw.
    const bool sprites = std::ranges::any_of(gpu.batch.ActiveTexRuns(), &BatchTexRun::sprite);
    const Uint32 first =
        radiance || sprites ? EmitAuthoredBrightmapRuns(pass, cmd, base, page, bound_tex) : 0U;
    EmitLightRun(pass, cmd, base, first, static_cast<Uint32>(gpu.batch.index_count) - first,
                 nullptr, bound_tex);
}

void EmitMaterialRun(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, FragUbo ubo, Uint32 first,
                     Uint32 count, const BatchTexRun* run)
{
    if (count == 0U)
    {
        return;
    }
    const auto& gpu = ActiveGPU();
    auto* vram = gpu.targets.vram_sample.Get();
    auto* fallback = gpu.targets.normal_fallback_tex ? gpu.targets.normal_fallback_tex.Get() : vram;
    if (run)
    {
        ubo.set_mask = static_cast<Uint32>(run->texel_rect.x);
        ubo.check_mask = static_cast<Uint32>(run->texel_rect.y);
        constexpr int kAuthoredOcclusion = 4;
        ubo.tex_width = (run->normal_tex ? 1 : 0) | (run->orm_tex ? 2 : 0) |
                        (gpu.present.light_controls.diorama_details ? kAuthoredOcclusion : 0);
        ubo.tex_height = run->scale;
        if (run->sprite)
        {
            ubo.flags |= kSpriteArt;
            vram = run->tex;
        }
    }
    const std::array bindings{
        SDL_GPUTextureSamplerBinding{vram, gpu.res.sampler.Get()},
        SDL_GPUTextureSamplerBinding{run && run->normal_tex ? run->normal_tex : fallback,
                                     gpu.res.sampler.Get()},
        SDL_GPUTextureSamplerBinding{run && run->orm_tex ? run->orm_tex : fallback,
                                     gpu.res.sampler.Get()},
    };
    SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<Uint32>(bindings.size()));
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUIndexedPrimitives(pass, count, 1, first, 0, 0);
}

bool IsIsolatedOverlayBucket(psx::DrawBucket bucket) noexcept
{
    return bucket == psx::DrawBucket::GameUI || bucket == psx::DrawBucket::TopFade;
}

SDL_GPUGraphicsPipeline* LayerPipelineForRun(PsxBlendMode blend) noexcept
{
    constexpr std::size_t kLayerPipeMix50 = 1U;
    constexpr std::size_t kLayerPipeSub = 3U;
    const auto& pipes = ActiveGPU().res.psx_layer_pipes;
    // Pipeline 3 (REVERSE_SUBTRACT) handles untextured Sub; pipeline 1 (ONE / ONE_MINUS_SRC_ALPHA,
    // ZERO / ONE_MINUS_SRC_ALPHA) is exact for Opaque, Mix50, Add, and Add25 including mixed
    // opaque/semi-transparent texels within a textured sprite.
    return blend == PsxBlendMode::HwSub ? pipes[kLayerPipeSub].Get() : pipes[kLayerPipeMix50].Get();
}

void EmitUpscaledLayerRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                           const BatchTargetSpec& spec, SDL_GPUTexture* vram)
{
    const auto& gpu = ActiveGPU();
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    SDL_GPUTexture* bound_tex = nullptr;
    bool bound_any = false;
    const BatchTexRun* pushed_run = nullptr;
    for (const BatchTexRun& run : gpu.batch.ActiveTexRuns())
    {
        SDL_GPUGraphicsPipeline* pipe = LayerPipelineForRun(run.blend);
        if (pipe != bound_pipe)
        {
            SDL_BindGPUGraphicsPipeline(pass, pipe);
            bound_pipe = pipe;
        }
        if (!bound_any || run.tex != bound_tex)
        {
            BindFragmentTextures(pass, vram, run.tex);
            bound_tex = run.tex;
            bound_any = true;
        }
        if (!SameSamplerUniforms(pushed_run, run))
        {
            PushFragUniforms(cmd, spec.scale, false, false, spec.offset_x_extra, false, &run, true);
            pushed_run = &run;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void EmitLayerRuns(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& spec)
{
    const auto& gpu = ActiveGPU();
    auto* vram = gpu.targets.vram_sample.Get();
    if (spec.use_upscaled && !gpu.batch.ActiveTexRuns().empty())
    {
        EmitUpscaledLayerRuns(pass, cmd, spec, vram);
        return;
    }
    SDL_GPUGraphicsPipeline* bound_pipe = nullptr;
    BindFragmentTextures(pass, vram, nullptr);
    PushFragUniforms(cmd, spec.scale, false, false, spec.offset_x_extra, false, nullptr, true);
    for (const BatchDrawRun& run : gpu.batch.ActiveRuns())
    {
        SDL_GPUGraphicsPipeline* pipe = LayerPipelineForRun(run.blend);
        if (pipe != bound_pipe)
        {
            SDL_BindGPUGraphicsPipeline(pass, pipe);
            bound_pipe = pipe;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void EmitMaterialNormal(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                        SDL_GPUGraphicsPipeline* pipe)
{
    const auto& gpu = ActiveGPU();
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    const bool world = gpu.present.scene_layer == psx::SceneLayer::World;
    const FragUbo base{.flags = world ? 1U : 0U};
    Uint32 first = 0U;
    for (const auto& run : gpu.batch.ActiveTexRuns())
    {
        if (run.sprite || run.normal_tex != nullptr || run.orm_tex != nullptr)
        {
            EmitMaterialRun(pass, cmd, base, first, run.first_index - first, nullptr);
            EmitMaterialRun(pass, cmd, base, run.first_index, run.index_count, &run);
            first = run.first_index + run.index_count;
        }
    }
    EmitMaterialRun(pass, cmd, base, first, static_cast<Uint32>(gpu.batch.index_count) - first,
                    nullptr);
}

void EmitBattleActor(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                     SDL_GPUGraphicsPipeline* pipe)
{
    const auto& gpu = ActiveGPU();
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    SDL_GPUTexture* bound = nullptr;
    constexpr std::uint8_t kNoPushedRole = 0xFFU;
    std::uint8_t pushed_role = kNoPushedRole;
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    BattleActorUbo actor{.floors = BuildSpriteFloorUbo(gpu.present.pages[page].environment)};
    for (const auto& run : gpu.batch.ActiveActorRuns())
    {
        auto* texture = gpu.targets.vram_sample.Get();
        if (run.sprite)
        {
            const auto runs = gpu.batch.ActiveTexRuns();
            const auto it = std::ranges::find(runs, run.first_index, &BatchTexRun::first_index);
            if (it == runs.end() || !it->sprite)
            {
                continue;
            }
            texture = it->tex;
        }
        if (bound != texture)
        {
            const SDL_GPUTextureSamplerBinding binding{texture, gpu.res.sampler.Get()};
            SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1U);
            const FragUbo base{.flags = 1U | (run.sprite ? kSpriteArt : 0U)};
            SDL_PushGPUFragmentUniformData(cmd, 0, &base, sizeof(base));
            bound = texture;
        }
        if (run.role != pushed_role)
        {
            actor.role[0] = run.role == 1U ? 0.6F : 1.0F;
            SDL_PushGPUFragmentUniformData(cmd, 1, &actor, sizeof(actor));
            pushed_role = run.role;
        }
        SDL_DrawGPUIndexedPrimitives(pass, run.index_count, 1, run.first_index, 0, 0);
    }
}

void ComputeSampleRects(std::uint16_t tpage, std::uint16_t clut, SDL_Rect& page_out,
                        SDL_Rect& pal_out, bool& has_pal_out) noexcept
{
    constexpr int kPageUnitW = 64;
    constexpr int kPageH = 256;
    constexpr int kClutUnitX = 16;
    constexpr int kClutMaskX = 63;
    constexpr int kClutMaskY = 511;
    constexpr unsigned kBppShift = 7U;
    constexpr unsigned kPageXMask = 0xFU;
    constexpr unsigned kPageYShift = 4U;
    constexpr unsigned kClutYShift = 6U;
    constexpr int kClut4Colors = 16;
    constexpr int kClut8Colors = 256;
    const int bpp = std::min(static_cast<int>((tpage >> kBppShift) & kTwoBitMask), 2);
    page_out = {static_cast<int>(tpage & kPageXMask) * kPageUnitW,
                static_cast<int>((tpage >> kPageYShift) & 1U) * kPageH,
                kPageUnitW << static_cast<unsigned>(bpp), kPageH};
    has_pal_out = bpp < 2;
    if (has_pal_out)
    {
        pal_out = {static_cast<int>(clut & kClutMaskX) * kClutUnitX,
                   static_cast<int>((clut >> kClutYShift) & kClutMaskY),
                   bpp != 0 ? kClut8Colors : kClut4Colors, 1};
    }
}

bool PrimSamplesPendingTiles(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    const GPUContext& gpu = ActiveGPU();
    if (gpu.batch.pending_box.w <= 0 || gpu.batch.pending_box.h <= 0)
    {
        return false;
    }
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    if (OverlapsTileBitsWrappedX(gpu.batch.pending_tiles, page))
    {
        return true;
    }
    return has_pal && OverlapsTileBitsWrappedX(gpu.batch.pending_tiles, pal);
}

SDL_Rect VerticesBounds(const GPUVertex* verts, std::size_t count)
{
    return VerticesBoundsInClip(verts, count, 0, ActiveGPU().batch.scissor);
}

SDL_Rect WideVerticesBounds(const GPUVertex* verts, std::size_t count)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (!NeedsSceneTarget(extra) || !IsMainDisplayScissor(ActiveGPU().batch.scissor))
    {
        return {0, 0, 0, 0};
    }
    return VerticesBoundsInClip(verts, count, extra, BatchWideClip(extra));
}

bool HwBlendDepthAllows(const SDL_Rect& box) noexcept
{
    const SDL_Rect c = ClampToVRAM(box);
    if (c.w <= 0 || c.h <= 0)
    {
        return true;
    }
    const int tx0 = c.x >> kHwDepthTileShift;
    const int tx1 = (c.x + c.w - 1) >> kHwDepthTileShift;
    const int ty0 = c.y >> kHwDepthTileShift;
    const int ty1 = (c.y + c.h - 1) >> kHwDepthTileShift;
    const auto& depth = ActiveGPU().batch.hw_blend_depth;
    for (int ty = ty0; ty <= ty1; ++ty)
    {
        const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
        for (int tx = tx0; tx <= tx1; ++tx)
        {
            if (depth[row + static_cast<std::size_t>(tx)] >= kMaxHwBlendDepth)
            {
                return false;
            }
        }
    }
    return true;
}

struct SnapTargetSpec
{
    SDL_GPUTexture* target = nullptr;
    SDL_GPUTexture* dst_tex = nullptr;
    SDL_GPUTexture* msaa_target = nullptr;
    SDL_GPUTexture* msaa_dst_tex = nullptr;
    SDL_Rect* msaa_dirty_rect = nullptr;
    bool* msaa_needs_resolve = nullptr;
    unsigned scale = 1U;
    int target_w = kVRAMWidth;
    int target_h = kVRAMHeight;
    SDL_Rect area_1x{0, 0, 0, 0};
};

void PrepareSnap5Msaa(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec, bool use_msaa_dst,
                      const SDL_Rect& scaled, unsigned tw, unsigned th)
{
    if (spec.msaa_dirty_rect == nullptr)
    {
        return;
    }
    if (use_msaa_dst)
    {
        if (RectsIntersect(*spec.msaa_dirty_rect, scaled))
        {
            SeedMsaaTargetRect(cmd, spec.target, spec.msaa_target, tw, th, *spec.msaa_dirty_rect);
        }
    }
    else if (spec.msaa_needs_resolve != nullptr)
    {
        ResolveMsaaTargetIfNeeded(cmd, spec.msaa_target, spec.target, tw, th, *spec.msaa_dirty_rect,
                                  *spec.msaa_needs_resolve);
    }
}

bool UploadSnap5QuadAndCopyDst(SDL_GPUCommandBuffer* cmd, const SDL_Rect& area_1x,
                               SDL_GPUTexture* src_copy, SDL_GPUTexture* dst_copy,
                               const SDL_Rect& scaled, Uint32& out_vbuf_off, Uint32& out_ibuf_off)
{
    GPUContext& gpu = ActiveGPU();
    const auto x0 = static_cast<std::int16_t>(area_1x.x);
    const auto y0 = static_cast<std::int16_t>(area_1x.y);
    const auto x1 = static_cast<std::int16_t>(area_1x.x + area_1x.w);
    const auto y1 = static_cast<std::int16_t>(area_1x.y + area_1x.h);
    const std::array<GPUVertex, kQuadVertices> q = {
        GPUVertex{.x = x0, .y = y0}, GPUVertex{.x = x1, .y = y0}, GPUVertex{.x = x0, .y = y1},
        GPUVertex{.x = x1, .y = y1}};
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 1, 3, 2};
    const auto vtx_bytes = static_cast<Uint32>(sizeof(q));
    const auto idx_bytes = static_cast<Uint32>(sizeof(kIdx));
    const Uint32 vtx_aligned = (vtx_bytes + kGeomAlign - 1U) & ~(kGeomAlign - 1U);
    Uint32 xfer_off = 0U;
    bool xfer_cycle = true;
    AllocGPURingSlot(vtx_aligned + idx_bytes, kVtxTransferRingBytes, gpu.res.vtx_transfer_used,
                     gpu.res.vtx_transfer_cycle, xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + xfer_off, q.data(), vtx_bytes);
    std::memcpy(mapped + xfer_off + vtx_aligned, kIdx.data(), idx_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());

    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
    AllocGPURingSlot(vtx_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle, out_vbuf_off,
                     vbuf_cycle);
    AllocGPURingSlot(idx_bytes, kIbufRingBytes, gpu.res.ibuf_used, gpu.res.ibuf_cycle, out_ibuf_off,
                     ibuf_cycle);

    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return false;
    }
    const SDL_GPUTransferBufferLocation vsrc{gpu.res.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion vdst{gpu.res.vbuf.Get(), out_vbuf_off, vtx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &vsrc, &vdst, vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.res.vtx_transfer.Get(), xfer_off + vtx_aligned};
    const SDL_GPUBufferRegion idst{gpu.res.ibuf.Get(), out_ibuf_off, idx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &isrc, &idst, ibuf_cycle);
    CopyTextureRegion(copy.Get(), src_copy, dst_copy, scaled);
    return true;
}

void DrawSnap5QuadPass(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec, bool use_msaa,
                       bool use_msaa_dst, SDL_GPUTexture* dst_copy, const SDL_Rect& scaled,
                       unsigned tw, unsigned th, Uint32 vbuf_off, Uint32 ibuf_off)
{
    GPUContext& gpu = ActiveGPU();
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = use_msaa ? spec.msaa_target : spec.target;
    color_target.load_op = SDL_GPU_LOADOP_LOAD;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass(cmd, &color_target, 1);
    if (!pass)
    {
        return;
    }
    SDL_GPUGraphicsPipeline* pipe = gpu.res.psx_pipes[0].Get();
    if (use_msaa_dst)
    {
        pipe = gpu.res.psx_msaa_blend_pipe.Get();
    }
    else if (use_msaa)
    {
        pipe = gpu.res.psx_msaa_pipes[0].Get();
    }
    SDL_BindGPUGraphicsPipeline(pass.Get(), pipe);
    const SDL_GPUViewport viewport{0.0F, 0.0F, static_cast<float>(tw), static_cast<float>(th),
                                   0.0F, 1.0F};
    SDL_SetGPUViewport(pass.Get(), &viewport);
    SDL_SetGPUScissor(pass.Get(), &scaled);
    const SDL_GPUBufferBinding vb{gpu.res.vbuf.Get(), vbuf_off};
    const SDL_GPUBufferBinding ib{gpu.res.ibuf.Get(), ibuf_off};
    SDL_BindGPUVertexBuffers(pass.Get(), 0, &vb, 1);
    SDL_BindGPUIndexBuffer(pass.Get(), &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    constexpr float kHalfPixel = 0.5F;
    const VertexUbo vubo{0.0F,
                         0.0F,
                         kHalfPixel,
                         kHalfPixel,
                         static_cast<float>(spec.target_w),
                         static_cast<float>(spec.target_h),
                         0.0F,
                         0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &vubo, sizeof(vubo));
    BindFragmentTextures(pass.Get(), dst_copy, nullptr, use_msaa_dst);
    constexpr std::uint32_t kSnap5FlagBit = 1U << 14U;
    const FragUbo fubo{.flags = kSnap5FlagBit, .dither_scale = spec.scale};
    SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
    SDL_DrawGPUIndexedPrimitives(pass.Get(), static_cast<Uint32>(kQuadIndices), 1, 0, 0, 0);
    if (use_msaa && spec.msaa_needs_resolve != nullptr)
    {
        *spec.msaa_needs_resolve = true;
    }
}

void EmitSnap5Pass(SDL_GPUCommandBuffer* cmd, const SnapTargetSpec& spec)
{
    GPUContext& gpu = ActiveGPU();
    const bool use_msaa =
        spec.msaa_target != nullptr && static_cast<bool>(gpu.res.psx_msaa_pipes[0]);
    const bool use_msaa_dst =
        use_msaa && spec.msaa_dst_tex != nullptr && static_cast<bool>(gpu.res.psx_msaa_blend_pipe);
    SDL_GPUTexture* src_copy = use_msaa_dst ? spec.msaa_target : spec.target;
    SDL_GPUTexture* dst_copy = use_msaa_dst ? spec.msaa_dst_tex : spec.dst_tex;
    if (cmd == nullptr || spec.target == nullptr || dst_copy == nullptr || spec.area_1x.w <= 0 ||
        spec.area_1x.h <= 0)
    {
        return;
    }
    const SDL_Rect scaled = ScaleRect(spec.area_1x, spec.scale);
    const unsigned tw = static_cast<unsigned>(spec.target_w) * spec.scale;
    const unsigned th = static_cast<unsigned>(spec.target_h) * spec.scale;
    if (use_msaa)
    {
        PrepareSnap5Msaa(cmd, spec, use_msaa_dst, scaled, tw, th);
    }
    Uint32 vbuf_off = 0U;
    Uint32 ibuf_off = 0U;
    if (!UploadSnap5QuadAndCopyDst(cmd, spec.area_1x, src_copy, dst_copy, scaled, vbuf_off,
                                   ibuf_off))
    {
        return;
    }

    DrawSnap5QuadPass(cmd, spec, use_msaa, use_msaa_dst, dst_copy, scaled, tw, th, vbuf_off,
                      ibuf_off);
}

void SnapWideAndMotionHwTargets(FrameCommands cmd, const SDL_Rect& wide_area)
{
    GPUContext& gpu = ActiveGPU();
    if (gpu.present.color_24bit || wide_area.w <= 0 || wide_area.h <= 0)
    {
        return;
    }
    if (gpu.targets.wide_target && EnsureWideDst())
    {
        EmitSnap5Pass(cmd, {.target = gpu.targets.wide_target.Get(),
                            .dst_tex = gpu.targets.wide_dst.Get(),
                            .msaa_target = gpu.targets.wide_msaa_target.Get(),
                            .msaa_dst_tex = gpu.targets.wide_msaa_dst.Get(),
                            .msaa_dirty_rect = &gpu.targets.wide_msaa_dirty_rect,
                            .msaa_needs_resolve = &gpu.targets.wide_msaa_needs_resolve,
                            .scale = gpu.targets.wide_target_scale,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .area_1x = wide_area});
    }
    if (gpu.motion_state.motion.rendering && gpu.motion_state.motion.target &&
        gpu.motion_state.motion.dst)
    {
        EmitSnap5Pass(cmd, {.target = gpu.motion_state.motion.target.Get(),
                            .dst_tex = gpu.motion_state.motion.dst.Get(),
                            .msaa_target = gpu.motion_state.motion.msaa_target.Get(),
                            .msaa_dst_tex = gpu.motion_state.motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &gpu.motion_state.motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &gpu.motion_state.motion.msaa_needs_resolve,
                            .scale = gpu.motion_state.motion.scale,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .area_1x = wide_area});
    }
}

void SnapHwBlendTargets()
{
    GPUContext& gpu = ActiveGPU();
    if (!gpu.res.IsDeviceReady())
    {
        ClearAllHwBlendDepth();
        return;
    }
    const auto cmd = AcquireCmd();
    if (cmd == nullptr)
    {
        return;
    }
    const SDL_Rect area = ClampToVRAM(gpu.batch.hw_blend_dirty_box);
    if (area.w > 0 && area.h > 0)
    {
        EmitSnap5Pass(cmd, {.target = gpu.targets.vram_1x.Get(),
                            .dst_tex = gpu.targets.vram_sample.Get(),
                            .scale = 1U,
                            .target_w = kVRAMWidth,
                            .target_h = kVRAMHeight,
                            .area_1x = area});
        if (!gpu.present.color_24bit && HasDisplayTarget() && EnsureDstNx())
        {
            EmitSnap5Pass(cmd, {.target = gpu.targets.display_nx.Get(),
                                .dst_tex = gpu.targets.dst_nx.Get(),
                                .msaa_target = gpu.targets.msaa_target.Get(),
                                .msaa_dst_tex = gpu.targets.msaa_dst.Get(),
                                .msaa_dirty_rect = &gpu.targets.msaa_dirty_rect,
                                .msaa_needs_resolve = &gpu.targets.msaa_needs_resolve,
                                .scale = ActiveRenderScale(),
                                .target_w = kVRAMWidth,
                                .target_h = kVRAMHeight,
                                .area_1x = area});
        }
    }
    SnapWideAndMotionHwTargets(cmd, ClampToWide(gpu.batch.wide_hw_blend_dirty_box));
    ClearAllHwBlendDepth();
}

void RecordSampledBounds(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    SDL_Rect page{};
    SDL_Rect pal{};
    bool has_pal = false;
    ComputeSampleRects(tpage, clut, page, pal, has_pal);
    VRAMTileMask& sample_tiles = ActiveGPU().batch.batch_sample_tiles;
    MarkTileBitsWrappedX(sample_tiles, page);
    if (has_pal)
    {
        MarkTileBitsWrappedX(sample_tiles, pal);
    }
}

void TrackFlashPrimitive(const GPUVertex* verts, std::size_t n_verts, bool is_textured,
                         const SDL_Rect& box)
{
    auto& gpu = ActiveGPU();
    const auto area = static_cast<std::int64_t>(std::max(0, box.w)) * std::max(0, box.h);
    const auto disp = static_cast<std::int64_t>(std::max(1, gpu.disp_w)) * std::max(1, gpu.disp_h);
    if (!gpu.present.flash_reduction || n_verts == 0U || is_textured ||
        (verts->tpage & kTpageSpellWashMask) == kTpageSpellWashMask || (area * 5) < disp)
    {
        return;
    }
    int peak = 0;
    bool red = false;
    for (const auto& v : std::span(verts, n_verts))
    {
        peak = std::max(peak, v.r + v.g + v.b);
        red = red || (v.r >= 192 && v.r > (v.g + 64) && v.r > (v.b + 64));
    }
    gpu.present.RecordFlashSample(peak, red);
}

bool TraceGeometry()
{
    static const char* const s_ticks = core::GetEnv("GPU_GEOMETRY_TICKS");
    static const bool s_configured = s_ticks && core::GetEnv("GPU_GEOMETRY_TRACE");
    if (!s_configured)
    {
        return false;
    }
    static std::uint64_t s_last = 0;
    static bool s_enabled = false;
    const auto tick = CurrentVideoTick();
    if (tick != s_last)
    {
        s_last = tick;
        s_enabled = std::string_view(s_ticks).contains(std::format(",{},", tick));
    }
    return s_enabled;
}

ProjectedPoint TracePosition(const GPUVertex& vertex, bool scaled)
{
    if (scaled && vertex.projected.depth != 0.0F)
    {
        return vertex.projected;
    }
    return {static_cast<float>(vertex.x), static_cast<float>(vertex.y), 0};
}

void LogGeometry(std::span<const GPUVertex> input)
{
    const auto& gpu = ActiveGPU();
    const auto& motion = gpu.motion_state.motion;
    const auto& owner = motion.owner;
    if (!owner.name || input.size() != kQuadVertices)
    {
        return;
    }
    const bool paired =
        motion.rendering && motion.vertices.size() >= gpu.batch.vertex_count + input.size();
    std::string row = std::format("{} {} {} {} {} {}", CurrentVideoTick(), owner.name,
                                  owner.anchored, owner.anchor_x, owner.anchor_y, paired);
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        const auto& v = input[i];
        const auto& m = paired ? motion.vertices[gpu.batch.vertex_count + i] : v;
        const bool scaled = gpu.targets.wide_target_scale > 1U || ActiveRenderScale() > 1U;
        const auto current = TracePosition(v, scaled);
        const auto mid = TracePosition(m, scaled);
        const float unit = paired ? 0.5F : 1.0F;
        row += std::format(" {} {} {} {} {} {} {}", v.x, v.y, current.x, current.y, mid.x * unit,
                           mid.y * unit, motion.sources[i]);
    }
    static const auto s_trace = core::OpenFile(core::GetEnv("GPU_GEOMETRY_TRACE"), "w");
    if (s_trace)
    {
        std::fprintf(s_trace.get(), "%s\n", row.c_str());
        std::fflush(s_trace.get());
    }
}

void RecordLightSource()
{
    auto& gpu = ActiveGPU();
    if (IsMainDisplayScissor(gpu.batch.scissor))
    {
        gpu.present.pages[static_cast<std::size_t>(gpu.batch.scissor.y / (kWideBaseHeight / 2))]
            .light_sources = true;
    }
}

void SetLightTag(std::span<GPUVertex> vertices, std::uint8_t tag)
{
    for (auto& vertex : vertices)
    {
        vertex.a = tag;
    }
}

bool IsUILightSprite(const GPUVertex& v) noexcept
{
    if ((v.tpage & kTpageNoTextureBit) != 0U)
    {
        return false;
    }
    constexpr std::uint16_t kPageIdxMask = 0x1FU;
    constexpr std::uint16_t kFontPageIdx = 0x0FU;
    constexpr std::uint16_t kBattlePanelPageIdx = 0x1EU;
    constexpr std::uint16_t kBattlePanelClut = 0x7E81U;
    const std::uint16_t page_idx = v.tpage & kPageIdxMask;
    if (page_idx == kFontPageIdx)
    {
        return true;
    }
    const auto& gpu = ActiveGPU();
    if (!IsMainDisplayScissor(gpu.batch.scissor))
    {
        return false;
    }
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    const auto region = gpu.present.pages[page].environment.region;
    const bool battle = IsBattleRegion(region);
    return battle && page_idx == kBattlePanelPageIdx && v.clut == kBattlePanelClut;
}

// The lighthouse, Zublo and shrine fans fade to a black rim. Beam ribbons
// fade to a black edge. These untextured effects also use the font draw page.
bool IsLightGradient(std::span<const GPUVertex> vertices) noexcept
{
    constexpr unsigned kFanPage = 0x3EU;
    constexpr unsigned kBeamPage = 0x2FU;
    constexpr unsigned kColumnPage = 0xB5U;
    const unsigned texture = vertices.front().tpage;
    const unsigned page = texture & kTpageMask;
    if ((texture & kTpageNoTextureBit) == 0U ||
        (page != kFanPage && page != kBeamPage && page != kColumnPage))
    {
        return false;
    }
    const auto black = [](const GPUVertex& v) { return v.r == 0 && v.g == 0 && v.b == 0; };
    return std::ranges::count_if(vertices, black) == 2;
}

void TagLightEffect(std::span<GPUVertex> vertices, bool raised)
{
    constexpr unsigned kAdditiveBit = 1U << 5U;
    if ((vertices.front().tpage & kAdditiveBit) == 0U || IsUILightSprite(vertices.front()))
    {
        return;
    }
    // Keep tags within the semi-transparent range shared with the colour pass.
    constexpr auto kLightGradient = kSemiAlpha + 2;
    RecordLightSource();
    if (raised)
    {
        SetLightTag(vertices, RaisedEffectTag(ActiveGPU(), vertices.front()));
    }
    else if (IsLightGradient(vertices))
    {
        SetLightTag(vertices, kLightGradient);
    }
}

constexpr int kLightActorAlpha = 192;
constexpr auto kLightUnanchoredActor = kLightActorAlpha - 1;
constexpr auto kLightLampAlpha = kLightRaisedAlpha - 1;
constexpr auto kLightOpaqueEffectAlpha = kLightLampAlpha - 1;

// Keep the signed distance to the feet through rasterization. Clamping a
// corner of a tall cell changes the apparent anchor of every row in it.
void TagAnchoredVertices(std::span<GPUVertex> vertices, int anchor_y, int blend_offset = 0,
                         std::uint8_t combatant_slot = 0U) noexcept
{
    constexpr std::uint8_t kMaxCombatantSlot = 11U;
    const int slot = combatant_slot <= kMaxCombatantSlot ? static_cast<int>(combatant_slot) : 0;
    for (auto& vertex : vertices)
    {
        vertex.actor_height = static_cast<float>(anchor_y - vertex.y);
        vertex.a = static_cast<std::uint8_t>(kLightActorAlpha + slot - blend_offset);
    }
}

void TagOpaqueLightVertices(std::span<GPUVertex> vertices, const psx::PrimitiveOwner& owner)
{
    if (owner.anchored)
    {
        TagAnchoredVertices(vertices, owner.anchor_y, 0, owner.combatant_slot);
        return;
    }
    // A battle role identifies the owner for reveal, but a loose tile has no feet.
    if (owner.battle_role != 0U)
    {
        SetLightTag(vertices, kLightUnanchoredActor);
        return;
    }
    if (owner.raised)
    {
        if (IsLantern(vertices.front()))
        {
            RecordLightSource();
            SetLightTag(vertices, kLightLampAlpha);
        }
        else
        {
            SetLightTag(vertices, kLightRaisedAlpha);
        }
        return;
    }
    const psx::DrawBucket bucket = ActiveGPU().present.draw_bucket;
    if (bucket == psx::DrawBucket::Effect || bucket == psx::DrawBucket::EffectFront ||
        (bucket == psx::DrawBucket::BattleScene && owner.name == 0U))
    {
        SetLightTag(vertices, kLightOpaqueEffectAlpha);
    }
}

void TagLightVertices(std::span<GPUVertex> vertices, bool semi, const SDL_Rect& box)
{
    constexpr int kMaxSourceSize = kWideBaseWidth / 2;
    constexpr std::uint8_t kLightMaskPassThroughAlpha = 0U;
    const auto& owner = ActiveGPU().motion_state.motion.owner;
    if (semi)
    {
        if ((box.w > kMaxSourceSize || box.h > kMaxSourceSize) &&
            !IsProjectedLightMesh(ActiveGPU(), vertices.front()))
        {
            SetLightTag(vertices, kLightMaskPassThroughAlpha);
        }
        else
        {
            if (owner.anchored && !owner.raised)
            {
                // In mixed STP cells only opaque texels own the actor mask.
                TagAnchoredVertices(vertices, owner.anchor_y, kSemiAlpha, owner.combatant_slot);
            }
            TagLightEffect(vertices, owner.raised);
        }
        return;
    }
    TagOpaqueLightVertices(vertices, owner);
}

bool IsScreenFadeOverlay(bool is_textured, bool is_semi, const SDL_Rect& box) noexcept
{
    // All BOF3 UI windows/panels are <= 284 px wide (<= 256 in field/menu, <= 284 in battle).
    // Fullscreen fades (320x240) and split-screen magic fades (320x120) span >= 319 x 119.
    constexpr int kMinFadeW = kWideBaseWidth - 1;
    constexpr int kMinFadeH = (kWideBaseHeight / 4) - 1;
    return !is_textured && is_semi && box.w >= kMinFadeW && box.h >= kMinFadeH;
}

bool ApplyLightLayerTag(psx::SceneLayer layer, std::span<GPUVertex> verts, bool is_textured,
                        bool is_semi, const SDL_Rect& box, bool force_passthrough)
{
    constexpr std::uint8_t kLightMaskPassThroughAlpha = 0U;
    if (layer == psx::SceneLayer::Inactive)
    {
        return false;
    }
    const bool world = layer == psx::SceneLayer::World;
    const auto& gpu = ActiveGPU();
    const auto& owner = gpu.motion_state.motion.owner;
    constexpr unsigned kAdditiveBit = 1U << 5U;
    // Translucent attacks paint colour but cannot own the receiver or its depth.
    const bool attack =
        is_semi && BattleNeedsShadowMask(gpu) && !IsUILightSprite(verts.front()) &&
        (world ? !owner.anchored && !owner.raised : (verts.front().tpage & kAdditiveBit) != 0U);
    if (force_passthrough || attack || (!world && IsScreenFadeOverlay(is_textured, is_semi, box)))
    {
        SetLightTag(verts, kLightMaskPassThroughAlpha);
        return true;
    }
    if (world)
    {
        TagLightVertices(verts, is_semi, box);
    }
    return world;
}

void PrepareLightVertices(std::size_t n_verts, bool is_textured, bool is_semi, const SDL_Rect& box,
                          bool force_passthrough = false)
{
    auto& gpu = ActiveGPU();
    const std::span<GPUVertex> verts{&gpu.batch.vertices[gpu.batch.vertex_count], n_verts};
    if (!ApplyLightLayerTag(gpu.present.scene_layer, verts, is_textured, is_semi, box,
                            force_passthrough))
    {
        return;
    }
    const bool collect_fixtures =
        HasModernWorldLights(gpu.present.light_controls) ||
        (gpu.present.light_controls.modern_shadows && gpu.present.soft_shadows != 0);
    if (is_textured && n_verts > 0 && collect_fixtures &&
        gpu.present.scene_layer == psx::SceneLayer::World &&
        (is_semi || verts.front().a == kLightLampAlpha ||
         (verts.front().a == kOpaqueAlpha && verts.front().clut == kEnamelClut) ||
         (verts.front().a == kLightRaisedAlpha &&
          (verts.front().clut == kFlameClut || verts.front().clut == kBeaconClut ||
           verts.front().clut == kEnamelClut))))
    {
        QueueFixture(gpu, verts, verts.front().a == kLightLampAlpha);
    }
    if (gpu.motion_state.motion.rendering &&
        gpu.motion_state.motion.vertices.size() >= gpu.batch.vertex_count + n_verts)
    {
        for (std::size_t i = 0; i < n_verts; ++i)
        {
            const auto index = gpu.batch.vertex_count + i;
            auto& vertex = gpu.motion_state.motion.vertices[index];
            vertex.a = gpu.batch.vertices[index].a;
            vertex.actor_height = gpu.batch.vertices[index].actor_height;
        }
    }
}

void EmitWideWingQuad(int x0, int x1, int y0, int y1, const GPUVertex& top_ref,
                      const GPUVertex& bot_ref, bool is_semi)
{
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    std::array<GPUVertex, kQuadVertices> wing = {top_ref, top_ref, bot_ref, bot_ref};
    constexpr std::size_t kV3 = 3U;
    wing[0].x = static_cast<std::int16_t>(x0);
    wing[0].y = static_cast<std::int16_t>(y0);
    wing[1].x = static_cast<std::int16_t>(x1);
    wing[1].y = static_cast<std::int16_t>(y0);
    wing[2].x = static_cast<std::int16_t>(x0);
    wing[2].y = static_cast<std::int16_t>(y1);
    wing[kV3].x = static_cast<std::int16_t>(x1);
    wing[kV3].y = static_cast<std::int16_t>(y1);
    for (auto& v : wing)
    {
        v.projected = {};
    }
    const SDL_Rect wide_box = WideVerticesBounds(wing.data(), wing.size());
    if (wide_box.w <= 0 || wide_box.h <= 0)
    {
        return;
    }
    const PsxBlendMode blend =
        ResolveBlendMode(false, is_semi, top_ref.tpage, 0U, {0, 0, 0, 0}, false);
    FlushForHazard(false, blend, {0, 0, 0, 0}, wide_box, kQuadVertices, kQuadIndices, false);
    if (IsHwBlendMode(blend))
    {
        RecordHwBlendDepth({0, 0, 0, 0}, wide_box);
    }
    constexpr std::array<std::uint16_t, kQuadIndices> kIdx = {0, 1, 2, 2, 1, 3};
    AppendVertices(wing.data(), wing.size(), kIdx.data(), kIdx.size(), false, is_semi, blend,
                   {0, 0, 0, 0}, wide_box, 0U, is_semi);
}

void ComputeQuadExtents(const GPUVertex* verts, int& min_x, int& max_x, int& min_y, int& max_y)
{
    min_x = max_x = verts[0].x;
    min_y = max_y = verts[0].y;
    for (std::size_t i = 1; i < kQuadVertices; ++i)
    {
        min_x = std::min<int>(min_x, verts[i].x);
        max_x = std::max<int>(max_x, verts[i].x);
        min_y = std::min<int>(min_y, verts[i].y);
        max_y = std::max<int>(max_y, verts[i].y);
    }
}

struct ScreenQuadExtents
{
    int min_x = 0;
    int max_x = 0;
    int min_y = 0;
    int max_y = 0;
    int draw_offset_x = 0;
    int draw_offset_y = 0;
    int screen_left = 0;
    int screen_right = 0;
    int page_top = 0;
    int page_bottom = 0;
};

ScreenQuadExtents ComputeScreenQuadExtents(const GPUVertex* vertices) noexcept
{
    ScreenQuadExtents extents{};
    ComputeQuadExtents(vertices, extents.min_x, extents.max_x, extents.min_y, extents.max_y);
    extents.draw_offset_x = ActiveGPU().draw_offset_x;
    extents.draw_offset_y = ActiveGPU().draw_offset_y;
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const int page_y = (ActiveGPU().batch.scissor.y / kPageHeight) * kPageHeight;
    extents.screen_left = extents.min_x + extents.draw_offset_x;
    extents.screen_right = extents.max_x + extents.draw_offset_x;
    extents.page_top = extents.min_y + extents.draw_offset_y - page_y;
    extents.page_bottom = extents.max_y + extents.draw_offset_y - page_y;
    return extents;
}

constexpr int kWideMinCoverW = kWideBaseWidth - 1;
constexpr int kWideMinCoverH = 223;
constexpr int kWideShakeTolerance = 16;

bool SpansRetailViewportWidth(const ScreenQuadExtents& extents) noexcept
{
    const int width = extents.max_x - extents.min_x;
    return width >= kWideMinCoverW && extents.screen_left <= kWideShakeTolerance &&
           extents.screen_right >= (kWideMinCoverW - kWideShakeTolerance);
}

bool SpansRetailViewportHeight(const ScreenQuadExtents& extents) noexcept
{
    const int height = extents.max_y - extents.min_y;
    return height >= kWideMinCoverH && extents.page_top <= kWideShakeTolerance &&
           extents.page_bottom >= (kWideMinCoverH - kWideShakeTolerance);
}

bool IsFullWidthBackdropQuad(const ScreenQuadExtents& extents) noexcept
{
    constexpr int kWideMinStripH = 16;
    const int height = extents.max_y - extents.min_y;
    return SpansRetailViewportWidth(extents) &&
           (SpansRetailViewportHeight(extents) || height >= kWideMinStripH);
}

struct BackdropQuad
{
    ScreenQuadExtents extents{};
    std::array<const GPUVertex*, kQuadVertices> corners{};
};

std::optional<BackdropQuad> FindBackdropQuad(const GPUVertex* vertices) noexcept
{
    BackdropQuad quad{.extents = ComputeScreenQuadExtents(vertices)};
    if (!IsFullWidthBackdropQuad(quad.extents))
    {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < kQuadVertices; ++i)
    {
        const bool is_left = vertices[i].x == quad.extents.min_x;
        const bool is_right = vertices[i].x == quad.extents.max_x;
        const bool is_top = vertices[i].y == quad.extents.min_y;
        const bool is_bot = vertices[i].y == quad.extents.max_y;
        if ((!is_left && !is_right) || (!is_top && !is_bot))
        {
            return std::nullopt;
        }
        const std::size_t slot =
            static_cast<std::size_t>(is_right) | (static_cast<std::size_t>(is_bot) << 1U);
        quad.corners[slot] = &vertices[i];
    }
    if (!std::ranges::all_of(quad.corners, [](const GPUVertex* ptr) { return ptr != nullptr; }))
    {
        return std::nullopt;
    }
    return quad;
}

void AppendWidescreenBackdropWings(const GPUVertex* vertices, std::size_t vertex_count,
                                   bool is_textured, bool is_semi)
{
    const int extra = psx::WidescreenHostExtraCols();
    if (extra <= 0 || is_textured || vertex_count != kQuadVertices ||
        !IsFullWidthMainDisplayScissor(ActiveGPU().batch.scissor))
    {
        return;
    }
    const auto quad = FindBackdropQuad(vertices);
    if (!quad)
    {
        return;
    }
    const auto pan = StageOffset(extra);
    const auto& e = quad->extents;
    const auto& c = quad->corners;
    const int left = -extra - e.draw_offset_x - pan.x;
    const int right = left + kWideBaseWidth + extra + extra;
    if (pan.y && e.page_top == 0)
    {
        EmitWideWingQuad(left, right, e.min_y - pan.y, e.min_y, *c[0], *c[0], is_semi);
    }
    EmitWideWingQuad(left, e.min_x, e.min_y, e.max_y, *c[0], *c[2], is_semi);
    EmitWideWingQuad(e.max_x, right, e.min_y, e.max_y, *c[1], *c.back(), is_semi);
}

template <typename Point>
bool SameSideOfQuadDiagonal(const Point& a, const Point& b, const Point& c, const Point& d)
{
    const auto side = [&](const Point& p)
    { return ((c.x - b.x) * (p.y - b.y)) - ((c.y - b.y) * (p.x - b.x)); };
    const auto first = side(a);
    const auto last = side(d);
    return (first < 0 && last < 0) || (first > 0 && last > 0);
}

bool QuadTrianglesOverlap(const std::array<GPUVertex, kQuadVertices>& vertices)
{
    const auto& [a, b, c, d] = vertices;
    return SameSideOfQuadDiagonal(a, b, c, d) ||
           (a.projected.depth != 0.0F &&
            SameSideOfQuadDiagonal(a.projected, b.projected, c.projected, d.projected));
}

bool BypassesViewportClip(const GPUVertex* verts, std::size_t n_verts, bool textured) noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    const auto& gpu = ActiveGPU();
    if (!gpu.batch.clip_to_viewport || extra <= 0 || textured || n_verts != kQuadVertices ||
        !IsFullWidthMainDisplayScissor(gpu.batch.scissor))
    {
        return false;
    }
    const ScreenQuadExtents extents = ComputeScreenQuadExtents(verts);
    const int vis_extra = GetWidescreenExtraCols();
    const int bypass_extra = vis_extra > 0 ? vis_extra : extra;
    if (extents.screen_left <= -bypass_extra &&
        extents.screen_right >= kWideBaseWidth + bypass_extra - 1)
    {
        return true;
    }
    return FindBackdropQuad(verts).has_value();
}

void UpdateScissor()
{
    const int width = ActiveGPU().area_end_x - ActiveGPU().area_start_x + 1;
    const int height = ActiveGPU().area_end_y - ActiveGPU().area_start_y + 1;
    const SDL_Rect next =
        (width <= 0 || height <= 0)
            ? SDL_Rect{0, 0, 0, 0}
            : ClampToVRAM({ActiveGPU().area_start_x, ActiveGPU().area_start_y, width, height});
    if (next.x == ActiveGPU().batch.scissor.x && next.y == ActiveGPU().batch.scissor.y &&
        next.w == ActiveGPU().batch.scissor.w && next.h == ActiveGPU().batch.scissor.h)
    {
        return;
    }
    if (!ActiveGPU().res.device && !InitPlatform())
    {
        return;
    }
    Draw_FlushBuffer();
    auto& gpu = ActiveGPU();
    gpu.batch.scissor = next;
}

void PrepareSingleDstMsaa(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* resolved_tex,
                          SDL_GPUTexture* msaa_tex, unsigned w, unsigned h, bool use_msaa_dst,
                          const SDL_Rect& copy_rect, SDL_Rect& dirty_rect, bool& needs_resolve)
{
    if (msaa_tex == nullptr)
    {
        return;
    }
    if (!use_msaa_dst)
    {
        ResolveMsaaTargetIfNeeded(cmd, msaa_tex, resolved_tex, w, h, dirty_rect, needs_resolve);
        return;
    }
    if (RectsIntersect(dirty_rect, copy_rect))
    {
        SeedMsaaTargetRect(cmd, resolved_tex, msaa_tex, w, h, dirty_rect);
    }
}

struct StagedBatchSlices
{
    Uint32 xfer_off = 0U;
    Uint32 vtx_bytes = 0U;
    Uint32 vtx_aligned = 0U;
    Uint32 idx_bytes = 0U;
    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
};

bool StageBatchSlices(StagedBatchSlices& out)
{
    GPUContext& gpu = ActiveGPU();
    out.vtx_bytes = static_cast<Uint32>(gpu.batch.vertex_count * sizeof(GPUVertex));
    out.idx_bytes = static_cast<Uint32>(gpu.batch.index_count * sizeof(std::uint16_t));
    out.vtx_aligned = (out.vtx_bytes + kGeomAlign - 1U) & ~(kGeomAlign - 1U);
    bool xfer_cycle = true;
    AllocGPURingSlot(out.vtx_aligned + out.idx_bytes, kVtxTransferRingBytes,
                     gpu.res.vtx_transfer_used, gpu.res.vtx_transfer_cycle, out.xfer_off,
                     xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out.xfer_off, gpu.batch.vertices.data(), out.vtx_bytes);
    std::memcpy(mapped + out.xfer_off + out.vtx_aligned, gpu.batch.indices.data(), out.idx_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());
    AllocGPURingSlot(out.vtx_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle,
                     gpu.res.batch_vbuf_offset, out.vbuf_cycle);
    AllocGPURingSlot(out.idx_bytes, kIbufRingBytes, gpu.res.ibuf_used, gpu.res.ibuf_cycle,
                     gpu.res.batch_ibuf_offset, out.ibuf_cycle);
    return true;
}

struct BatchDstCopyPlan
{
    SDL_GPUTexture* nx_src = nullptr;
    SDL_GPUTexture* nx_dst = nullptr;
    SDL_Rect nx_rect{0, 0, 0, 0};
    SDL_GPUTexture* wide_src = nullptr;
    SDL_GPUTexture* wide_dst = nullptr;
    SDL_Rect wide_rect{0, 0, 0, 0};
};

BatchDstCopyPlan PrepareBatchDstCopies(FrameCommands cmd, bool needs_dst, bool draw_wide,
                                       const SDL_Rect& dst_box)
{
    BatchDstCopyPlan plan{};
    GPUContext& gpu = ActiveGPU();
    if (!needs_dst)
    {
        return plan;
    }
    if (HasDisplayTarget() && EnsureDstNx())
    {
        const unsigned rs = ActiveRenderScale();
        plan.nx_rect = ScaleRect(dst_box, rs);
        PlanSingleDstCopy(cmd, gpu.targets.display_nx.Get(), gpu.targets.dst_nx.Get(),
                          gpu.targets.msaa_target.Get(), gpu.targets.msaa_dst.Get(),
                          static_cast<unsigned>(kVRAMWidth) * rs,
                          static_cast<unsigned>(kVRAMHeight) * rs, plan.nx_rect,
                          gpu.targets.msaa_dirty_rect, gpu.targets.msaa_needs_resolve, plan.nx_src,
                          plan.nx_dst);
    }
    if (draw_wide && EnsureWideDst())
    {
        plan.wide_rect =
            ScaleRect(ClampToWide(gpu.batch.wide_pending_box), gpu.targets.wide_target_scale);
        PlanSingleDstCopy(cmd, gpu.targets.wide_target.Get(), gpu.targets.wide_dst.Get(),
                          gpu.targets.wide_msaa_target.Get(), gpu.targets.wide_msaa_dst.Get(),
                          gpu.targets.wide_target_w, gpu.targets.wide_target_h, plan.wide_rect,
                          gpu.targets.wide_msaa_dirty_rect, gpu.targets.wide_msaa_needs_resolve,
                          plan.wide_src, plan.wide_dst);
    }
    return plan;
}

bool UploadBatchGeometry(FrameCommands cmd, bool needs_dst, bool draw_wide)
{
    StagedBatchSlices staged{};
    if (!StageBatchSlices(staged))
    {
        return false;
    }
    GPUContext& gpu = ActiveGPU();
    const bool sync_vram_tex =
        gpu.batch.batch_has_texture &&
        TilesOverlap(gpu.batch.vram_dirty_tiles, gpu.batch.batch_sample_tiles);
    const SDL_Rect dst_box = ClampToVRAM(gpu.batch.pending_box);
    const BatchDstCopyPlan plan = PrepareBatchDstCopies(cmd, needs_dst, draw_wide, dst_box);

    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return false;
    }
    const SDL_GPUTransferBufferLocation vsrc{gpu.res.vtx_transfer.Get(), staged.xfer_off};
    const SDL_GPUBufferRegion vdst{gpu.res.vbuf.Get(), gpu.res.batch_vbuf_offset, staged.vtx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &vsrc, &vdst, staged.vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.res.vtx_transfer.Get(),
                                             staged.xfer_off + staged.vtx_aligned};
    const SDL_GPUBufferRegion idst{gpu.res.ibuf.Get(), gpu.res.batch_ibuf_offset, staged.idx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &isrc, &idst, staged.ibuf_cycle);
    CopySampleRegions(copy.Get(), gpu.targets, sync_vram_tex ? gpu.batch.vram_dirty : SDL_Rect{},
                      needs_dst ? dst_box : SDL_Rect{});
    if (sync_vram_tex)
    {
        gpu.batch.vram_dirty = {0, 0, 0, 0};
        gpu.batch.vram_dirty_tiles.fill(0ULL);
    }
    if (plan.nx_src != nullptr)
    {
        CopyTextureRegion(copy.Get(), plan.nx_src, plan.nx_dst, plan.nx_rect);
    }
    if (plan.wide_src != nullptr)
    {
        CopyTextureRegion(copy.Get(), plan.wide_src, plan.wide_dst, plan.wide_rect);
    }
    return true;
}

void EmitBatchPassDraws(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                        const BatchTargetSpec& spec, bool use_msaa, bool use_msaa_blend)
{
    if (spec.light_mask)
    {
        EmitLightMask(pass, cmd, spec.light_mask);
    }
    else if (spec.material_normal)
    {
        EmitMaterialNormal(pass, cmd, spec.material_normal);
    }
    else if (spec.battle_actor)
    {
        EmitBattleActor(pass, cmd, spec.battle_actor);
    }
    else if (spec.layer_pass)
    {
        EmitLayerRuns(pass, cmd, spec);
    }
    else if (spec.use_upscaled && !ActiveGPU().batch.ActiveTexRuns().empty())
    {
        EmitUpscaledBatchRuns(pass, cmd, spec, use_msaa, use_msaa_blend);
    }
    else
    {
        EmitDrawRuns(pass, cmd, spec, use_msaa, use_msaa_blend);
    }
}

}

bool IsHwBlendMode(PsxBlendMode mode) noexcept
{
    return mode == PsxBlendMode::HwAdd || mode == PsxBlendMode::HwAddTex ||
           mode == PsxBlendMode::HwSub || mode == PsxBlendMode::HwMix50;
}

void DrawBatchToTarget(SDL_GPUCommandBuffer* cmd, const BatchTargetSpec& target)
{
    auto spec = target;
    const auto pan = StageOffset(spec.offset_x_extra);
    spec.offset_x_extra += pan.x;
    spec.offset_y_extra += pan.y;
    const bool use_msaa = spec.msaa_target != nullptr && ActiveGPU().res.psx_msaa_pipes[0];
    const bool use_msaa_blend = use_msaa && spec.needs_dst && spec.msaa_dst_tex != nullptr &&
                                static_cast<bool>(ActiveGPU().res.psx_msaa_blend_pipe);
    const SDL_Rect scissor = ScaleRect(spec.scissor_1x, spec.scale);
    if (use_msaa && spec.msaa_dirty_rect != nullptr &&
        RectsIntersect(*spec.msaa_dirty_rect, scissor))
    {
        SeedMsaaTargetRect(
            cmd, spec.target, spec.msaa_target, static_cast<unsigned>(spec.target_w) * spec.scale,
            static_cast<unsigned>(spec.target_h) * spec.scale, *spec.msaa_dirty_rect);
    }
    const SDL_GPUViewport viewport = MakeBatchViewport(spec);
    std::array<SDL_GPUColorTargetInfo, kMaxColorTargets> color_targets{};
    color_targets[0].texture = use_msaa ? spec.msaa_target : spec.target;
    color_targets[0].load_op = SDL_GPU_LOADOP_LOAD;
    color_targets[0].store_op = SDL_GPU_STOREOP_STORE;
    Uint32 num_targets = 1U;
    if (spec.light_mask != nullptr && spec.aux_target != nullptr && spec.depth_target != nullptr)
    {
        color_targets[1].texture = spec.aux_target;
        color_targets[1].load_op = SDL_GPU_LOADOP_LOAD;
        color_targets[1].store_op = SDL_GPU_STOREOP_STORE;
        color_targets[2].texture = spec.depth_target;
        color_targets[2].load_op = SDL_GPU_LOADOP_LOAD;
        color_targets[2].store_op = SDL_GPU_STOREOP_STORE;
        num_targets = 3U;
    }

    {
        const ScopedRenderPass pass(cmd, color_targets.data(), num_targets);
        if (!pass)
        {
            return;
        }
        SDL_SetGPUViewport(pass.Get(), &viewport);
        SDL_SetGPUScissor(pass.Get(), &scissor);
        const SDL_GPUBufferBinding vb{ActiveGPU().res.vbuf.Get(), spec.vbuf_offset};
        const SDL_GPUBufferBinding ib{ActiveGPU().res.ibuf.Get(), spec.ibuf_offset};
        SDL_BindGPUVertexBuffers(pass.Get(), 0, &vb, 1);
        SDL_BindGPUIndexBuffer(pass.Get(), &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
        PushVertexUniforms(cmd, spec, use_msaa);
        EmitBatchPassDraws(pass.Get(), cmd, spec, use_msaa, use_msaa_blend);
    }
    if (use_msaa && spec.msaa_needs_resolve != nullptr)
    {
        *spec.msaa_needs_resolve = true;
    }
}

namespace
{
[[nodiscard]] inline int FastFloorToInt(float v) noexcept
{
    const int i = static_cast<int>(v);
    return i - static_cast<int>(v < static_cast<float>(i));
}

void IncludeBoundPoint(int x, int y, int& min_x, int& max_x, int& min_y, int& max_y) noexcept
{
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
    min_y = std::min(min_y, y);
    max_y = std::max(max_y, y);
}

template <int ScaleMode>
void AccumulateVertexBounds(std::span<const GPUVertex> verts, int units, int& min_x, int& max_x,
                            int& min_y, int& max_y) noexcept
{
    const float scale =
        ScaleMode == 1 ? 1.0F : (ScaleMode == 2 ? 0.5F : (1.0F / static_cast<float>(units)));
    for (const auto& v : verts)
    {
        const int vx = ScaleMode == 1 ? v.x : (ScaleMode == 2 ? (v.x / 2) : (v.x / units));
        const int vy = ScaleMode == 1 ? v.y : (ScaleMode == 2 ? (v.y / 2) : (v.y / units));
        IncludeBoundPoint(vx, vy, min_x, max_x, min_y, max_y);
        if (v.projected.depth != 0.0F)
        {
            IncludeBoundPoint(FastFloorToInt(v.projected.x * scale),
                              FastFloorToInt(v.projected.y * scale), min_x, max_x, min_y, max_y);
        }
    }
}
} // namespace

SDL_Rect VerticesBoundsInClip(const GPUVertex* verts, std::size_t count, int offset_x_extra,
                              const SDL_Rect& clip, int units)
{
    int min_x = units == 1 ? verts[0].x : (units == 2 ? (verts[0].x / 2) : (verts[0].x / units));
    int max_x = min_x;
    int min_y = units == 1 ? verts[0].y : (units == 2 ? (verts[0].y / 2) : (verts[0].y / units));
    int max_y = min_y;
    if (units == 1)
    {
        AccumulateVertexBounds<1>({verts, count}, 1, min_x, max_x, min_y, max_y);
    }
    else if (units == 2)
    {
        AccumulateVertexBounds<2>({verts, count}, 2, min_x, max_x, min_y, max_y);
    }
    else
    {
        AccumulateVertexBounds<0>({verts, count}, units, min_x, max_x, min_y, max_y);
    }
    const auto& gpu = ActiveGPU();
    const auto pan = StageOffset(offset_x_extra);
    const SDL_Rect raw{min_x + gpu.draw_offset_x + offset_x_extra + pan.x,
                       min_y + gpu.draw_offset_y + pan.y, max_x - min_x + 1, max_y - min_y + 1};
    SDL_Rect clipped{};
    return SDL_GetRectIntersection(&raw, &clip, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
}

bool NeedsHwBlendSnap5(const GPUContext& gpu) noexcept;

void RecordHwBlendDepth(const SDL_Rect& box, const SDL_Rect& wide_box) noexcept
{
    GPUContext& gpu = ActiveGPU();
    if (!NeedsHwBlendSnap5(gpu))
    {
        return;
    }
    if (wide_box.w > 0 && wide_box.h > 0)
    {
        gpu.batch.wide_hw_blend_dirty_box = UnionRect(gpu.batch.wide_hw_blend_dirty_box, wide_box);
    }
    const SDL_Rect c = ClampToVRAM(box);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    gpu.batch.hw_blend_dirty_box = UnionRect(gpu.batch.hw_blend_dirty_box, c);
    const int tx0 = c.x >> kHwDepthTileShift;
    const int tx1 = (c.x + c.w - 1) >> kHwDepthTileShift;
    const int ty0 = c.y >> kHwDepthTileShift;
    const int ty1 = (c.y + c.h - 1) >> kHwDepthTileShift;
    auto& depth = gpu.batch.hw_blend_depth;
    for (int ty = ty0; ty <= ty1; ++ty)
    {
        const std::size_t row = static_cast<std::size_t>(ty) * kHwDepthTileCols;
        for (int tx = tx0; tx <= tx1; ++tx)
        {
            auto& cell = depth[row + static_cast<std::size_t>(tx)];
            if (cell < kMaxHwBlendDepth)
            {
                ++cell;
            }
        }
    }
}

bool NeedsHwBlendSnap5(const GPUContext& gpu) noexcept
{
    // In 24-bit color mode (including offscreen runs without a swapchain) the presented targets
    // never snap to 5-bit, so flushing and snapping vram_1x every 8 overlapping additive particles
    // would only split spell bursts into dozens of redundant render passes. Keep headless runs
    // snapped so canonical 5-bit parity tests remain exact.
    return !gpu.present.color_24bit || gpu.res.headless_mode;
}

namespace
{
bool ClutRowMaskCovers(const std::array<std::uint64_t, kVRAMHeight>& table, std::uint16_t tpage,
                       std::uint16_t clut) noexcept
{
    constexpr unsigned kTpShift = 7U;
    constexpr unsigned kTpMask = 3U;
    constexpr unsigned kClutYShift = 6U;
    constexpr unsigned kClutYMask = 0x1FFU;
    constexpr unsigned kClutXMask = 0x3FU;
    constexpr unsigned kMax8BitBlockX = 48U;
    constexpr std::uint64_t kFull16BlocksMask = 0xFFFFULL;
    const unsigned tp = (static_cast<unsigned>(tpage) >> kTpShift) & kTpMask;
    const unsigned cy = (static_cast<unsigned>(clut) >> kClutYShift) & kClutYMask;
    const unsigned bx = static_cast<unsigned>(clut) & kClutXMask;
    const std::uint64_t row_mask = table[cy];
    if (tp == 0U)
    {
        return (row_mask & (1ULL << bx)) != 0ULL;
    }
    if (tp == 1U)
    {
        return bx <= kMax8BitBlockX && ((row_mask >> bx) & kFull16BlocksMask) == kFull16BlocksMask;
    }
    return false;
}

bool IsClutFullySemiTransparent(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    return ClutRowMaskCovers(ActiveGPU().targets.clut16_all_stp_mask, tpage, clut);
}

bool IsClutFullyOpaque(std::uint16_t tpage, std::uint16_t clut) noexcept
{
    return ClutRowMaskCovers(ActiveGPU().targets.clut16_all_non_stp_mask, tpage, clut);
}
} // namespace

PsxBlendMode ResolveAbr0BlendMode(const GPUContext& gpu, bool is_textured) noexcept
{
    if (is_textured)
    {
        return (NeedsHwBlendSnap5(gpu) || gpu.set_mask) ? PsxBlendMode::Software
                                                        : PsxBlendMode::HwAddTex;
    }
    return NeedsHwBlendSnap5(gpu) ? PsxBlendMode::Software : PsxBlendMode::HwMix50;
}

PsxBlendMode ResolveCandidateBlendMode(const GPUContext& gpu, bool is_textured, std::uint16_t tpage,
                                       std::uint16_t clut, bool samples_pending) noexcept
{
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrSub = 2U;
    const unsigned abr = (static_cast<unsigned>(tpage) >> kAbrShift) & kTwoBitMask;
    const bool no_pending = is_textured && !gpu.set_mask && !samples_pending;
    if (no_pending && IsClutFullyOpaque(tpage, clut))
    {
        return PsxBlendMode::Opaque;
    }
    if (abr == 0U)
    {
        return ResolveAbr0BlendMode(gpu, is_textured);
    }
    if (abr == kAbrSub)
    {
        const bool clut_all_stp = no_pending && IsClutFullySemiTransparent(tpage, clut);
        return (!is_textured || clut_all_stp) ? PsxBlendMode::HwSub : PsxBlendMode::Software;
    }
    if (!is_textured)
    {
        return PsxBlendMode::HwAdd;
    }
    return gpu.set_mask ? PsxBlendMode::Software : PsxBlendMode::HwAddTex;
}

PsxBlendMode ResolveBlendMode(bool is_textured, bool is_semi, std::uint16_t tpage,
                              std::uint16_t clut, const SDL_Rect& box, bool samples_pending)
{
    const GPUContext& gpu = ActiveGPU();
    if (gpu.check_mask)
    {
        return PsxBlendMode::Software;
    }
    if (!is_semi)
    {
        return PsxBlendMode::Opaque;
    }
    const PsxBlendMode candidate =
        ResolveCandidateBlendMode(gpu, is_textured, tpage, clut, samples_pending);
    if (IsHwBlendMode(candidate) && NeedsHwBlendSnap5(gpu) && !HwBlendDepthAllows(box))
    {
        Draw_FlushBuffer();
        SnapHwBlendTargets();
    }
    return candidate;
}

void FlushForHazard(bool is_textured, PsxBlendMode blend, const SDL_Rect& box,
                    const SDL_Rect& wide_box, std::size_t need_verts, std::size_t need_indices,
                    bool samples_pending)
{
    GPUContext& gpu = ActiveGPU();
    const bool overflow = gpu.batch.vertex_count + need_verts > kMaxVertices ||
                          gpu.batch.index_count + need_indices > kMaxIndices;
    const bool tex_hazard = is_textured && gpu.batch.vertex_count > 0U && samples_pending;
    const bool blend_hazard =
        blend == PsxBlendMode::Software &&
        (OverlapsTileBits(gpu.batch.pending_tiles, box) ||
         (NeedsSceneTarget() && OverlapsWideTileBits(gpu.batch.wide_pending_tiles, wide_box)));
    if (overflow || tex_hazard || blend_hazard)
    {
        if (tex_hazard || blend_hazard)
        {
            ++gpu.present.frame_hazard_flushes;
        }
        Draw_FlushBuffer();
    }
}

void RecordBattleActorRun(GPUContext& gpu, bool is_textured, bool is_semi, bool sprite,
                          std::uint32_t first_index, std::uint32_t index_count)
{
    if (!is_textured || is_semi || gpu.present.scene_layer != psx::SceneLayer::World ||
        IsIsolatedOverlayBucket(gpu.present.draw_bucket) || !gpu.present.BattleRevealEnabled() ||
        gpu.motion_state.motion.owner.battle_role == 0U)
    {
        return;
    }
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    if (!IsBattleRegion(gpu.present.pages[page].environment.region))
    {
        return;
    }
    const std::uint8_t role = gpu.motion_state.motion.owner.battle_role;
    auto& aruns = gpu.batch.battle_actor_runs;
    if (!sprite && !aruns.empty() && !aruns.back().sprite && aruns.back().role == role &&
        aruns.back().first_index + aruns.back().index_count == first_index)
    {
        aruns.back().index_count += index_count;
    }
    else
    {
        aruns.push_back({first_index, index_count, role, sprite});
    }
}

void AppendVertices(const GPUVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                    std::size_t n_idx, bool is_textured, bool is_semi, PsxBlendMode blend,
                    const SDL_Rect& box, const SDL_Rect& wide_box, std::uint16_t item_key,
                    bool force_passthrough, SpriteDraw sprite)
{
    auto& batch = ActiveGPU().batch;
    if (batch.vertex_count == 0U)
    {
        batch.draw_wide = NeedsSceneTarget() && !ActiveGPU().display_rgb24 &&
                          IsMainDisplayScissor(batch.scissor) && EnsureWideTarget();
    }
    TrackFlashPrimitive(verts, n_verts, is_textured, box);
    if (ActiveGPU().motion_state.motion.tracking)
    {
        TrackFieldVertices(verts, n_verts, is_textured);
    }
    if (TraceGeometry())
    {
        LogGeometry({verts, n_verts});
    }
    GPUContext& gpu = ActiveGPU();
    const auto base = static_cast<std::uint16_t>(gpu.batch.vertex_count);
    const auto first_index = static_cast<std::uint32_t>(gpu.batch.index_count);
    std::memcpy(&gpu.batch.vertices[gpu.batch.vertex_count], verts, n_verts * sizeof(GPUVertex));
    PrepareLightVertices(n_verts, is_textured, is_semi, box, force_passthrough);
    std::uint16_t* dst_idx = &gpu.batch.indices[gpu.batch.index_count];
    for (std::size_t i = 0; i < n_idx; ++i)
    {
        dst_idx[i] = static_cast<std::uint16_t>(base + idx[i]);
    }
    gpu.batch.vertex_count += n_verts;
    gpu.batch.index_count += n_idx;
    const auto index_count = static_cast<std::uint32_t>(n_idx);
    AppendBatchRun(first_index, index_count, blend, item_key, sprite);
    RecordBattleActorRun(gpu, is_textured, is_semi, sprite.id != 0U, first_index, index_count);
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrSub = 2U;
    const bool is_textured_sub =
        is_textured && is_semi && n_verts > 0U &&
        (((static_cast<unsigned>(verts[0].tpage) >> kAbrShift) & kTwoBitMask) == kAbrSub);
    gpu.batch.batch_has_texture = gpu.batch.batch_has_texture || is_textured;
    gpu.batch.batch_has_sprite_ext = gpu.batch.batch_has_sprite_ext || sprite.id != 0U;
    gpu.batch.batch_has_semitrans = gpu.batch.batch_has_semitrans || is_semi;
    gpu.batch.batch_has_textured_sub = gpu.batch.batch_has_textured_sub || is_textured_sub;
    gpu.batch.batch_needs_dst = gpu.batch.batch_needs_dst || (blend == PsxBlendMode::Software);
    gpu.batch.pending_box = UnionRect(gpu.batch.pending_box, box);
    gpu.batch.wide_pending_box = UnionRect(gpu.batch.wide_pending_box, wide_box);
    MarkTileBits(gpu.batch.pending_tiles, box);
    if (wide_box.w > 0 && wide_box.h > 0)
    {
        MarkWideTileBits(gpu.batch.wide_pending_tiles, wide_box);
    }
}

void FlushForOverlaySubTransition(bool textured, bool semi, std::uint16_t tpage)
{
    constexpr unsigned kAbrShift = 5U;
    constexpr unsigned kAbrSub = 2U;
    const bool is_textured_sub =
        textured && semi &&
        (((static_cast<unsigned>(tpage) >> kAbrShift) & kTwoBitMask) == kAbrSub);
    const auto& gpu = ActiveGPU();
    if (gpu.batch.vertex_count > 0 && IsIsolatedOverlayBucket(gpu.present.draw_bucket) &&
        gpu.batch.batch_has_textured_sub != is_textured_sub)
    {
        Draw_FlushBuffer();
    }
}

std::optional<std::array<GPUVertex, kQuadVertices>>
StretchWidescreenSpellOverlay(const std::array<GPUVertex, kQuadVertices>& vertices,
                              std::size_t vertex_count, bool is_textured, bool is_semi) noexcept
{
    const int extra = psx::WidescreenHostExtraCols();
    const auto& gpu = ActiveGPU();
    if (extra <= 0 || !is_textured || !is_semi || vertex_count != kQuadVertices ||
        !IsFullWidthMainDisplayScissor(gpu.batch.scissor))
    {
        return std::nullopt;
    }
    // A projected cloud can span the viewport on a diagonal. Only a screen-aligned
    // backdrop has two complete edges that can move into the widescreen margins.
    const auto quad = FindBackdropQuad(vertices.data());
    if (!quad || vertices.front().projected.depth > 0.0F)
    {
        return std::nullopt;
    }
    const auto& extents = quad->extents;
    std::array<GPUVertex, kQuadVertices> stretched = vertices;
    const int origin = extents.draw_offset_x + StageOffset(extra).x;
    const auto left_x = static_cast<std::int16_t>(-extra - origin);
    const auto right_x = static_cast<std::int16_t>(kWideBaseWidth + extra - origin);
    for (GPUVertex& v : stretched)
    {
        if (v.x == extents.min_x)
        {
            v.x = left_x;
            v.projected = {};
        }
        else if (v.x == extents.max_x)
        {
            v.x = right_x;
            v.projected = {};
        }
    }
    return stretched;
}

PsxBlendMode ResolvePrimitiveBlend(const std::array<GPUVertex, kQuadVertices>& active_vertices,
                                   std::size_t n_idx, bool textured, bool semi, std::uint16_t tpage,
                                   std::uint16_t clut, const SDL_Rect& box, bool samples_pending)
{
    const bool overlap =
        textured && semi && n_idx == kQuadIndices && QuadTrianglesOverlap(active_vertices);
    return overlap ? PsxBlendMode::Software
                   : ResolveBlendMode(textured, semi, tpage, clut, box, samples_pending);
}

bool RectIsEmpty(const SDL_Rect& r) noexcept
{
    return r.w <= 0 || r.h <= 0;
}

void CommitPrimitive(const std::array<GPUVertex, kQuadVertices>& vertices, std::size_t n_verts,
                     const std::uint16_t* idx, std::size_t n_idx, bool textured, bool semi,
                     std::uint16_t tpage, std::uint16_t clut, std::uint16_t item_key,
                     SpriteDraw sprite)
{
    const auto stretched = StretchWidescreenSpellOverlay(vertices, n_verts, textured, semi);
    const auto& active_vertices = stretched.has_value() ? *stretched : vertices;
    const auto* verts = active_vertices.data();
    // Retail cells, completed poses and mod layers all share the actor's current fade.
    if (textured && ActiveGPU().present.scene_layer == psx::SceneLayer::World &&
        (!(verts->tpage & kTpagePolygonBit) || (verts->tpage & kTpageSpriteQuadBit)))
    {
        sprite.fade = ActiveGPU().motion_state.motion.owner.fade;
    }
    const bool was_clipped = ActiveGPU().batch.clip_to_viewport;
    const bool bypass_clip =
        was_clipped && (stretched.has_value() || BypassesViewportClip(verts, n_verts, textured));
    const SDL_Rect box = VerticesBounds(verts, n_verts);
    const SDL_Rect wide_box = WideVerticesBounds(verts, n_verts);
    if (!bypass_clip && RectIsEmpty(box) && RectIsEmpty(wide_box))
    {
        return;
    }
    if (bypass_clip)
    {
        Draw_FlushBuffer();
        ActiveGPU().batch.clip_to_viewport = false;
    }
    FlushForOverlaySubTransition(textured, semi, tpage);
    const bool samples_pending = textured && PrimSamplesPendingTiles(tpage, clut);
    const auto blend = ResolvePrimitiveBlend(active_vertices, n_idx, textured, semi, tpage, clut,
                                             box, samples_pending);
    FlushForHazard(textured, blend, box, wide_box, n_verts, n_idx, samples_pending);
    if (textured)
    {
        RecordSampledBounds(tpage, clut);
    }
    if (IsHwBlendMode(blend))
    {
        RecordHwBlendDepth(box, wide_box);
    }
    AppendVertices(verts, n_verts, idx, n_idx, textured, semi, blend, box, wide_box, item_key,
                   false, sprite);
    AppendWidescreenBackdropWings(verts, n_verts, textured, semi);
    if (bypass_clip)
    {
        Draw_FlushBuffer();
        ActiveGPU().batch.clip_to_viewport = true;
    }
}

void PlanSingleDstCopy(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUTexture* dst_tex,
                       SDL_GPUTexture* msaa_target, SDL_GPUTexture* msaa_dst, unsigned tw,
                       unsigned th, const SDL_Rect& copy_rect, SDL_Rect& msaa_dirty_rect,
                       bool& msaa_needs_resolve, SDL_GPUTexture*& out_src, SDL_GPUTexture*& out_dst)
{
    const bool use_msaa_dst = msaa_target != nullptr && msaa_dst != nullptr &&
                              static_cast<bool>(ActiveGPU().res.psx_msaa_blend_pipe);
    PrepareSingleDstMsaa(cmd, target, msaa_target, tw, th, use_msaa_dst, copy_rect, msaa_dirty_rect,
                         msaa_needs_resolve);
    out_src = use_msaa_dst ? msaa_target : target;
    out_dst = use_msaa_dst ? msaa_dst : dst_tex;
}

void DispatchLightMask(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units)
{
    const auto& gpu = ActiveGPU();
    const auto& mask = PostPass(slot);
    auto* pipe = PostPass(PostSlot::LightMask).pipe.Get();
    if (!mask.target || !pipe || !IsMainDisplayScissor(gpu.batch.scissor) ||
        !std::cmp_equal(mask.target_w, WideLogicalWidth()))
    {
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    const bool midpoint = slot == PostSlot::LightMidpoint;
    const auto& aux = PostPass(midpoint ? PostSlot::SurfaceAuxMidpoint : PostSlot::SurfaceAux);
    if (!aux.target || aux.target_w != mask.target_w)
    {
        return;
    }
    const auto depth_slot = midpoint ? PostSlot::SceneDepthMidpoint : PostSlot::SceneDepth;
    const auto& depth = PostPass(depth_slot);
    SDL_GPUTexture* depth_tex = nullptr;
    if (gpu.targets.scene_depth_mrt_supported)
    {
        const auto page = static_cast<std::size_t>(gpu.batch.scissor.y / (kWideBaseHeight / 2));
        if (page < gpu.present.pages.size() && gpu.present.pages[page].HasSceneDepth(midpoint) &&
            depth.target && depth.target_w == mask.target_w)
        {
            depth_tex = depth.target.Get();
        }
    }
    else
    {
        depth_tex = EnsurePostTarget(PostPass(depth_slot), mask.target_w, kWideBaseHeight);
    }
    if (!depth_tex)
    {
        return;
    }
    DrawBatchToTarget(cmd, {.target = mask.target.Get(),
                            .vbuf_offset = offset,
                            .ibuf_offset = gpu.res.batch_ibuf_offset,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = BatchWideClip(extra),
                            .light_mask = pipe,
                            .aux_target = aux.target.Get(),
                            .depth_target = depth_tex,
                            .units_per_pixel = units});
}

void DispatchMaterialNormal(FrameCommands cmd, PostSlot slot, Uint32 offset, float units)
{
    auto& gpu = ActiveGPU();
    auto* pipe = PostPass(PostSlot::MaterialNormal).pipe.Get();
    if (!pipe || IsIsolatedOverlayBucket(gpu.present.draw_bucket) ||
        !IsMainDisplayScissor(gpu.batch.scissor))
    {
        return;
    }
    const bool batch_has_maps =
        std::ranges::any_of(gpu.batch.ActiveTexRuns(), [](const BatchTexRun& r)
                            { return r.normal_tex != nullptr || r.orm_tex != nullptr; });
    const auto page =
        static_cast<std::size_t>(std::clamp(gpu.batch.scissor.y / (kWideBaseHeight / 2), 0, 1));
    if (!batch_has_maps && !gpu.present.pages[page].material_normal)
    {
        return;
    }
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    auto& target_slot = PostPass(slot);
    const bool freshly_allocated = !target_slot.target || target_slot.target_w != width;
    auto* target = EnsurePostTarget(target_slot, width, kWideBaseHeight);
    if (!target)
    {
        return;
    }
    if (freshly_allocated || !gpu.present.pages[page].material_normal)
    {
        constexpr int kPageHeight = kWideBaseHeight / 2;
        constexpr std::uint8_t kNeutralNormalByte = 128U;
        constexpr std::uint8_t kDefaultRoughnessByte = 217U;
        const SDL_Rect clear{0, static_cast<int>(page) * kPageHeight, WideLogicalWidth(),
                             kPageHeight};
        FillTargetRect(target, width, kWideBaseHeight, clear, kNeutralNormalByte,
                       kNeutralNormalByte, kDefaultRoughnessByte);
        if (slot == PostSlot::MaterialNormal)
        {
            gpu.present.pages[page].material_normal = true;
        }
    }
    const int extra = psx::WidescreenHostExtraCols();
    DrawBatchToTarget(cmd, {.target = target,
                            .vbuf_offset = offset,
                            .ibuf_offset = gpu.res.batch_ibuf_offset,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = BatchWideClip(extra),
                            .material_normal = pipe,
                            .units_per_pixel = units});
}

void DispatchBattleActor(SDL_GPUCommandBuffer* cmd, PostSlot slot, Uint32 offset, float units)
{
    auto& gpu = ActiveGPU();
    auto* pipe = PostPass(PostSlot::BattleActor).pipe.Get();
    if (!pipe || !gpu.present.BattleRevealEnabled() || gpu.batch.ActiveActorRuns().empty() ||
        !IsMainDisplayScissor(gpu.batch.scissor))
    {
        return;
    }
    const auto page = DisplayPageIndex(gpu.batch.scissor.y);
    if (!IsBattleRegion(gpu.present.pages[page].environment.region))
    {
        return;
    }
    const auto width = static_cast<unsigned>(WideLogicalWidth());
    auto& target_slot = PostPass(slot);
    if (!target_slot.target || target_slot.target_w != width)
    {
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    DrawBatchToTarget(cmd, {.target = target_slot.target.Get(),
                            .vbuf_offset = offset,
                            .ibuf_offset = gpu.res.batch_ibuf_offset,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = BatchWideClip(extra),
                            .battle_actor = pipe,
                            .units_per_pixel = units});
    if (slot == PostSlot::BattleActor)
    {
        gpu.present.pages[page].battle_reveal = true;
    }
    else if (slot == PostSlot::BattleActorMidpoint)
    {
        gpu.present.pages[page].battle_reveal_midpoint = true;
    }
}

psx::PrimitiveOwner ResolvePrimitiveOwner(const GPUPacketWord* packets)
{
    const auto& gpu = ActiveGPU();
    const bool track = gpu.motion_state.motion.tracking || TraceGeometry() ||
                       gpu.present.scene_layer == psx::SceneLayer::World ||
                       gpu.motion_state.replay_world_layer;
    return track && packets ? psx::FindPrimitiveOwner(packets) : psx::PrimitiveOwner{};
}

PostSlot LayerPostSlot(bool is_ui, std::size_t page) noexcept
{
    if (is_ui)
    {
        return page == 0U ? PostSlot::GameUIPage0 : PostSlot::GameUIPage1;
    }
    return page == 0U ? PostSlot::TopFadePage0 : PostSlot::TopFadePage1;
}

SDL_GPUTexture* EnsureLayerPageTarget(PostSlot slot, OverlayLayerState& state, unsigned layer_w,
                                      unsigned layer_h, FrameCommands cmd)
{
    auto& pass_slot = PostPass(slot);
    if (state == OverlayLayerState::Empty || !pass_slot.target || pass_slot.target_w != layer_w ||
        pass_slot.target_h != layer_h)
    {
        if (!ClearLayerTargetPage(slot, layer_w, layer_h, cmd))
        {
            return nullptr;
        }
        state = OverlayLayerState::Cleared;
    }
    return pass_slot.target.Get();
}

SDL_Rect ClipLayerPageScissor(int extra, int page_y, int page_height) noexcept
{
    SDL_Rect scissor = BatchWideClip(extra);
    const int y0 = std::clamp(scissor.y - page_y, 0, page_height);
    const int y1 = std::clamp(scissor.y + scissor.h - page_y, y0, page_height);
    scissor.y = y0;
    scissor.h = y1 - y0;
    return scissor;
}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    using namespace platform::gfx::detail;

    void Draw_Reset(void)
    {
        Draw_FlushBuffer();
        platform::gfx::ResetFieldMotion();
        ActiveGPU().batch.clip_to_viewport = false;
        ActiveGPU().present.scene_layer = psx::SceneLayer::Inactive;
        ActiveGPU().motion_state.replay_world_layer = false;
        ActiveGPU().present.pending_world_env.reset();
        ActiveGPU().motion_state.replay_dirty = false;
        ActiveGPU().cur_tpage = 0;
        ActiveGPU().cur_twin = kDefaultTwin;
        ActiveGPU().tex_flip_x = false;
        ActiveGPU().tex_flip_y = false;
        ActiveGPU().dither_flag = false;
        ActiveGPU().set_mask = false;
        ActiveGPU().check_mask = false;
    }

    void Draw_DisplayEnable(unsigned int on)
    {
        ActiveGPU().disp_on = on != 0;
        if (ActiveGPU().disp_on)
        {
            ApplyDisplayPendingChanges();
        }
    }

    void Draw_DisplayArea(unsigned int x, unsigned int y)
    {
        auto& gpu = ActiveGPU();
        gpu.motion_state.motion.tracking = false;
        gpu.motion_state.motion.rendering = false;
        gpu.motion_state.replay_world_layer = false;
        gpu.present.pending_world_env.reset();
        if (std::cmp_not_equal(gpu.disp_x, x) || std::cmp_not_equal(gpu.disp_y, y))
        {
            if (gpu.display_rgb24 && gpu.disp_on)
            {
                gpu.movie.StartIfArmed(platform::CurrentVideoTick());
            }
            gpu.disp_x = static_cast<int>(x);
            gpu.disp_y = static_cast<int>(y);
            gpu.targets.rgb24_dirty = true;
            psx::InvalidateTransientProjections();
            ApplyDisplayPendingChanges();
        }
    }

    void MarkDynamicWidescreenIf(bool changed) noexcept
    {
        auto& ws = ActiveGPU().present.widescreen;
        ws.dirty = ws.dirty || (changed && ws.IsDynamic());
    }

    void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end)
    {
        const int prev = ActiveGPU().disp_horiz;
        ActiveGPU().SetHorizontalRange(start, end);
        MarkDynamicWidescreenIf(ActiveGPU().disp_horiz != prev);
        ApplyDisplayPendingChanges();
    }

    void Draw_DisplayVerticalRange(unsigned int start, unsigned int end)
    {
        if (end > start)
        {
            const int lines = static_cast<int>(end - start);
            MarkDynamicWidescreenIf(lines != ActiveGPU().present.disp_v_lines);
            ActiveGPU().present.disp_v_lines = lines;
        }
    }

    void Draw_SetDisplayMode(const psx::VideoDisplayMode* mode)
    {
        auto& gpu = ActiveGPU();
        const bool prev_rgb24 = gpu.display_rgb24;
        const bool prev_pal = gpu.present.display_pal;
        const int prev_w = gpu.disp_w;
        const int prev_h = gpu.disp_h;
        gpu.SetDisplayMode(*mode);
        gpu.present.display_pal = mode->pal != 0;
        gpu.targets.rgb24_dirty = gpu.targets.rgb24_dirty || prev_rgb24 != gpu.display_rgb24 ||
                                  prev_w != gpu.disp_w || prev_h != gpu.disp_h;
        MarkDynamicWidescreenIf(prev_h != gpu.disp_h || prev_pal != gpu.present.display_pal);
        TransitionDisplayColorMode(gpu, prev_rgb24);
        ApplyDisplayPendingChanges();
        if (const double fps = mode->pal != 0 ? kPalFps : kNtscFps; fps != gpu.present.target_fps)
        {
            UpdateTargetFramerate(fps);
        }
    }

    void Draw_SetTexpageMode(const psx::VideoTexpageMode* p)
    {
        ActiveGPU().SetTexpageMode(*p);
    }

    void Draw_SetTextureWindow(unsigned int mx, unsigned int my, unsigned int ox, unsigned int oy)
    {
        ActiveGPU().SetTextureWindow(mx, my, ox, oy);
    }

    void Draw_SetAreaStart(int x, int y)
    {
        ActiveGPU().area_start_x = x;
        ActiveGPU().area_start_y = y;
        UpdateScissor();
    }

    void Draw_SetAreaEnd(int x, int y)
    {
        ActiveGPU().area_end_x = x;
        ActiveGPU().area_end_y = y;
        UpdateScissor();
    }

    void Draw_SetOffset(int x, int y)
    {
        auto& gpu = ActiveGPU();
        const int nx = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(x));
        const int ny = core::SignExtend<kCoordBits>(static_cast<std::uint32_t>(y));
        if (nx != gpu.draw_offset_x || ny != gpu.draw_offset_y)
        {
            Draw_FlushBuffer();
            gpu.draw_offset_x = nx;
            gpu.draw_offset_y = ny;
        }
    }

    void Draw_SetMask(int set_mask, int check_mask)
    {
        auto& gpu = ActiveGPU();
        if ((set_mask != 0) != gpu.set_mask || (check_mask != 0) != gpu.check_mask)
        {
            Draw_FlushBuffer();
            gpu.set_mask = set_mask != 0;
            gpu.check_mask = check_mask != 0;
        }
    }

    void Draw_ResetBuffer(void)
    {
        auto& gpu = ActiveGPU();
        gpu.motion_state.motion.vertices.clear();
        gpu.motion_state.motion.batch_deltas.clear();
        gpu.batch.ResetGeometry();
    }

    int Draw_PushPrim(const GPUPacketWord* packets, int max_len, std::uint16_t item_key)
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
        auto& gpu = ActiveGPU();
        const auto& scissor = gpu.batch.scissor;
        if (gpu.present.pending_world_env && !gpu.display_rgb24 && IsMainDisplayScissor(scissor) &&
            DisplayPageIndex(scissor.y) == DisplayPageIndex(scissor.y + scissor.h - 1))
        {
            const bool overlay = gpu.present.scene_layer == psx::SceneLayer::Overlay;
            ActivateWorldLightPage(*std::exchange(gpu.present.pending_world_env, std::nullopt));
            if (overlay && gpu.present.scene_layer == psx::SceneLayer::World)
            {
                gpu.present.scene_layer = psx::SceneLayer::Overlay;
            }
        }
        auto& motion = gpu.motion_state.motion;
        motion.sources = {};
        motion.pending_preproj = {};
        psx::FieldProjection projection{};
        const auto& present = ActiveGPU().present;
        const auto& lights = present.light_controls;
        if (motion.owner.anchored && present.scene_layer == psx::SceneLayer::World &&
            (lights.diorama_details || (lights.modern_shadows && present.soft_shadows != 0)))
        {
            psx::FindProjection(packets, &projection);
        }
        motion.pending_sprite_depth = projection.sprite_depth;
        motion.owner_part = 0;
        const auto code = static_cast<std::uint8_t>((packets[0] >> kTopByteShift) & kByteMask);
        if ((code & kPrimLineFlag) == 0 && (code & kPrimTriangle) != 0)
        {
            return PushPolygon(packets, max_len, code);
        }
        const auto type = code & kPrimTypeMask;
        return type == kPrimLineFlag   ? PushLine(packets, max_len, code)
               : type == kPrimTileFlag ? PushTile(packets, max_len, code, item_key)
                                       : 1;
    }

    void DispatchScaledFlushTarget(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_upscaled)
    {
        platform::gfx::GPUContext& gpu = ActiveGPU();
        if (!HasDisplayTarget() || (needs_dst && !gpu.targets.dst_nx))
        {
            return;
        }
        DrawBatchToTarget(
            cmd, {.target = gpu.targets.display_nx.Get(),
                  .dst_tex = needs_dst ? gpu.targets.dst_nx.Get() : gpu.targets.vram_sample.Get(),
                  .msaa_target = gpu.targets.msaa_target.Get(),
                  .msaa_dst_tex = needs_dst ? gpu.targets.msaa_dst.Get() : nullptr,
                  .msaa_dirty_rect = &gpu.targets.msaa_dirty_rect,
                  .msaa_needs_resolve = &gpu.targets.msaa_needs_resolve,
                  .vbuf_offset = gpu.res.batch_vbuf_offset,
                  .ibuf_offset = gpu.res.batch_ibuf_offset,
                  .scale = ActiveRenderScale(),
                  .offset_x_extra = 0,
                  .target_w = kVRAMWidth,
                  .target_h = kVRAMHeight,
                  .scissor_1x = gpu.batch.scissor,
                  .use_upscaled = draw_upscaled,
                  .canonical = false,
                  .needs_dst = needs_dst});
    }

    void DispatchWideFlushTarget(SDL_GPUCommandBuffer* cmd, bool needs_dst, bool draw_wide,
                                 bool draw_upscaled)
    {
        platform::gfx::GPUContext& gpu = ActiveGPU();
        if (!draw_wide || (needs_dst && !gpu.targets.wide_dst))
        {
            return;
        }
        const int extra = psx::WidescreenHostExtraCols();
        DrawBatchToTarget(
            cmd, {.target = gpu.targets.wide_target.Get(),
                  .dst_tex = needs_dst ? gpu.targets.wide_dst.Get() : gpu.targets.vram_sample.Get(),
                  .msaa_target = gpu.targets.wide_msaa_target.Get(),
                  .msaa_dst_tex = needs_dst ? gpu.targets.wide_msaa_dst.Get() : nullptr,
                  .msaa_dirty_rect = &gpu.targets.wide_msaa_dirty_rect,
                  .msaa_needs_resolve = &gpu.targets.wide_msaa_needs_resolve,
                  .vbuf_offset = gpu.res.batch_vbuf_offset,
                  .ibuf_offset = gpu.res.batch_ibuf_offset,
                  .scale = gpu.targets.wide_target_scale,
                  .offset_x_extra = extra,
                  .target_w = WideLogicalWidth(),
                  .target_h = kWideBaseHeight,
                  .scissor_1x = BatchWideClip(extra),
                  .use_upscaled = draw_upscaled,
                  .canonical = false,
                  .needs_dst = needs_dst});
    }

    bool DispatchLayerFlushTarget(FrameCommands cmd, bool draw_upscaled)
    {
        platform::gfx::GPUContext& gpu = ActiveGPU();
        if (!EnsureLayerPipelines())
        {
            return false;
        }
        constexpr int kPageHeight = kWideBaseHeight / 2;
        const bool is_ui = gpu.present.draw_bucket == psx::DrawBucket::GameUI;
        const std::size_t page = DisplayPageIndex(gpu.batch.scissor.y);
        const PostSlot slot = LayerPostSlot(is_ui, page);
        const unsigned scale = std::max(1U, gpu.targets.wide_target_scale);
        const unsigned layer_w = gpu.targets.wide_target_w;
        const unsigned layer_h = static_cast<unsigned>(kPageHeight) * scale;
        auto& page_state = gpu.present.pages[page];
        auto& layer_state = is_ui ? page_state.game_ui : page_state.top_fade;
        SDL_GPUTexture* target = EnsureLayerPageTarget(slot, layer_state, layer_w, layer_h, cmd);
        if (target == nullptr)
        {
            return false;
        }
        const int extra = psx::WidescreenHostExtraCols();
        const int page_y = static_cast<int>(page) * kPageHeight;
        const SDL_Rect page_scissor = ClipLayerPageScissor(extra, page_y, kPageHeight);
        if (page_scissor.w <= 0 || page_scissor.h <= 0)
        {
            return true;
        }
        DrawBatchToTarget(cmd, {.target = target,
                                .dst_tex = gpu.targets.vram_sample.Get(),
                                .vbuf_offset = gpu.res.batch_vbuf_offset,
                                .ibuf_offset = gpu.res.batch_ibuf_offset,
                                .scale = scale,
                                .offset_x_extra = extra,
                                .offset_y_extra = -page_y,
                                .target_w = WideLogicalWidth(),
                                .target_h = kPageHeight,
                                .scissor_1x = page_scissor,
                                .use_upscaled = draw_upscaled,
                                .canonical = false,
                                .needs_dst = false,
                                .layer_pass = true});
        layer_state = platform::gfx::OverlayLayerState::Drawn;
        return true;
    }

    enum class LayerDispatchAction : std::uint8_t
    {
        Normal = 0,
        Isolate = 1,
        FlattenAndBypass = 2
    };

    LayerDispatchAction ResolveLayerDispatchAction(const platform::gfx::GPUContext& gpu,
                                                   bool draw_wide) noexcept
    {
        const bool isolate = draw_wide &&
                             gpu.present.LayerIsolationEligible(gpu.display_rgb24, draw_wide) &&
                             IsIsolatedOverlayBucket(gpu.present.draw_bucket);
        return !isolate ? LayerDispatchAction::Normal
                        : (gpu.batch.batch_has_textured_sub ? LayerDispatchAction::FlattenAndBypass
                                                            : LayerDispatchAction::Isolate);
    }

    bool DispatchFlushTargets(FrameCommands cmd, bool needs_dst, bool draw_wide, bool draw_upscaled,
                              LayerDispatchAction layer_action)
    {
        platform::gfx::GPUContext& gpu = ActiveGPU();
        DrawBatchToTarget(cmd, {.target = gpu.targets.vram_1x.Get(),
                                .dst_tex = gpu.targets.vram_sample.Get(),
                                .vbuf_offset = gpu.res.batch_vbuf_offset,
                                .ibuf_offset = gpu.res.batch_ibuf_offset,
                                .scale = 1U,
                                .offset_x_extra = 0,
                                .target_w = kVRAMWidth,
                                .target_h = kVRAMHeight,
                                .scissor_1x = gpu.batch.scissor,
                                .use_upscaled = false,
                                .canonical = true,
                                .needs_dst = needs_dst});
        DispatchScaledFlushTarget(cmd, needs_dst, draw_upscaled);
        if (layer_action == LayerDispatchAction::Isolate &&
            DispatchLayerFlushTarget(cmd, draw_upscaled))
        {
            return true;
        }
        DispatchWideFlushTarget(cmd, needs_dst, draw_wide, draw_upscaled);
        if (gpu.present.scene_layer != psx::SceneLayer::Inactive)
        {
            DispatchLightMask(cmd, PostSlot::LightMask, gpu.res.batch_vbuf_offset, 1.0F);
            DispatchMaterialNormal(cmd, PostSlot::MaterialNormal, gpu.res.batch_vbuf_offset, 1.0F);
            DispatchBattleActor(cmd, PostSlot::BattleActor, gpu.res.batch_vbuf_offset, 1.0F);
        }
        return false;
    }

    bool ShouldDrawUpscaledBatch(bool draw_wide) noexcept
    {
        const auto& gpu = ActiveGPU();
        // A 1x display still needs authored sprite runs when it shares no wide scene target.
        const auto policy = gpu.present.texture_policy;
        const bool sprite_maps =
            psx::PrecisionEnabled() && (policy == platform::gfx::TexturePolicy::All ||
                                        policy == platform::gfx::TexturePolicy::SpritesOnly);
        return gpu.batch.batch_has_sprite_ext ||
               (gpu.present.texture_scale > 1 && gpu.batch.batch_has_texture &&
                ((HasDisplayTarget() && (ActiveRenderScale() > 1U || sprite_maps)) || draw_wide));
    }

    void RecordFlushStats()
    {
        auto& gpu = ActiveGPU();
        ++gpu.present.frame_batches;
        gpu.present.frame_triangles +=
            static_cast<std::uint32_t>(gpu.batch.index_count / kTriIndices);
        const SDL_Rect dirty_box = ClampToVRAM(gpu.batch.pending_box);
        MarkShadowTilesInvalid(dirty_box);
        InvalidateClutStpMask(dirty_box);
        MarkVRAMDirty(dirty_box);
        Draw_ResetBuffer();
    }

    void Draw_FlushBuffer(void)
    {
        if (ActiveGPU().batch.vertex_count == 0 || ActiveGPU().batch.index_count == 0)
        {
            return;
        }
        if (RectIsEmpty(ActiveGPU().batch.scissor))
        {
            Draw_ResetBuffer();
            return;
        }
        CORE_ZONE_SCOPED_N("GPU::FlushBatch");
        if (!ActiveGPU().res.device && !InitPlatform())
        {
            Draw_ResetBuffer();
            return;
        }
        const bool draw_wide = ActiveGPU().batch.draw_wide && ActiveGPU().targets.wide_target;
        const bool draw_upscaled = ShouldDrawUpscaledBatch(draw_wide);
        const bool needs_dst = ActiveGPU().batch.batch_needs_dst;
        if (draw_upscaled)
        {
            PrepareBatchTexScaleRuns();
        }
        const auto cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            Draw_ResetBuffer();
            return;
        }
        const auto layer_action = ResolveLayerDispatchAction(ActiveGPU(), draw_wide);
        if (layer_action == LayerDispatchAction::FlattenAndBypass &&
            ActiveGPU().flatten_layer_pages_fn != nullptr)
        {
            ActiveGPU().flatten_layer_pages_fn(cmd, DisplayPageIndex(ActiveGPU().batch.scissor.y));
        }
        if (!UploadBatchGeometry(cmd, needs_dst, draw_wide))
        {
            Draw_ResetBuffer();
            return;
        }
        const bool isolated =
            DispatchFlushTargets(cmd, needs_dst, draw_wide, draw_upscaled, layer_action);
        if (!isolated && ActiveGPU().motion_state.motion.rendering)
        {
            DrawFieldMidpoint(cmd, needs_dst, draw_upscaled);
        }
        RecordFlushStats();
    }
}
// NOLINTEND(readability-identifier-naming)
