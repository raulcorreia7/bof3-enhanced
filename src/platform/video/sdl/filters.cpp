#include "console/gpu/scene.h"

#include "internal.h"
#include "platform/video/hdr_color.h"
#include "platform/video/render_overrides.h"
#include "platform/video/shaders/psx_spv.h"
#include "platform/video/video.h"
#include "platform/video/visual_fx_system.h"
#include "platform/video/weather_particles.h"
#include "platform/window/host.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace platform
{
namespace gfx::detail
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

SDL_GPUTexture* ResolveSceneDepthTex(SDL_GPUCommandBuffer* cmd, bool midpoint, std::size_t page,
                                     bool& has_depth);
SDL_GPUTextureFormat ScenePostFmt() noexcept;

void RunSmaaPass(SDL_GPUCommandBuffer* cmd, PassSource& src, bool midpoint, std::size_t page)
{
    const auto w = static_cast<unsigned>(src.rect.w);
    const auto h = static_cast<unsigned>(src.rect.h);
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::SmaaEdge), w, h);
    SDL_GPUTexture* weight_tex = EnsurePostTarget(PostPass(PostSlot::SmaaWeight), w, h);
    SDL_GPUGraphicsPipeline* edge_pipe = EnsurePostPipeline(
        PostPass(PostSlot::SmaaEdge), kPostSmaaEdgeFragSpv, kPostSmaaEdgeFragSpvLen, kPostFmt, 2U);
    SDL_GPUGraphicsPipeline* weight_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaWeight), kPostSmaaWeightFragSpv,
                           kPostSmaaWeightFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaBlend), kPostSmaaBlendFragSpv,
                           kPostSmaaBlendFragSpvLen, kPostFmt, 2U);
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    if (edge_tex == nullptr || weight_tex == nullptr || edge_pipe == nullptr ||
        weight_pipe == nullptr || blend_pipe == nullptr || depth_tex == nullptr)
    {
        return;
    }
    const std::array<SDL_GPUTextureSamplerBinding, 2> edge_bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {depth_tex, ActiveGPU().res.sampler.Get()},
    }};
    DrawFullscreenPassBindings(cmd, edge_pipe, edge_tex, false, dst, edge_bindings,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    DrawFullscreenPass(cmd, weight_pipe, weight_tex, false, dst, edge_tex,
                       MakePresentUbo(dst, w, h, dst, 0.0F));
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {weight_tex, ActiveGPU().res.linear_sampler.Get()},
    }};
    // The weight pass finished reading the edges. Reuse that target for the final blend.
    DrawFullscreenPassBindings(cmd, blend_pipe, edge_tex, false, dst, bindings,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    src = {edge_tex, dst, w, h};
}

void RunCmaa2Pass(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    const auto w = static_cast<unsigned>(src.rect.w);
    const auto h = static_cast<unsigned>(src.rect.h);
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::Cmaa2Edge), w, h);
    SDL_GPUTexture* blend_tex = EnsurePostTarget(PostPass(PostSlot::Cmaa2Blend), w, h);
    SDL_GPUGraphicsPipeline* edge_pipe = EnsurePostPipeline(
        PostPass(PostSlot::Cmaa2Edge), kPostCmaa2EdgeFragSpv, kPostCmaa2EdgeFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::Cmaa2Blend), kPostCmaa2BlendFragSpv,
                           kPostCmaa2BlendFragSpvLen, kPostFmt, 2U);
    if (edge_tex == nullptr || blend_tex == nullptr || edge_pipe == nullptr ||
        blend_pipe == nullptr)
    {
        return;
    }
    DrawFullscreenPass(cmd, edge_pipe, edge_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {edge_tex, ActiveGPU().res.sampler.Get()},
    }};
    DrawFullscreenPassBindings(cmd, blend_pipe, blend_tex, false, dst, bindings,
                               MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F));
    src = {blend_tex, dst, w, h};
}

void RunBloomPass(SDL_GPUCommandBuffer* cmd, PassSource& src, int intensity,
                  float bloom_damp = 1.0F)
{
    constexpr float kBloomThreshold = 0.85F;
    constexpr float kBloomStrength = 0.09F;
    constexpr float kBloomRadius = 1.15F;
    constexpr Uint32 kTwoSamplers = 2U;
    const float scale = EffectIntensityScalar(intensity);
    const auto full_w = static_cast<unsigned>(src.rect.w);
    const auto full_h = static_cast<unsigned>(src.rect.h);
    const unsigned w0 = std::max(1U, full_w / 2U);
    const unsigned h0 = std::max(1U, full_h / 2U);
    const unsigned w1 = std::max(1U, w0 / 2U);
    const unsigned h1 = std::max(1U, h0 / 2U);
    const SDL_Rect r0{0, 0, static_cast<int>(w0), static_cast<int>(h0)};
    const SDL_Rect r1{0, 0, static_cast<int>(w1), static_cast<int>(h1)};
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    const SDL_GPUTextureFormat fmt = ScenePostFmt();
    SDL_GPUTexture* t0 = EnsurePostTarget(PostPass(PostSlot::BloomDown0), w0, h0, fmt);
    SDL_GPUTexture* t1 = EnsurePostTarget(PostPass(PostSlot::BloomDown1), w1, h1, fmt);
    SDL_GPUTexture* up = EnsurePostTarget(PostPass(PostSlot::BloomUp), full_w, full_h, fmt);
    SDL_GPUGraphicsPipeline* p0 = EnsurePostPipeline(
        PostPass(PostSlot::BloomDown0), kPostBloomDownFragSpv, kPostBloomDownFragSpvLen, fmt);
    SDL_GPUGraphicsPipeline* p1 = EnsurePostPipeline(
        PostPass(PostSlot::BloomDown1), kPostBloomDownFragSpv, kPostBloomDownFragSpvLen, fmt);
    SDL_GPUGraphicsPipeline* pup =
        EnsurePostPipeline(PostPass(PostSlot::BloomUp), kPostBloomUpFragSpv, kPostBloomUpFragSpvLen,
                           fmt, kTwoSamplers);
    if (!t0 || !t1 || !up || !p0 || !p1 || !pup)
    {
        return;
    }
    PresentUbo u0 = MakePresentUbo(src.rect, src.tex_w, src.tex_h, r0, 1.0F);
    u0.disp_h = kBloomThreshold;
    DrawFullscreenPass(cmd, p0, t0, false, r0, src.tex, u0);
    const PresentUbo u1 = MakePresentUbo(r0, w0, h0, r1, 0.0F);
    DrawFullscreenPass(cmd, p1, t1, false, r1, t0, u1);
    constexpr float kBloomRadiusBase = 0.80F;
    constexpr float kBloomRadiusGain = 0.20F;
    PresentUbo uup =
        MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, kBloomStrength * scale * bloom_damp);
    uup.disp_h = kBloomRadius * (kBloomRadiusBase + (kBloomRadiusGain * scale));
    auto* linear = ActiveGPU().res.linear_sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {
        {{src.tex, linear}, {t1, linear}}};
    DrawFullscreenPassBindings(cmd, pup, up, false, dst, bindings, uup);
    src = {up, dst, full_w, full_h};
}

void RunDofPass(SDL_GPUCommandBuffer* cmd, PassSource& src, bool midpoint, std::size_t page,
                int intensity)
{
    constexpr float kDofStrength = 0.28F;
    constexpr float kDofFocusBand = 0.18F;
    constexpr float kDofMaxRadius = 2.0F;
    constexpr Uint32 kTwoSamplers = 2U;
    const float scale = EffectIntensityScalar(intensity);
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    if (!has_depth || depth_tex == nullptr)
    {
        return;
    }
    const auto w = static_cast<unsigned>(src.rect.w);
    const auto h = static_cast<unsigned>(src.rect.h);
    const SDL_Rect dst{0, 0, src.rect.w, src.rect.h};
    const SDL_GPUTextureFormat fmt = ScenePostFmt();
    SDL_GPUTexture* dof_tex = EnsurePostTarget(PostPass(PostSlot::Dof), w, h, fmt);
    SDL_GPUGraphicsPipeline* dof_pipe = EnsurePostPipeline(PostPass(PostSlot::Dof), kPostDofFragSpv,
                                                           kPostDofFragSpvLen, fmt, kTwoSamplers);
    if (dof_tex == nullptr || dof_pipe == nullptr)
    {
        return;
    }
    constexpr float kDofRadiusBase = 0.75F;
    constexpr float kDofRadiusGain = 0.25F;
    PresentUbo ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, kDofStrength * scale);
    ubo.disp_h = 0.0F;
    ubo.disp_w = kDofFocusBand;
    ubo.pad = kDofMaxRadius * (kDofRadiusBase + (kDofRadiusGain * scale));
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {depth_tex, ActiveGPU().res.sampler.Get()},
    }};
    DrawFullscreenPassBindings(cmd, dof_pipe, dof_tex, false, dst, bindings, ubo);
    src = {dof_tex, dst, w, h};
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
    const auto& gpu = ActiveGPU();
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
    const PresentUbo pubo =
        MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst_rect, static_cast<float>(output_filter));
    const PresentHdrUbo hdr_ubo{};
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{src.tex, ActiveGPU().res.linear_sampler.Get()}}};
    DrawFullscreenPassUbos(cmd, pipe, target_tex, clear_target, dst_rect, bindings, &pubo,
                           static_cast<Uint32>(sizeof(pubo)), &hdr_ubo,
                           static_cast<Uint32>(sizeof(hdr_ubo)));
    return true;
}

struct LightView
{
    SDL_Rect rect;
    PresentUbo ubo;
    int spacing;
    int levels;
    float reach;
    float refine_flag;
};

constexpr float kPercent = 0.01F;

bool IsBattle(SceneEnvironment region)
{
    return region == SceneBattle || region == SceneOutdoorBattle;
}

float CompositeFlags(const GPUContext& gpu, bool sources, SceneEnvironment region,
                     int effective_soft_shadows)
{
    constexpr unsigned kLongShadow = 1U;
    constexpr int kHighShadowLevel = 3;
    constexpr unsigned kOcclusion = 2U;
    constexpr unsigned kBattle = 16U;
    constexpr unsigned kRim = 4U;
    constexpr unsigned kShafts = 8U;
    const auto& c = gpu.present.light_controls;
    return static_cast<float>((effective_soft_shadows >= kHighShadowLevel ? kLongShadow : 0U) |
                              (c.ambient_occlusion != 0 && region != SceneMap ? kOcclusion : 0U) |
                              (IsBattle(region) ? kBattle : 0U) |
                              (c.rim_lighting != 0 ? kRim : 0U) |
                              (c.light_shafts != 0 && sources ? kShafts : 0U));
}

constexpr std::size_t kVec4Count = 4U;
// Sentinel for screen positions that must lie outside every visible light and impact radius.
constexpr float kOffscreenCoord = -1000.0F;
constexpr float kNoSplitProjection = -10000.0F;
constexpr unsigned kRgbRedShift = 16U;
constexpr unsigned kRgbGreenShift = 8U;
constexpr std::uint32_t kRgbChannelMask = 0xFFU;
constexpr float kRgbChannelMax = 255.0F;
constexpr float kDefaultRoughness = 0.82F;
constexpr float kDefaultSunDiag = 0.7071F;
constexpr std::size_t kLightSceneModUboBytes = 528U;
constexpr std::size_t kLightAoModUboBytes = 64U;
constexpr std::size_t kLightCompositeModUboBytes = 352U;
constexpr std::size_t kFieldModUboBytes = 80U;
constexpr float kSrgbLinearCutoff = 0.04045F;
constexpr float kSrgbLinearScale = 12.92F;
constexpr float kSrgbCurveOffset = 0.055F;
constexpr float kSrgbCurveScale = 1.055F;
constexpr float kSrgbGamma = 2.4F;
constexpr float kFlickerEpsilon = 0.001F;
constexpr std::size_t kLayerCompositeUboBytes = 64U;
constexpr std::size_t kWeatherParticleUboBytes = 16U;
constexpr float kDefaultWeatherDtSec = 1.0F / 60.0F;
constexpr double kMaxWeatherStepSec = 0.05;

struct LightSceneModUbo
{
    std::array<float, kVec4Count> header{0.0F, 1.0F, 0.0F, 0.0F};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> pos_radius{};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> color_pad{};
};

struct LightAoModUbo
{
    std::array<float, kVec4Count> mod_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_map_params{0.0F, 0.0F, kOffscreenCoord, kOffscreenCoord};
    std::array<float, kVec4Count> dom_light_params{0.0F, 0.0F, 0.0F, 0.0F};
};

struct LightCompositeModUbo
{
    std::array<float, kVec4Count> mat_ground{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> mat_actor{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> mat_raised{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> gain_rim_ao{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> sun_dir_pad{kDefaultSunDiag, kDefaultSunDiag, 0.0F, 0.0F};
    std::array<float, kVec4Count> hdr_shadow_params{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, kVec4Count> depth_wet_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> eye_candy_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> eye_candy_time{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> yoshikawa_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> modern_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> battle_focus_pos{kOffscreenCoord, kOffscreenCoord,
                                                   kOffscreenCoord, kOffscreenCoord};
    std::array<float, kVec4Count> battle_impact_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> battle_impact_color{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> direct_light_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> direct_light_color{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> aura_anchor0_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> aura_anchor0_col{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> aura_anchor1_pos{kOffscreenCoord, kOffscreenCoord, 0.0F, 0.0F};
    std::array<float, kVec4Count> aura_anchor1_col{1.0F, 1.0F, 1.0F, 0.0F};
    std::array<float, kVec4Count> exp_mode_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> style_control_params{0.0F, 0.0F, 0.0F, 0.0F};
};

struct FieldModUbo
{
    std::array<float, kVec4Count> fog_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> tint_params{1.0F, 1.0F, 1.0F, 1.0F};
    std::array<float, kVec4Count> reflect_params{0.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> style_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> fx_scale{1.0F, 1.0F, 1.0F, 1.0F};
};

static_assert(sizeof(LightSceneModUbo) == kLightSceneModUboBytes);
static_assert(sizeof(LightAoModUbo) == kLightAoModUboBytes);
static_assert(sizeof(LightCompositeModUbo) == kLightCompositeModUboBytes);
static_assert(sizeof(FieldModUbo) == kFieldModUboBytes);

SDL_GPUTextureFormat ScenePostFmt() noexcept
{
    const auto& present = ActiveGPU().present;
    return (present.HdrActive() && present.feature_caps.supports_hdr_float)
               ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
               : kPostFmt;
}

constexpr float SrgbChannelToLinear(float c) noexcept
{
    return c <= kSrgbLinearCutoff ? (c / kSrgbLinearScale)
                                  : std::pow((c + kSrgbCurveOffset) / kSrgbCurveScale, kSrgbGamma);
}

struct LinearRgb
{
    float r;
    float g;
    float b;
};

float Rgb24ChannelToLinear(std::uint32_t rgb, unsigned shift) noexcept
{
    return SrgbChannelToLinear(static_cast<float>((rgb >> shift) & kRgbChannelMask) /
                               kRgbChannelMax);
}

LinearRgb Rgb24ToLinear(std::uint32_t rgb) noexcept
{
    return {Rgb24ChannelToLinear(rgb, kRgbRedShift), Rgb24ChannelToLinear(rgb, kRgbGreenShift),
            Rgb24ChannelToLinear(rgb, 0U)};
}

constexpr std::size_t kFallbackPixelBytes = 4U;

SDL_GPUTexture* EnsureFallbackTex(SDL_GPUCommandBuffer* cmd, GPUTextureHandle& slot,
                                  const std::array<std::uint8_t, kFallbackPixelBytes>& pixel)
{
    if (slot)
    {
        return slot.Get();
    }
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    if (dev == nullptr)
    {
        return nullptr;
    }
    const SDL_GPUTextureCreateInfo info{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
        .width = 1U,
        .height = 1U,
        .layer_count_or_depth = 1U,
        .num_levels = 1U,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0U,
    };
    slot.Reset(dev, SDL_CreateGPUTexture(dev, &info));
    if (!slot)
    {
        return nullptr;
    }
    const SDL_GPUTransferBufferCreateInfo tinfo{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 4U, 0U};
    GPUTransferBufferHandle xfer(dev, SDL_CreateGPUTransferBuffer(dev, &tinfo));
    if (!xfer)
    {
        return slot.Get();
    }
    void* mapped = SDL_MapGPUTransferBuffer(dev, xfer.Get(), false);
    if (mapped != nullptr)
    {
        std::memcpy(mapped, pixel.data(), pixel.size());
        SDL_UnmapGPUTransferBuffer(dev, xfer.Get());
        if (const ScopedCopyPass copy{cmd}; copy)
        {
            const SDL_GPUTextureTransferInfo src{xfer.Get(), 0U, 1U, 1U};
            const SDL_GPUTextureRegion dst{slot.Get(), 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U};
            SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
        }
    }
    return slot.Get();
}

SDL_GPUTexture* EnsureNormalFallbackTex(SDL_GPUCommandBuffer* cmd)
{
    constexpr std::array<std::uint8_t, 4> kNeutral{128U, 128U, 217U, 0U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.normal_fallback_tex, kNeutral);
}

struct LightViewAnchor
{
    float x = kOffscreenCoord;
    float y = kOffscreenCoord;
};

constexpr int kSceneMinScreenX = -64;
constexpr int kSceneMaxScreenX = 384;
constexpr int kSceneMaxScreenY = 260;

constexpr bool ValidSceneScreenPos(int x, int y) noexcept
{
    return (x != 0 || y != 0) && x > kSceneMinScreenX && x < kSceneMaxScreenX && y > 0 &&
           y < kSceneMaxScreenY;
}

constexpr LightViewAnchor ProjectScreenToLightView(float sx, float sy, int wide_margin,
                                                   const PresentUbo& view_ubo) noexcept
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const int overscan_y = static_cast<int>(view_ubo.tex_h) % kPageHeight;
    return {
        .x = sx + static_cast<float>(wide_margin) - view_ubo.tex_w,
        .y = sy - static_cast<float>(overscan_y),
    };
}

LightViewAnchor ProjectDynamicLightToView(const RenderDynamicLight& l,
                                          const FieldEnvironment& field, int wide_margin,
                                          const PresentUbo& view_ubo) noexcept
{
    float sx = l.x;
    float sy = l.y;
    if (l.space == LightSpace::World)
    {
        sx -= field.cam_x;
        sy -= field.cam_y;
    }
    else if (l.space == LightSpace::Actor)
    {
        if (IsBattle(field.region) && (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U)
        {
            sx += static_cast<float>(field.active_actor_x);
            sy += static_cast<float>(field.active_actor_y);
        }
        else if (ValidSceneScreenPos(field.foot_x, field.foot_y))
        {
            sx += static_cast<float>(field.foot_x);
            sy += static_cast<float>(field.foot_y);
        }
    }
    return ProjectScreenToLightView(sx, sy, wide_margin, view_ubo);
}

LightSceneModUbo BuildLightSceneModUbo(const FieldEnvironment& field, int margin,
                                       const PresentUbo& view_ubo)
{
    LightSceneModUbo mod{};
    const auto lights = GetEffectiveDynamicLights();
    const float time_sec = static_cast<float>(field.frame) / 60.0F;
    const auto mat_g = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
    mod.header = {0.0F, mat_g.active ? mat_g.emissive_gain : 1.0F, time_sec, 0.0F};
    std::size_t out_idx = 0U;
    constexpr float kTwoPi = 6.28318530718F;
    for (const auto& l : lights)
    {
        if (out_idx >= kMaxDynamicLights)
        {
            break;
        }
        const LightViewAnchor pos = ProjectDynamicLightToView(l, field, margin, view_ubo);
        float flicker = 1.0F;
        if (l.flicker_amp > kFlickerEpsilon && l.flicker_hz > kFlickerEpsilon)
        {
            flicker = 1.0F + l.flicker_amp * std::sin(time_sec * l.flicker_hz * kTwoPi);
        }
        mod.pos_radius[out_idx] = {pos.x, pos.y, l.radius, std::max(0.0F, l.intensity * flicker)};
        const LinearRgb lin = Rgb24ToLinear(l.color_rgb);
        mod.color_pad[out_idx] = {lin.r, lin.g, lin.b, 0.0F};
        ++out_idx;
    }
    mod.header[0] = static_cast<float>(out_idx);
    return mod;
}

std::array<float, kVec4Count> PackMatProfile(const RenderMaterialProfile& m) noexcept
{
    if (!m.active)
    {
        return {kDefaultRoughness, 0.0F, 0.0F, 0.0F};
    }
    return {m.roughness, m.metallic, m.normal_strength, m.specular_strength};
}

struct CascadeQualitySpec
{
    int spacing;
    int levels;
    float refine_flag;
};

constexpr std::array<CascadeQualitySpec, 5> kCascadeQualitySpecs = {{
    {4, 4, 0.0F}, // 0: Off (unused)
    {4, 4, 0.0F}, // 1: Low
    {4, 5, 0.0F}, // 2: Medium
    {2, 5, 1.0F}, // 3: High
    {2, 6, 1.0F}, // 4: Ultra
}};

constexpr CascadeQualitySpec ResolveCascadeQuality(int quality) noexcept
{
    const int clamped = std::clamp(quality, 0, static_cast<int>(kCascadeQualitySpecs.size() - 1U));
    return kCascadeQualitySpecs[static_cast<std::size_t>(clamped)];
}

LightView MakeLightView(const PassSource& src, bool radiance, bool sources, SceneEnvironment region,
                        float fade, const RenderAtmosphereOverride& atmo)
{
    const auto& gpu = ActiveGPU();
    const int scale =
        static_cast<int>(WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale());
    const int margin = (WidePresentActive() || src.tex == gpu.motion_state.motion.target.Get())
                           ? 0
                           : (WideLogicalWidth() - kWideBaseWidth) / 2;
    const auto eff =
        ResolveEffectiveRenderFeatures({.radiance_cascades = gpu.present.radiance_cascades,
                                        .soft_shadows = gpu.present.soft_shadows},
                                       gpu.present.feature_caps);
    const CascadeQualitySpec spec = ResolveCascadeQuality(eff.radiance_cascades);
    const int spacing = spec.spacing;
    const SDL_Rect dst{0, 0, src.rect.w / scale, src.rect.h / scale};
    auto ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst,
                              radiance ? static_cast<float>(spacing) : 0.0F);
    const int origin_x = (src.rect.x / scale) + margin;
    const int origin_y = src.rect.y / scale;
    ubo.tex_w = static_cast<float>(origin_x);
    ubo.tex_h = static_cast<float>(origin_y);
    const float shadow_mul = atmo.shadow_strength.value_or(1.0F);
    const float rad_mul = atmo.radiance_gain.value_or(1.0F);
    const float reach_mul = atmo.radiance_reach.value_or(1.0F);
    const float base_shadow =
        eff.soft_shadows != 0
            ? static_cast<float>(gpu.present.light_controls.shadow_strength) * kPercent * fade
            : 0.0F;
    ubo.disp_h = base_shadow * shadow_mul;
    ubo.disp_w =
        static_cast<float>(gpu.present.light_controls.light_intensity) * kPercent * fade * rad_mul;
    ubo.pad = CompositeFlags(gpu, sources, region, eff.soft_shadows);
    constexpr float kBattleReach = 0.65F;
    const float reach =
        static_cast<float>(gpu.present.light_controls.light_reach) * kPercent * reach_mul;
    return {dst,
            ubo,
            spacing,
            spec.levels,
            IsBattle(region) ? reach * kBattleReach : reach,
            spec.refine_flag};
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
                      .pad = view.refine_flag};
}

SDL_GPUTexture* TraceCascades(SDL_GPUCommandBuffer* cmd, const LightView& view,
                              SDL_GPUTexture* scene, SDL_GPUTextureFormat light_fmt)
{
    constexpr int kBaseRays = 8;
    constexpr unsigned kMaxCascadeAtlasWidth = 4096U;
    constexpr int kSafeFallbackLevels = 5;
    const int width = (view.rect.w + view.spacing - 1) / view.spacing;
    const int height = (view.rect.h + view.spacing - 1) / view.spacing;
    int levels = view.levels;
    int align = 1 << (levels - 1);
    auto atlas_w = static_cast<unsigned>(((width + align - 1) / align) * align * (kBaseRays / 2));
    if (levels > kSafeFallbackLevels && atlas_w > kMaxCascadeAtlasWidth)
    {
        levels = kSafeFallbackLevels;
        align = 1 << (levels - 1);
        atlas_w = static_cast<unsigned>(((width + align - 1) / align) * align * (kBaseRays / 2));
    }
    SDL_GPUTexture* farther = scene;
    for (int level = levels - 1; level >= 0; --level)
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
        auto* sampler = ActiveGPU().res.linear_sampler.Get();
        const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {
            {{scene, sampler}, {farther, sampler}}};
        DrawFullscreenPassBindings(cmd, pipe, target, false, dst, inputs, ubo);
        farther = target;
    }
    return farther;
}

SDL_GPUTexture* GatherLighting(SDL_GPUCommandBuffer* cmd, const LightView& view,
                               SDL_GPUTexture* src, SDL_GPUTexture* mask,
                               const FieldEnvironment& field)
{
    if (view.ubo.preset == 0.0F)
    {
        return mask;
    }
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    auto& slot = PostPass(PostSlot::LightScene);
    auto* scene = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                   static_cast<unsigned>(view.rect.h), light_fmt);
    auto* pipe = EnsurePostPipeline(slot, kLightSceneSpv, kLightSceneSpvLen, light_fmt, 2U, 2U);
    if (!pipe || !scene)
    {
        return nullptr;
    }
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const LightSceneModUbo mod_ubo = BuildLightSceneModUbo(field, margin, view.ubo);
    auto* sampler = ActiveGPU().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {{{src, sampler}, {mask, sampler}}};
    DrawFullscreenPassUbos(cmd, pipe, scene, false, view.rect, inputs, &view.ubo,
                           static_cast<Uint32>(sizeof(view.ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)));
    return TraceCascades(cmd, view, scene, light_fmt);
}

bool CanLightScene(const PostPassResource& mask, int page_y)
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto& gpu = ActiveGPU();
    if (gpu.display_rgb24 || gpu.disp_x != 0 || gpu.disp_w != kWideBaseWidth ||
        gpu.disp_h != kPageHeight || (page_y != 0 && page_y != kPageHeight))
    {
        return false;
    }
    const auto page = static_cast<std::size_t>(page_y / kPageHeight);
    const bool active = gpu.LightingEnabled() ||
                        gpu.present.BattleRevealActiveFor(gpu.present.environment[page].region);
    return active && gpu.present.light_pages[page] && mask.target &&
           static_cast<int>(mask.target_w) == WideLogicalWidth();
}

SDL_GPUTexture* EnsureDepthFallbackTex(SDL_GPUCommandBuffer* cmd)
{
    constexpr std::array<std::uint8_t, 4> kZero{0U, 0U, 0U, 0U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.depth_fallback_tex, kZero);
}

SDL_GPUTexture* ResolveSceneDepthTex(SDL_GPUCommandBuffer* cmd, bool midpoint, std::size_t page,
                                     bool& has_depth)
{
    const auto& gpu = ActiveGPU();
    const bool page_ready = midpoint ? gpu.present.scene_depth_midpoint_pages[page]
                                     : gpu.present.scene_depth_pages[page];
    const PostSlot slot = midpoint ? PostSlot::SceneDepthMidpoint : PostSlot::SceneDepth;
    SDL_GPUTexture* tex = (gpu.targets.scene_depth_mrt_supported && page_ready)
                              ? PostPass(slot).target.Get()
                              : nullptr;
    has_depth = tex != nullptr;
    return has_depth ? tex : EnsureDepthFallbackTex(cmd);
}

float ReactiveWorldLightScalar(const GPUContext& gpu) noexcept
{
    return gpu.present.flash_reduction
               ? 0.0F
               : EffectIntensityScalar(gpu.present.light_controls.reactive_world_light);
}

struct DominantLightInfo
{
    float mx = kOffscreenCoord;
    float my = kOffscreenCoord;
    float radius = 0.0F;
    float strength = 0.0F;
    float r_lin = 1.0F;
    float g_lin = 1.0F;
    float b_lin = 1.0F;
};

DominantLightInfo ResolveDominantDynamicLight(const FieldEnvironment& field, int margin,
                                              const PresentUbo& view_ubo) noexcept
{
    DominantLightInfo best{};
    const auto lights = GetEffectiveDynamicLights();
    for (const auto& l : lights)
    {
        if (!l.enabled || l.intensity <= best.strength)
        {
            continue;
        }
        const LightViewAnchor pos = ProjectDynamicLightToView(l, field, margin, view_ubo);
        best.mx = pos.x;
        best.my = pos.y;
        best.radius = l.radius;
        best.strength = l.intensity;
        const LinearRgb lin = Rgb24ToLinear(l.color_rgb);
        best.r_lin = lin.r;
        best.g_lin = lin.g;
        best.b_lin = lin.b;
    }
    return best;
}

LightAoModUbo BuildLightAoModUbo(const GPUContext& gpu, const FieldEnvironment& field, float fade,
                                 bool has_depth, const RenderAtmosphereOverride& atmo,
                                 const PresentUbo& view_ubo)
{
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
            .light_shafts = gpu.present.light_controls.light_shafts,
        },
        gpu.present.feature_caps);
    const float ao_mul = AmbientOcclusionStrengthScalar(eff.ambient_occlusion);
    const float ao_rad = AmbientOcclusionRadiusScalar(eff.ambient_occlusion);
    const float shaft_mul = EffectIntensityScalar(eff.light_shafts);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const DominantLightInfo dom = ResolveDominantDynamicLight(field, margin, view_ubo);
    const float shadow_map_str =
        EffectIntensityScalar(gpu.present.light_controls.shadow_maps) * fade;
    const LightAoModUbo mod_ubo{
        .mod_params = {atmo.ao_strength.value_or(1.0F) * ao_mul,
                       atmo.shaft_strength.value_or(1.0F) * shaft_mul,
                       atmo.sun_azimuth.value_or(0.0F), atmo.sun_azimuth.has_value() ? 1.0F : 0.0F},
        .shadow_params = {atmo.shadow_strength.value_or(1.0F), atmo.shadow_softness.value_or(1.0F),
                          ao_rad, ReactiveWorldLightScalar(gpu)},
        .shadow_map_params = {shadow_map_str, has_depth ? 1.0F : 0.0F, dom.mx, dom.my},
        .dom_light_params = {dom.radius, dom.strength, IsBattle(field.region) ? 1.0F : 0.0F,
                             static_cast<float>(
                                 gpu.present.light_controls.experimental_shadow_mode)},
    };
    return mod_ubo;
}

SDL_GPUTexture* GatherAoShadow(SDL_GPUCommandBuffer* cmd, const LightView& view,
                               SDL_GPUTexture* src, SDL_GPUTexture* mask, SDL_GPUTexture* light,
                               SDL_GPUTexture* depth_tex, bool has_depth,
                               const FieldEnvironment& field, float sun_phase, float fade,
                               const RenderAtmosphereOverride& atmo)
{
    auto& slot = PostPass(PostSlot::LightAo);
    auto* target = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                    static_cast<unsigned>(view.rect.h));
    constexpr unsigned kAoSamplers = 4U;
    auto* pipe = EnsurePostPipeline(slot, kLightAoSpv, kLightAoSpvLen, kPostFmt, kAoSamplers, 2U);
    if (!pipe || !target || !depth_tex)
    {
        return nullptr;
    }
    auto* sampler = ActiveGPU().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, 4> inputs = {
        {{src, sampler},
         {mask, sampler},
         {light, ActiveGPU().res.linear_sampler.Get()},
         {depth_tex, sampler}}};
    const FieldUbo ubo{
        .base = view.ubo,
        .extra_x = sun_phase,
        .extra_y = field.cam_yaw,
        .extra_z = static_cast<float>(field.frame),
        .extra_w = fade,
    };
    const LightAoModUbo mod_ubo =
        BuildLightAoModUbo(ActiveGPU(), field, fade, has_depth, atmo, view.ubo);
    DrawFullscreenPassUbos(cmd, pipe, target, false, view.rect, inputs, &ubo,
                           static_cast<Uint32>(sizeof(ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)));
    return target;
}

SDL_Rect LiveCappedPostRect(const GPUContext& gpu, const SDL_Rect& src) noexcept
{
    if (gpu.res.headless_mode || !gpu.res.window_claim || gpu.present.last_dst_rect.w <= 0 ||
        gpu.present.last_dst_rect.h <= 0)
    {
        return {0, 0, src.w, src.h};
    }
    return {0, 0, std::min(src.w, gpu.present.last_dst_rect.w),
            std::min(src.h, gpu.present.last_dst_rect.h)};
}

constexpr float WeatherWetness(int weather) noexcept
{
    constexpr int kRainMode = 2;
    constexpr int kStormMode = 5;
    constexpr float kStormWetness = 0.85F;
    constexpr float kRainWetness = 0.55F;
    if (weather == kStormMode)
    {
        return kStormWetness;
    }
    return weather == kRainMode ? kRainWetness : 0.0F;
}

void FillEyeCandyUboFields(LightCompositeModUbo& ubo, const GPUContext& gpu,
                           const FieldEnvironment& field, float fade) noexcept
{
    constexpr float kEyeCandyFrameTimeScale = 0.05F;
    const auto& lc = gpu.present.light_controls;
    const bool muted = gpu.present.flash_reduction;
    constexpr std::size_t kTransitionPolishSlot = 2U;
    constexpr std::size_t kSceneFadeSlot = 3U;
    ubo.depth_wet_params[kTransitionPolishSlot] =
        EffectIntensityScalar(gpu.present.post_effects.transition_polish);
    ubo.depth_wet_params[kSceneFadeSlot] = std::clamp(fade, 0.0F, 1.0F);
    ubo.eye_candy_params = {EffectIntensityScalar(lc.contact_shadows),
                            EffectIntensityScalar(lc.pbr_micro_relief),
                            EffectIntensityScalar(lc.dynamic_caustics),
                            muted ? 0.0F : EffectIntensityScalar(lc.spell_impact_fx)};
    ubo.eye_candy_time = {static_cast<float>(field.frame) * kEyeCandyFrameTimeScale,
                          field.region == SceneWater ? 1.0F : 0.0F,
                          IsBattle(field.region) ? 1.0F : 0.0F, muted ? 1.0F : 0.0F};
    ubo.yoshikawa_params = {EffectIntensityScalar(lc.sprite_lighting),
                            muted ? 0.0F : EffectIntensityScalar(lc.spell_geometry_polish),
                            EffectIntensityScalar(lc.gi_bounce),
                            muted ? 0.0F : EffectIntensityScalar(lc.character_micro_fx)};
}

void FillAuraSlot(const BattleCombatantVisual& c, int margin, const PresentUbo& view_ubo,
                  float aura_scalar, std::array<float, kVec4Count>& out_pos,
                  std::array<float, kVec4Count>& out_col) noexcept
{
    const CombatantAuraSignature sig = ResolveCombatantAuraSignature(c);
    const std::uint32_t rgb = sig.pigment.start_rgb;
    const LightViewAnchor pos = ProjectScreenToLightView(
        static_cast<float>(c.screen_x), static_cast<float>(c.screen_y), margin, view_ubo);
    out_pos = {pos.x, pos.y, sig.shader_kind, aura_scalar};
    const LinearRgb lin = Rgb24ToLinear(rgb);
    out_col = {lin.r, lin.g, lin.b, sig.beam_strength};
}

int AuraPriority(const BattleCombatantVisual& c) noexcept
{
    return ResolveCombatantAuraSignature(c).priority;
}

float ResolveRetailElementHint(std::uint16_t em) noexcept
{
    return ResolveElementalSignature(em).shader_element_hint;
}

constexpr int kCombatantFootRaise = 16;
constexpr float kBattleSplitMinDistSq = 16.0F;
constexpr float kMidpointScale = 0.5F;
constexpr float kRegularRoleMode = 1.0F;
constexpr float kBossRoleMode = 2.0F;
constexpr float kMinImpactProgress = 0.001F;
constexpr float kMinImpactDuration = 0.001F;
constexpr float kAuraVisibleMin = 0.001F;
constexpr float kExperimentalAuraStrength = 0.72F;
constexpr int kExperimentalAuraMinMode = 2;

struct BattleSplit
{
    float role_mode = 0.0F;
    float theta = 0.0F;
    float proj = kNoSplitProjection;
};

struct CentroidAccum
{
    float sum_x = 0.0F;
    float sum_y = 0.0F;
    int count = 0;

    void Add(float x, float y) noexcept
    {
        sum_x += x;
        sum_y += y;
        ++count;
    }

    [[nodiscard]] float MeanX() const noexcept { return sum_x / static_cast<float>(count); }

    [[nodiscard]] float MeanY() const noexcept { return sum_y / static_cast<float>(count); }
};

// Axis between the party and enemy centroids, used by the battle style split shading.
BattleSplit ComputeBattleSplit(const FieldEnvironment& field, int margin,
                               const PresentUbo& view_ubo) noexcept
{
    BattleSplit split{};
    split.role_mode =
        (field.battle_visual_flags & SceneBattleVisBoss) != 0U ? kBossRoleMode : kRegularRoleMode;
    CentroidAccum party;
    CentroidAccum enemy;
    const auto count = std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const BattleCombatantVisual& c = field.combatants[i];
        const LightViewAnchor pos = ProjectScreenToLightView(
            static_cast<float>(c.screen_x), static_cast<float>(c.screen_y - kCombatantFootRaise),
            margin, view_ubo);
        if ((c.form_or_stat_hint & SceneCombatantEnemyFlag) != 0U)
        {
            enemy.Add(pos.x, pos.y);
        }
        else
        {
            party.Add(pos.x, pos.y);
        }
    }
    if (party.count > 0 && enemy.count > 0)
    {
        const float party_cx = party.MeanX();
        const float party_cy = party.MeanY();
        const float enemy_cx = enemy.MeanX();
        const float enemy_cy = enemy.MeanY();
        const float dx = enemy_cx - party_cx;
        const float dy = enemy_cy - party_cy;
        if ((dx * dx) + (dy * dy) > kBattleSplitMinDistSq)
        {
            split.theta = std::atan2(dy, dx);
            split.proj = kMidpointScale * ((party_cx + enemy_cx) * std::cos(split.theta) +
                                           (party_cy + enemy_cy) * std::sin(split.theta));
        }
    }
    return split;
}

std::array<float, kVec4Count> BattleFocusPositions(const FieldEnvironment& field, int margin,
                                                   const PresentUbo& view_ubo) noexcept
{
    const bool has_active = (field.battle_visual_flags & SceneBattleVisActiveActor) != 0U;
    const bool has_target = (field.battle_visual_flags & SceneBattleVisTargetActor) != 0U;
    const LightViewAnchor active =
        has_active
            ? ProjectScreenToLightView(static_cast<float>(field.active_actor_x),
                                       static_cast<float>(field.active_actor_y), margin, view_ubo)
            : LightViewAnchor{};
    const LightViewAnchor target =
        has_target
            ? ProjectScreenToLightView(static_cast<float>(field.target_actor_x),
                                       static_cast<float>(field.target_actor_y), margin, view_ubo)
            : LightViewAnchor{};
    return {active.x, active.y, target.x, target.y};
}

void FillBattleImpactFields(LightCompositeModUbo& ubo, int margin,
                            const PresentUbo& view_ubo) noexcept
{
    ActiveBattleImpactPulse best{};
    if (QueryPeakBattleImpactPulse(best) && best.duration_sec > kMinImpactDuration)
    {
        const float prog =
            std::clamp(best.elapsed_sec / best.duration_sec, kMinImpactProgress, 1.0F);
        const LinearRgb lin = Rgb24ToLinear(best.color_rgb);
        const LightViewAnchor pos =
            ProjectScreenToLightView(best.screen_x, best.screen_y, margin, view_ubo);
        ubo.battle_impact_pos = {pos.x, pos.y, best.radius, best.shockwave ? -prog : prog};
        ubo.battle_impact_color = {lin.r, lin.g, lin.b, best.intensity};
    }
}

bool WantsAuraAnchors(const FieldEnvironment& field, float aura_scalar, int aura_mode) noexcept
{
    return field.region != SceneMap && field.combatant_count > 0U &&
           (aura_scalar > kAuraVisibleMin || aura_mode >= kExperimentalAuraMinMode);
}

// Picks the two highest priority combatants and writes their aura anchors.
void FillAuraAnchors(LightCompositeModUbo& ubo, const FieldEnvironment& field, int margin,
                     const PresentUbo& view_ubo, float aura_scalar) noexcept
{
    const float eff_aura = aura_scalar > kAuraVisibleMin ? aura_scalar : kExperimentalAuraStrength;
    int best_idx0 = -1;
    int best_pri0 = 0;
    int best_idx1 = -1;
    int best_pri1 = 0;
    const auto count = std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const int pri = AuraPriority(field.combatants[i]);
        if (pri > best_pri0)
        {
            best_pri1 = best_pri0;
            best_idx1 = best_idx0;
            best_pri0 = pri;
            best_idx0 = static_cast<int>(i);
        }
        else if (pri > best_pri1)
        {
            best_pri1 = pri;
            best_idx1 = static_cast<int>(i);
        }
    }
    if (best_idx0 >= 0)
    {
        FillAuraSlot(field.combatants[static_cast<std::size_t>(best_idx0)], margin, view_ubo,
                     eff_aura, ubo.aura_anchor0_pos, ubo.aura_anchor0_col);
    }
    if (best_idx1 >= 0)
    {
        FillAuraSlot(field.combatants[static_cast<std::size_t>(best_idx1)], margin, view_ubo,
                     eff_aura, ubo.aura_anchor1_pos, ubo.aura_anchor1_col);
    }
}

void FillBattleModernUboFields(LightCompositeModUbo& ubo, const GPUContext& gpu,
                               const FieldEnvironment& field, const PresentUbo& view_ubo) noexcept
{
    const auto& lc = gpu.present.light_controls;
    const bool muted = gpu.present.flash_reduction;
    const float aura_scalar = EffectIntensityScalar(gpu.present.field_effects.status_aura_fx);
    ubo.modern_params = {EffectIntensityScalar(lc.pbr_shading),
                         EffectIntensityScalar(lc.shadow_maps),
                         EffectIntensityScalar(lc.battle_modern_fx), aura_scalar};
    ubo.exp_mode_params = {static_cast<float>(lc.experimental_pbr_mode),
                           static_cast<float>(lc.experimental_shadow_mode),
                           static_cast<float>(lc.experimental_spell_aura_mode),
                           ResolveRetailElementHint(field.active_element_mask)};
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool battle = IsBattle(field.region);
    const BattleSplit split = battle ? ComputeBattleSplit(field, margin, view_ubo) : BattleSplit{};
    ubo.style_control_params = {EffectIntensityScalar(lc.yoshikawa_style), split.role_mode,
                                split.theta, split.proj};
    if (battle)
    {
        ubo.battle_focus_pos = BattleFocusPositions(field, margin, view_ubo);
    }
    else if (ValidSceneScreenPos(field.foot_x, field.foot_y))
    {
        constexpr int kFieldFocusLift = 12;
        const LightViewAnchor leader = ProjectScreenToLightView(
            static_cast<float>(field.foot_x), static_cast<float>(field.foot_y - kFieldFocusLift),
            margin, view_ubo);
        ubo.battle_focus_pos = {leader.x, leader.y, kOffscreenCoord, kOffscreenCoord};
    }
    if (!muted)
    {
        FillBattleImpactFields(ubo, margin, view_ubo);
    }
    const DominantLightInfo dom = ResolveDominantDynamicLight(field, margin, view_ubo);
    const bool spell_dim =
        !muted && battle && (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    ubo.direct_light_pos = {dom.mx, dom.my, dom.radius, spell_dim ? 1.0F : 0.0F};
    ubo.direct_light_color = {dom.r_lin, dom.g_lin, dom.b_lin, dom.strength};
    if (WantsAuraAnchors(field, aura_scalar, lc.experimental_spell_aura_mode))
    {
        FillAuraAnchors(ubo, field, margin, view_ubo, aura_scalar);
    }
}

LightCompositeModUbo BuildLightCompositeModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                               float sun_phase, float fade, bool has_mat_buf,
                                               bool has_depth, const RenderAtmosphereOverride& atmo,
                                               const PresentUbo& view_ubo)
{
    constexpr float kTwoPi = 6.28318530718F;
    const float sun_az = atmo.sun_azimuth.value_or(sun_phase >= 0.0F ? sun_phase * kTwoPi : 0.95F);
    const auto m_ground = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
    const auto m_actor = ResolveRenderMaterialForClass(MaterialSurfaceClass::Actor);
    const auto m_raised = ResolveRenderMaterialForClass(MaterialSurfaceClass::Raised);
    const float hdr_headroom = HdrHeadroom(gpu.present.hdr, gpu.present.active_hdr_mode);
    const float emissive_gain = m_ground.active ? m_ground.emissive_gain : 1.0F;
    constexpr float kSurfaceSheenDefault = 0.36F;
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
            .light_shafts = gpu.present.light_controls.light_shafts,
            .surface_sheen = gpu.present.field_effects.surface_sheen,
        },
        gpu.present.feature_caps);
    const float rim_mul = EffectIntensityScalar(eff.rim_lighting);
    const float ao_mul = AmbientOcclusionStrengthScalar(eff.ambient_occlusion);
    const float weather_wet =
        WeatherWetness(atmo.weather.value_or(gpu.present.field_effects.weather));
    const float sheen_wet = kSurfaceSheenDefault * EffectIntensityScalar(eff.surface_sheen);
    const float wetness = eff.surface_sheen != 0 ? std::max(weather_wet, sheen_wet) : weather_wet;
    LightCompositeModUbo ubo{
        .mat_ground = PackMatProfile(m_ground),
        .mat_actor = PackMatProfile(m_actor),
        .mat_raised = PackMatProfile(m_raised),
        .gain_rim_ao = {atmo.rim_strength.value_or(1.0F) * rim_mul,
                        atmo.ao_strength.value_or(1.0F) * ao_mul, emissive_gain,
                        HasRenderMaterialOverrides() ? 1.0F : 0.0F},
        .sun_dir_pad = {std::cos(sun_az), std::sin(sun_az), has_mat_buf ? 1.0F : 0.0F,
                        ReactiveWorldLightScalar(gpu)},
        .hdr_shadow_params = {hdr_headroom, atmo.shadow_strength.value_or(1.0F),
                              atmo.shadow_softness.value_or(1.0F), emissive_gain},
        .depth_wet_params = {wetness, has_depth ? 1.0F : 0.0F, 0.0F, 0.0F},
    };
    FillEyeCandyUboFields(ubo, gpu, field, fade);
    FillBattleModernUboFields(ubo, gpu, field, view_ubo);
    return ubo;
}

SDL_GPUTexture* ResolveMaterialNormalTex(SDL_GPUCommandBuffer* cmd, const GPUContext& gpu,
                                         bool midpoint, std::size_t page, bool& has_mat_buf)
{
    const PostSlot mat_slot =
        midpoint ? PostSlot::MaterialNormalMidpoint : PostSlot::MaterialNormal;
    SDL_GPUTexture* mat_tex =
        gpu.present.material_normal_pages[page] ? PostPass(mat_slot).target.Get() : nullptr;
    has_mat_buf = mat_tex != nullptr;
    return mat_tex != nullptr ? mat_tex : EnsureNormalFallbackTex(cmd);
}

void CompositeLighting(SDL_GPUCommandBuffer* cmd, PassSource& src, const LightView& view,
                       SDL_GPUTexture* mask, const FieldEnvironment& field, bool midpoint,
                       std::size_t page, float sun_phase, float fade,
                       const RenderAtmosphereOverride& atmo)
{
    auto* light = GatherLighting(cmd, view, src.tex, mask, field);
    if (!light)
    {
        return;
    }
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    auto* gather = GatherAoShadow(cmd, view, src.tex, mask, light, depth_tex, has_depth, field,
                                  sun_phase, fade, atmo);
    auto& slot = PostPass(PostSlot::LightComposite);
    const auto& gpu = ActiveGPU();
    const SDL_Rect capped = LiveCappedPostRect(gpu, src.rect);
    const auto w = static_cast<unsigned>(capped.w);
    const auto h = static_cast<unsigned>(capped.h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto* target = EnsurePostTarget(slot, w, h, post_fmt);
    constexpr unsigned kCompositeSamplers = 6U;
    auto* pipe = EnsurePostPipeline(slot, kLightCompositeSpv, kLightCompositeSpvLen, post_fmt,
                                    kCompositeSamplers, 2U);
    bool has_mat_buf = false;
    SDL_GPUTexture* mat_tex = ResolveMaterialNormalTex(cmd, gpu, midpoint, page, has_mat_buf);
    if (!gather || !pipe || !target || !mat_tex || !depth_tex)
    {
        return;
    }
    auto* sampler = gpu.res.sampler.Get();
    auto* linear = gpu.res.linear_sampler.Get();
    auto* scene_sampler = (capped.w < src.rect.w || capped.h < src.rect.h) ? linear : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 6> inputs = {{{src.tex, scene_sampler},
                                                                 {mask, sampler},
                                                                 {light, linear},
                                                                 {gather, linear},
                                                                 {mat_tex, sampler},
                                                                 {depth_tex, sampler}}};
    const LightCompositeModUbo mod_ubo = BuildLightCompositeModUbo(
        gpu, field, sun_phase, fade, has_mat_buf, has_depth, atmo, view.ubo);
    DrawFullscreenPassUbos(cmd, pipe, target, false, capped, inputs, &view.ubo,
                           static_cast<Uint32>(sizeof(view.ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)));
    src = {target, capped, w, h};
}

int ApplyBoolOverride(int base_level, std::optional<bool> override_val) noexcept
{
    if (!override_val.has_value())
    {
        return base_level;
    }
    if (!*override_val)
    {
        return 0;
    }
    return base_level != 0 ? base_level : kDefaultEnabledIntensity;
}

FieldEffects ResolveFieldEffects(const FieldEffects& base, const RenderAtmosphereOverride& atmo)
{
    FieldEffects eff = base;
    if (atmo.builtin_only)
    {
        if (base.weather == 0 && atmo.weather.has_value())
        {
            eff.weather = *atmo.weather;
        }
        if (base.color_grade == 0 && atmo.color_grade.has_value())
        {
            eff.color_grade = *atmo.color_grade;
        }
    }
    else
    {
        eff.weather = atmo.weather.value_or(eff.weather);
        eff.color_grade = atmo.color_grade.value_or(eff.color_grade);
    }
    eff.ambient_particles = ApplyBoolOverride(eff.ambient_particles, atmo.ambient_particles);
    eff.environment_light = atmo.environment_light.value_or(eff.environment_light);
    eff.water_effects = ApplyBoolOverride(eff.water_effects, atmo.water_effects);
    eff.mist = ApplyBoolOverride(eff.mist, atmo.mist);
    eff.scene_detail = ApplyBoolOverride(eff.scene_detail, atmo.scene_detail);
    return eff;
}

constexpr int ResolveTimeVariant(int day_night_cycle) noexcept
{
    constexpr int kBlueHourMode = 8;
    constexpr int kOvercastMode = 9;
    constexpr int kBloodMoonMode = 10;
    constexpr int kBlueHourVariant = 1;
    constexpr int kOvercastVariant = 2;
    constexpr int kBloodMoonVariant = 3;
    if (day_night_cycle == kBlueHourMode)
    {
        return kBlueHourVariant;
    }
    if (day_night_cycle == kOvercastMode)
    {
        return kOvercastVariant;
    }
    return day_night_cycle == kBloodMoonMode ? kBloodMoonVariant : 0;
}

FieldModUbo BuildFieldModUbo(const GPUContext& gpu, const FieldEffects& eff,
                             const RenderAtmosphereOverride& atmo,
                             const RenderMaterialProfile& mat_g, bool has_tint, float refl_strength,
                             bool has_depth)
{
    constexpr unsigned kRedShift = 16U;
    constexpr unsigned kGreenShift = 8U;
    constexpr std::uint32_t kByteMask = 0xFFU;
    constexpr float kByteMaxF = 255.0F;
    constexpr float kDefaultDepthFogScale = 0.45F;
    constexpr float kBuiltinDepthFogDensity = 0.14F;
    constexpr int kDefaultReflectionZoneMask = 3;
    const int time_variant = ResolveTimeVariant(eff.day_night_cycle);
    const std::uint32_t fog_rgb = atmo.fog_color.value_or(0xA8B8CCU);
    const float fog_density = atmo.fog_density.value_or(
        eff.depth_fog != 0 ? kBuiltinDepthFogDensity * EffectIntensityScalar(eff.depth_fog) : 0.0F);
    const std::uint32_t tint_rgb = has_tint ? mat_g.albedo_tint : 0xFFFFFFU;
    return {
        .fog_params = {static_cast<float>((fog_rgb >> kRedShift) & kByteMask) / kByteMaxF,
                       static_cast<float>((fog_rgb >> kGreenShift) & kByteMask) / kByteMaxF,
                       static_cast<float>(fog_rgb & kByteMask) / kByteMaxF, fog_density},
        .tint_params = {static_cast<float>((tint_rgb >> kRedShift) & kByteMask) / kByteMaxF,
                        static_cast<float>((tint_rgb >> kGreenShift) & kByteMask) / kByteMaxF,
                        static_cast<float>(tint_rgb & kByteMask) / kByteMaxF,
                        EffectIntensityScalar(eff.footstep_particles)},
        .reflect_params = {refl_strength, atmo.reflection_ripple.value_or(1.0F),
                           static_cast<float>(
                               atmo.reflection_zone_mask.value_or(kDefaultReflectionZoneMask)),
                           gpu.present.HdrActive() ? 1.0F : 0.0F},
        .style_params = {static_cast<float>(eff.weather), static_cast<float>(eff.color_grade),
                         static_cast<float>(time_variant),
                         has_depth ? kDefaultDepthFogScale : 0.0F},
        .fx_scale = {EffectIntensityScalar(eff.mist), EffectIntensityScalar(eff.scene_detail),
                     EffectIntensityScalar(eff.water_effects),
                     EffectIntensityScalar(eff.ambient_particles)},
    };
}

FieldEffects ResolveGatedFieldEffects(const GPUContext& gpu,
                                      const RenderAtmosphereOverride& atmo) noexcept
{
    FieldEffects eff = ResolveFieldEffects(gpu.present.field_effects, atmo);
    const auto gated = ResolveEffectiveRenderFeatures(
        {.depth_fog = eff.depth_fog, .surface_sheen = eff.surface_sheen}, gpu.present.feature_caps);
    eff.depth_fog = gated.depth_fog;
    eff.surface_sheen = gated.surface_sheen;
    return eff;
}

struct FieldEffectFlags
{
    unsigned flags = 0U;
    float sun_phase = -1.0F;
    float refl_strength = 0.0F;
    bool has_tint = false;
    bool active = false;
    RenderMaterialProfile mat_g{};
};

FieldEffectFlags ResolveFieldEffectFlags(const FieldEnvironment& field, const FieldEffects& eff,
                                         float sun_phase, const RenderAtmosphereOverride& atmo)
{
    constexpr unsigned kDaylightFlag = 1U << 16U;
    constexpr std::uint32_t kWhiteAlbedoTint = 0x00FFFFFFU;
    FieldEffectFlags out{};
    out.flags = EnvironmentFlags(field, eff);
    if (atmo.day_phase.has_value() && sun_phase >= 0.0F)
    {
        out.flags |= kDaylightFlag | static_cast<unsigned>(field.region);
    }
    out.sun_phase = ((out.flags & kDaylightFlag) != 0U) ? sun_phase : -1.0F;
    const bool has_fog =
        (atmo.fog_density.has_value() && *atmo.fog_density > 0.001F) || eff.depth_fog != 0;
    out.refl_strength = atmo.reflection_strength.value_or(0.0F);
    const bool has_reflection =
        out.refl_strength > 0.001F && atmo.reflection_zone_mask.value_or(3) > 0;
    out.mat_g = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
    out.has_tint = out.mat_g.active && out.mat_g.albedo_tint != kWhiteAlbedoTint;
    out.active = (out.flags != 0U) || has_fog || out.has_tint || has_reflection;
    return out;
}

void RunFieldEffects(SDL_GPUCommandBuffer* cmd, PassSource& src, PresentUbo ubo,
                     SDL_GPUTexture* mask, bool midpoint, std::size_t page,
                     const FieldEnvironment& field, float sun_phase,
                     const RenderAtmosphereOverride& atmo)
{
    const auto& gpu = ActiveGPU();
    const FieldEffects eff = ResolveGatedFieldEffects(gpu, atmo);
    const FieldEffectFlags state = ResolveFieldEffectFlags(field, eff, sun_phase, atmo);
    if (!state.active)
    {
        return;
    }
    auto& slot = PostPass(PostSlot::FieldEffects);
    const SDL_Rect capped = LiveCappedPostRect(gpu, src.rect);
    const auto w = static_cast<unsigned>(capped.w);
    const auto h = static_cast<unsigned>(capped.h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto* target = EnsurePostTarget(slot, w, h, post_fmt);
    constexpr unsigned kFieldEffectsSamplers = 3U;
    auto* pipe = EnsurePostPipeline(slot, kFieldEffectsSpv, kFieldEffectsSpvLen, post_fmt,
                                    kFieldEffectsSamplers, 2U);
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    if (!target || !pipe || !depth_tex)
    {
        return;
    }
    ubo.src_x = static_cast<float>(src.rect.x);
    ubo.src_y = static_cast<float>(src.rect.y);
    ubo.src_w = static_cast<float>(src.rect.w);
    ubo.src_h = static_cast<float>(src.rect.h);
    constexpr unsigned kFootstepFlag = 128U;
    const bool valid_foot = ValidSceneScreenPos(field.foot_x, field.foot_y);
    ubo.preset = static_cast<float>(valid_foot ? state.flags : (state.flags & ~kFootstepFlag));
    ubo.disp_h = static_cast<float>(field.frame);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const LightViewAnchor foot =
        valid_foot ? ProjectScreenToLightView(static_cast<float>(field.foot_x),
                                              static_cast<float>(field.foot_y), margin, ubo)
                   : LightViewAnchor{};
    ubo.disp_w = foot.x;
    ubo.pad = foot.y;
    const FieldUbo field_ubo{ubo, field.cam_x, field.cam_y, field.cam_yaw, state.sun_phase};
    const FieldModUbo mod_ubo = BuildFieldModUbo(gpu, eff, atmo, state.mat_g, state.has_tint,
                                                 state.refl_strength, has_depth);
    auto* sampler = gpu.res.sampler.Get();
    auto* scene_sampler =
        (capped.w < src.rect.w || capped.h < src.rect.h) ? gpu.res.linear_sampler.Get() : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 3> inputs = {
        {{src.tex, scene_sampler}, {mask, sampler}, {depth_tex, sampler}}};
    DrawFullscreenPassUbos(cmd, pipe, target, false, capped, inputs, &field_ubo,
                           static_cast<Uint32>(sizeof(field_ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)));
    src = {target, capped, w, h};
}

float EaseSceneFade(float t, int transition_polish) noexcept
{
    constexpr float kHermiteA = 3.0F;
    constexpr float kHermiteB = 2.0F;
    if (transition_polish > 0)
    {
        return t * t * (kHermiteA - (kHermiteB * t));
    }
    return t;
}

float UpdateSceneFade(GPUContext& gpu, SceneEnvironment region) noexcept
{
    const std::uint64_t tick = CurrentVideoTick();
    constexpr std::uint64_t kMaxFadeGap = 60U;
    constexpr float kFadePerTick = 0.125F;
    constexpr float kPolishFadePerTick = 0.095F;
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
        const bool crossed = prev_out != cur_out && dt <= kMaxFadeGap;
        const float rate =
            gpu.present.post_effects.transition_polish > 0 ? kPolishFadePerTick : kFadePerTick;
        gpu.present.scene_fade =
            crossed ? std::min(gpu.present.scene_fade, kTransitionFadeFloor)
                    : std::min(1.0F, gpu.present.scene_fade + (static_cast<float>(dt) * rate));
        gpu.present.scene_fade_tick = tick;
        gpu.present.scene_fade_region = region;
    }
    else if (tick < gpu.present.scene_fade_tick)
    {
        gpu.present.scene_fade = 1.0F;
        gpu.present.scene_fade_tick = tick;
        gpu.present.scene_fade_region = region;
    }
    return EaseSceneFade(gpu.present.scene_fade, gpu.present.post_effects.transition_polish);
}

void RunBattleOcclusionReveal(SDL_GPUCommandBuffer* cmd, PassSource& src, const LightView& view,
                              SDL_GPUTexture* mask, bool midpoint, std::size_t page,
                              BattleOcclusionMode mode)
{
    auto& gpu = ActiveGPU();
    const bool has_actor_page = midpoint ? gpu.present.battle_reveal_midpoint_pages[page]
                                         : gpu.present.battle_reveal_pages[page];
    if (mode == BattleOcclusionMode::Off || !has_actor_page)
    {
        return;
    }
    const auto& actor_slot =
        PostPass(midpoint ? PostSlot::BattleActorMidpoint : PostSlot::BattleActor);
    if (!actor_slot.target)
    {
        return;
    }
    auto& slot = PostPass(PostSlot::BattleReveal);
    const SDL_Rect capped = LiveCappedPostRect(gpu, src.rect);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto* dst = EnsurePostTarget(slot, static_cast<unsigned>(capped.w),
                                 static_cast<unsigned>(capped.h), post_fmt);
    constexpr Uint32 kBattleRevealSamplers = 3U;
    auto* pipe = EnsurePostPipeline(slot, kBattleRevealSpv, kBattleRevealSpvLen, post_fmt,
                                    kBattleRevealSamplers);
    if (dst == nullptr || pipe == nullptr)
    {
        return;
    }
    auto* sampler = gpu.res.sampler.Get();
    auto* linear_sampler = gpu.res.linear_sampler.Get();
    auto* scene_sampler =
        (capped.w < src.rect.w || capped.h < src.rect.h) ? linear_sampler : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 3> inputs = {
        {{src.tex, scene_sampler}, {mask, sampler}, {actor_slot.target.Get(), linear_sampler}}};
    PresentUbo ubo = view.ubo;
    ubo.src_x = static_cast<float>(src.rect.x);
    ubo.src_y = static_cast<float>(src.rect.y);
    ubo.src_w = static_cast<float>(src.rect.w);
    ubo.src_h = static_cast<float>(src.rect.h);
    ubo.preset = static_cast<float>(mode);
    ubo.disp_h = EffectIntensityScalar(gpu.present.light_controls.yoshikawa_style);
    ubo.disp_w = (gpu.present.environment[page].battle_visual_flags & SceneBattleVisBoss) != 0U
                     ? 1.0F
                     : 0.0F;
    ubo.pad = gpu.present.HdrActive() ? 1.0F : 0.0F;
    DrawFullscreenPassBindings(cmd, pipe, dst, false, capped, inputs, ubo);
    src.tex = dst;
    src.tex_w = static_cast<unsigned>(capped.w);
    src.tex_h = static_cast<unsigned>(capped.h);
    src.rect = capped;
}

struct LayerCompositeUbo
{
    std::array<float, kVec4Count> src_rect{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> layer_uv_rect{0.0F, 0.0F, 1.0F, 1.0F};
    std::array<float, 2> tex_size{1.0F, 1.0F};
    std::array<float, 2> flags{0.0F, 0.0F};
    std::array<float, kVec4Count> mode_info{0.0F, 0.0F, 0.0F, 0.0F};
};

static_assert(sizeof(LayerCompositeUbo) == kLayerCompositeUboBytes);

struct WeatherParticleUbo
{
    float view_w = 1.0F;
    float view_h = 1.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

static_assert(sizeof(WeatherParticleUbo) == kWeatherParticleUboBytes);

std::array<WeatherParticleVertex, kMaxWeatherParticles * kVerticesPerWeatherParticle>
    s_weather_vertices{};
std::uint64_t s_last_weather_tick = 0U;
Uint64 s_last_weather_ns = 0U;

void StepWeatherForCurrentTick(GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const int logical_w = WidePresentActive() ? WideLogicalWidth() : kWideBaseWidth;
    SetWeatherLogicalViewWidth(static_cast<float>(logical_w));
    SetActiveVisualViewportWidth(logical_w);
    if (IsWeatherVanillaDisabled())
    {
        return;
    }
    const std::uint64_t tick = CurrentVideoTick();
    if (tick == s_last_weather_tick)
    {
        return;
    }
    const Uint64 now_ns = SDL_GetTicksNS();
    float dt_sec = kDefaultWeatherDtSec;
    if (s_last_weather_ns != 0U && now_ns > s_last_weather_ns)
    {
        const double raw_dt = static_cast<double>(now_ns - s_last_weather_ns) / 1.0e9;
        dt_sec = static_cast<float>(std::clamp(raw_dt, 0.0, kMaxWeatherStepSec));
    }
    s_last_weather_tick = tick;
    s_last_weather_ns = now_ns;

    float cam_dx_norm = 0.0F;
    float cam_dy_norm = 0.0F;
    constexpr float kMaxCamDelta = 48.0F;
    const float logical_h = static_cast<float>(std::max(1, gpu.disp_h));
    if (!IsBattle(field.region) && gpu.present.cam_delta_valid &&
        gpu.present.last_weather_area_id == field.area_id)
    {
        const float raw_dx = field.cam_x - gpu.present.last_weather_cam_x;
        const float raw_dy = field.cam_y - gpu.present.last_weather_cam_y;
        if (std::abs(raw_dx) < kMaxCamDelta && std::abs(raw_dy) < kMaxCamDelta)
        {
            cam_dx_norm = raw_dx / static_cast<float>(std::max(1, logical_w));
            cam_dy_norm = raw_dy / logical_h;
        }
    }
    gpu.present.last_weather_cam_x = field.cam_x;
    gpu.present.last_weather_cam_y = field.cam_y;
    gpu.present.last_weather_area_id = field.area_id;
    gpu.present.cam_delta_valid = true;

    StepWeatherParticles(dt_sec, field.area_id, cam_dx_norm, cam_dy_norm);
    StepRenderLightImpulses(dt_sec);
    platform::StepBattleImpactPulses(dt_sec);
}

bool PrepareWeatherTarget(SDL_GPUCommandBuffer* cmd, GPUContext& gpu, const PassSource& src,
                          SDL_GPUTextureFormat post_fmt, PassSource& target)
{
    target = src;
    const bool persistent_src = src.tex == gpu.targets.wide_target.Get() ||
                                src.tex == gpu.motion_state.motion.target.Get() ||
                                src.tex == gpu.targets.display_nx.Get() ||
                                src.tex == gpu.targets.vram_1x.Get();
    if (!persistent_src)
    {
        return true;
    }
    const auto tw = static_cast<unsigned>(src.rect.w);
    const auto th = static_cast<unsigned>(src.rect.h);
    SDL_GPUTexture* copy_tex =
        EnsurePostTarget(PostPass(PostSlot::WeatherParticle), tw, th, post_fmt);
    SDL_GPUGraphicsPipeline* copy_pipe = EnsurePresentPipeline(post_fmt);
    if (copy_tex == nullptr || copy_pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect dst_rect{0, 0, src.rect.w, src.rect.h};
    const PresentUbo pubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst_rect, 1.0F);
    const PresentHdrUbo hdr_ubo{};
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{src.tex, gpu.res.linear_sampler.Get()}}};
    DrawFullscreenPassUbos(cmd, copy_pipe, copy_tex, false, dst_rect, bindings, &pubo,
                           static_cast<Uint32>(sizeof(pubo)), &hdr_ubo,
                           static_cast<Uint32>(sizeof(hdr_ubo)));
    target = {copy_tex, dst_rect, tw, th};
    return true;
}

bool UploadWeatherVertices(SDL_GPUCommandBuffer* cmd, GPUContext& gpu, std::size_t vcount)
{
    const auto vbytes = static_cast<Uint32>(vcount * sizeof(WeatherParticleVertex));
    void* mapped =
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.weather_vtx_transfer.Get(), true);
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped, s_weather_vertices.data(), vbytes);
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.weather_vtx_transfer.Get());
    const ScopedCopyPass copy(cmd);
    if (copy)
    {
        const SDL_GPUTransferBufferLocation xsrc{gpu.res.weather_vtx_transfer.Get(), 0U};
        const SDL_GPUBufferRegion vdst{gpu.res.weather_vbuf.Get(), 0U, vbytes};
        SDL_UploadToGPUBuffer(copy.Get(), &xsrc, &vdst, true);
    }
    return true;
}

void DrawWeatherParticles(SDL_GPUCommandBuffer* cmd, const GPUContext& gpu,
                          const PassSource& target, float view_w, float view_h, Uint32 quad_count)
{
    SDL_GPUColorTargetInfo color{};
    color.texture = target.tex;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    const ScopedRenderPass pass_guard(cmd, &color, 1, nullptr);
    if (!pass_guard)
    {
        return;
    }
    SDL_GPURenderPass* pass = pass_guard.Get();
    SDL_BindGPUGraphicsPipeline(pass, gpu.res.weather_pipe.Get());
    const SDL_GPUViewport viewport{static_cast<float>(target.rect.x),
                                   static_cast<float>(target.rect.y),
                                   view_w,
                                   view_h,
                                   0.0F,
                                   1.0F};
    SDL_SetGPUViewport(pass, &viewport);
    SDL_SetGPUScissor(pass, &target.rect);
    const SDL_GPUBufferBinding vb{gpu.res.weather_vbuf.Get(), 0U};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    const SDL_GPUBufferBinding ib{gpu.res.weather_ibuf.Get(), 0U};
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    const WeatherParticleUbo ubo{view_w, view_h, 0.0F, 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUIndexedPrimitives(pass, quad_count * static_cast<Uint32>(kIndicesPerWeatherParticle),
                                 1U, 0U, 0, 0U);
}

void RunWeatherParticlesPass(SDL_GPUCommandBuffer* cmd, PassSource& src, std::uint16_t area_id)
{
    if (IsWeatherVanillaDisabled() || !HasActiveWeatherParticles(area_id) || src.tex == nullptr ||
        src.rect.w <= 0 || src.rect.h <= 0)
    {
        return;
    }
    const auto view_w = static_cast<float>(src.rect.w);
    const auto view_h = static_cast<float>(src.rect.h);
    const std::size_t vcount =
        FillParticleVertices(s_weather_vertices.data(), s_weather_vertices.size(), view_w, view_h);
    const auto quad_count = static_cast<Uint32>(vcount / kVerticesPerWeatherParticle);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    if (quad_count == 0U || !EnsureWeatherPipeline(post_fmt))
    {
        return;
    }
    auto& gpu = ActiveGPU();
    PassSource target{};
    if (!PrepareWeatherTarget(cmd, gpu, src, post_fmt, target) ||
        !UploadWeatherVertices(cmd, gpu, vcount))
    {
        return;
    }
    DrawWeatherParticles(cmd, gpu, target, view_w, view_h, quad_count);
    src = target;
}

std::array<float, kVec4Count> ComputeLayerUvRect(const GPUContext& gpu,
                                                 const PostPassResource& ui_res,
                                                 const PostPassResource& top_res, bool has_ui,
                                                 bool has_top, const SDL_Rect& orig_src_rect,
                                                 std::size_t page)
{
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const unsigned scale =
        WidePresentActive() ? std::max(1U, gpu.targets.wide_target_scale) : ActiveRenderScale();
    unsigned ref_w = gpu.targets.wide_target_w;
    unsigned ref_h = static_cast<unsigned>(kPageHeight) * scale;
    if (has_ui)
    {
        ref_w = ui_res.target_w;
        ref_h = ui_res.target_h;
    }
    else if (has_top)
    {
        ref_w = top_res.target_w;
        ref_h = top_res.target_h;
    }
    const float lw = static_cast<float>(std::max(1U, ref_w));
    const float lh = static_cast<float>(std::max(1U, ref_h));
    const auto page_off_y =
        static_cast<float>(static_cast<int>(page) * kPageHeight * static_cast<int>(scale));
    return {
        static_cast<float>(orig_src_rect.x) / lw,
        (static_cast<float>(orig_src_rect.y) - page_off_y) / lh,
        static_cast<float>(orig_src_rect.w) / lw,
        static_cast<float>(orig_src_rect.h) / lh,
    };
}

bool ShouldSkipLayerComposite(const GPUContext& gpu, const PassSource& cur,
                              LayerIsolationDebugMode mode) noexcept
{
    return mode == LayerIsolationDebugMode::Disabled || gpu.display_rgb24 ||
           gpu.present.debug_show_vram || cur.tex == nullptr || cur.rect.w <= 0 || cur.rect.h <= 0;
}

void RunLayerCompositePass(SDL_GPUCommandBuffer* cmd, PassSource& cur,
                           const SDL_Rect& orig_src_rect, int page_y)
{
    auto& gpu = ActiveGPU();
    const LayerIsolationDebugMode mode = gpu.present.layer_isolation_debug;
    if (ShouldSkipLayerComposite(gpu, cur, mode))
    {
        return;
    }
    const std::size_t page = DisplayPageIndex(page_y);
    const auto& ui_res = PostPass(page == 0U ? PostSlot::GameUIPage0 : PostSlot::GameUIPage1);
    const auto& top_res = PostPass(page == 0U ? PostSlot::TopFadePage0 : PostSlot::TopFadePage1);
    const bool has_ui = gpu.present.game_ui_pages[page] && ui_res.target;
    const bool has_top = gpu.present.top_fade_pages[page] && top_res.target;
    if (mode == LayerIsolationDebugMode::Composite && !has_ui && !has_top)
    {
        return;
    }
    const auto dst_w = static_cast<unsigned>(cur.rect.w);
    const auto dst_h = static_cast<unsigned>(cur.rect.h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto& comp_slot = PostPass(PostSlot::LayerComposite);
    SDL_GPUTexture* out_tex = EnsurePostTarget(comp_slot, dst_w, dst_h, post_fmt);
    constexpr Uint32 kLayerCompositeSamplers = 3U;
    SDL_GPUGraphicsPipeline* pipe =
        EnsurePostPipeline(comp_slot, kLayerCompositeFragSpv, kLayerCompositeFragSpvLen, post_fmt,
                           kLayerCompositeSamplers);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return;
    }
    const LayerCompositeUbo ubo{
        .src_rect = {static_cast<float>(cur.rect.x), static_cast<float>(cur.rect.y),
                     static_cast<float>(cur.rect.w), static_cast<float>(cur.rect.h)},
        .layer_uv_rect =
            ComputeLayerUvRect(gpu, ui_res, top_res, has_ui, has_top, orig_src_rect, page),
        .tex_size = {static_cast<float>(std::max(1U, cur.tex_w)),
                     static_cast<float>(std::max(1U, cur.tex_h))},
        .flags = {static_cast<float>(has_ui), static_cast<float>(has_top)},
        .mode_info = {static_cast<float>(mode),
                      EffectIntensityScalar(gpu.present.post_effects.transition_polish),
                      gpu.present.HdrActive() ? 1.0F : 0.0F, 0.0F},
    };
    const std::array<SDL_GPUTextureSamplerBinding, 3> bindings = {{
        {cur.tex, gpu.res.linear_sampler.Get()},
        {has_ui ? ui_res.target.Get() : cur.tex, gpu.res.sampler.Get()},
        {has_top ? top_res.target.Get() : cur.tex, gpu.res.sampler.Get()},
    }};
    const SDL_Rect dst_rect{0, 0, cur.rect.w, cur.rect.h};
    DrawFullscreenPassUbo(cmd, pipe, out_tex, false, dst_rect, bindings, &ubo,
                          static_cast<Uint32>(sizeof(ubo)));
    cur = {out_tex, dst_rect, dst_w, dst_h};
}

void EmitWideLayerFlattenPass(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipe,
                              SDL_GPUTexture* ui_tex, SDL_GPUTexture* top_tex, std::size_t page)
{
    auto& gpu = ActiveGPU();
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const unsigned scale = std::max(1U, gpu.targets.wide_target_scale);
    const SDL_Rect page_rect{0, static_cast<int>(page) * kPageHeight * static_cast<int>(scale),
                             static_cast<int>(gpu.targets.wide_target_w),
                             kPageHeight * static_cast<int>(scale)};
    ResolveMsaaTargetIfNeeded(cmd, gpu.targets.wide_msaa_target.Get(),
                              gpu.targets.wide_target.Get(), gpu.targets.wide_target_w,
                              gpu.targets.wide_target_h, gpu.targets.wide_msaa_dirty_rect,
                              gpu.targets.wide_msaa_needs_resolve);
    {
        const ScopedCopyPass copy(cmd);
        if (!copy)
        {
            return;
        }
        CopyTextureRegion(copy.Get(), gpu.targets.wide_target.Get(), gpu.targets.wide_dst.Get(),
                          page_rect);
    }
    const LayerCompositeUbo ubo{
        .src_rect = {static_cast<float>(page_rect.x), static_cast<float>(page_rect.y),
                     static_cast<float>(page_rect.w), static_cast<float>(page_rect.h)},
        .layer_uv_rect = {0.0F, 0.0F, 1.0F, 1.0F},
        .tex_size = {static_cast<float>(std::max(1U, gpu.targets.wide_target_w)),
                     static_cast<float>(std::max(1U, gpu.targets.wide_target_h))},
        .flags = {static_cast<float>(ui_tex != nullptr), static_cast<float>(top_tex != nullptr)},
        .mode_info = {0.0F, EffectIntensityScalar(gpu.present.post_effects.transition_polish),
                      gpu.present.HdrActive() ? 1.0F : 0.0F, 0.0F},
    };
    const std::array<SDL_GPUTextureSamplerBinding, 3> bindings = {{
        {gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
        {ui_tex != nullptr ? ui_tex : gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
        {top_tex != nullptr ? top_tex : gpu.targets.wide_dst.Get(), gpu.res.sampler.Get()},
    }};
    DrawFullscreenPassUbo(cmd, pipe, gpu.targets.wide_target.Get(), false, page_rect, bindings,
                          &ubo, static_cast<Uint32>(sizeof(ubo)));
    MarkMsaaDirtyRect(gpu.targets.wide_msaa_dirty_rect, page_rect);
}

void FlattenLayerPagesToWideTarget(SDL_GPUCommandBuffer* cmd, std::size_t page)
{
    auto& gpu = ActiveGPU();
    if (gpu.present.layer_isolation_debug != LayerIsolationDebugMode::Composite ||
        !gpu.targets.wide_target)
    {
        return;
    }
    const auto& ui_res = PostPass(page == 0U ? PostSlot::GameUIPage0 : PostSlot::GameUIPage1);
    const auto& top_res = PostPass(page == 0U ? PostSlot::TopFadePage0 : PostSlot::TopFadePage1);
    SDL_GPUTexture* ui_tex = gpu.present.game_ui_pages[page] ? ui_res.target.Get() : nullptr;
    SDL_GPUTexture* top_tex = gpu.present.top_fade_pages[page] ? top_res.target.Get() : nullptr;
    if ((ui_tex == nullptr && top_tex == nullptr) || !EnsureWideDst())
    {
        return;
    }
    constexpr Uint32 kLayerCompositeSamplers = 3U;
    SDL_GPUGraphicsPipeline* pipe = EnsurePostPipeline(
        PostPass(PostSlot::LayerCompositeWide), kLayerCompositeFragSpv, kLayerCompositeFragSpvLen,
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, kLayerCompositeSamplers);
    if (pipe == nullptr)
    {
        return;
    }
    EmitWideLayerFlattenPass(cmd, pipe, ui_tex, top_tex, page);
    gpu.present.game_ui_pages[page] = false;
    gpu.present.top_fade_pages[page] = false;
    gpu.present.game_ui_cleared[page] = false;
    gpu.present.top_fade_cleared[page] = false;
}

EffectiveRenderFeatures ResolveActiveRenderFeatures(const GPUContext& gpu,
                                                    PostAaMode post_aa = PostAaMode::None) noexcept
{
    return ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
            .light_shafts = gpu.present.light_controls.light_shafts,
            .depth_fog = gpu.present.field_effects.depth_fog,
            .surface_sheen = gpu.present.field_effects.surface_sheen,
            .depth_of_field = gpu.present.post_effects.depth_of_field,
            .bloom = gpu.present.post_effects.bloom,
            .post_aa_mode = post_aa,
        },
        gpu.present.feature_caps);
}

void RunPendingBattleOcclusionReveal(SDL_GPUCommandBuffer* cmd, PassSource& cur)
{
    auto& gpu = ActiveGPU();
    const PendingBattleReveal reveal = gpu.present.pending_battle_reveal;
    gpu.present.pending_battle_reveal = {};
    if (!reveal.active || reveal.mask == nullptr || reveal.mode == BattleOcclusionMode::Off)
    {
        return;
    }
    LightView view{};
    view.ubo = reveal.ubo;
    RunBattleOcclusionReveal(cmd, cur, view, reveal.mask, reveal.midpoint, reveal.page,
                             reveal.mode);
}

bool HasAlwaysOnEyeCandyControl(const LightControls& lc) noexcept
{
    return lc.contact_shadows != 0 || lc.pbr_micro_relief != 0 || lc.dynamic_caustics != 0 ||
           lc.sprite_lighting != 0 || lc.gi_bounce != 0 || lc.character_micro_fx != 0 ||
           lc.pbr_shading != 0 || lc.shadow_maps != 0 || lc.battle_modern_fx != 0;
}

bool HasExperimentalEyeCandyControl(const LightControls& lc) noexcept
{
    return lc.experimental_pbr_mode != 0 || lc.experimental_shadow_mode != 0 ||
           lc.experimental_spell_aura_mode != 0 || lc.yoshikawa_style != 0;
}

bool HasContextualEyeCandy(const GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const auto& lc = gpu.present.light_controls;
    const bool flash_safe = !gpu.present.flash_reduction;
    const bool status_aura = gpu.present.field_effects.status_aura_fx != 0 &&
                             field.region != SceneMap && field.combatant_count > 0U;
    const bool reactive_world = lc.reactive_world_light != 0 && flash_safe;
    const bool spell_polish =
        (lc.spell_impact_fx != 0 || lc.spell_geometry_polish != 0) && flash_safe;
    return status_aura || reactive_world || spell_polish ||
           gpu.present.post_effects.transition_polish != 0;
}

bool HasSceneEyeCandy(const GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const auto& lc = gpu.present.light_controls;
    return HasAlwaysOnEyeCandyControl(lc) || HasExperimentalEyeCandyControl(lc) ||
           HasContextualEyeCandy(gpu, field);
}

RenderPassPlan BuildSceneLightingPlan(const GPUContext& gpu, const FieldEnvironment& field,
                                      bool sources, bool has_dyn_lights, bool midpoint,
                                      std::size_t page) noexcept
{
    const bool has_actor_page = midpoint ? gpu.present.battle_reveal_midpoint_pages[page]
                                         : gpu.present.battle_reveal_pages[page];
    return ResolveRenderPassPlan({
        .can_light_scene = true,
        .has_light_sources = sources,
        .has_dynamic_lights = has_dyn_lights,
        .has_material_overrides = HasRenderMaterialOverrides(),
        .has_eye_candy = HasSceneEyeCandy(gpu, field),
        .is_battle_region = IsBattleRegion(field.region),
        .has_battle_actor_page = has_actor_page,
        .has_weather_particles = HasActiveWeatherParticles(field.area_id),
        .rgb24_video = gpu.display_rgb24,
        .debug_show_vram = gpu.present.debug_show_vram,
        .features = ResolveActiveRenderFeatures(gpu),
        .radiance_mode = gpu.present.LightMode(),
        .battle_occlusion_mode = gpu.present.battle_occlusion_mode,
    });
}

void QueuePendingBattleReveal(GPUContext& gpu, const RenderPassPlan& plan, const LightView& view,
                              SDL_GPUTexture* mask, bool midpoint, std::size_t page) noexcept
{
    if (plan.battle_occlusion_mode == BattleOcclusionMode::Off)
    {
        return;
    }
    gpu.present.pending_battle_reveal = {.active = true,
                                         .midpoint = midpoint,
                                         .page = page,
                                         .mode = plan.battle_occlusion_mode,
                                         .ubo = view.ubo,
                                         .mask = mask};
}

constexpr int kBattleMicroActorRaise = 14;
constexpr int kFieldMicroFootRaise = 12;

std::optional<LightViewAnchor> CombatantCentroid(const FieldEnvironment& field) noexcept
{
    CentroidAccum acc;
    const auto count = std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const BattleCombatantVisual& c = field.combatants[i];
        if (ValidSceneScreenPos(c.screen_x, c.screen_y))
        {
            acc.Add(static_cast<float>(c.screen_x), static_cast<float>(c.screen_y));
        }
    }
    if (acc.count == 0)
    {
        return std::nullopt;
    }
    return LightViewAnchor{acc.MeanX(), acc.MeanY()};
}

void MaybeEmitBattleSpellParticles(const GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const int level = gpu.present.field_effects.spell_particles;
    if (level == 0 || gpu.present.flash_reduction || !IsBattleRegion(field.region) ||
        field.active_bmagic_id == 0U || (field.flags & SceneEnvFlagNoEffectLight) != 0U ||
        IsWeatherVanillaDisabled())
    {
        return;
    }
    float sx = 0.0F;
    float sy = 0.0F;
    if ((field.battle_visual_flags & SceneBattleVisTargetActor) != 0U)
    {
        sx = static_cast<float>(field.target_actor_x);
        sy = static_cast<float>(field.target_actor_y);
    }
    else if ((field.battle_visual_flags & SceneBattleVisActiveActor) != 0U)
    {
        sx = static_cast<float>(field.active_actor_x);
        sy = static_cast<float>(field.active_actor_y);
    }
    else if (const auto centroid = CombatantCentroid(field))
    {
        sx = centroid->x;
        sy = centroid->y;
    }
    else
    {
        return;
    }
    const VisualViewportCoord coord =
        MapScreenToVisualCoord(sx, sy - static_cast<float>(kBattleMicroActorRaise));
    const bool spell_active = (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    (void)DispatchVisualMotif(
        MakeActiveSpellStreamMotif(coord, field.active_element_mask, level, spell_active),
        gpu.present.flash_reduction);
}

struct MicroPresenceStyle
{
    float spread_x;
    float spread_y;
    float speed;
    float size;
    float life_sec;
};

constexpr MicroPresenceStyle kBattleMicroStyle{0.06F, 0.05F, 0.06F, 0.64F, 0.78F};
constexpr MicroPresenceStyle kFieldMicroStyle{0.05F, 0.04F, 0.04F, 0.56F, 0.92F};
constexpr std::uint64_t kBattleCadenceTicks = 28U;
constexpr std::uint64_t kFieldCadenceTicks = 42U;
constexpr std::size_t kMaxBattleMicroCount = 2U;
constexpr float kBattleGlintEmissive = 0.35F;
constexpr float kBattleMoteEmissive = 0.25F;
constexpr float kFieldMicroEmissive = 0.22F;
constexpr std::uint32_t kBattleGlintRgb = 0xFFF2C8U;
constexpr std::uint32_t kBattleMoteRgb = 0xAEE8FFU;
constexpr std::uint32_t kCampMoteRgb = 0xFFD996U;
constexpr std::uint32_t kFieldGlintRgb = 0xC8F4FFU;

VisualMotifDesc MakeMicroMotif(const VisualViewportCoord& coord, ParticleKind kind,
                               std::size_t count, const MicroPresenceStyle& style, float emissive,
                               std::uint32_t rgb) noexcept
{
    return MakeMicroPresenceMotif(coord, kind, count, style.spread_x, style.spread_y, style.speed,
                                  style.size, style.life_sec, emissive, rgb);
}

void EmitBattleMicroPresence(GPUContext& gpu, const FieldEnvironment& field, int level,
                             std::uint64_t tick) noexcept
{
    if (tick < gpu.present.last_micro_tick + kBattleCadenceTicks)
    {
        return;
    }
    float ax = 0.0F;
    float ay = 0.0F;
    if ((field.battle_visual_flags & SceneBattleVisActiveActor) != 0U)
    {
        ax = static_cast<float>(field.active_actor_x);
        ay = static_cast<float>(field.active_actor_y - kBattleMicroActorRaise);
    }
    else if (field.combatant_count > 0U)
    {
        const auto count =
            std::min<std::size_t>(field.combatant_count, SCENE_MAX_BATTLE_COMBATANTS);
        const BattleCombatantVisual& c = field.combatants[tick % count];
        if (!ValidSceneScreenPos(c.screen_x, c.screen_y))
        {
            return;
        }
        ax = static_cast<float>(c.screen_x);
        ay = static_cast<float>(c.screen_y - kBattleMicroActorRaise);
    }
    else
    {
        return;
    }
    gpu.present.last_micro_tick = tick;
    const VisualViewportCoord coord = MapScreenToVisualCoord(ax, ay);
    const bool glint = (field.active_bmagic_id != 0U) || ((tick & 1U) != 0U);
    const auto count =
        static_cast<std::size_t>(std::min(level, static_cast<int>(kMaxBattleMicroCount)));
    (void)DispatchVisualMotif(
        MakeMicroMotif(coord, glint ? ParticleKind::StarGlimmer : ParticleKind::AuraMote, count,
                       kBattleMicroStyle, glint ? kBattleGlintEmissive : kBattleMoteEmissive,
                       glint ? kBattleGlintRgb : kBattleMoteRgb),
        gpu.present.flash_reduction);
}

void EmitFieldMicroPresence(GPUContext& gpu, const FieldEnvironment& field,
                            std::uint64_t tick) noexcept
{
    if (!ValidSceneScreenPos(field.foot_x, field.foot_y))
    {
        return;
    }
    const bool moved =
        gpu.present.micro_foot_valid && (field.foot_x != gpu.present.last_micro_foot_x ||
                                         field.foot_y != gpu.present.last_micro_foot_y);
    gpu.present.last_micro_foot_x = field.foot_x;
    gpu.present.last_micro_foot_y = field.foot_y;
    gpu.present.micro_foot_valid = true;
    const bool ambient_camp = field.region == SceneCamp;
    if ((moved || ambient_camp) && tick >= gpu.present.last_micro_tick + kFieldCadenceTicks)
    {
        gpu.present.last_micro_tick = tick;
        const VisualViewportCoord coord =
            MapScreenToVisualCoord(static_cast<float>(field.foot_x),
                                   static_cast<float>(field.foot_y - kFieldMicroFootRaise));
        (void)DispatchVisualMotif(
            MakeMicroMotif(coord, ambient_camp ? ParticleKind::AuraMote : ParticleKind::StarGlimmer,
                           1U, kFieldMicroStyle, kFieldMicroEmissive,
                           ambient_camp ? kCampMoteRgb : kFieldGlintRgb),
            gpu.present.flash_reduction);
    }
}

void MaybeEmitCharacterMicroParticles(GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const int level = gpu.present.light_controls.character_micro_fx;
    if (level == 0 || gpu.present.flash_reduction || IsWeatherVanillaDisabled())
    {
        return;
    }
    const std::uint64_t tick = CurrentVideoTick();
    if (IsBattleRegion(field.region))
    {
        EmitBattleMicroPresence(gpu, field, level, tick);
        return;
    }
    EmitFieldMicroPresence(gpu, field, tick);
}

void ExecuteSceneLightingPasses(SDL_GPUCommandBuffer* cmd, PassSource& src,
                                const RenderPassPlan& plan, const LightView& view,
                                SDL_GPUTexture* mask, const FieldEnvironment& field, bool midpoint,
                                std::size_t page, float sun_phase, float fade,
                                const RenderAtmosphereOverride& atmo)
{
    // Stages 1 to 3: Lighting -> Field Effects -> Weather/Spell Particles.
    if (plan.run_composite_lighting)
    {
        CompositeLighting(cmd, src, view, mask, field, midpoint, page, sun_phase, fade, atmo);
    }
    if (plan.run_field_effects)
    {
        RunFieldEffects(cmd, src, view.ubo, mask, midpoint, page, field, sun_phase, atmo);
    }
    if (plan.run_weather_particles)
    {
        RunWeatherParticlesPass(cmd, src, field.area_id);
    }
}

void RunWeatherOnlyFallback(SDL_GPUCommandBuffer* cmd, PassSource& src, GPUContext& gpu,
                            std::size_t page)
{
    gpu.present.scene_fade_valid = false;
    gpu.present.scene_fade = 1.0F;
    if (!gpu.display_rgb24 && !gpu.present.debug_show_vram)
    {
        const FieldEnvironment& env = gpu.present.environment[page];
        StepWeatherForCurrentTick(gpu, env);
        RunWeatherParticlesPass(cmd, src, env.area_id);
    }
}

void NotifySustainedAura(GPUContext& gpu, const FieldEnvironment& field)
{
    if (gpu.present.sustained_aura_cb != nullptr && gpu.present.field_effects.status_aura_fx > 0)
    {
        gpu.present.sustained_aura_cb(field, gpu.present.field_effects.status_aura_fx,
                                      CurrentVideoTick(),
                                      gpu.present.light_controls.experimental_spell_aura_mode);
    }
}

void RunSceneLighting(SDL_GPUCommandBuffer* cmd, PassSource& src)
{
    auto& gpu = ActiveGPU();
    gpu.present.pending_battle_reveal = {};
    const bool midpoint = src.tex == gpu.motion_state.motion.target.Get();
    const int page_y = midpoint ? gpu.motion_state.motion.page : gpu.disp_y;
    const auto page = DisplayPageIndex(page_y);
    const auto& slot = PostPass(midpoint ? PostSlot::LightMidpoint : PostSlot::LightMask);
    if (!CanLightScene(slot, page_y))
    {
        RunWeatherOnlyFallback(cmd, src, gpu, page);
        return;
    }
    FieldEnvironment field = gpu.present.environment[page];
    const RenderAtmosphereOverride atmo = ResolveAtmosphereForArea(field.area_id);
    field.region = atmo.region.value_or(field.region);
    StepWeatherForCurrentTick(gpu, field);
    MaybeEmitBattleSpellParticles(gpu, field);
    MaybeEmitCharacterMicroParticles(gpu, field);
    NotifySustainedAura(gpu, field);
    const float fade = UpdateSceneFade(gpu, field.region);
    const bool has_dyn_lights = HasDynamicRenderLights();
    const RadianceLightMode rad_mode = gpu.present.LightMode();
    const bool sources = rad_mode == RadianceLightMode::AllLighting ||
                         gpu.present.light_sources[page] || has_dyn_lights;
    const RenderPassPlan plan =
        BuildSceneLightingPlan(gpu, field, sources, has_dyn_lights, midpoint, page);
    const bool radiance = (rad_mode != RadianceLightMode::Off || has_dyn_lights) && sources;
    const auto view = MakeLightView(src, radiance, sources, field.region, fade, atmo);
    const float user_sun = DayPhaseNorm(field, gpu.present.field_effects);
    const float sun_phase =
        (atmo.builtin_only && user_sun >= 0.0F) ? user_sun : atmo.day_phase.value_or(user_sun);
    auto* mask = slot.target.Get();
    ExecuteSceneLightingPasses(cmd, src, plan, view, mask, field, midpoint, page, sun_phase, fade,
                               atmo);
    QueuePendingBattleReveal(gpu, plan, view, mask, midpoint, page);
}

int CappedPostDim(int src_dim, int dst_dim) noexcept
{
    return dst_dim > 0 ? std::min(src_dim, dst_dim) : src_dim;
}

void RunPostAaPass(SDL_GPUCommandBuffer* cmd, PassSource& cur, int post_w, int post_h,
                   PostAaMode post_aa, bool midpoint, std::size_t page)
{
    if (post_aa == PostAaMode::Fxaa)
    {
        RunSinglePostPass(cmd, PostSlot::Fxaa, {kPostFxaaFragSpv, kPostFxaaFragSpvLen}, cur, post_w,
                          post_h);
    }
    else if (post_aa == PostAaMode::Smaa)
    {
        RunSmaaPass(cmd, cur, midpoint, page);
    }
    else if (post_aa == PostAaMode::Cmaa2)
    {
        RunCmaa2Pass(cmd, cur);
    }
}

bool IsWorldStylisticEffect(DisplayEffect effect) noexcept
{
    return IsWorldStylisticDisplayEffect(effect);
}

PresentUbo BuildDisplayEffectUbo(const SDL_Rect& scaled_rect, unsigned dw, unsigned dh,
                                 const SDL_Rect& dst_rect, float eff_w, DisplayEffect effect)
{
    auto ubo = MakePresentUbo(scaled_rect, dw, dh, dst_rect, eff_w);
    if (effect == DisplayEffect::SelectiveGlow)
    {
        // The last vec4 holds four RGB24 integers, each exactly representable in float.
        const auto atmo = GetEffectiveRenderAtmosphere();
        const auto& colors =
            atmo.glow_colors.has_value() ? *atmo.glow_colors : ActiveGPU().present.glow_colors;
        ubo.preset = static_cast<float>(colors[0]);
        ubo.disp_h = static_cast<float>(colors[1]);
        ubo.disp_w = static_cast<float>(colors[2]);
        ubo.pad = static_cast<float>(colors.back());
    }
    return ubo;
}

void RunWorldStylisticEffectPass(SDL_GPUCommandBuffer* cmd, PassSource& cur, DisplayEffect effect)
{
    if (!IsWorldStylisticEffect(effect) || cur.tex == nullptr || cur.rect.w <= 0 || cur.rect.h <= 0)
    {
        return;
    }
    const ShaderBlob disp_post = DisplayPostShader(effect);
    if (disp_post.spv == nullptr)
    {
        return;
    }
    const auto dw = static_cast<unsigned>(cur.rect.w);
    const auto dh = static_cast<unsigned>(cur.rect.h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto& slot = PostPass(DisplayEffectSlot(effect));
    SDL_GPUTexture* out_tex = EnsurePostTarget(slot, dw, dh, post_fmt);
    SDL_GPUGraphicsPipeline* pipe =
        EnsurePostPipeline(slot, disp_post.spv, disp_post.len, post_fmt);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return;
    }
    const SDL_Rect dst{0, 0, cur.rect.w, cur.rect.h};
    const auto eff_w = static_cast<float>(std::max(1, EffectiveDisplayWidth()));
    const auto ubo = BuildDisplayEffectUbo(cur.rect, cur.tex_w, cur.tex_h, dst, eff_w, effect);
    DrawFullscreenPass(cmd, pipe, out_tex, false, dst, cur.tex, ubo);
    cur = {out_tex, dst, dw, dh};
}

float ComputeBloomDamp(const GPUContext& g, const RenderPassPlan& plan) noexcept
{
    constexpr float kFadeBloomFloor = 0.15F;
    constexpr float kFadeBloomWeight = 0.75F;
    constexpr float kSelectiveGlowBloomDamp = 0.62F;
    constexpr float kActiveFadeEpsilon = 0.999F;
    float damp = 1.0F;
    if (g.present.post_effects.transition_polish != 0 && g.present.scene_fade < kActiveFadeEpsilon)
    {
        const float p = EffectIntensityScalar(g.present.post_effects.transition_polish);
        damp *= std::lerp(1.0F, std::max(kFadeBloomFloor, g.present.scene_fade),
                          std::min(p * kFadeBloomWeight, 1.0F));
    }
    if (plan.world_stylistic_effect == DisplayEffect::SelectiveGlow)
    {
        damp *= kSelectiveGlowBloomDamp;
    }
    return damp;
}

void RunPreScalePostPasses(SDL_GPUCommandBuffer* cmd, PassSource& cur, const SDL_Rect& dst_rect,
                           const RenderPassPlan& plan, bool midpoint, std::size_t page)
{
    const GPUContext& g = ActiveGPU();
    unsigned pres_scale =
        WidePresentActive() ? std::max(1U, g.targets.wide_target_scale) : ActiveRenderScale();
    // Stage 4: SSAA Downsample -> Chroma Smooth -> Deband -> Bloom -> DoF -> WorldStylisticEffect.
    if (plan.run_ssaa_downsample)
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
    if (plan.run_chroma_smooth)
    {
        RunSinglePostPass(cmd, PostSlot::Chroma, {kPostChromaFragSpv, kPostChromaFragSpvLen}, cur,
                          cur.rect.w, cur.rect.h);
    }
    // Cap Deband/FXAA to the output rect when supersampling (e.g. 4x on 720p/800p) so we do not
    // shade and write 2.3x extra pixels that the final present pass immediately downscales away.
    const int post_w = CappedPostDim(cur.rect.w, dst_rect.w);
    const int post_h = CappedPostDim(cur.rect.h, dst_rect.h);
    if (plan.run_deband)
    {
        RunSinglePostPass(cmd, PostSlot::Deband, {kPostDebandFragSpv, kPostDebandFragSpvLen}, cur,
                          post_w, post_h, static_cast<float>(pres_scale));
    }
    if (plan.bloom_level != 0)
    {
        RunBloomPass(cmd, cur, plan.bloom_level, ComputeBloomDamp(g, plan));
    }
    if (plan.dof_level != 0)
    {
        RunDofPass(cmd, cur, midpoint, page, plan.dof_level);
    }
    if (plan.vignette_level != 0)
    {
        RunSinglePostPass(cmd, PostSlot::Vignette, {kPostVignetteFragSpv, kPostVignetteFragSpvLen},
                          cur, post_w, post_h, EffectIntensityScalar(plan.vignette_level));
    }
    RunWorldStylisticEffectPass(cmd, cur, plan.world_stylistic_effect);
    // Stage 5: Smooth AA Battle Occlusion Reveal (strictly before Post-AA & GameUI).
    RunPendingBattleOcclusionReveal(cmd, cur);
    // Stage 6: Post-AA (CMAA2 / SMAA / FXAA).
    RunPostAaPass(cmd, cur, post_w, post_h, plan.post_aa_mode, midpoint, page);
}

bool RunDisplayEffectPass(SDL_GPUCommandBuffer* cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                          SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect,
                          int& output_filter, DisplayEffect effect)
{
    if (IsWorldStylisticEffect(effect))
    {
        return false;
    }
    const ShaderBlob disp_post = DisplayPostShader(effect);
    if (disp_post.spv == nullptr)
    {
        return false;
    }
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    SDL_GPUTexture* pre_tex = EnsurePostTarget(PostPass(PostSlot::DisplayPre), dw, dh);
    const bool hdr_handoff = ActiveGPU().present.active_hdr_mode != HdrSwapchainMode::Sdr;
    const SDL_GPUTextureFormat out_fmt = hdr_handoff ? kPostFmt : target_fmt;
    SDL_GPUTexture* out_tex =
        hdr_handoff ? EnsurePostTarget(PostPass(PostSlot::DisplayHdrOut), dw, dh, kPostFmt)
                    : target_tex;
    SDL_GPUGraphicsPipeline* post_pipe = EnsurePostPipeline(PostPass(DisplayEffectSlot(effect)),
                                                            disp_post.spv, disp_post.len, out_fmt);
    const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
    if (pre_tex == nullptr || out_tex == nullptr || post_pipe == nullptr ||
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
    const SDL_Rect pass_dst = hdr_handoff ? scaled_rect : dst_rect;
    const auto ubo = BuildDisplayEffectUbo(scaled_rect, dw, dh, pass_dst, eff_w, effect);
    DrawFullscreenPass(cmd, post_pipe, out_tex, !hdr_handoff, pass_dst, post_src, ubo);
    if (hdr_handoff)
    {
        cur = {out_tex, scaled_rect, dw, dh};
        output_filter = static_cast<int>(OutputFilter::Nearest);
        return false;
    }
    return true;
}

bool ApplyPostFilters(SDL_GPUCommandBuffer* cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                      SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, PostAaMode post_aa,
                      DisplayEffect disp_effect, int& output_filter, const SDL_Rect& orig_src_rect,
                      int page_y)
{
    const GPUContext& g = ActiveGPU();
    const bool midpoint = cur.tex == g.motion_state.motion.target.Get();
    const std::size_t page = DisplayPageIndex(page_y);
    const unsigned pres_scale =
        WidePresentActive() ? std::max(1U, g.targets.wide_target_scale) : ActiveRenderScale();
    const RenderPassPlan plan = ResolveRenderPassPlan({
        .can_light_scene = true,
        .rgb24_video = g.display_rgb24,
        .debug_show_vram = g.present.debug_show_vram,
        .can_ssaa_downsample = !g.display_rgb24 && g.present.aa_mode == AntiAliasMode::Ssaa2x &&
                               pres_scale > g.present.internal_res,
        .chroma_smooth = g.present.chroma_smooth,
        .deband =
            !g.display_rgb24 && g.present.dither_setting == static_cast<int>(DitherMode::Deband),
        .cinematic_vignette = g.present.post_effects.cinematic_vignette,
        .features = ResolveActiveRenderFeatures(g, post_aa),
        .radiance_mode = g.present.LightMode(),
        .battle_occlusion_mode = g.present.battle_occlusion_mode,
        .display_effect = disp_effect,
        .output_filter = static_cast<OutputFilter>(output_filter),
        .has_layer_overlays = true,
    });
    RunPreScalePostPasses(cmd, cur, dst_rect, plan, midpoint, page);
    // Stage 7: GameUI + TopFade strictly on top of world FX, silhouettes, and Post-AA.
    RunLayerCompositePass(cmd, cur, orig_src_rect, page_y);

    // Stage 8: DisplayEffect (CRT/LCD/NTSC) -> OutputScale / FSR1.
    if (RunDisplayEffectPass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter,
                             plan.screen_display_effect))
    {
        return true;
    }

    return plan.run_fsr1 && TryRunFsr1Pass(cmd, cur, target_tex, target_fmt, dst_rect, true);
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

    const std::array<FixedPass, 12U> fixed_passes = {{
        {PostSlot::Downsample, kPostDownsampleFragSpv, kPostDownsampleFragSpvLen, kOneSampler},
        {PostSlot::Chroma, kPostChromaFragSpv, kPostChromaFragSpvLen, kOneSampler},
        {PostSlot::Deband, kPostDebandFragSpv, kPostDebandFragSpvLen, kOneSampler},
        {PostSlot::Vignette, kPostVignetteFragSpv, kPostVignetteFragSpvLen, kOneSampler},
        {PostSlot::Fxaa, kPostFxaaFragSpv, kPostFxaaFragSpvLen, kOneSampler},
        {PostSlot::SmaaEdge, kPostSmaaEdgeFragSpv, kPostSmaaEdgeFragSpvLen, kTwoSamplers},
        {PostSlot::SmaaWeight, kPostSmaaWeightFragSpv, kPostSmaaWeightFragSpvLen, kOneSampler},
        {PostSlot::SmaaBlend, kPostSmaaBlendFragSpv, kPostSmaaBlendFragSpvLen, kTwoSamplers},
        {PostSlot::Cmaa2Edge, kPostCmaa2EdgeFragSpv, kPostCmaa2EdgeFragSpvLen, kOneSampler},
        {PostSlot::Cmaa2Blend, kPostCmaa2BlendFragSpv, kPostCmaa2BlendFragSpvLen, kTwoSamplers},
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
    if (!ActiveGPU().res.device)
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
            const SDL_GPUTextureFormat fmt =
                IsWorldStylisticEffect(effect) ? ScenePostFmt() : screen;
            (void)EnsurePostPipeline(PostPass(DisplayEffectSlot(effect)), blob.spv, blob.len, fmt,
                                     kOneSampler);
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
    platform::gfx::detail::ActiveGPU().present.glow_colors = colors;
}

void SetBattleOcclusionReveal(BattleOcclusionMode mode) noexcept
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    if (gpu.present.battle_occlusion_mode == mode)
    {
        return;
    }
    ::Draw_FlushBuffer();
    gpu.present.battle_occlusion_mode = mode;
    if (mode == BattleOcclusionMode::Off)
    {
        gpu.present.battle_reveal_pages = {};
        gpu.present.battle_reveal_midpoint_pages = {};
    }
    gpu.motion_state.replay_dirty = true;
}

BattleOcclusionMode GetBattleOcclusionReveal() noexcept
{
    return platform::gfx::detail::ActiveGPU().present.battle_occlusion_mode;
}

void SetLayerIsolationDebugMode(LayerIsolationDebugMode mode) noexcept
{
    auto& gpu = platform::gfx::detail::ActiveGPU();
    if (gpu.present.layer_isolation_debug == mode)
    {
        return;
    }
    gpu.present.layer_isolation_debug = mode;
    gpu.motion_state.replay_dirty = true;
}

LayerIsolationDebugMode GetLayerIsolationDebugMode() noexcept
{
    return platform::gfx::detail::ActiveGPU().present.layer_isolation_debug;
}

void RegisterPostFilters() noexcept
{
    platform::gfx::detail::ActiveGPU().scene_filter_fn = &platform::gfx::detail::RunSceneLighting;
    platform::gfx::detail::ActiveGPU().layer_composite_fn =
        &platform::gfx::detail::RunLayerCompositePass;
    platform::gfx::detail::ActiveGPU().flatten_layer_pages_fn =
        &platform::gfx::detail::FlattenLayerPagesToWideTarget;
    platform::gfx::detail::ActiveGPU().post_filter_fn = &platform::gfx::detail::ApplyPostFilters;
    platform::gfx::detail::ActiveGPU().post_warm_fn =
        &platform::gfx::detail::WarmPostFilterPipelines;
}

}
