#include "console/gpu/scene.h"

#include "gpu_sdl3_internal.h"
#include "platform/video/shaders/psx_spv.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace frontend
{
namespace gpu_detail
{
namespace
{

struct ShaderBlob
{
    const std::uint8_t* spv = nullptr;
    std::size_t len = 0;
};

constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

bool RunSinglePostPass(SDL_GPUCommandBuffer* cmd, PostSlot slot_id, ShaderBlob blob,
                       PassSource& src, int out_w, int out_h, float param0 = 0.0F)
{
    if (out_w <= 0 || out_h <= 0 || blob.spv == nullptr)
    {
        return false;
    }
    PostPassResource& slot = PostPass(slot_id);
    SDL_GPUTexture* out_tex =
        EnsurePostTarget(slot, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h));
    SDL_GPUGraphicsPipeline* pipe = EnsurePostPipeline(slot, blob.spv, blob.len, kPostFmt);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect dst{0, 0, out_w, out_h};
    DrawFullscreenPass(cmd, pipe, out_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, param0));
    src = {out_tex, dst, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h)};
    return true;
}

void RunSmaaPass(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    const auto w = static_cast<unsigned>(src.rect.w);
    const auto h = static_cast<unsigned>(src.rect.h);
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::SmaaEdge), w, h);
    SDL_GPUTexture* weight_tex = EnsurePostTarget(PostPass(PostSlot::SmaaWeight), w, h);
    SDL_GPUGraphicsPipeline* edge_pipe = EnsurePostPipeline(
        PostPass(PostSlot::SmaaEdge), kPostSmaaEdgeFragSpv, kPostSmaaEdgeFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* weight_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaWeight), kPostSmaaWeightFragSpv,
                           kPostSmaaWeightFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaBlend), kPostSmaaBlendFragSpv,
                           kPostSmaaBlendFragSpvLen, kPostFmt, 2U);
    if (edge_tex == nullptr || weight_tex == nullptr || edge_pipe == nullptr ||
        weight_pipe == nullptr || blend_pipe == nullptr)
    {
        return;
    }
    DrawFullscreenPass(cmd, edge_pipe, edge_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    DrawFullscreenPass(cmd, weight_pipe, weight_tex, false, dst, edge_tex,
                       MakePresentUbo(dst, w, h, dst, 0.0F));
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGpu().res.linear_sampler.Get()},
        {weight_tex, ActiveGpu().res.linear_sampler.Get()},
    }};
    // The weight pass finished reading the edges. Reuse that target for the final blend.
    DrawFullscreenPassBindings(cmd, blend_pipe, edge_tex, false, dst, bindings,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    src = {edge_tex, dst, w, h};
}

ShaderBlob DisplayPostShader(DisplayEffect effect) noexcept
{
    if (effect == DisplayEffect::Crt || effect == DisplayEffect::NtscCrt)
    {
        return {kPostCrtFragSpv, kPostCrtFragSpvLen};
    }
    if (effect == DisplayEffect::CrtHeavy || effect == DisplayEffect::NtscCrtHeavy)
    {
        return {kPostCrtHeavyFragSpv, kPostCrtHeavyFragSpvLen};
    }
    if (effect == DisplayEffect::Ntsc)
    {
        return {kPostNtscFragSpv, kPostNtscFragSpvLen};
    }
    if (effect == DisplayEffect::CoolShadows)
    {
        return {kPostCoolShadowsFragSpv, kPostCoolShadowsFragSpvLen};
    }
    if (effect == DisplayEffect::SelectiveGlow)
    {
        return {kPostSelectiveGlowFragSpv, kPostSelectiveGlowFragSpvLen};
    }
    if (effect == DisplayEffect::Lcd)
    {
        return {kPostLcdFragSpv, kPostLcdFragSpvLen};
    }
    return {};
}

PostSlot DisplayEffectSlot(DisplayEffect effect) noexcept
{
    switch (effect)
    {
    case DisplayEffect::Crt:
    case DisplayEffect::NtscCrt:
        return PostSlot::DisplayCrt;
    case DisplayEffect::CrtHeavy:
    case DisplayEffect::NtscCrtHeavy:
        return PostSlot::DisplayCrtHeavy;
    case DisplayEffect::Ntsc:
        return PostSlot::DisplayNtsc;
    case DisplayEffect::Lcd:
        return PostSlot::DisplayLcd;
    case DisplayEffect::SelectiveGlow:
        return PostSlot::DisplaySelectiveGlow;
    case DisplayEffect::CoolShadows:
        return PostSlot::DisplayCoolShadows;
    default:
        return PostSlot::DisplayCrt;
    }
}

SDL_GPUTextureFormat ScreenTargetFormat() noexcept
{
    const auto& gpu = ActiveGpu();
    if (gpu.res.window_claim && gpu.res.window != nullptr)
    {
        const SDL_GPUTextureFormat format =
            SDL_GetGPUSwapchainTextureFormat(gpu.res.device.get(), gpu.res.window);
        if (format != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            return format;
        }
    }
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

bool HasNtscPrePass(DisplayEffect effect) noexcept
{
    return effect == DisplayEffect::NtscCrt || effect == DisplayEffect::NtscCrtHeavy;
}

bool TryRunFsr1Pass(SDL_GPUCommandBuffer* cmd, const PassSource& src, SDL_GPUTexture* target_tex,
                    SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, bool clear_target)
{
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    SDL_GPUTexture* easu_tex = EnsurePostTarget(PostPass(PostSlot::FsrEasu), dw, dh);
    SDL_GPUGraphicsPipeline* easu_pipe = EnsurePostPipeline(
        PostPass(PostSlot::FsrEasu), kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, kPostFmt);
    const PostSlot rcas_slot = target_fmt == kPostFmt ? PostSlot::FsrRcas : PostSlot::FsrRcasScreen;
    SDL_GPUGraphicsPipeline* rcas_pipe = EnsurePostPipeline(
        PostPass(rcas_slot), kPostFsrRcasFragSpv, kPostFsrRcasFragSpvLen, target_fmt);
    if (easu_tex == nullptr || easu_pipe == nullptr || rcas_pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect mid{0, 0, dst_rect.w, dst_rect.h};
    DrawFullscreenPass(cmd, easu_pipe, easu_tex, false, mid, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, mid, 0.0F));
    DrawFullscreenPass(cmd, rcas_pipe, target_tex, clear_target, dst_rect, easu_tex,
                       MakePresentUbo(mid, dw, dh, dst_rect, 0.0F));
    return true;
}

bool RunOutputScalePass(SDL_GPUCommandBuffer* cmd, const PassSource& src,
                        SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                        const SDL_Rect& dst_rect, int output_filter, bool clear_target)
{
    if (output_filter == static_cast<int>(OutputFilter::Fsr1) &&
        TryRunFsr1Pass(cmd, src, target_tex, target_fmt, dst_rect, clear_target))
    {
        return true;
    }
    SDL_GPUGraphicsPipeline* pipe = EnsurePresentPipeline(target_fmt);
    if (pipe == nullptr)
    {
        return false;
    }
    DrawFullscreenPass(cmd, pipe, target_tex, clear_target, dst_rect, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst_rect,
                                      static_cast<float>(output_filter)));
    return true;
}

struct LightView
{
    SDL_Rect rect;
    PresentUbo ubo;
    int spacing;
    int levels;
    float reach;
};

constexpr float kPercent = 0.01F;

bool IsBattle(SceneEnvironment region)
{
    return region == SceneBattle || region == SceneOutdoorBattle;
}

float CompositeFlags(const GpuContext& gpu, bool sources, SceneEnvironment region)
{
    constexpr unsigned kLongShadow = 1U;
    constexpr unsigned kOcclusion = 2U;
    constexpr unsigned kBattle = 16U;
    constexpr unsigned kRim = 4U;
    constexpr unsigned kShafts = 8U;
    const auto& c = gpu.present.light_controls;
    return static_cast<float>((gpu.present.soft_shadows == 2 ? kLongShadow : 0U) |
                              (c.ambient_occlusion && region != SceneMap ? kOcclusion : 0U) |
                              (IsBattle(region) ? kBattle : 0U) | (c.rim_lighting ? kRim : 0U) |
                              (c.light_shafts && sources ? kShafts : 0U));
}

LightView MakeLightView(const PassSource& src, bool radiance, bool sources, SceneEnvironment region,
                        float fade)
{
    const auto& gpu = ActiveGpu();
    const int scale =
        static_cast<int>(WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale());
    const int margin = (WidePresentActive() || src.tex == gpu.motion_state.motion.target.Get())
                           ? 0
                           : (WideLogicalWidth() - kWideBaseWidth) / 2;
    const int spacing = gpu.present.radiance_cascades == 2 ? 2 : 4;
    constexpr int kLowLevels = 4;
    constexpr int kHighLevels = 5;
    const SDL_Rect dst{0, 0, src.rect.w / scale, src.rect.h / scale};
    auto ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst,
                              radiance ? static_cast<float>(spacing) : 0.0F);
    const int origin_x = (src.rect.x / scale) + margin;
    const int origin_y = src.rect.y / scale;
    ubo.tex_w = static_cast<float>(origin_x);
    ubo.tex_h = static_cast<float>(origin_y);
    ubo.disp_h =
        gpu.present.soft_shadows
            ? static_cast<float>(gpu.present.light_controls.shadow_strength) * kPercent * fade
            : 0.0F;
    ubo.disp_w = static_cast<float>(gpu.present.light_controls.light_intensity) * kPercent * fade;
    ubo.pad = CompositeFlags(gpu, sources, region);
    constexpr float kBattleReach = 0.65F;
    const float reach = static_cast<float>(gpu.present.light_controls.light_reach) * kPercent;
    return {dst, ubo, spacing, gpu.present.radiance_cascades == 2 ? kHighLevels : kLowLevels,
            IsBattle(region) ? reach * kBattleReach : reach};
}

PresentUbo CascadeUniforms(const LightView& view, SDL_Rect grid, int level, int tiles)
{
    const int stride = 1 << level;
    constexpr float kIntervalScale = 2.0F;
    const auto step = static_cast<float>(stride * view.spacing) * view.reach;
    return PresentUbo{.src_x = static_cast<float>(grid.w),
                      .src_y = static_cast<float>(grid.h),
                      .src_w = static_cast<float>(stride * view.spacing),
                      .src_h = static_cast<float>(tiles),
                      .preset = level == 0 ? 0.0F : step,
                      .disp_h = kIntervalScale * step,
                      .disp_w = level + 1 == view.levels ? 0.0F : 1.0F,
                      .pad = ActiveGpu().present.radiance_cascades == 2 ? 1.0F : 0.0F};
}

SDL_GPUTexture* TraceCascades(SDL_GPUCommandBuffer* cmd, const LightView& view,
                              SDL_GPUTexture* scene, SDL_GPUTextureFormat light_fmt)
{
    constexpr int kBaseRays = 8;
    const int width = (view.rect.w + view.spacing - 1) / view.spacing;
    const int height = (view.rect.h + view.spacing - 1) / view.spacing;
    const int align = 1 << (view.levels - 1);
    const auto atlas_w =
        static_cast<unsigned>(((width + align - 1) / align) * align * (kBaseRays / 2));
    SDL_GPUTexture* farther = scene;
    for (int level = view.levels - 1; level >= 0; --level)
    {
        auto& slot = PostPass(level % 2 == 0 ? PostSlot::LightEven : PostSlot::LightOdd);
        const int rows = level % 2 == 0 ? height : (height + 1) / 2;
        auto* target = EnsurePostTarget(slot, atlas_w, static_cast<unsigned>(rows), light_fmt);
        auto* pipe = EnsurePostPipeline(slot, kLightCascadeSpv, kLightCascadeSpvLen, light_fmt, 2U);
        if (!pipe || !target)
        {
            return nullptr;
        }
        const int stride = 1 << level;
        const int tiles = level == 0 ? 1 : (kBaseRays / 2) * stride;
        const SDL_Rect grid{0, 0, (width + stride - 1) / stride, (height + stride - 1) / stride};
        const SDL_Rect dst{0, 0, grid.w * tiles, grid.h};
        const auto ubo = CascadeUniforms(view, grid, level, tiles);
        auto* sampler = ActiveGpu().res.linear_sampler.Get();
        const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {
            {{scene, sampler}, {farther, sampler}}};
        DrawFullscreenPassBindings(cmd, pipe, target, false, dst, inputs, ubo);
        farther = target;
    }
    return farther;
}

SDL_GPUTexture* GatherLighting(SDL_GPUCommandBuffer* cmd, const LightView& view,
                               SDL_GPUTexture* src, SDL_GPUTexture* mask)
{
    if (view.ubo.preset == 0.0F)
    {
        return mask;
    }
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    auto& slot = PostPass(PostSlot::LightScene);
    auto* scene = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                   static_cast<unsigned>(view.rect.h), light_fmt);
    auto* pipe = EnsurePostPipeline(slot, kLightSceneSpv, kLightSceneSpvLen, light_fmt, 2U);
    if (!pipe || !scene)
    {
        return nullptr;
    }
    auto* sampler = ActiveGpu().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {{{src, sampler}, {mask, sampler}}};
    DrawFullscreenPassBindings(cmd, pipe, scene, false, view.rect, inputs, view.ubo);
    return TraceCascades(cmd, view, scene, light_fmt);
}

bool CanLightScene(const PostPassResource& mask, int page_y)
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto& gpu = ActiveGpu();

    return gpu.LightingEnabled() && !gpu.display_rgb24 && gpu.disp_x == 0 &&
           gpu.disp_w == kWideBaseWidth && gpu.disp_h == kPageHeight &&
           (page_y == 0 || page_y == kPageHeight) &&
           gpu.present.light_pages[static_cast<std::size_t>(page_y / kPageHeight)] && mask.target &&
           static_cast<int>(mask.target_w) == WideLogicalWidth();
}

SDL_GPUTexture* GatherAoShadow(SDL_GPUCommandBuffer* cmd, const LightView& view,
                               SDL_GPUTexture* src, SDL_GPUTexture* mask, SDL_GPUTexture* light,
                               float sun_phase, float cam_yaw, std::uint32_t frame, float fade)
{
    auto& slot = PostPass(PostSlot::LightAo);
    auto* target = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                    static_cast<unsigned>(view.rect.h));
    constexpr unsigned kAoSamplers = 3U;
    auto* pipe = EnsurePostPipeline(slot, kLightAoSpv, kLightAoSpvLen, kPostFmt, kAoSamplers);
    if (!pipe || !target)
    {
        return nullptr;
    }
    auto* sampler = ActiveGpu().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 3> inputs = {
        {{src, sampler}, {mask, sampler}, {light, ActiveGpu().res.linear_sampler.Get()}}};
    const FieldUbo ubo{
        .base = view.ubo,
        .extra_x = sun_phase,
        .extra_y = cam_yaw,
        .extra_z = static_cast<float>(frame),
        .extra_w = fade,
    };
    DrawFullscreenPassUbo(cmd, pipe, target, false, view.rect, inputs, &ubo,
                          static_cast<Uint32>(sizeof(ubo)));
    return target;
}

SDL_Rect LiveCappedPostRect(const GpuContext& gpu, const SDL_Rect& src) noexcept
{
    if (gpu.res.headless_mode || !gpu.res.window_claim || gpu.present.last_dst_rect.w <= 0 ||
        gpu.present.last_dst_rect.h <= 0)
    {
        return {0, 0, src.w, src.h};
    }
    return {0, 0, std::min(src.w, gpu.present.last_dst_rect.w),
            std::min(src.h, gpu.present.last_dst_rect.h)};
}

void CompositeLighting(SDL_GPUCommandBuffer* cmd, PassSource& src, const LightView& view,
                       SDL_GPUTexture* mask, float sun_phase, float cam_yaw, std::uint32_t frame,
                       float fade)
{
    auto* light = GatherLighting(cmd, view, src.tex, mask);
    if (!light)
    {
        return;
    }
    auto* gather = GatherAoShadow(cmd, view, src.tex, mask, light, sun_phase, cam_yaw, frame, fade);
    auto& slot = PostPass(PostSlot::LightComposite);
    const auto& gpu = ActiveGpu();
    const SDL_Rect capped = LiveCappedPostRect(gpu, src.rect);
    const int dst_w = capped.w;
    const int dst_h = capped.h;
    const auto w = static_cast<unsigned>(dst_w);
    const auto h = static_cast<unsigned>(dst_h);
    auto* target = EnsurePostTarget(slot, w, h);
    constexpr unsigned kCompositeSamplers = 4U;
    auto* pipe = EnsurePostPipeline(slot, kLightCompositeSpv, kLightCompositeSpvLen, kPostFmt,
                                    kCompositeSamplers);
    if (!gather || !pipe || !target)
    {
        return;
    }
    auto* sampler = gpu.res.sampler.Get();
    auto* linear = gpu.res.linear_sampler.Get();
    auto* scene_sampler = (dst_w < src.rect.w || dst_h < src.rect.h) ? linear : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 4> inputs = {
        {{src.tex, scene_sampler}, {mask, sampler}, {light, linear}, {gather, linear}}};
    const SDL_Rect dst{0, 0, dst_w, dst_h};
    DrawFullscreenPassBindings(cmd, pipe, target, false, dst, inputs, view.ubo);
    src = {target, dst, w, h};
}

void RunFieldEffects(SDL_GPUCommandBuffer* cmd, PassSource& src, PresentUbo ubo,
                     SDL_GPUTexture* mask, const FieldEnvironment& field, float sun_phase)
{
    const auto& gpu = ActiveGpu();
    const unsigned flags = EnvironmentFlags(field, gpu.present.field_effects);
    if (!flags)
    {
        return;
    }
    auto& slot = PostPass(PostSlot::FieldEffects);
    const SDL_Rect capped = LiveCappedPostRect(gpu, src.rect);
    const int dst_w = capped.w;
    const int dst_h = capped.h;
    const auto w = static_cast<unsigned>(dst_w);
    const auto h = static_cast<unsigned>(dst_h);
    auto* target = EnsurePostTarget(slot, w, h);
    auto* pipe = EnsurePostPipeline(slot, kFieldEffectsSpv, kFieldEffectsSpvLen, kPostFmt, 2U);
    if (!target || !pipe)
    {
        return;
    }
    ubo.src_x = static_cast<float>(src.rect.x);
    ubo.src_y = static_cast<float>(src.rect.y);
    ubo.src_w = static_cast<float>(src.rect.w);
    ubo.src_h = static_cast<float>(src.rect.h);
    ubo.preset = static_cast<float>(flags);
    ubo.disp_h = static_cast<float>(field.frame);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    ubo.disp_w = static_cast<float>(field.foot_x + margin) - ubo.tex_w;
    ubo.pad = static_cast<float>(field.foot_y);
    const FieldUbo field_ubo{
        .base = ubo,
        .extra_x = field.cam_x,
        .extra_y = field.cam_y,
        .extra_z = field.cam_yaw,
        .extra_w = sun_phase,
    };
    auto* sampler = gpu.res.sampler.Get();
    auto* scene_sampler =
        (dst_w < src.rect.w || dst_h < src.rect.h) ? gpu.res.linear_sampler.Get() : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {
        {{src.tex, scene_sampler}, {mask, sampler}}};
    const SDL_Rect dst{0, 0, dst_w, dst_h};
    DrawFullscreenPassUbo(cmd, pipe, target, false, dst, inputs, &field_ubo,
                          static_cast<Uint32>(sizeof(field_ubo)));
    src = {target, dst, w, h};
}

float UpdateSceneFade(GpuContext& gpu, SceneEnvironment region) noexcept
{
    const std::uint64_t tick = CurrentVideoTick();
    constexpr std::uint64_t kMaxFadeGap = 60U;
    constexpr float kFadePerTick = 0.125F;
    constexpr float kTransitionFadeFloor = 0.25F;
    if (!gpu.present.scene_fade_valid)
    {
        gpu.present.scene_fade = 1.0F;
        gpu.present.scene_fade_region = region;
        gpu.present.scene_fade_tick = tick;
        gpu.present.scene_fade_valid = true;
        return 1.0F;
    }
    const bool prev_out =
        IsOutside(gpu.present.scene_fade_region) || gpu.present.scene_fade_region == SceneWater;
    const bool cur_out = IsOutside(region) || region == SceneWater;
    if (tick > gpu.present.scene_fade_tick)
    {
        const std::uint64_t dt = tick - gpu.present.scene_fade_tick;
        if (prev_out != cur_out && dt <= kMaxFadeGap)
        {
            gpu.present.scene_fade = std::min(gpu.present.scene_fade, kTransitionFadeFloor);
        }
        else
        {
            gpu.present.scene_fade =
                std::min(1.0F, gpu.present.scene_fade + (static_cast<float>(dt) * kFadePerTick));
        }
        gpu.present.scene_fade_tick = tick;
        gpu.present.scene_fade_region = region;
    }
    else if (tick < gpu.present.scene_fade_tick)
    {
        gpu.present.scene_fade = 1.0F;
        gpu.present.scene_fade_tick = tick;
        gpu.present.scene_fade_region = region;
    }
    return gpu.present.scene_fade;
}

void RunSceneLighting(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    auto& gpu = ActiveGpu();
    const bool midpoint = src.tex == gpu.motion_state.motion.target.Get();
    const int page_y = midpoint ? gpu.motion_state.motion.page : gpu.disp_y;
    const auto& slot = PostPass(midpoint ? PostSlot::LightMidpoint : PostSlot::LightMask);
    if (!CanLightScene(slot, page_y))
    {
        gpu.present.scene_fade_valid = false;
        gpu.present.scene_fade = 1.0F;
        return;
    }
    const auto page = static_cast<std::size_t>(page_y / (kWideBaseHeight / 2));
    const auto& field = gpu.present.environment[page];
    const float fade = UpdateSceneFade(gpu, field.region);
    const bool radiance = gpu.present.radiance_cascades && gpu.present.light_sources[page];
    const auto view =
        MakeLightView(src, radiance, gpu.present.light_sources[page], field.region, fade);
    const float sun_phase = DayPhaseNorm(field, gpu.present.field_effects);
    auto* mask = slot.target.Get();
    if (radiance || gpu.present.soft_shadows || gpu.present.light_controls.Enabled())
    {
        CompositeLighting(cmd, src, view, mask, sun_phase, field.cam_yaw, field.frame, fade);
    }
    RunFieldEffects(cmd, src, view.ubo, mask, field, sun_phase);
}

int CappedPostDim(int src_dim, int dst_dim) noexcept
{
    return dst_dim > 0 ? std::min(src_dim, dst_dim) : src_dim;
}

void RunPreScalePostPasses(SDL_GPUCommandBuffer* cmd, PassSource& cur, const SDL_Rect& dst_rect,
                           PostAaMode post_aa)
{
    const GpuContext& g = ActiveGpu();
    unsigned pres_scale =
        WidePresentActive() ? std::max(1U, g.targets.wide_target_scale) : ActiveRenderScale();
    if (!g.display_rgb24 && g.present.aa_mode == AntiAliasMode::Ssaa2x &&
        pres_scale > g.present.internal_res)
    {
        const int half_w = std::max(1, cur.rect.w / 2);
        const int half_h = std::max(1, cur.rect.h / 2);
        if (RunSinglePostPass(cmd, PostSlot::Downsample,
                              {kPostDownsampleFragSpv, kPostDownsampleFragSpvLen}, cur, half_w,
                              half_h))
        {
            pres_scale /= 2U;
        }
    }
    if (g.display_rgb24 && g.present.chroma_smooth)
    {
        RunSinglePostPass(cmd, PostSlot::Chroma, {kPostChromaFragSpv, kPostChromaFragSpvLen}, cur,
                          cur.rect.w, cur.rect.h);
    }
    // Cap Deband/FXAA to the output rect when supersampling (e.g. 4x on 720p/800p) so we do not
    // shade and write 2.3x extra pixels that the final present pass immediately downscales away.
    const int post_w = CappedPostDim(cur.rect.w, dst_rect.w);
    const int post_h = CappedPostDim(cur.rect.h, dst_rect.h);
    if (!g.display_rgb24 && g.present.dither_setting == static_cast<int>(DitherMode::Deband))
    {
        RunSinglePostPass(cmd, PostSlot::Deband, {kPostDebandFragSpv, kPostDebandFragSpvLen}, cur,
                          post_w, post_h, static_cast<float>(pres_scale));
    }
    if (post_aa == PostAaMode::Fxaa)
    {
        RunSinglePostPass(cmd, PostSlot::Fxaa, {kPostFxaaFragSpv, kPostFxaaFragSpvLen}, cur, post_w,
                          post_h);
    }
    else if (post_aa == PostAaMode::Smaa)
    {
        RunSmaaPass(cmd, cur);
    }
}

bool RunDisplayEffectPass(SDL_GPUCommandBuffer* cmd, const PassSource& cur,
                          SDL_GPUTexture* target_tex, SDL_GPUTextureFormat target_fmt,
                          const SDL_Rect& dst_rect, int output_filter, DisplayEffect effect)
{
    const ShaderBlob disp_post = DisplayPostShader(effect);
    if (disp_post.spv == nullptr)
    {
        return false;
    }
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    SDL_GPUTexture* pre_tex = EnsurePostTarget(PostPass(PostSlot::DisplayPre), dw, dh);
    SDL_GPUGraphicsPipeline* post_pipe = EnsurePostPipeline(
        PostPass(DisplayEffectSlot(effect)), disp_post.spv, disp_post.len, target_fmt);
    const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
    if (pre_tex == nullptr || post_pipe == nullptr ||
        !RunOutputScalePass(cmd, cur, pre_tex, kPostFmt, scaled_rect, output_filter, false))
    {
        return false;
    }
    const auto eff_w = static_cast<float>(std::max(1, EffectiveDisplayWidth()));
    SDL_GPUTexture* post_src = pre_tex;
    if (HasNtscPrePass(effect))
    {
        SDL_GPUTexture* mid_tex = EnsurePostTarget(PostPass(PostSlot::DisplayMid), dw, dh);
        SDL_GPUGraphicsPipeline* ntsc_pipe = EnsurePostPipeline(
            PostPass(PostSlot::DisplayMid), kPostNtscFragSpv, kPostNtscFragSpvLen, kPostFmt);
        if (mid_tex != nullptr && ntsc_pipe != nullptr)
        {
            DrawFullscreenPass(cmd, ntsc_pipe, mid_tex, false, scaled_rect, pre_tex,
                               MakePresentUbo(scaled_rect, dw, dh, scaled_rect, eff_w));
            post_src = mid_tex;
        }
    }
    auto ubo = MakePresentUbo(scaled_rect, dw, dh, dst_rect, eff_w);
    if (effect == DisplayEffect::SelectiveGlow)
    {
        // The last vec4 holds four RGB24 integers, each exactly representable in float.
        const auto& colors = ActiveGpu().present.glow_colors;
        ubo.preset = static_cast<float>(colors[0]);
        ubo.disp_h = static_cast<float>(colors[1]);
        ubo.disp_w = static_cast<float>(colors[2]);
        ubo.pad = static_cast<float>(colors.back());
    }
    DrawFullscreenPass(cmd, post_pipe, target_tex, true, dst_rect, post_src, ubo);
    return true;
}

bool ApplyPostFilters(SDL_GPUCommandBuffer* cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                      SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, PostAaMode post_aa,
                      DisplayEffect disp_effect, int output_filter)
{
    RunPreScalePostPasses(cmd, cur, dst_rect, post_aa);

    if (RunDisplayEffectPass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter,
                             disp_effect))
    {
        return true;
    }

    return output_filter == static_cast<int>(OutputFilter::Fsr1) &&
           TryRunFsr1Pass(cmd, cur, target_tex, target_fmt, dst_rect, true);
}

void WarmFixedPostPipelines(SDL_GPUTextureFormat format)
{
    constexpr std::uint32_t kOneSampler = 1U;
    constexpr std::uint32_t kTwoSamplers = 2U;

    struct FixedPass
    {
        PostSlot slot;
        const std::uint8_t* spv;
        std::size_t len;
        std::uint32_t samplers;
    };

    const std::array<FixedPass, 9U> fixed_passes = {{
        {PostSlot::Downsample, kPostDownsampleFragSpv, kPostDownsampleFragSpvLen, kOneSampler},
        {PostSlot::Chroma, kPostChromaFragSpv, kPostChromaFragSpvLen, kOneSampler},
        {PostSlot::Deband, kPostDebandFragSpv, kPostDebandFragSpvLen, kOneSampler},
        {PostSlot::Fxaa, kPostFxaaFragSpv, kPostFxaaFragSpvLen, kOneSampler},
        {PostSlot::SmaaEdge, kPostSmaaEdgeFragSpv, kPostSmaaEdgeFragSpvLen, kOneSampler},
        {PostSlot::SmaaWeight, kPostSmaaWeightFragSpv, kPostSmaaWeightFragSpvLen, kOneSampler},
        {PostSlot::SmaaBlend, kPostSmaaBlendFragSpv, kPostSmaaBlendFragSpvLen, kTwoSamplers},
        {PostSlot::FsrEasu, kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, kOneSampler},
        {PostSlot::DisplayMid, kPostNtscFragSpv, kPostNtscFragSpvLen, kOneSampler},
    }};
    for (const FixedPass& pass : fixed_passes)
    {
        (void)EnsurePostPipeline(PostPass(pass.slot), pass.spv, pass.len, format, pass.samplers);
    }
}

}

void WarmPostFilterPipelines()
{
    if (!ActiveGpu().res.device)
    {
        return;
    }
    constexpr std::uint32_t kOneSampler = 1U;
    WarmFixedPostPipelines(kPostFmt);

    const SDL_GPUTextureFormat screen = ScreenTargetFormat();
    (void)EnsurePostPipeline(PostPass(PostSlot::FsrRcas), kPostFsrRcasFragSpv,
                             kPostFsrRcasFragSpvLen, kPostFmt, kOneSampler);
    (void)EnsurePostPipeline(PostPass(PostSlot::FsrRcasScreen), kPostFsrRcasFragSpv,
                             kPostFsrRcasFragSpvLen, screen, kOneSampler);
    for (const DisplayEffect effect :
         {DisplayEffect::Crt, DisplayEffect::CrtHeavy, DisplayEffect::Ntsc, DisplayEffect::Lcd,
          DisplayEffect::NtscCrt, DisplayEffect::NtscCrtHeavy, DisplayEffect::SelectiveGlow,
          DisplayEffect::CoolShadows})
    {
        const ShaderBlob blob = DisplayPostShader(effect);
        if (blob.spv != nullptr)
        {
            (void)EnsurePostPipeline(PostPass(DisplayEffectSlot(effect)), blob.spv, blob.len,
                                     screen, kOneSampler);
        }
    }
    (void)EnsurePresentPipeline(kPostFmt);
    if (screen != kPostFmt)
    {
        (void)EnsurePresentPipeline(screen);
    }
}

}

void SetGlowColors(const GlowColors& colors) noexcept
{
    gpu_detail::ActiveGpu().present.glow_colors = colors;
}

void RegisterPostFilters() noexcept
{
    gpu_detail::ActiveGpu().scene_filter_fn = &gpu_detail::RunSceneLighting;
    gpu_detail::ActiveGpu().post_filter_fn = &gpu_detail::ApplyPostFilters;
    gpu_detail::ActiveGpu().post_warm_fn = &gpu_detail::WarmPostFilterPipelines;
}

}
