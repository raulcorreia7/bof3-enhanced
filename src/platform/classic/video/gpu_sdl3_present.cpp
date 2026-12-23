#include "base/bits.h"
#include "base/log.h"
#include "gpu_sdl3_internal.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host.h"

#include <algorithm>

namespace platform
{
namespace gfx::detail
{
namespace
{
PresentRect FitRectToWindow(float aspect, int win_w, int win_h) noexcept
{
    if (aspect <= 0.0F || win_w <= 0 || win_h <= 0)
    {
        return {0, 0, win_w, win_h};
    }
    const float win_aspect = static_cast<float>(win_w) / static_cast<float>(win_h);
    PresentRect r{};
    if (win_aspect > aspect)
    {
        r.h = win_h;
        r.w = core::RoundAwayFromZero(static_cast<float>(win_h) * aspect);
    }
    else
    {
        r.w = win_w;
        r.h = core::RoundAwayFromZero(static_cast<float>(win_w) / aspect);
    }
    r.x = (win_w - r.w) / 2;
    r.y = (win_h - r.h) / 2;
    return r;
}

void DrawPresentPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target_tex,
                     SDL_GPUTextureFormat target_fmt, SDL_GPUTexture* src_tex,
                     const SDL_Rect& src_rect, unsigned src_tex_w, unsigned src_tex_h,
                     const SDL_Rect& dst_rect)
{
    if (!ActiveGPU().sampler || dst_rect.w <= 0 || dst_rect.h <= 0 || src_rect.w <= 0 ||
        src_rect.h <= 0)
    {
        BlitTexture(src_tex, src_rect, target_tex, dst_rect, true);
        return;
    }

    SDL_GPUGraphicsPipeline* pipe = EnsurePresentPipeline(target_fmt);
    if (pipe == nullptr)
    {
        BlitTexture(src_tex, src_rect, target_tex, dst_rect, true);
        return;
    }

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target_tex;
    color_target.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
    color_target.load_op = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, nullptr);
    if (pass == nullptr)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, pipe);
    const SDL_GPUViewport viewport{
        .x = static_cast<float>(dst_rect.x),
        .y = static_cast<float>(dst_rect.y),
        .w = static_cast<float>(dst_rect.w),
        .h = static_cast<float>(dst_rect.h),
        .min_depth = 0.0F,
        .max_depth = 1.0F,
    };
    SDL_SetGPUViewport(pass, &viewport);
    const SDL_GPUTextureSamplerBinding binding{src_tex, ActiveGPU().sampler.Get()};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    const PresentUbo ubo{
        .src_x = static_cast<float>(src_rect.x),
        .src_y = static_cast<float>(src_rect.y),
        .src_w = static_cast<float>(src_rect.w),
        .src_h = static_cast<float>(src_rect.h),
        .tex_w = static_cast<float>(std::max(1U, src_tex_w)),
        .tex_h = static_cast<float>(std::max(1U, src_tex_h)),
    };
    SDL_PushGPUFragmentUniformData(cmd, 0, &ubo, sizeof(ubo));
    SDL_DrawGPUPrimitives(pass, kPresentTriangleVertices, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

void BlitDisplayToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                            SDL_GPUTexture* rgb24)
{
    const GPUContext& gpu = ActiveGPU();
    SDL_GPUTexture* tex = rgb24 != nullptr ? rgb24 : gpu.vram_1x.Get();
    const unsigned tex_w = rgb24 != nullptr ? gpu.rgb24_tex_w : static_cast<unsigned>(kVRAMWidth);
    const unsigned tex_h = rgb24 != nullptr ? gpu.rgb24_tex_h : static_cast<unsigned>(kVRAMHeight);
    const PresentRect full_src = rgb24 != nullptr
                                     ? PresentRect{0, 0, gpu.disp_w, gpu.disp_h}
                                     : PresentRect{gpu.disp_x, gpu.disp_y, gpu.disp_w, gpu.disp_h};
    const float aspect = ConsoleDisplayAspect(gpu.disp_horiz, gpu.disp_v_lines, gpu.display_pal);
    const PresentLayout layout =
        ComputePresentLayout(static_cast<int>(sc_w), static_cast<int>(sc_h), full_src, aspect);
    const SDL_Rect src_rect{layout.src.x, layout.src.y, layout.src.w, layout.src.h};
    const SDL_Rect dst_rect{layout.dst.x, layout.dst.y, layout.dst.w, layout.dst.h};
    DrawPresentPass(cmd, swapchain, target_fmt, tex, src_rect, tex_w, tex_h, dst_rect);
}

void PresentToSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                        SDL_GPUTextureFormat target_fmt, Uint32 sc_w, Uint32 sc_h,
                        SDL_GPUTexture* rgb24)
{
    if (!ActiveGPU().disp_on)
    {
        SDL_GPUColorTargetInfo blank{};
        blank.texture = swapchain;
        blank.clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
        blank.load_op = SDL_GPU_LOADOP_CLEAR;
        blank.store_op = SDL_GPU_STOREOP_STORE;
        if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &blank, 1, nullptr))
        {
            SDL_EndGPURenderPass(pass);
        }
        return;
    }
    BlitDisplayToSwapchain(cmd, swapchain, target_fmt, sc_w, sc_h, rgb24);
}

bool HasVisibleSwapchain() noexcept
{
    if (!ActiveGPU().window_claim || ActiveGPU().window == nullptr ||
        !platform::IsHostWindowVisible())
    {
        return false;
    }
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(ActiveGPU().window);
    return (wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
}

void PresentToVisibleSwapchain(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* rgb24)
{
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sc_w = 0;
    Uint32 sc_h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, ActiveGPU().window, &swapchain, &sc_w, &sc_h))
    {
        if (!ActiveGPU().swapchain_acquire_warned)
        {
            ActiveGPU().swapchain_acquire_warned = true;
            core::Log::Warn("psyz", "SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                            SDL_GetError());
        }
        return;
    }
    if (swapchain != nullptr && sc_w > 0U && sc_h > 0U)
    {
        const SDL_GPUTextureFormat sc_fmt =
            SDL_GetGPUSwapchainTextureFormat(ActiveGPU().device.get(), ActiveGPU().window);
        if (sc_fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            PresentToSwapchain(cmd, swapchain, sc_fmt, sc_w, sc_h, rgb24);
        }
    }
}

}

void PresentFrame(bool flush_pending)
{
    if (!ActiveGPU().device && !Classic_InitPlatform())
    {
        return;
    }
    if (platform::IsHostInBackground())
    {
        return;
    }
    const bool visible = HasVisibleSwapchain();
    if (flush_pending)
    {
        Classic_Draw_FlushBuffer();
    }
    ApplyPendingHostFullscreen();
    SDL_GPUTexture* rgb24 =
        (visible && ActiveGPU().disp_on && ActiveGPU().display_rgb24) ? PrepareRgb24() : nullptr;
    if (visible)
    {
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        if (cmd == nullptr)
        {
            return;
        }
        PresentToVisibleSwapchain(cmd, rgb24);
    }
    if (ActiveGPU().cmd != nullptr)
    {
        SubmitFrame();
    }
}

}

void PresentDisplay(bool flush_pending)
{
    if (ConsumeHostTimingReset(TimingResetConsumer::GPU) &&
        platform::gfx::detail::ActiveGPU().init_ok)
    {
        platform::gfx::detail::ConfigureVSync();
    }
    platform::gfx::detail::PresentFrame(flush_pending);
}

PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                   float display_aspect) noexcept
{
    return {full_src, platform::gfx::detail::FitRectToWindow(display_aspect, win_w, win_h)};
}

float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept
{
    const float active_h = is_pal ? platform::gfx::detail::kPalActiveHorizRange
                                  : platform::gfx::detail::kNtscActiveHorizRange;
    const float active_v =
        is_pal ? platform::gfx::detail::kPalVisibleLines : platform::gfx::detail::kNtscVisibleLines;
    const float h =
        disp_horiz > 0 ? static_cast<float>(disp_horiz) : platform::gfx::detail::kBaseHorizRange;
    const float v = disp_v_lines > 0 ? static_cast<float>(disp_v_lines) : active_v;
    return platform::gfx::detail::kAspectFourThirds * (h / active_h) * (active_v / v);
}

}
