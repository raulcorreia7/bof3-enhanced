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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>

namespace platform::gfx
{
namespace detail
{
namespace
{

struct ShaderBlob
{
    const std::uint8_t* spv = nullptr;
    std::size_t len = 0;
};

constexpr SDL_GPUTextureFormat kPostFmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

constexpr std::size_t kVec4Count = 4U;

struct AaCoverage
{
    SDL_GPUTexture* mask = nullptr;
    std::array<float, kVec4Count> rect{};

    [[nodiscard]] SDL_GPUTextureSamplerBinding Bind(PresentUbo& ubo, SDL_GPUTexture* fallback) const
    {
        ubo.preset = rect[0];
        ubo.disp_h = rect[1];
        ubo.disp_w = rect[2];
        ubo.pad = rect[3];
        return {mask ? mask : fallback, ActiveGPU().res.sampler.Get()};
    }
};

SceneColor WorldColor(SDL_GPUTextureFormat format) noexcept
{
    return ActiveGPU().present.light_controls.diorama_details && format != kPostFmt
               ? SceneColor::Linear
               : SceneColor::GameRgb;
}

bool RunSinglePostPass(FrameCommands cmd, PostSlot slot_id, ShaderBlob blob, PassSource& src,
                       int out_w, int out_h, float param0 = 0.0F,
                       SDL_GPUTextureFormat fmt = kPostFmt, const AaCoverage* coverage = nullptr)
{
    if (out_w <= 0 || out_h <= 0 || blob.spv == nullptr)
    {
        return false;
    }
    PostPassResource& slot = PostPass(slot_id);
    SDL_GPUTexture* out_tex =
        EnsurePostTarget(slot, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h), fmt);
    SDL_GPUGraphicsPipeline* pipe =
        EnsurePostPipeline(slot, blob.spv, blob.len, fmt, coverage ? 2U : 1U);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect dst{0, 0, out_w, out_h};
    auto ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, param0);
    if (slot_id == PostSlot::Deband)
    {
        ubo.pad = static_cast<float>(src.Linear());
    }
    if (coverage)
    {
        const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {{
            {src.tex, ActiveGPU().res.linear_sampler.Get()},
            coverage->Bind(ubo, src.tex),
        }};
        DrawFullscreenPassBindings(cmd, pipe, out_tex, false, dst, inputs, ubo, true);
    }
    else
    {
        DrawFullscreenPass(cmd, pipe, out_tex, false, dst, src.tex, ubo, true);
    }
    src = {out_tex, dst, static_cast<unsigned>(out_w), static_cast<unsigned>(out_h), src.color};
    return true;
}

SDL_GPUTexture* ResolveSceneDepthTex(FrameCommands cmd, bool midpoint, std::size_t page,
                                     bool& has_depth);

std::array<float, kVec4Count> BuildDepthRectUbo(const GPUContext& gpu,
                                                const SDL_Rect& orig_src_rect, bool midpoint,
                                                std::size_t page) noexcept
{
    const bool wide_view = WidePresentActive() || midpoint;
    const float scale = static_cast<float>(std::max(
        1U, midpoint
                ? gpu.motion_state.motion.scale
                : (WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale())));
    if (orig_src_rect.w > 0 && orig_src_rect.h > 0)
    {
        const float x_off = wide_view ? 0.0F : static_cast<float>(psx::WidescreenHostExtraCols());
        return {(static_cast<float>(orig_src_rect.x) / scale) + x_off,
                static_cast<float>(orig_src_rect.y) / scale,
                std::max(1.0F, static_cast<float>(orig_src_rect.w) / scale),
                std::max(1.0F, static_cast<float>(orig_src_rect.h) / scale)};
    }
    const int margin = wide_view ? ((WideLogicalWidth() - EffectiveDisplayWidth()) / 2)
                                 : (psx::WidescreenHostExtraCols() + gpu.disp_x);
    const int eff_w = wide_view ? EffectiveDisplayWidth() : gpu.disp_w;
    const int page_y = static_cast<int>(page) * (kWideBaseHeight / 2);
    const int disp_h = std::max(1, gpu.disp_h);
    return {static_cast<float>(margin), static_cast<float>(page_y),
            static_cast<float>(std::max(1, eff_w)), static_cast<float>(disp_h)};
}

constexpr Uint32 kAaBlendSamplers = 3U;

void DrawAaBlend(FrameCommands cmd, PassSource& src, const AaCoverage& coverage,
                 SDL_GPUTextureSamplerBinding weights, SDL_GPUGraphicsPipeline* pipe,
                 SDL_GPUTexture* target, const SDL_Rect& dst, bool cycle)
{
    auto& gpu = ActiveGPU();
    auto ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F);
    const std::array<SDL_GPUTextureSamplerBinding, kAaBlendSamplers> inputs = {{
        {src.tex, gpu.res.linear_sampler.Get()},
        weights,
        coverage.Bind(ubo, src.tex),
    }};
    DrawFullscreenPassBindings(cmd, pipe, target, false, dst, inputs, ubo, cycle);
    src = {target, dst, static_cast<unsigned>(dst.w), static_cast<unsigned>(dst.h), src.color};
}

void RunSmaaPass(FrameCommands cmd, PassSource& src, int out_w, int out_h,
                 const SDL_Rect& orig_src_rect, bool midpoint, std::size_t page,
                 const AaCoverage& coverage)
{
    const auto w = static_cast<unsigned>(out_w);
    const auto h = static_cast<unsigned>(out_h);
    const SDL_Rect dst{0, 0, out_w, out_h};
    const SDL_GPUTextureFormat out_fmt = ScenePostFmt();
    const bool reuse_edge = (out_fmt == kPostFmt);
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::SmaaEdge), w, h);
    SDL_GPUTexture* weight_tex = EnsurePostTarget(PostPass(PostSlot::SmaaWeight), w, h);
    SDL_GPUTexture* blend_tex =
        reuse_edge ? edge_tex : EnsurePostTarget(PostPass(PostSlot::SmaaBlend), w, h, out_fmt);
    SDL_GPUGraphicsPipeline* edge_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaEdge), kPostSmaaEdgeFragSpv,
                           kPostSmaaEdgeFragSpvLen, kPostFmt, 2U, 2U);
    SDL_GPUGraphicsPipeline* weight_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaWeight), kPostSmaaWeightFragSpv,
                           kPostSmaaWeightFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::SmaaBlend), kPostSmaaBlendFragSpv,
                           kPostSmaaBlendFragSpvLen, out_fmt, kAaBlendSamplers);
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    if (edge_tex == nullptr || weight_tex == nullptr || blend_tex == nullptr ||
        edge_pipe == nullptr || weight_pipe == nullptr || blend_pipe == nullptr ||
        depth_tex == nullptr)
    {
        return;
    }
    const std::array<SDL_GPUTextureSamplerBinding, 2> edge_bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {depth_tex, ActiveGPU().res.sampler.Get()},
    }};
    const PresentUbo edge_ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F);
    const std::array<float, kVec4Count> depth_rect =
        BuildDepthRectUbo(ActiveGPU(), orig_src_rect, midpoint, page);
    DrawFullscreenPassUbos(cmd, edge_pipe, edge_tex, false, dst, edge_bindings, &edge_ubo,
                           static_cast<Uint32>(sizeof(edge_ubo)), depth_rect.data(),
                           static_cast<Uint32>(sizeof(depth_rect)));
    DrawFullscreenPass(cmd, weight_pipe, weight_tex, false, dst, edge_tex,
                       MakePresentUbo(dst, w, h, dst, 0.0F));
    DrawAaBlend(cmd, src, coverage, {weight_tex, ActiveGPU().res.linear_sampler.Get()}, blend_pipe,
                blend_tex, dst, false);
}

void RunCmaa2Pass(FrameCommands cmd, PassSource& src, int out_w, int out_h,
                  const AaCoverage& coverage)
{
    const auto w = static_cast<unsigned>(out_w);
    const auto h = static_cast<unsigned>(out_h);
    const SDL_Rect dst{0, 0, out_w, out_h};
    const SDL_GPUTextureFormat out_fmt = ScenePostFmt();
    SDL_GPUTexture* edge_tex = EnsurePostTarget(PostPass(PostSlot::Cmaa2Edge), w, h);
    SDL_GPUTexture* blend_tex = EnsurePostTarget(PostPass(PostSlot::Cmaa2Blend), w, h, out_fmt);
    SDL_GPUGraphicsPipeline* edge_pipe = EnsurePostPipeline(
        PostPass(PostSlot::Cmaa2Edge), kPostCmaa2EdgeFragSpv, kPostCmaa2EdgeFragSpvLen, kPostFmt);
    SDL_GPUGraphicsPipeline* blend_pipe =
        EnsurePostPipeline(PostPass(PostSlot::Cmaa2Blend), kPostCmaa2BlendFragSpv,
                           kPostCmaa2BlendFragSpvLen, out_fmt, kAaBlendSamplers);
    if (edge_tex == nullptr || blend_tex == nullptr || edge_pipe == nullptr ||
        blend_pipe == nullptr)
    {
        return;
    }
    DrawFullscreenPass(cmd, edge_pipe, edge_tex, false, dst, src.tex,
                       MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F), true);
    DrawAaBlend(cmd, src, coverage, {edge_tex, ActiveGPU().res.sampler.Get()}, blend_pipe,
                blend_tex, dst, true);
}

struct BloomMip
{
    unsigned w = 1U;
    unsigned h = 1U;
    SDL_Rect rect{0, 0, 1, 1};
    SDL_GPUTexture* down = nullptr;
    SDL_GPUTexture* up = nullptr;
    SDL_GPUGraphicsPipeline* down_pipe = nullptr;
    SDL_GPUGraphicsPipeline* up_pipe = nullptr;
};

constexpr std::size_t kBloomMipCount = 4U;

bool PrepareBloomMips(std::array<BloomMip, kBloomMipCount>& mips, unsigned full_w, unsigned full_h,
                      SDL_GPUTextureFormat fmt)
{
    constexpr std::array<PostSlot, kBloomMipCount> kDownSlots = {
        PostSlot::BloomDown0, PostSlot::BloomDown1, PostSlot::BloomDown2, PostSlot::BloomDown3};
    constexpr Uint32 kTwoSamplers = 2U;
    unsigned cur_w = full_w;
    unsigned cur_h = full_h;
    for (std::size_t i = 0U; i < kBloomMipCount; ++i)
    {
        cur_w = std::max(1U, cur_w / 2U);
        cur_h = std::max(1U, cur_h / 2U);
        mips[i].w = cur_w;
        mips[i].h = cur_h;
        mips[i].rect = {0, 0, static_cast<int>(cur_w), static_cast<int>(cur_h)};
        mips[i].down = EnsurePostTarget(PostPass(kDownSlots[i]), cur_w, cur_h, fmt);
        mips[i].down_pipe = EnsurePostPipeline(PostPass(kDownSlots[i]), kPostBloomDownFragSpv,
                                               kPostBloomDownFragSpvLen, fmt);
        if (!mips[i].down || !mips[i].down_pipe)
        {
            return false;
        }
    }
    constexpr std::array<PostSlot, 3U> kPyramidUpSlots = {PostSlot::BloomUp0, PostSlot::BloomUp1,
                                                          PostSlot::BloomUp2};
    for (std::size_t i = 0U; i < kPyramidUpSlots.size(); ++i)
    {
        mips[i].up = EnsurePostTarget(PostPass(kPyramidUpSlots[i]), mips[i].w, mips[i].h, fmt);
        mips[i].up_pipe = EnsurePostPipeline(PostPass(kPyramidUpSlots[i]), kPostBloomUpFragSpv,
                                             kPostBloomUpFragSpvLen, fmt, kTwoSamplers);
        if (!mips[i].up || !mips[i].up_pipe)
        {
            return false;
        }
    }
    return true;
}

void RunBloomPass(FrameCommands cmd, PassSource& src, int mip_w, int mip_h, int intensity,
                  float bloom_damp = 1.0F)
{
    constexpr float kBloomThreshold = 0.85F;
    constexpr float kLinearBloomThreshold = 0.70F;
    constexpr float kBloomStrength = 0.09F;
    constexpr float kBloomRadius = 1.15F;
    constexpr float kMipBlendWeight = 0.65F;
    constexpr float kBloomRadiusBase = 0.80F;
    constexpr float kBloomRadiusGain = 0.20F;
    constexpr Uint32 kTwoSamplers = 2U;
    const auto full_w = static_cast<unsigned>(mip_w);
    const auto full_h = static_cast<unsigned>(mip_h);
    const SDL_Rect dst{0, 0, mip_w, mip_h};
    const SDL_GPUTextureFormat fmt = ScenePostFmt();
    std::array<BloomMip, kBloomMipCount> mips{};
    SDL_GPUTexture* up = EnsurePostTarget(PostPass(PostSlot::BloomUp), full_w, full_h, fmt);
    SDL_GPUGraphicsPipeline* pup =
        EnsurePostPipeline(PostPass(PostSlot::BloomUp), kPostBloomUpFragSpv, kPostBloomUpFragSpvLen,
                           fmt, kTwoSamplers);
    if (!up || !pup ||
        !PrepareBloomMips(mips, static_cast<unsigned>(mip_w), static_cast<unsigned>(mip_h), fmt))
    {
        return;
    }
    PresentUbo u0 = MakePresentUbo(src.rect, src.tex_w, src.tex_h, mips[0].rect, 1.0F);
    const bool linear_bloom = fmt != kPostFmt;
    u0.disp_h = linear_bloom ? kLinearBloomThreshold : kBloomThreshold;
    u0.pad = linear_bloom && !src.Linear() ? 1.0F : 0.0F;
    DrawFullscreenPass(cmd, mips[0].down_pipe, mips[0].down, false, mips[0].rect, src.tex, u0,
                       true);
    for (std::size_t i = 1U; i < kBloomMipCount; ++i)
    {
        const auto& prev = mips[i - 1U];
        DrawFullscreenPass(cmd, mips[i].down_pipe, mips[i].down, false, mips[i].rect, prev.down,
                           MakePresentUbo(prev.rect, prev.w, prev.h, mips[i].rect, 0.0F), true);
    }
    auto* linear = ActiveGPU().res.linear_sampler.Get();
    SDL_GPUTexture* coarse = mips[kBloomMipCount - 1U].down;
    for (std::size_t idx = kBloomMipCount - 1U; idx > 0U; --idx)
    {
        auto& cur = mips[idx - 1U];
        PresentUbo uup = MakePresentUbo(cur.rect, cur.w, cur.h, cur.rect, kMipBlendWeight);
        uup.disp_h = 1.0F;
        DrawFullscreenPassBindings(cmd, cur.up_pipe, cur.up, false, cur.rect,
                                   {{{cur.down, linear}, {coarse, linear}}}, uup, true);
        coarse = cur.up;
    }
    const float scale = EffectIntensityScalar(intensity);
    PresentUbo uup =
        MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, kBloomStrength * scale * bloom_damp);
    uup.disp_h = kBloomRadius * (kBloomRadiusBase + (kBloomRadiusGain * scale));
    const auto color = WorldColor(fmt);
    uup.pad = color == SceneColor::Linear && !src.Linear() ? 2.0F : u0.pad;
    DrawFullscreenPassBindings(cmd, pup, up, false, dst, {{{src.tex, linear}, {coarse, linear}}},
                               uup, true);
    src = {up, dst, full_w, full_h, color};
}

std::array<float, 2> GroundFocusAnchor(const FieldEnvironment& field,
                                       const std::array<float, kVec4Count>& depth_rect,
                                       std::size_t page) noexcept
{
    const bool target = IsBattleRegion(field.region) &&
                        (field.battle_visual_flags & SceneBattleVisTargetActor) != 0U;
    const int x = target ? field.target_actor_x : field.foot_x;
    const int y = target ? field.target_actor_y : field.foot_y;
    const float fx =
        (static_cast<float>(x + psx::WidescreenHostExtraCols()) - depth_rect[0]) / depth_rect[2];
    const float page_y = static_cast<float>(static_cast<int>(page) * (kWideBaseHeight / 2));
    const float fy = ((static_cast<float>(y + 3) + page_y) - depth_rect[1]) / depth_rect[3];
    const bool anchored = y > 0 && fy > 0.0F && fy < 1.0F && fx > 0.0F && fx < 1.0F;
    return {anchored ? fx : 0.5F, anchored ? fy : 0.54F};
}

void RunDofPass(FrameCommands cmd, PassSource& src, int out_w, int out_h,
                const SDL_Rect& orig_src_rect, bool midpoint, std::size_t page, int intensity)
{
    constexpr float kFocusBand = 0.10F;
    constexpr float kBlurRadius = 1.6F;
    constexpr float kMaxRadius = 8.0F;
    constexpr Uint32 kTwoSamplers = 2U;
    constexpr Uint32 kTwoUbos = 2U;
    const float scale = EffectIntensityScalar(intensity);
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    if (!has_depth || depth_tex == nullptr)
    {
        return;
    }
    const auto w = static_cast<unsigned>(out_w);
    const auto h = static_cast<unsigned>(out_h);
    const SDL_Rect dst{0, 0, out_w, out_h};
    const SDL_GPUTextureFormat fmt = ScenePostFmt();
    SDL_GPUTexture* dof_tex = EnsurePostTarget(PostPass(PostSlot::Dof), w, h, fmt);
    SDL_GPUGraphicsPipeline* dof_pipe = EnsurePostPipeline(
        PostPass(PostSlot::Dof), kPostDofFragSpv, kPostDofFragSpvLen, fmt, kTwoSamplers, kTwoUbos);
    if (dof_tex == nullptr || dof_pipe == nullptr)
    {
        return;
    }
    const auto& gpu = ActiveGPU();
    const auto& field = gpu.present.pages[page].environment;
    const auto depth_rect = BuildDepthRectUbo(gpu, orig_src_rect, midpoint, page);
    const auto anchor = GroundFocusAnchor(field, depth_rect, page);
    PresentUbo ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, anchor[0]);
    ubo.disp_h = anchor[1];
    ubo.disp_w = kFocusBand;
    ubo.pad = std::min(kMaxRadius, kBlurRadius * scale * ubo.src_h / depth_rect[3]);
    const std::array<SDL_GPUTextureSamplerBinding, 2> bindings = {{
        {src.tex, ActiveGPU().res.linear_sampler.Get()},
        {depth_tex, ActiveGPU().res.sampler.Get()},
    }};
    DrawFullscreenPassUbos(cmd, dof_pipe, dof_tex, false, dst, bindings, &ubo,
                           static_cast<Uint32>(sizeof(ubo)), depth_rect.data(),
                           static_cast<Uint32>(sizeof(depth_rect)), true);
    src = {dof_tex, dst, w, h, src.color};
}

struct DisplayEffectSpec
{
    PostSlot slot = PostSlot::DisplayCrt;
    ShaderBlob blob{};
};

DisplayEffectSpec ResolveDisplayEffectSpec(DisplayEffect effect) noexcept
{
    switch (effect)
    {
    case DisplayEffect::Crt:
    case DisplayEffect::NtscCrt:
        return {PostSlot::DisplayCrt, {kPostCrtFragSpv, kPostCrtFragSpvLen}};
    case DisplayEffect::CrtHeavy:
    case DisplayEffect::NtscCrtHeavy:
        return {PostSlot::DisplayCrtHeavy, {kPostCrtHeavyFragSpv, kPostCrtHeavyFragSpvLen}};
    case DisplayEffect::Ntsc:
        return {PostSlot::DisplayNtsc, {kPostNtscFragSpv, kPostNtscFragSpvLen}};
    case DisplayEffect::Lcd:
        return {PostSlot::DisplayLcd, {kPostLcdFragSpv, kPostLcdFragSpvLen}};
    case DisplayEffect::SelectiveGlow:
        return {PostSlot::DisplaySelectiveGlow,
                {kPostSelectiveGlowFragSpv, kPostSelectiveGlowFragSpvLen}};
    case DisplayEffect::CoolShadows:
        return {PostSlot::DisplayCoolShadows,
                {kPostCoolShadowsFragSpv, kPostCoolShadowsFragSpvLen}};
    default:
        return {};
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

bool IsExactFullTarget(const PassSource& src, const SDL_Rect& dst, unsigned dw,
                       unsigned dh) noexcept
{
    return src.rect.x == 0 && src.rect.y == 0 && src.rect.w == dst.w && src.rect.h == dst.h &&
           src.tex_w == dw && src.tex_h == dh;
}

bool TryRunFsr1Pass(FrameCommands cmd, const PassSource& src, SDL_GPUTexture* target_tex,
                    SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, bool clear_target)
{
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    const PostSlot rcas_slot = target_fmt == kPostFmt ? PostSlot::FsrRcas : PostSlot::FsrRcasScreen;
    SDL_GPUGraphicsPipeline* rcas_pipe = EnsurePostPipeline(
        PostPass(rcas_slot), kPostFsrRcasFragSpv, kPostFsrRcasFragSpvLen, target_fmt);
    if (rcas_pipe == nullptr)
    {
        return false;
    }
    const SDL_Rect mid{0, 0, dst_rect.w, dst_rect.h};
    SDL_GPUTexture* rcas_src = src.tex;
    const bool details = ActiveGPU().present.light_controls.diorama_details;
    // RCAS already clamps to the source page. A cropped 1:1 view needs no EASU copy.
    const bool resample = details ? src.rect.w != dst_rect.w || src.rect.h != dst_rect.h
                                  : !IsExactFullTarget(src, dst_rect, dw, dh);
    auto sharpen = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst_rect, 0.0F);
    if (resample)
    {
        const SDL_GPUTextureFormat easu_fmt = ScenePostFmt();
        rcas_src = EnsurePostTarget(PostPass(PostSlot::FsrEasu), dw, dh, easu_fmt);
        SDL_GPUGraphicsPipeline* easu_pipe = EnsurePostPipeline(
            PostPass(PostSlot::FsrEasu), kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, easu_fmt);
        if (rcas_src == nullptr || easu_pipe == nullptr)
        {
            return false;
        }
        auto easu = MakePresentUbo(src.rect, src.tex_w, src.tex_h, mid, 0.0F);
        easu.pad = static_cast<float>(details);
        DrawFullscreenPass(cmd, easu_pipe, rcas_src, false, mid, src.tex, easu, true);
        sharpen = MakePresentUbo(mid, dw, dh, dst_rect, 0.0F);
    }
    if (details)
    {
        sharpen.preset = std::min(static_cast<float>(dst_rect.w) / static_cast<float>(src.rect.w),
                                  static_cast<float>(dst_rect.h) / static_cast<float>(src.rect.h));
    }
    DrawFullscreenPass(cmd, rcas_pipe, target_tex, clear_target, dst_rect, rcas_src, sharpen);
    return true;
}

bool NeedsDisplayEncoder(const PassSource& cur) noexcept
{
    const auto& present = ActiveGPU().present;
    return present.HdrActive() ||
           (cur.color != SceneColor::DisplayRgb && present.hdr.tonemap != TonemapMode::None);
}

bool RunFsr1ScreenPass(FrameCommands cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                       SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect,
                       int& output_filter)
{
    if (NeedsDisplayEncoder(cur))
    {
        const auto dw = static_cast<unsigned>(dst_rect.w);
        const auto dh = static_cast<unsigned>(dst_rect.h);
        const SDL_GPUTextureFormat hdr_fmt = ScenePostFmt();
        SDL_GPUTexture* hdr_out =
            EnsurePostTarget(PostPass(PostSlot::DisplayHdrOut), dw, dh, hdr_fmt);
        const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
        // A failed intermediate must still pass through the display encoder.
        output_filter = static_cast<int>(OutputFilter::Bilinear);
        if (hdr_out != nullptr && TryRunFsr1Pass(cmd, cur, hdr_out, hdr_fmt, scaled_rect, false))
        {
            cur = {hdr_out, scaled_rect, dw, dh, cur.color};
            output_filter = static_cast<int>(OutputFilter::Nearest);
        }
        return false;
    }
    return TryRunFsr1Pass(cmd, cur, target_tex, target_fmt, dst_rect, true);
}

bool RunOutputScalePass(FrameCommands cmd, const PassSource& src, SDL_GPUTexture* target_tex,
                        SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect,
                        int output_filter, bool clear_target)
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
    PresentUbo pubo = BuildPresentPassUbo(src, dst_rect, output_filter);
    if (target_fmt == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
    {
        pubo.pad = 2.0F; // Unencoded scene on its way to a display effect.
    }
    const PresentHdrUbo hdr_ubo{};
    const std::array<SDL_GPUTextureSamplerBinding, 1> bindings = {
        {{src.tex, ActiveGPU().res.linear_sampler.Get()}}};
    DrawFullscreenPassUbos(cmd, pipe, target_tex, clear_target, dst_rect, bindings, &pubo,
                           static_cast<Uint32>(sizeof(pubo)), &hdr_ubo,
                           static_cast<Uint32>(sizeof(hdr_ubo)));
    return true;
}

struct LightSceneModUbo
{
    std::array<float, kVec4Count> header{0.0F, 1.0F, 0.0F, 0.0F};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> pos_radius{};
    std::array<std::array<float, kVec4Count>, kMaxDynamicLights> color_pad{};
};

struct LightView
{
    SDL_Rect rect;
    PresentUbo ubo;
    int spacing;
    int levels;
    float reach;
    float refine_flag;
    LightSceneModUbo lights{};
    std::size_t dominant = 0U;
};

constexpr float kPercent = 0.01F;

float CompositeFlags(const GPUContext& gpu, SceneEnvironment region, int effective_soft_shadows)
{
    constexpr unsigned kLongShadow = 1U;
    constexpr int kHighShadowLevel = 3;
    constexpr unsigned kOcclusion = 2U;
    constexpr unsigned kBattle = 16U;
    constexpr unsigned kRim = 4U;
    const auto& c = gpu.present.light_controls;
    return static_cast<float>((effective_soft_shadows >= kHighShadowLevel ? kLongShadow : 0U) |
                              (c.ambient_occlusion != 0 && region != SceneMap ? kOcclusion : 0U) |
                              (IsBattleRegion(region) ? kBattle : 0U) |
                              (c.rim_lighting != 0 ? kRim : 0U));
}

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
constexpr std::size_t kLightAoModUboBytes = 80U;
constexpr std::size_t kLightCompositeModUboBytes = 336U;
constexpr std::size_t kFieldModUboBytes = 112U;
constexpr float kSrgbLinearCutoff = 0.04045F;
constexpr float kSrgbLinearScale = 12.92F;
constexpr float kSrgbCurveOffset = 0.055F;
constexpr float kSrgbCurveScale = 1.055F;
constexpr float kSrgbGamma = 2.4F;
constexpr float kFlickerEpsilon = 0.001F;
constexpr std::size_t kWeatherParticleUboBytes = 16U;

struct LightAoModUbo
{
    std::array<float, kVec4Count> mod_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_params{1.0F, 1.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> shadow_map_params{0.0F, 0.0F, kOffscreenCoord, kOffscreenCoord};
    std::array<float, kVec4Count> dom_light_params{0.0F, 0.0F, 0.0F, 0.0F};
    std::array<float, kVec4Count> volume{};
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
    std::array<float, kVec4Count> ambient_tint{};
    std::array<float, kVec4Count> key_tint{};
};

static_assert(sizeof(LightSceneModUbo) == kLightSceneModUboBytes);
static_assert(sizeof(LightAoModUbo) == kLightAoModUboBytes);
static_assert(sizeof(LightCompositeModUbo) == kLightCompositeModUboBytes);
static_assert(sizeof(FieldModUbo) == kFieldModUboBytes);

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

SDL_GPUTexture* EnsureFallbackTex(FrameCommands cmd, GPUTextureHandle& slot,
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
    const SDL_GPUTransferBufferCreateInfo tinfo{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                                kFallbackPixelBytes, 0U};
    GPUTransferBufferHandle xfer(dev, SDL_CreateGPUTransferBuffer(dev, &tinfo));
    if (!xfer)
    {
        return nullptr;
    }
    void* mapped = SDL_MapGPUTransferBuffer(dev, xfer.Get(), false);
    if (!mapped)
    {
        return nullptr;
    }
    std::memcpy(mapped, pixel.data(), pixel.size());
    SDL_UnmapGPUTransferBuffer(dev, xfer.Get());
    GPUTextureHandle texture{
        dev, CreateFrameTexture2D(dev, 1U, 1U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_SAMPLECOUNT_1, SDL_GPU_TEXTUREUSAGE_SAMPLER)};
    if (!texture)
    {
        return nullptr;
    }
    const ScopedCopyPass copy{cmd};
    if (!copy)
    {
        return nullptr;
    }
    const SDL_GPUTextureTransferInfo src{xfer.Get(), 0U, 1U, 1U};
    const SDL_GPUTextureRegion dst{texture.Get(), 0U, 0U, 0U, 0U, 0U, 1U, 1U, 1U};
    SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
    slot = std::move(texture);
    return slot.Get();
}

SDL_GPUTexture* EnsureNormalFallbackTex(FrameCommands cmd)
{
    constexpr std::array<std::uint8_t, 4> kNeutral{128U, 128U, 217U, 0U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.normal_fallback_tex, kNeutral);
}

struct LightViewAnchor
{
    float x = kOffscreenCoord;
    float y = kOffscreenCoord;
};

constexpr int kSceneMinScreenX = -(psx::kMaxWidescreenExtraCols + 64);
constexpr int kSceneMaxScreenX = kWideBaseWidth + psx::kMaxWidescreenExtraCols + 64;
constexpr int kSceneMaxScreenY = 260;

constexpr bool ValidSceneScreenPos(int x, int y) noexcept
{
    return (x != 0 || y != 0) && x > kSceneMinScreenX && x < kSceneMaxScreenX && y > 0 &&
           y < kSceneMaxScreenY;
}

LightViewAnchor ProjectScreenToLightView(float sx, float sy, int wide_margin,
                                         const PresentUbo& view_ubo) noexcept
{
    constexpr float kPageHeight = static_cast<float>(kWideBaseHeight / 2);
    const float overscan_y =
        view_ubo.tex_h - (std::floor(view_ubo.tex_h / kPageHeight) * kPageHeight);
    return {
        .x = sx + static_cast<float>(wide_margin) - view_ubo.tex_w,
        .y = sy - overscan_y,
    };
}

bool ProjectViewLight(const LightViewQuery& query, RenderDynamicLight& light) noexcept
{
    float sx = light.x;
    float sy = light.y;
    if (light.space == LightSpace::World)
    {
        sx -= query.field.cam_x;
        sy -= query.field.cam_y;
    }
    else if (light.space == LightSpace::Actor)
    {
        if (IsBattleRegion(query.field.region) &&
            (query.field.battle_visual_flags & SceneBattleVisActiveActor) != 0U)
        {
            sx += static_cast<float>(query.field.active_actor_x);
            sy += static_cast<float>(query.field.active_actor_y);
        }
        else if (ValidSceneScreenPos(query.field.foot_x, query.field.foot_y))
        {
            sx += static_cast<float>(query.field.foot_x);
            sy += static_cast<float>(query.field.foot_y);
        }
        else
        {
            return false;
        }
    }
    const auto pos = ProjectScreenToLightView(sx, sy, query.wide_margin, query.view);
    if (pos.x + light.radius <= 0.0F || pos.y + light.radius <= 0.0F ||
        pos.x - light.radius >= query.view.dst_w || pos.y - light.radius >= query.view.dst_h ||
        light.color_rgb == 0U)
    {
        return false;
    }
    light.x = pos.x;
    light.y = pos.y;
    if (query.animate && light.flicker_amp > kFlickerEpsilon && light.flicker_hz > kFlickerEpsilon)
    {
        constexpr float kTwoPi = 6.28318530718F;
        const float time_sec = static_cast<float>(query.field.frame) / 30.0F;
        light.intensity *=
            1.0F + light.flicker_amp * std::sin(time_sec * light.flicker_hz * kTwoPi);
    }
    return light.intensity > kFlickerEpsilon;
}

bool PrepareLightEmitters(LightView& view, const FieldEnvironment& field, bool include_particles)
{
    auto& mod = view.lights;
    const auto& present = ActiveGPU().present;
    mod.header[2] = present.flash_reduction
                        ? 0.0F
                        : EffectIntensityScalar(present.light_controls.spell_impact_fx);
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool animate = !present.light_controls.reduced_motion && !present.flash_reduction;
    const LightViewQuery query{field,   view.ubo,         margin, include_particles && animate,
                               animate, &ProjectViewLight};
    std::array<RenderDynamicLight, kMaxDynamicLights> lights{};
    const auto count = FillViewLights(lights.data(), lights.size(), &query);
    if (HasRenderMaterialOverrides())
    {
        const auto mat = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
        mod.header[1] = mat.active ? mat.emissive_gain : 1.0F;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& light = lights[i];
        mod.pos_radius[i] = {light.x, light.y, light.radius, light.intensity};
        const LinearRgb lin = Rgb24ToLinear(light.color_rgb);
        mod.color_pad[i] = {lin.r, lin.g, lin.b, 0.0F};
        if (light.intensity > lights[view.dominant].intensity)
        {
            view.dominant = i;
        }
    }
    mod.header[0] = static_cast<float>(count);
    return count != 0U;
}

std::array<float, kVec4Count> PackMatProfile(const RenderMaterialProfile& m) noexcept
{
    return m.active ? std::array<float, kVec4Count>{m.roughness, m.metallic, m.normal_strength,
                                                    m.specular_strength}
                    : std::array<float, kVec4Count>{kDefaultRoughness, 0.0F, 0.0F, 0.0F};
}

struct CascadeQualitySpec
{
    int spacing;
    int levels;
    float refine_flag;
};

constexpr std::array<CascadeQualitySpec, 5> kCascadeQualitySpecs = {{
    {4, 4, 0.5F}, // 0: No retail sources, explicit pack lights only
    {4, 4, 0.5F}, // 1: Short reach, keep the same near-field occlusion as Medium
    {4, 5, 0.5F}, // 2: Medium, refine through the 8-pixel grid
    {2, 6, 0.5F}, // 3: High, same physical reach with a denser grid
    {2, 6, 1.0F}, // 4: Ultra
}};

constexpr CascadeQualitySpec ResolveCascadeQuality(int quality) noexcept
{
    const int clamped = std::clamp(quality, 0, static_cast<int>(kCascadeQualitySpecs.size() - 1U));
    return kCascadeQualitySpecs[static_cast<std::size_t>(clamped)];
}

LightView MakeLightView(const PassSource& src, SceneEnvironment region, float fade,
                        const RenderAtmosphereOverride& atmo)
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
    const SDL_Rect dst{0, 0, std::max(1, (src.rect.w + scale - 1) / scale),
                       std::max(1, (src.rect.h + scale - 1) / scale)};
    auto ubo = MakePresentUbo(src.rect, src.tex_w, src.tex_h, dst, 0.0F);
    const float origin_x =
        (static_cast<float>(src.rect.x) / static_cast<float>(scale)) + static_cast<float>(margin);
    const float origin_y = static_cast<float>(src.rect.y) / static_cast<float>(scale);
    ubo.tex_w = origin_x;
    ubo.tex_h = origin_y;
    const float rad_mul = atmo.radiance_gain.value_or(1.0F);
    const float reach_mul = atmo.radiance_reach.value_or(1.0F);
    const float base_shadow =
        eff.soft_shadows != 0
            ? static_cast<float>(gpu.present.light_controls.shadow_strength) * kPercent
            : 0.0F;
    ubo.disp_h = base_shadow;
    ubo.disp_w =
        static_cast<float>(gpu.present.light_controls.light_intensity) * kPercent * fade * rad_mul;
    ubo.pad = CompositeFlags(gpu, region, eff.soft_shadows);
    constexpr float kBattleReach = 0.65F;
    const float reach =
        static_cast<float>(gpu.present.light_controls.light_reach) * kPercent * reach_mul;
    return {dst,
            ubo,
            spacing,
            spec.levels,
            IsBattleRegion(region) ? reach * kBattleReach : reach,
            spec.refine_flag};
}

PresentUbo CascadeUniforms(const LightView& view, SDL_Rect grid, int level, int tiles, bool has_far)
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
                      .disp_w = has_far ? 1.0F : 0.0F,
                      .pad = view.refine_flag};
}

SDL_GPUTexture* TraceCascades(FrameCommands cmd, const LightView& view, SDL_GPUTexture* scene,
                              SDL_GPUTextureFormat light_fmt)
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
        const auto ubo = CascadeUniforms(view, grid, level, tiles, level + 1 < levels);
        auto* sampler = ActiveGPU().res.linear_sampler.Get();
        const std::array<SDL_GPUTextureSamplerBinding, 2> inputs = {
            {{scene, sampler}, {farther, sampler}}};
        DrawFullscreenPassBindings(cmd, pipe, target, true, dst, inputs, ubo);
        farther = target;
    }
    return farther;
}

SDL_GPUTexture* GatherLighting(FrameCommands cmd, const LightView& view, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* depth)
{
    if (view.ubo.preset == 0.0F)
    {
        return mask;
    }
    const SDL_GPUTextureFormat light_fmt = LinearLightFormat();
    auto& slot = PostPass(PostSlot::LightScene);
    auto* scene = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                   static_cast<unsigned>(view.rect.h), light_fmt);
    auto* pipe = EnsurePostPipeline(slot, kLightSceneSpv, kLightSceneSpvLen, light_fmt,
                                    kLightSceneSamplers, 2U);
    if (!pipe || !scene)
    {
        return nullptr;
    }
    auto* sampler = ActiveGPU().res.sampler.Get();
    const std::array<SDL_GPUTextureSamplerBinding, kLightSceneSamplers> inputs = {
        {{src, sampler}, {mask, sampler}, {depth, sampler}}};
    DrawFullscreenPassUbos(cmd, pipe, scene, false, view.rect, inputs, &view.ubo,
                           static_cast<Uint32>(sizeof(view.ubo)), &view.lights,
                           static_cast<Uint32>(sizeof(view.lights)), true);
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
    const bool active = gpu.LightingEnabled() || gpu.present.BattleRevealActiveFor(
                                                     gpu.present.pages[page].environment.region);
    return active && gpu.present.pages[page].light && mask.target &&
           static_cast<int>(mask.target_w) == WideLogicalWidth();
}

SDL_GPUTexture* EnsureDepthFallbackTex(FrameCommands cmd)
{
    constexpr std::array<std::uint8_t, 4> kZero{0U, 0U, 0U, 0U};
    return EnsureFallbackTex(cmd, ActiveGPU().targets.depth_fallback_tex, kZero);
}

SDL_GPUTexture* ResolveSceneDepthTex(FrameCommands cmd, bool midpoint, std::size_t page,
                                     bool& has_depth)
{
    const auto& gpu = ActiveGPU();
    const bool page_ready = gpu.present.pages[page].HasSceneDepth(midpoint);
    const PostSlot slot = midpoint ? PostSlot::SceneDepthMidpoint : PostSlot::SceneDepth;
    SDL_GPUTexture* tex = (gpu.targets.scene_depth_mrt_supported && page_ready)
                              ? PostPass(slot).target.Get()
                              : nullptr;
    has_depth = tex != nullptr;
    return has_depth ? tex : EnsureDepthFallbackTex(cmd);
}

constexpr int EffectiveExperimentalShadowMode(const GPUContext& gpu,
                                              SceneEnvironment region) noexcept
{
    return region == SceneMap ? 0 : gpu.present.light_controls.experimental_shadow_mode;
}

float ProjectionFocalPixels(const GPUContext& gpu, const PresentUbo& view) noexcept
{
    constexpr float kFieldFocal = 1000.0F;
    const auto page = DisplayPageIndex(static_cast<int>(view.tex_h));
    const float focal = gpu.present.pages[page].projection_focal;
    return focal > 0.0F ? focal : kFieldFocal;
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

LightAoModUbo BuildLightAoModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                 bool has_depth, const RenderAtmosphereOverride& atmo,
                                 const LightView& view)
{
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
        },
        gpu.present.feature_caps);
    const float ao_mul = AmbientOcclusionStrengthScalar(eff.ambient_occlusion);
    const float ao_rad = AmbientOcclusionRadiusScalar(eff.ambient_occlusion);
    const auto& dom = view.lights.pos_radius[view.dominant];
    const float exp_shadow_mode =
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region));
    const auto& controls = gpu.present.light_controls;
    const auto dust =
        ApplyBoolOverride(gpu.present.field_effects.ambient_particles, atmo.ambient_particles);
    const bool animate = controls.diorama_details && !controls.reduced_motion &&
                         !IsBattleRegion(field.region) && !gpu.present.flash_reduction;
    const LightAoModUbo mod_ubo{
        .mod_params = {atmo.ao_strength.value_or(1.0F) * ao_mul,
                       gpu.present.flash_reduction ? 0.0F : atmo.shaft_strength.value_or(1.0F),
                       atmo.sun_azimuth.value_or(0.0F), atmo.sun_azimuth.has_value() ? 1.0F : 0.0F},
        .shadow_params = {atmo.shadow_strength.value_or(1.0F), atmo.shadow_softness.value_or(1.0F),
                          ao_rad, static_cast<float>(controls.diorama_details)},
        .shadow_map_params = {ProjectionFocalPixels(gpu, view.ubo), has_depth ? 1.0F : 0.0F, dom[0],
                              dom[1]},
        .dom_light_params = {dom[2], dom[3], IsBattleRegion(field.region) ? 1.0F : 0.0F,
                             exp_shadow_mode},
        .volume = {field.cam_x, field.cam_y, animate ? EffectIntensityScalar(dust) : 0.0F, 0.0F},
    };
    return mod_ubo;
}

SDL_GPUTexture* GatherAoShadow(FrameCommands cmd, const LightView& view, SDL_GPUTexture* src,
                               SDL_GPUTexture* mask, SDL_GPUTexture* light,
                               SDL_GPUTexture* depth_tex, bool has_depth,
                               const FieldEnvironment& field, float sun_phase, float fade,
                               const RenderAtmosphereOverride& atmo)
{
    auto& slot = PostPass(PostSlot::LightAo);
    const auto& gpu = ActiveGPU();
    const auto fmt = LightAoFormat();
    auto* target = EnsurePostTarget(slot, static_cast<unsigned>(view.rect.w),
                                    static_cast<unsigned>(view.rect.h), fmt);
    constexpr unsigned kAoSamplers = 4U;
    auto* pipe = EnsurePostPipeline(slot, kLightAoSpv, kLightAoSpvLen, fmt, kAoSamplers, 2U);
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
    const LightAoModUbo mod_ubo = BuildLightAoModUbo(gpu, field, has_depth, atmo, view);
    DrawFullscreenPassUbos(cmd, pipe, target, false, view.rect, inputs, &ubo,
                           static_cast<Uint32>(sizeof(ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)), true);
    return target;
}

SDL_Rect LiveCappedPostRect(const GPUContext& gpu, const SDL_Rect& src) noexcept
{
    if (gpu.res.headless_mode || !gpu.res.window_claim || gpu.present.last_dst_rect.w <= 0 ||
        gpu.present.last_dst_rect.h <= 0)
    {
        return {0, 0, src.w, src.h};
    }
    const bool ssaa =
        gpu.present.light_controls.diorama_details && gpu.present.aa_mode == AntiAliasMode::Ssaa2x;
    return {0, 0, CappedPostDim(src.w, gpu.present.last_dst_rect.w, ssaa),
            CappedPostDim(src.h, gpu.present.last_dst_rect.h, ssaa)};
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
    constexpr std::size_t kSceneFadeSlot = 3U;
    ubo.depth_wet_params[kSceneFadeSlot] = std::clamp(fade, 0.0F, 1.0F);
    ubo.eye_candy_params = {
        EffectIntensityScalar(lc.contact_shadows), EffectIntensityScalar(lc.pbr_micro_relief),
        static_cast<float>(!lc.reduced_motion && (!lc.diorama_details || lc.impact_motion)),
        muted ? 0.0F : EffectIntensityScalar(lc.spell_impact_fx)};
    ubo.eye_candy_time = {
        lc.reduced_motion ? 0.0F : static_cast<float>(field.frame) * kEyeCandyFrameTimeScale,
        field.region == SceneWater ? 1.0F : 0.0F, IsBattleRegion(field.region) ? 1.0F : 0.0F,
        muted ? 1.0F : 0.0F};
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
        const int pri = ResolveCombatantAuraSignature(field.combatants[i]).priority;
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
                               const FieldEnvironment& field, const LightView& view) noexcept
{
    const auto& view_ubo = view.ubo;
    const auto& lc = gpu.present.light_controls;
    const bool muted = gpu.present.flash_reduction;
    const float aura_scalar = EffectIntensityScalar(gpu.present.field_effects.status_aura_fx);
    ubo.modern_params = {EffectIntensityScalar(lc.pbr_shading),
                         static_cast<float>(lc.diorama_details),
                         EffectIntensityScalar(lc.battle_modern_fx), aura_scalar};
    ubo.exp_mode_params = {
        static_cast<float>(lc.experimental_pbr_mode),
        static_cast<float>(EffectiveExperimentalShadowMode(gpu, field.region)),
        static_cast<float>(lc.experimental_spell_aura_mode),
        ResolveElementalSignature(field.active_element_mask).shader_element_hint};
    const int margin = (WideLogicalWidth() - kWideBaseWidth) / 2;
    const bool battle = IsBattleRegion(field.region);
    const BattleSplit split = battle ? ComputeBattleSplit(field, margin, view_ubo) : BattleSplit{};
    ubo.style_control_params = {0.0F, split.role_mode, split.theta, split.proj};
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
    if (!muted && !lc.reduced_motion)
    {
        FillBattleImpactFields(ubo, margin, view_ubo);
    }
    const auto& dom = view.lights.pos_radius[view.dominant];
    const auto& color = view.lights.color_pad[view.dominant];
    const bool spell_dim =
        !muted && battle && (field.battle_visual_flags & SceneBattleVisSpellActive) != 0U;
    ubo.direct_light_pos = {dom[0], dom[1], dom[2], spell_dim ? 1.0F : 0.0F};
    ubo.direct_light_color = {color[0], color[1], color[2], dom[3]};
    if (WantsAuraAnchors(field, aura_scalar, lc.experimental_spell_aura_mode))
    {
        FillAuraAnchors(ubo, field, margin, view_ubo, aura_scalar);
    }
}

LightCompositeModUbo BuildLightCompositeModUbo(const GPUContext& gpu, const FieldEnvironment& field,
                                               float sun_phase, float fade, bool has_mat_buf,
                                               bool has_depth, const RenderAtmosphereOverride& atmo,
                                               const LightView& view)
{
    constexpr float kTwoPi = 6.28318530718F;
    const float sun_az = atmo.sun_azimuth.value_or(sun_phase >= 0.0F ? sun_phase * kTwoPi : 0.95F);
    const auto m_ground = ResolveRenderMaterialForClass(MaterialSurfaceClass::Ground);
    const auto m_actor = ResolveRenderMaterialForClass(MaterialSurfaceClass::Actor);
    const auto m_raised = ResolveRenderMaterialForClass(MaterialSurfaceClass::Raised);
    // Reserve half a paper white for luminous surfaces feeding SDR bloom.
    constexpr float kBloomHeadroom = 1.5F;
    const bool float_bloom = !gpu.present.HdrActive() && gpu.present.post_effects.bloom != 0 &&
                             ScenePostFmt() != kPostFmt;
    const float hdr_headroom =
        float_bloom ? kBloomHeadroom : HdrHeadroom(gpu.present.hdr, gpu.present.active_hdr_mode);
    const float emissive_gain = m_ground.active ? m_ground.emissive_gain : 1.0F;
    constexpr float kSurfaceSheenDefault = 0.36F;
    const auto eff = ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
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
                        static_cast<float>(WorldColor(ScenePostFmt()) == SceneColor::Linear)},
        .hdr_shadow_params = {hdr_headroom, atmo.shadow_strength.value_or(1.0F),
                              atmo.shadow_softness.value_or(1.0F), emissive_gain},
        .depth_wet_params = {wetness, has_depth ? 1.0F : 0.0F, ProjectionFocalPixels(gpu, view.ubo),
                             0.0F},
    };
    FillEyeCandyUboFields(ubo, gpu, field, fade);
    FillBattleModernUboFields(ubo, gpu, field, view);
    return ubo;
}

SDL_GPUTexture* ResolveMaterialNormalTex(FrameCommands cmd, const GPUContext& gpu, bool midpoint,
                                         std::size_t page, bool& has_mat_buf)
{
    const PostSlot mat_slot =
        midpoint ? PostSlot::MaterialNormalMidpoint : PostSlot::MaterialNormal;
    SDL_GPUTexture* mat_tex =
        gpu.present.pages[page].material_normal ? PostPass(mat_slot).target.Get() : nullptr;
    has_mat_buf = mat_tex != nullptr;
    return mat_tex != nullptr ? mat_tex : EnsureNormalFallbackTex(cmd);
}

void CompositeLighting(FrameCommands cmd, PassSource& src, const LightView& view,
                       SDL_GPUTexture* mask, const FieldEnvironment& field, bool midpoint,
                       std::size_t page, float sun_phase, float fade,
                       const RenderAtmosphereOverride& atmo)
{
    bool has_depth = false;
    SDL_GPUTexture* depth_tex = ResolveSceneDepthTex(cmd, midpoint, page, has_depth);
    auto* light = depth_tex ? GatherLighting(cmd, view, src.tex, mask, depth_tex) : nullptr;
    if (!light)
    {
        return;
    }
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
    if (!gather || !pipe || !target || !mat_tex)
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
    const LightCompositeModUbo mod_ubo =
        BuildLightCompositeModUbo(gpu, field, sun_phase, fade, has_mat_buf, has_depth, atmo, view);
    DrawFullscreenPassUbos(cmd, pipe, target, false, capped, inputs, &view.ubo,
                           static_cast<Uint32>(sizeof(view.ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)), true);
    src = {target, capped, w, h, WorldColor(post_fmt)};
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
    eff.water_effects = ApplyBoolOverride(eff.water_effects, atmo.water_effects);
    eff.scene_detail = ApplyBoolOverride(eff.scene_detail, atmo.scene_detail);
    return eff;
}

constexpr int ResolveTimeVariant(int day_night_cycle) noexcept
{
    // The final three clock choices map to consecutive palette modifiers in the field shader.
    constexpr int kBlueHourMode = 8;
    constexpr int kBloodMoonMode = 10;
    return day_night_cycle >= kBlueHourMode && day_night_cycle <= kBloodMoonMode
               ? day_night_cycle - kBlueHourMode + 1
               : 0;
}

FieldModUbo BuildFieldModUbo(const GPUContext& gpu, const FieldEffects& eff,
                             const RenderAtmosphereOverride& atmo,
                             const RenderMaterialProfile& mat_g, bool has_tint, float refl_strength,
                             bool has_depth)
{
    const auto srgb = [](std::uint32_t rgb, float alpha)
    {
        return std::array{
            static_cast<float>((rgb >> kRgbRedShift) & kRgbChannelMask) / kRgbChannelMax,
            static_cast<float>((rgb >> kRgbGreenShift) & kRgbChannelMask) / kRgbChannelMax,
            static_cast<float>(rgb & kRgbChannelMask) / kRgbChannelMax, alpha};
    };
    const auto tint = [](std::optional<std::uint32_t> rgb)
    {
        const auto lin = Rgb24ToLinear(rgb.value_or(0xFFFFFFU));
        return std::array{lin.r, lin.g, lin.b, rgb ? 1.0F : 0.0F};
    };
    // Field geometry is centred around the camera's 4500-unit translation along view Z.
    constexpr float kDefaultDepthFogScale = 0.45F / 4500.0F;
    constexpr float kBuiltinDepthFogDensity = 0.14F;
    constexpr int kDefaultReflectionZoneMask = 3;
    const int time_variant = ResolveTimeVariant(eff.day_night_cycle);
    const std::uint32_t fog_rgb = atmo.fog_color.value_or(0xA8B8CCU);
    const float fog_density = atmo.fog_density.value_or(
        eff.depth_fog != 0 ? kBuiltinDepthFogDensity * EffectIntensityScalar(eff.depth_fog) : 0.0F);
    const std::uint32_t tint_rgb = has_tint ? mat_g.albedo_tint : 0xFFFFFFU;
    return {
        .fog_params = srgb(fog_rgb, fog_density),
        .tint_params = srgb(tint_rgb, 0.0F),
        .reflect_params = {refl_strength, atmo.reflection_ripple.value_or(1.0F),
                           static_cast<float>(
                               atmo.reflection_zone_mask.value_or(kDefaultReflectionZoneMask)),
                           static_cast<float>(ScenePostFmt() != kPostFmt)},
        .style_params = {static_cast<float>(eff.weather), static_cast<float>(eff.color_grade),
                         static_cast<float>(time_variant),
                         has_depth ? kDefaultDepthFogScale : 0.0F},
        .fx_scale = {static_cast<float>(gpu.present.light_controls.diorama_details),
                     EffectIntensityScalar(eff.scene_detail),
                     EffectIntensityScalar(eff.water_effects),
                     EffectIntensityScalar(eff.ambient_particles)},
        .ambient_tint = tint(atmo.ambient_color),
        .key_tint = tint(atmo.key_color),
    };
}

FieldEffects ResolveGatedFieldEffects(const GPUContext& gpu, SceneEnvironment region,
                                      const RenderAtmosphereOverride& atmo) noexcept
{
    FieldEffects eff = ResolveFieldEffects(gpu.present.field_effects, atmo);
    const auto gated = ResolveEffectiveRenderFeatures(
        {.depth_fog = eff.depth_fog, .surface_sheen = eff.surface_sheen}, gpu.present.feature_caps);
    eff.depth_fog = gated.depth_fog;
    eff.surface_sheen = gated.surface_sheen;
    // Forest leaves, camp embers and sand are regional. Generic dust belongs in beams only.
    const auto& controls = gpu.present.light_controls;
    const bool beam_dust = controls.diorama_details &&
                           EffectiveExperimentalShadowMode(gpu, region) >= 2 &&
                           region != SceneWoods && region != SceneCamp && region != SceneDesert;
    if (controls.reduced_motion || beam_dust)
    {
        eff.ambient_particles = 0;
    }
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
    out.active = (out.flags != 0U) || has_fog || out.has_tint || has_reflection ||
                 atmo.ambient_color || atmo.key_color;
    return out;
}

void RunFieldEffects(FrameCommands cmd, PassSource& src, PresentUbo ubo, SDL_GPUTexture* mask,
                     const SDL_Rect& orig_src_rect, bool midpoint, std::size_t page,
                     const FieldEnvironment& field, float sun_phase,
                     const RenderAtmosphereOverride& atmo)
{
    const auto& gpu = ActiveGPU();
    const FieldEffects eff = ResolveGatedFieldEffects(gpu, field.region, atmo);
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
    ubo.preset = static_cast<float>(state.flags);
    const auto& controls = gpu.present.light_controls;
    ubo.disp_h = controls.reduced_motion ? 0.0F : static_cast<float>(field.frame);
    const auto anchor =
        GroundFocusAnchor(field, BuildDepthRectUbo(gpu, orig_src_rect, midpoint, page), page);
    ubo.disp_w = anchor[0];
    ubo.pad = anchor[1];
    const FieldUbo field_ubo{ubo, field.cam_x, field.cam_y, field.cam_yaw, state.sun_phase};
    FieldModUbo mod_ubo = BuildFieldModUbo(gpu, eff, atmo, state.mat_g, state.has_tint,
                                           state.refl_strength, has_depth);
    mod_ubo.tint_params.back() = static_cast<float>(src.Linear());
    auto* sampler = gpu.res.sampler.Get();
    auto* scene_sampler =
        (capped.w < src.rect.w || capped.h < src.rect.h) ? gpu.res.linear_sampler.Get() : sampler;
    const std::array<SDL_GPUTextureSamplerBinding, 3> inputs = {
        {{src.tex, scene_sampler}, {mask, sampler}, {depth_tex, sampler}}};
    DrawFullscreenPassUbos(cmd, pipe, target, false, capped, inputs, &field_ubo,
                           static_cast<Uint32>(sizeof(field_ubo)), &mod_ubo,
                           static_cast<Uint32>(sizeof(mod_ubo)), true);
    src = {target, capped, w, h, WorldColor(post_fmt)};
}

float UpdateSceneFade(GPUContext& gpu, SceneEnvironment region) noexcept
{
    const bool prev_out =
        IsOutside(gpu.present.scene_fade.region) || gpu.present.scene_fade.region == SceneWater;
    const bool cur_out = IsOutside(region) || region == SceneWater;
    return gpu.present.scene_fade.Step(region, CurrentVideoTick(), prev_out, cur_out);
}

void RunBattleOcclusionReveal(FrameCommands cmd, PassSource& src, const LightView& view,
                              SDL_GPUTexture* mask, bool midpoint, std::size_t page,
                              BattleOcclusionMode mode)
{
    auto& gpu = ActiveGPU();
    const bool has_actor_page = gpu.present.pages[page].HasBattleReveal(midpoint);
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
    ubo.disp_h = static_cast<float>(src.Linear());
    ubo.disp_w =
        (gpu.present.pages[page].environment.battle_visual_flags & SceneBattleVisBoss) != 0U ? 1.0F
                                                                                             : 0.0F;
    ubo.pad = gpu.present.HdrActive() ? 1.0F : 0.0F;
    DrawFullscreenPassBindings(cmd, pipe, dst, false, capped, inputs, ubo);
    src.tex = dst;
    src.tex_w = static_cast<unsigned>(capped.w);
    src.tex_h = static_cast<unsigned>(capped.h);
    src.rect = capped;
}

struct WeatherParticleUbo
{
    float view_w = 1.0F;
    float view_h = 1.0F;
    float linear_color = 0.0F;
    float pad1 = 0.0F;
};

static_assert(sizeof(WeatherParticleUbo) == kWeatherParticleUboBytes);

std::array<WeatherParticleVertex, kMaxWeatherParticles * kVerticesPerWeatherParticle>
    s_weather_vertices{};

void StepWeatherForCurrentTick(GPUContext& gpu, const FieldEnvironment& field,
                               const SDL_Rect& orig_src_rect, bool midpoint) noexcept
{
    const unsigned scale = std::max(
        1U, midpoint ? gpu.motion_state.motion.scale
                     : (WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale()));
    const int logical_w =
        orig_src_rect.w > 0
            ? std::max(1, static_cast<int>(std::lround(static_cast<float>(orig_src_rect.w) /
                                                       static_cast<float>(scale))))
            : (WidePresentActive() ? EffectiveDisplayWidth() : kWideBaseWidth);
    SetWeatherLogicalViewWidth(static_cast<float>(logical_w));
    SetActiveVisualViewportWidth(logical_w);
    if (IsWeatherVanillaDisabled())
    {
        return;
    }
    const std::uint64_t tick = CurrentVideoTick();
    auto& previous = gpu.present.last_weather_tick;
    if (previous == tick)
    {
        return;
    }
    // Effects advance on guest VBlanks. Cuts and restored saves cannot cause a spawn backlog.
    constexpr std::uint64_t kMaxSteps = 6U;
    const auto delta = previous && tick > *previous ? tick - *previous : 1U;
    const auto steps = delta <= kMaxSteps ? delta : 1U;
    previous = tick;
    const float dt_sec = gpu.present.display_pal ? 1.0F / 50.0F : 1.0F / 60.0F;

    float cam_dx_norm = 0.0F;
    float cam_dy_norm = 0.0F;
    constexpr float kMaxCamDelta = 48.0F;
    const float logical_h = static_cast<float>(std::max(1, gpu.disp_h));
    if (!IsBattleRegion(field.region) && gpu.present.cam_delta_valid &&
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

    for (std::uint64_t i = 0; i < steps; ++i)
    {
        StepWeatherParticles(dt_sec, field.area_id, cam_dx_norm / static_cast<float>(steps),
                             cam_dy_norm / static_cast<float>(steps));
        StepRenderLightImpulses(dt_sec);
        StepBattleImpactPulses(dt_sec);
    }
}

bool PrepareWeatherTarget(FrameCommands cmd, GPUContext& gpu, const PassSource& src,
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
    if (copy_tex == nullptr)
    {
        return false;
    }
    SDL_GPUBlitInfo blit{};
    blit.source = {
        src.tex, 0U, 0U, static_cast<Uint32>(src.rect.x), static_cast<Uint32>(src.rect.y), tw, th};
    blit.destination = {copy_tex, 0U, 0U, 0U, 0U, tw, th};
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
    target = {copy_tex, {0, 0, src.rect.w, src.rect.h}, tw, th};
    return true;
}

bool UploadWeatherVertices(FrameCommands cmd, GPUContext& gpu, std::size_t vcount)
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

void DrawWeatherParticles(FrameCommands cmd, const GPUContext& gpu, const PassSource& target,
                          float view_w, float view_h, Uint32 quad_count)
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
    const WeatherParticleUbo ubo{view_w, view_h, static_cast<float>(target.Linear()), 0.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUIndexedPrimitives(pass, quad_count * static_cast<Uint32>(kIndicesPerWeatherParticle),
                                 1U, 0U, 0, 0U);
}

void RunWeatherParticlesPass(FrameCommands cmd, PassSource& src, std::uint16_t area_id)
{
    if (IsWeatherVanillaDisabled() || ActiveGPU().present.light_controls.reduced_motion ||
        !HasActiveWeatherParticles(area_id) || src.tex == nullptr || src.rect.w <= 0 ||
        src.rect.h <= 0)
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

EffectiveRenderFeatures ResolveActiveRenderFeatures(const GPUContext& gpu,
                                                    PostAaMode post_aa = PostAaMode::None) noexcept
{
    return ResolveEffectiveRenderFeatures(
        {
            .radiance_cascades = gpu.present.radiance_cascades,
            .soft_shadows = gpu.present.soft_shadows,
            .ambient_occlusion = gpu.present.light_controls.ambient_occlusion,
            .rim_lighting = gpu.present.light_controls.rim_lighting,
            .depth_fog = gpu.present.field_effects.depth_fog,
            .surface_sheen = gpu.present.field_effects.surface_sheen,
            .depth_of_field = gpu.present.post_effects.depth_of_field,
            .bloom = gpu.present.post_effects.bloom,
            .post_aa_mode = post_aa,
        },
        gpu.present.feature_caps);
}

void RunPendingBattleOcclusionReveal(FrameCommands cmd, PassSource& cur)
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
    return lc.contact_shadows != 0 || lc.pbr_micro_relief != 0 || lc.pbr_shading != 0 ||
           lc.battle_modern_fx != 0;
}

bool HasExperimentalEyeCandyControl(const GPUContext& gpu, SceneEnvironment region) noexcept
{
    const auto& lc = gpu.present.light_controls;
    return lc.experimental_pbr_mode != 0 || EffectiveExperimentalShadowMode(gpu, region) != 0 ||
           lc.experimental_spell_aura_mode != 0;
}

bool HasContextualEyeCandy(const GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const bool status_aura = gpu.present.field_effects.status_aura_fx != 0 &&
                             field.region != SceneMap && field.combatant_count > 0U;
    const bool spell_glow =
        gpu.present.light_controls.spell_impact_fx != 0 && !gpu.present.flash_reduction;
    return status_aura || spell_glow;
}

bool HasSceneEyeCandy(const GPUContext& gpu, const FieldEnvironment& field) noexcept
{
    const auto& lc = gpu.present.light_controls;
    return HasAlwaysOnEyeCandyControl(lc) || HasExperimentalEyeCandyControl(gpu, field.region) ||
           HasContextualEyeCandy(gpu, field);
}

RenderPassPlan BuildSceneLightingPlan(const GPUContext& gpu, const FieldEnvironment& field,
                                      bool sources, bool has_dyn_lights, bool midpoint,
                                      std::size_t page) noexcept
{
    const bool has_actor_page = gpu.present.pages[page].HasBattleReveal(midpoint);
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

void ExecuteSceneLightingPasses(FrameCommands cmd, PassSource& src, const SDL_Rect& orig_src_rect,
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
        RunFieldEffects(cmd, src, view.ubo, mask, orig_src_rect, midpoint, page, field, sun_phase,
                        atmo);
    }
    if (plan.run_weather_particles)
    {
        RunWeatherParticlesPass(cmd, src, field.area_id);
    }
}

void RunWeatherOnlyFallback(FrameCommands cmd, PassSource& src, GPUContext& gpu, std::size_t page,
                            bool midpoint)
{
    gpu.present.scene_fade.Reset();
    if (!gpu.display_rgb24 && !gpu.present.debug_show_vram)
    {
        const FieldEnvironment& env = gpu.present.pages[page].environment;
        StepWeatherForCurrentTick(gpu, env, src.rect, midpoint);
        RunWeatherParticlesPass(cmd, src, env.area_id);
    }
}

void NotifySustainedAura(GPUContext& gpu, const FieldEnvironment& field)
{
    if (gpu.present.sustained_aura_cb != nullptr && gpu.present.field_effects.status_aura_fx > 0 &&
        !gpu.present.light_controls.reduced_motion)
    {
        gpu.present.sustained_aura_cb(field, gpu.present.field_effects.status_aura_fx,
                                      CurrentVideoTick(),
                                      gpu.present.light_controls.experimental_spell_aura_mode);
    }
}

void RunSceneLighting(FrameCommands cmd, PassSource& src)
{
    auto& gpu = ActiveGPU();
    gpu.present.pending_battle_reveal = {};
    const SDL_Rect orig_src_rect = src.rect;
    const bool midpoint = src.tex == gpu.motion_state.motion.target.Get();
    const int page_y = midpoint ? gpu.motion_state.motion.page : gpu.disp_y;
    const auto page = DisplayPageIndex(page_y);
    const auto& slot = PostPass(midpoint ? PostSlot::LightMidpoint : PostSlot::LightMask);
    if (!CanLightScene(slot, page_y))
    {
        RunWeatherOnlyFallback(cmd, src, gpu, page, midpoint);
        return;
    }
    FieldEnvironment field = gpu.present.pages[page].environment;
    const RenderAtmosphereOverride atmo = gpu.present.render_overrides_any
                                              ? ResolveAtmosphereForArea(field.area_id)
                                              : RenderAtmosphereOverride{};
    field.region = atmo.region.value_or(field.region);
    StepWeatherForCurrentTick(gpu, field, orig_src_rect, midpoint);
    NotifySustainedAura(gpu, field);
    const float fade = UpdateSceneFade(gpu, field.region);
    const auto rad_mode = gpu.present.LightMode();
    auto view = MakeLightView(src, field.region, fade, atmo);
    const bool allowed = gpu.present.feature_caps.tier != GpuFeatureTier::Basic;
    const bool use_retail = allowed && rad_mode != RadianceLightMode::Off;
    const bool has_dyn_lights = allowed && (use_retail || gpu.present.render_overrides_any) &&
                                PrepareLightEmitters(view, field, use_retail);
    const bool sources =
        has_dyn_lights || (use_retail && (rad_mode == RadianceLightMode::AllLighting ||
                                          gpu.present.pages[page].light_sources));
    const auto plan = BuildSceneLightingPlan(gpu, field, sources, has_dyn_lights, midpoint, page);
    if (sources)
    {
        view.ubo.preset = static_cast<float>(view.spacing);
    }
    const float user_sun = DayPhaseNorm(field, gpu.present.field_effects);
    const float sun_phase =
        (atmo.builtin_only && user_sun >= 0.0F) ? user_sun : atmo.day_phase.value_or(user_sun);
    ExecuteSceneLightingPasses(cmd, src, orig_src_rect, plan, view, slot.target.Get(), field,
                               midpoint, page, sun_phase, fade, atmo);
    QueuePendingBattleReveal(gpu, plan, view, slot.target.Get(), midpoint, page);
}

AaCoverage ResolveAaCoverage(const SDL_Rect& orig_src_rect, bool midpoint, std::size_t page)
{
    const auto& gpu = ActiveGPU();
    const auto& slot = PostPass(midpoint ? PostSlot::LightMidpoint : PostSlot::LightMask);
    if (!gpu.present.TerrainAa() ||
        !CanLightScene(slot, static_cast<int>(page) * (kWideBaseHeight / 2)))
    {
        return {};
    }
    return {slot.target.Get(), BuildDepthRectUbo(gpu, orig_src_rect, midpoint, page)};
}

void RunPostAaPass(FrameCommands cmd, PassSource& cur, int post_w, int post_h, PostAaMode post_aa,
                   const SDL_Rect& orig_src_rect, bool midpoint, std::size_t page,
                   const AaCoverage& coverage)
{
    if (ActiveGPU().present.TerrainAa() && !coverage.mask)
    {
        return;
    }
    if (post_aa == PostAaMode::Fxaa)
    {
        RunSinglePostPass(cmd, PostSlot::Fxaa, {kPostFxaaFragSpv, kPostFxaaFragSpvLen}, cur, post_w,
                          post_h, 0.0F, ScenePostFmt(), &coverage);
    }
    else if (post_aa == PostAaMode::Smaa)
    {
        RunSmaaPass(cmd, cur, post_w, post_h, orig_src_rect, midpoint, page, coverage);
    }
    else if (post_aa == PostAaMode::Cmaa2)
    {
        RunCmaa2Pass(cmd, cur, post_w, post_h, coverage);
    }
}

PresentUbo BuildDisplayEffectUbo(const SDL_Rect& scaled_rect, unsigned dw, unsigned dh,
                                 const SDL_Rect& dst_rect, float eff_w, float eff_h,
                                 DisplayEffect effect)
{
    auto ubo = MakePresentUbo(scaled_rect, dw, dh, dst_rect, eff_w);
    ubo.disp_w = eff_w;
    ubo.disp_h = eff_h;
    ubo.pad = static_cast<float>(ActiveGPU().present.light_controls.diorama_details);
    if (effect == DisplayEffect::SelectiveGlow)
    {
        const auto& gpu = ActiveGPU();
        const auto atmo = gpu.present.render_overrides_any ? GetEffectiveRenderAtmosphere()
                                                           : RenderAtmosphereOverride{};
        const auto& colors =
            atmo.glow_colors.has_value() ? *atmo.glow_colors : gpu.present.glow_colors;
        ubo.preset = static_cast<float>(colors[0]);
        ubo.disp_h = static_cast<float>(colors[1]);
        ubo.disp_w = static_cast<float>(colors[2]);
        ubo.pad = static_cast<float>(colors.back());
    }
    return ubo;
}

void RunWorldStylisticEffectPass(FrameCommands cmd, PassSource& cur, int post_w, int post_h,
                                 float eff_w, float eff_h, DisplayEffect effect)
{
    if (!IsWorldStylisticDisplayEffect(effect) || cur.tex == nullptr || post_w <= 0 || post_h <= 0)
    {
        return;
    }
    const DisplayEffectSpec spec = ResolveDisplayEffectSpec(effect);
    if (spec.blob.spv == nullptr)
    {
        return;
    }
    const auto dw = static_cast<unsigned>(post_w);
    const auto dh = static_cast<unsigned>(post_h);
    const SDL_GPUTextureFormat post_fmt = ScenePostFmt();
    auto& slot = PostPass(spec.slot);
    SDL_GPUTexture* out_tex = EnsurePostTarget(slot, dw, dh, post_fmt);
    SDL_GPUGraphicsPipeline* pipe =
        EnsurePostPipeline(slot, spec.blob.spv, spec.blob.len, post_fmt);
    if (out_tex == nullptr || pipe == nullptr)
    {
        return;
    }
    const SDL_Rect dst{0, 0, post_w, post_h};
    auto ubo = BuildDisplayEffectUbo(cur.rect, cur.tex_w, cur.tex_h, dst, eff_w, eff_h, effect);
    // World-only color passes use texSize.z for the input transfer function.
    ubo.dst_w = static_cast<float>(cur.Linear());
    DrawFullscreenPass(cmd, pipe, out_tex, false, dst, cur.tex, ubo, true);
    cur = {out_tex, dst, dw, dh, cur.color};
}

float ComputeBloomDamp(const RenderPassPlan& plan) noexcept
{
    constexpr float kSelectiveGlowBloomDamp = 0.62F;
    return plan.world_stylistic_effect == DisplayEffect::SelectiveGlow ? kSelectiveGlowBloomDamp
                                                                       : 1.0F;
}

void RunPreScalePostPasses(FrameCommands cmd, PassSource& cur, const SDL_Rect& orig_src_rect,
                           const SDL_Rect& dst_rect, const RenderPassPlan& plan, float eff_w,
                           float eff_h, bool midpoint, std::size_t page)
{
    const GPUContext& g = ActiveGPU();
    unsigned pres_scale =
        WidePresentActive() ? std::max(1U, g.targets.wide_target_scale) : ActiveRenderScale();
    const AaCoverage coverage = ResolveAaCoverage(orig_src_rect, midpoint, page);
    // Stage 4: SSAA Downsample -> Chroma Smooth -> Deband -> Bloom -> DoF -> WorldStylisticEffect.
    if (plan.run_ssaa_downsample)
    {
        const int half_w = std::max(1, cur.rect.w / 2);
        const int half_h = std::max(1, cur.rect.h / 2);
        if (RunSinglePostPass(cmd, PostSlot::Downsample,
                              {kPostDownsampleFragSpv, kPostDownsampleFragSpvLen}, cur, half_w,
                              half_h, 0.0F, ScenePostFmt(), &coverage))
        {
            pres_scale /= 2U;
        }
    }
    // Cap post-processing to the output rect when supersampling (e.g. 4x/5x on 800p/1080p) so
    // Chroma Smooth, Deband, Bloom, DoF, WorldStylisticEffect, SMAA, and CMAA2 do not shade
    // extra supersampled pixels that the final present pass immediately downscales away.
    const int post_w = CappedPostDim(cur.rect.w, dst_rect.w);
    const int post_h = CappedPostDim(cur.rect.h, dst_rect.h);
    if (plan.run_chroma_smooth)
    {
        RunSinglePostPass(cmd, PostSlot::Chroma, {kPostChromaFragSpv, kPostChromaFragSpvLen}, cur,
                          post_w, post_h);
    }
    if (plan.run_deband)
    {
        RunSinglePostPass(cmd, PostSlot::Deband, {kPostDebandFragSpv, kPostDebandFragSpvLen}, cur,
                          post_w, post_h, static_cast<float>(pres_scale), ScenePostFmt());
    }
    if (plan.bloom_level != 0)
    {
        RunBloomPass(cmd, cur, post_w, post_h, plan.bloom_level, ComputeBloomDamp(plan));
    }
    if (plan.dof_level != 0)
    {
        RunDofPass(cmd, cur, post_w, post_h, orig_src_rect, midpoint, page, plan.dof_level);
    }
    RunWorldStylisticEffectPass(cmd, cur, post_w, post_h, eff_w, eff_h,
                                plan.world_stylistic_effect);
    // Stage 5: Smooth AA Battle Occlusion Reveal (strictly before Post-AA & GameUI).
    RunPendingBattleOcclusionReveal(cmd, cur);
    // Stage 6: Post-AA (CMAA2 / SMAA / FXAA).
    RunPostAaPass(cmd, cur, post_w, post_h, plan.post_aa_mode, orig_src_rect, midpoint, page,
                  coverage);
}

bool RunDisplayEffectPass(FrameCommands cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                          SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect,
                          int& output_filter, float eff_w, float eff_h, DisplayEffect effect)
{
    if (IsWorldStylisticDisplayEffect(effect))
    {
        return false;
    }
    const DisplayEffectSpec spec = ResolveDisplayEffectSpec(effect);
    if (spec.blob.spv == nullptr)
    {
        return false;
    }
    const auto dw = static_cast<unsigned>(dst_rect.w);
    const auto dh = static_cast<unsigned>(dst_rect.h);
    const bool hdr_handoff = NeedsDisplayEncoder(cur);
    const bool details = ActiveGPU().present.light_controls.diorama_details;
    const auto intermediate = details ? ScenePostFmt() : kPostFmt;
    const SDL_GPUTextureFormat out_fmt = hdr_handoff ? intermediate : target_fmt;
    SDL_GPUTexture* out_tex =
        hdr_handoff ? EnsurePostTarget(PostPass(PostSlot::DisplayHdrOut), dw, dh, out_fmt)
                    : target_tex;
    SDL_GPUGraphicsPipeline* post_pipe =
        EnsurePostPipeline(PostPass(spec.slot), spec.blob.spv, spec.blob.len, out_fmt);
    const SDL_Rect scaled_rect{0, 0, dst_rect.w, dst_rect.h};
    if (out_tex == nullptr || post_pipe == nullptr)
    {
        return false;
    }
    const bool identity_filter = output_filter == static_cast<int>(OutputFilter::Nearest) ||
                                 output_filter == static_cast<int>(OutputFilter::Bilinear) ||
                                 output_filter == static_cast<int>(OutputFilter::SharpBilinear) ||
                                 output_filter == static_cast<int>(OutputFilter::PixelArtAA);
    SDL_GPUTexture* pre_tex = cur.tex;
    if ((!details && hdr_handoff) || !identity_filter || !IsExactFullTarget(cur, dst_rect, dw, dh))
    {
        pre_tex = EnsurePostTarget(PostPass(PostSlot::DisplayPre), dw, dh, intermediate);
        if (pre_tex == nullptr ||
            !RunOutputScalePass(cmd, cur, pre_tex, intermediate, scaled_rect, output_filter, false))
        {
            return false;
        }
    }
    SDL_GPUTexture* post_src = pre_tex;
    if (HasNtscPrePass(effect))
    {
        SDL_GPUTexture* mid_tex =
            EnsurePostTarget(PostPass(PostSlot::DisplayMid), dw, dh, intermediate);
        SDL_GPUGraphicsPipeline* ntsc_pipe = EnsurePostPipeline(
            PostPass(PostSlot::DisplayMid), kPostNtscFragSpv, kPostNtscFragSpvLen, intermediate);
        if (mid_tex != nullptr && ntsc_pipe != nullptr)
        {
            auto ntsc = MakePresentUbo(scaled_rect, dw, dh, scaled_rect, eff_w);
            ntsc.disp_w = eff_w;
            ntsc.disp_h = eff_h;
            ntsc.pad = details ? 2.0F : 0.0F;
            DrawFullscreenPass(cmd, ntsc_pipe, mid_tex, false, scaled_rect, pre_tex, ntsc);
            post_src = mid_tex;
        }
    }
    const SDL_Rect pass_dst = hdr_handoff ? scaled_rect : dst_rect;
    const auto ubo = BuildDisplayEffectUbo(scaled_rect, dw, dh, pass_dst, eff_w, eff_h, effect);
    DrawFullscreenPass(cmd, post_pipe, out_tex, !hdr_handoff, pass_dst, post_src, ubo);
    if (hdr_handoff)
    {
        cur = {out_tex, scaled_rect, dw, dh, cur.color};
        output_filter = static_cast<int>(OutputFilter::Nearest);
        return false;
    }
    return true;
}

bool ApplyPostFilters(FrameCommands cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                      SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect, PostAaMode post_aa,
                      DisplayEffect disp_effect, int& output_filter, const SDL_Rect& orig_src_rect,
                      int page_y, bool midpoint)
{
    const GPUContext& g = ActiveGPU();
    const std::size_t page = DisplayPageIndex(page_y);
    const unsigned pres_scale = std::max(
        1U, midpoint ? g.motion_state.motion.scale
                     : (WidePresentActive() ? g.targets.wide_target_scale : ActiveRenderScale()));
    const float eff_w =
        orig_src_rect.w > 0
            ? std::max(1.0F, static_cast<float>(orig_src_rect.w) / static_cast<float>(pres_scale))
            : static_cast<float>(std::max(1, EffectiveDisplayWidth()));
    const float eff_h =
        orig_src_rect.h > 0
            ? std::max(1.0F, static_cast<float>(orig_src_rect.h) / static_cast<float>(pres_scale))
            : static_cast<float>(std::max(1, g.disp_h));
    const RenderPassPlan plan = ResolveRenderPassPlan({
        .can_light_scene = true,
        .rgb24_video = g.display_rgb24,
        .debug_show_vram = g.present.debug_show_vram,
        .can_ssaa_downsample = !g.display_rgb24 && g.present.aa_mode == AntiAliasMode::Ssaa2x &&
                               pres_scale > g.present.internal_res,
        .chroma_smooth = g.present.chroma_smooth && g.movie.phase != MoviePhase::Playing,
        .deband =
            !g.display_rgb24 && g.present.dither_setting == static_cast<int>(DitherMode::Deband),
        .features = ResolveActiveRenderFeatures(g, post_aa),
        .radiance_mode = g.present.LightMode(),
        .battle_occlusion_mode = g.present.battle_occlusion_mode,
        .display_effect = disp_effect,
        .output_filter = static_cast<OutputFilter>(output_filter),
        .has_layer_overlays = true,
    });
    RunPreScalePostPasses(cmd, cur, orig_src_rect, dst_rect, plan, eff_w, eff_h, midpoint, page);
    // Stage 7: GameUI + TopFade strictly on top of world FX, silhouettes, and Post-AA.
    RunLayerCompositePass(cmd, cur, orig_src_rect, dst_rect, page_y, midpoint);

    // A failed layer resolve must not feed raw light values to perceptual filters.
    if (cur.Linear() && (plan.run_fsr1 || plan.screen_display_effect != DisplayEffect::None))
    {
        output_filter = static_cast<int>(OutputFilter::Bilinear);
        return false;
    }
    // Stage 8: Output scaling -> CRT/LCD/NTSC -> display encoding.
    if (RunDisplayEffectPass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter, eff_w,
                             eff_h, plan.screen_display_effect))
    {
        return true;
    }

    return plan.run_fsr1 &&
           RunFsr1ScreenPass(cmd, cur, target_tex, target_fmt, dst_rect, output_filter);
}

void WarmFixedPostPipelines(SDL_GPUTextureFormat scene, SDL_GPUTextureFormat display)
{
    constexpr std::uint32_t kOneSampler = 1U;
    constexpr std::uint32_t kTwoSamplers = 2U;

    struct FixedPass
    {
        PostSlot slot;
        const std::uint8_t* spv;
        std::size_t len;
        std::uint32_t samplers;
        SDL_GPUTextureFormat format = kPostFmt;
    };

    const std::array<FixedPass, 10U> fixed_passes = {{
        {PostSlot::Downsample, kPostDownsampleFragSpv, kPostDownsampleFragSpvLen, kTwoSamplers,
         scene},
        {PostSlot::Chroma, kPostChromaFragSpv, kPostChromaFragSpvLen, kOneSampler},
        {PostSlot::Deband, kPostDebandFragSpv, kPostDebandFragSpvLen, kOneSampler, scene},
        {PostSlot::Fxaa, kPostFxaaFragSpv, kPostFxaaFragSpvLen, kTwoSamplers, scene},
        {PostSlot::SmaaWeight, kPostSmaaWeightFragSpv, kPostSmaaWeightFragSpvLen, kOneSampler},
        {PostSlot::SmaaBlend, kPostSmaaBlendFragSpv, kPostSmaaBlendFragSpvLen, kAaBlendSamplers,
         scene},
        {PostSlot::Cmaa2Edge, kPostCmaa2EdgeFragSpv, kPostCmaa2EdgeFragSpvLen, kOneSampler},
        {PostSlot::Cmaa2Blend, kPostCmaa2BlendFragSpv, kPostCmaa2BlendFragSpvLen, kAaBlendSamplers,
         scene},
        {PostSlot::FsrEasu, kPostFsrEasuFragSpv, kPostFsrEasuFragSpvLen, kOneSampler, scene},
        {PostSlot::DisplayMid, kPostNtscFragSpv, kPostNtscFragSpvLen, kOneSampler, display},
    }};
    for (const FixedPass& pass : fixed_passes)
    {
        (void)EnsurePostPipeline(PostPass(pass.slot), pass.spv, pass.len, pass.format,
                                 pass.samplers);
    }
    (void)EnsurePostPipeline(PostPass(PostSlot::SmaaEdge), kPostSmaaEdgeFragSpv,
                             kPostSmaaEdgeFragSpvLen, kPostFmt, kTwoSamplers, 2U);
}

}

void WarmPostFilterPipelines()
{
    if (!ActiveGPU().res.device)
    {
        return;
    }
    constexpr std::uint32_t kOneSampler = 1U;
    const auto& present = ActiveGPU().present;
    const auto scene = ScenePostFmt();
    const auto intermediate = present.light_controls.diorama_details ? scene : kPostFmt;
    WarmFixedPostPipelines(scene, intermediate);
    const SDL_GPUTextureFormat screen = ScreenTargetFormat();
    const auto filtered = present.HdrActive() ? intermediate : screen;
    const auto sharpened = present.HdrActive() ? scene : screen;
    (void)EnsurePostPipeline(PostPass(PostSlot::FsrRcas), kPostFsrRcasFragSpv,
                             kPostFsrRcasFragSpvLen, kPostFmt, kOneSampler);
    if (sharpened != kPostFmt)
    {
        (void)EnsurePostPipeline(PostPass(PostSlot::FsrRcasScreen), kPostFsrRcasFragSpv,
                                 kPostFsrRcasFragSpvLen, sharpened, kOneSampler);
    }
    for (const DisplayEffect effect :
         {DisplayEffect::Crt, DisplayEffect::CrtHeavy, DisplayEffect::Ntsc, DisplayEffect::Lcd,
          DisplayEffect::NtscCrt, DisplayEffect::NtscCrtHeavy, DisplayEffect::SelectiveGlow,
          DisplayEffect::CoolShadows})
    {
        const DisplayEffectSpec spec = ResolveDisplayEffectSpec(effect);
        if (spec.blob.spv != nullptr)
        {
            const SDL_GPUTextureFormat fmt =
                IsWorldStylisticDisplayEffect(effect) ? scene : filtered;
            (void)EnsurePostPipeline(PostPass(spec.slot), spec.blob.spv, spec.blob.len, fmt,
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
        for (auto& page : gpu.present.pages)
        {
            page.battle_reveal = false;
            page.battle_reveal_midpoint = false;
        }
        detail::ReleaseUnusedPostPasses();
    }
    detail::InvalidatePausedSceneCache();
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

} // namespace platform::gfx
