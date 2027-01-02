#include "engine/platform/video/shaders/psx_spv.h"
#include "engine/platform/video/tex_upscale.h"
#include "internal.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace platform::gfx::detail
{
namespace
{
constexpr int kPassScale = 2;

bool EnsureTexScaleTransfer(Uint32 need_bytes)
{
    auto& gpu = ActiveGPU();
    if (gpu.tex_cache.tex_scale_transfer && gpu.tex_cache.tex_scale_transfer_bytes >= need_bytes)
    {
        return true;
    }
    const auto full_page = static_cast<Uint32>(kPageTexels * gpu.present.texture_scale) *
                           static_cast<Uint32>(kPageTexels * gpu.present.texture_scale) *
                           kRgbaBytesPerPixel;
    const Uint32 alloc_bytes = std::max(need_bytes, full_page);
    if (gpu.tex_cache.tex_scale_transfer)
    {
        FlushTextureUploadBatch();
        // SDL3 defers release of in-flight transfer buffers until submitted work completes.
        gpu.tex_cache.tex_scale_transfer.Reset();
    }
    SDL_GPUDevice* dev = gpu.res.device.get();
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, alloc_bytes, 0};
    gpu.tex_cache.tex_scale_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
    gpu.tex_cache.tex_scale_transfer_bytes = gpu.tex_cache.tex_scale_transfer ? alloc_bytes : 0U;
    gpu.tex_cache.tex_scale_transfer_used = 0U;
    gpu.tex_cache.tex_scale_transfer_cycle = true;
    return static_cast<bool>(gpu.tex_cache.tex_scale_transfer);
}

struct ComputeUpscaleUbo
{
    int src_w = 0;
    int src_h = 0;
    int scale = 2;
    int twin_active = 0;
    int twin_mask_x = static_cast<int>(kByteMask);
    int twin_mask_y = static_cast<int>(kByteMask);
    int twin_off_x = 0;
    int twin_off_y = 0;
    int twin_origin_u = 0;
    int twin_origin_v = 0;
    int pad0 = 0;
    int pad1 = 0;
};

constexpr Uint32 kComputeGroupSize = 8U;

bool UploadPixelsToTexture(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* dst_tex, unsigned w,
                           unsigned h, std::span<const std::uint32_t> pixels,
                           bool generate_mips = false)
{
    if (cmd == nullptr || dst_tex == nullptr || pixels.size_bytes() > UINT32_MAX)
    {
        return false;
    }
    auto& gpu = ActiveGPU();
    auto& batch = gpu.tex_cache.upload_batch;
    if (batch.cmd != nullptr && batch.cmd != cmd)
    {
        FlushTextureUploadBatch();
    }
    const auto bytes = static_cast<Uint32>(pixels.size() * sizeof(std::uint32_t));
    if (!EnsureTexScaleTransfer(bytes))
    {
        return false;
    }
    Uint32 aligned =
        (gpu.tex_cache.tex_scale_transfer_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = gpu.tex_cache.tex_scale_transfer_cycle;
    if (cycle || aligned < gpu.tex_cache.tex_scale_transfer_used ||
        aligned > gpu.tex_cache.tex_scale_transfer_bytes - bytes)
    {
        FlushTextureUploadBatch(cmd);
        aligned = 0U;
        cycle = true;
    }
    SDL_GPUDevice* dev = gpu.res.device.get();
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, gpu.tex_cache.tex_scale_transfer.Get(), cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + aligned, pixels.data(), bytes);
    SDL_UnmapGPUTransferBuffer(dev, gpu.tex_cache.tex_scale_transfer.Get());
    gpu.tex_cache.tex_scale_transfer_used = aligned + bytes;
    gpu.tex_cache.tex_scale_transfer_cycle = false;

    batch.cmd = cmd;
    batch.uploads.push_back(PendingTextureUpload{dst_tex, aligned, w, h, generate_mips});
    return true;
}

GPUTextureHandle CreateRgbaTexture(unsigned w, unsigned h, SDL_GPUTextureUsageFlags usage,
                                   unsigned levels = 1U)
{
    SDL_GPUDevice* dev = ActiveGPU().res.device.get();
    return {dev, CreateFrameTexture2D(dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      SDL_GPU_SAMPLECOUNT_1, usage, levels)};
}

SDL_GPUComputePipeline* EnsureUpscaleComputePipe(UpscalerComputeKind kind)
{
    if (kind != UpscalerComputeKind::Mmpx)
    {
        return nullptr;
    }
    return ActiveGPU().tex_cache.upscale_compute_pipe.Resolve(
        "upscale_mmpx.comp", {kUpscaleMmpxCompSpv, kUpscaleMmpxCompSpvLen}, kComputeGroupSize,
        kComputeGroupSize, 1U);
}

SDL_GPUTexture* EnsureComputeScratchTex(UpscaleScratch& slot, unsigned w, unsigned h,
                                        SDL_GPUTextureUsageFlags usage)
{
    if (!slot.texture || slot.width < w || slot.height < h)
    {
        const auto width = std::max(slot.width, w);
        const auto height = std::max(slot.height, h);
        auto texture = CreateRgbaTexture(width, height, usage);
        if (!texture)
        {
            return nullptr;
        }
        slot = {std::move(texture), width, height};
    }
    return slot.texture.Get();
}

ComputeUpscaleUbo MakeComputeUbo(int src_w, int src_h, int scale,
                                 const TexWindowParams& twin) noexcept
{
    return {
        .src_w = src_w,
        .src_h = src_h,
        .scale = scale,
        .twin_active = twin.active ? 1 : 0,
        .twin_mask_x = twin.mask_x,
        .twin_mask_y = twin.mask_y,
        .twin_off_x = twin.off_x,
        .twin_off_y = twin.off_y,
        .twin_origin_u = twin.origin_u,
        .twin_origin_v = twin.origin_v,
    };
}

bool DispatchUpscalePass(SDL_GPUComputePipeline* pipe, SDL_GPUTexture* src, SDL_GPUTexture* dst,
                         const ComputeUpscaleUbo& ubo, unsigned dispatch_w, unsigned dispatch_h)
{
    const SDL_GPUStorageTextureReadWriteBinding rw_binding{
        .texture = dst,
        .mip_level = 0U,
        .layer = 0U,
        .cycle = false,
        .padding1 = 0U,
        .padding2 = 0U,
        .padding3 = 0U,
    };
    const auto cmd = AcquireCmd();
    const ScopedComputePass pass(cmd, &rw_binding, 1U);
    if (!pass)
    {
        return false;
    }
    SDL_BindGPUComputePipeline(pass.Get(), pipe);
    const SDL_GPUTextureSamplerBinding samp{src, ActiveGPU().res.sampler.Get()};
    SDL_BindGPUComputeSamplers(pass.Get(), 0U, &samp, 1U);
    SDL_PushGPUComputeUniformData(cmd, 0U, &ubo, sizeof(ubo));
    const Uint32 gx = (dispatch_w + kComputeGroupSize - 1U) / kComputeGroupSize;
    const Uint32 gy = (dispatch_h + kComputeGroupSize - 1U) / kComputeGroupSize;
    SDL_DispatchGPUCompute(pass.Get(), gx, gy, 1U);
    return true;
}

GPUTextureHandle BuildGPUComputeUpscaledTexture(UpscalerComputeKind kind,
                                                const TexWindowParams& twin, int src_w, int src_h,
                                                int scale, std::span<const std::uint32_t> src_px)
{
    SDL_GPUComputePipeline* pipe = EnsureUpscaleComputePipe(kind);
    if (pipe == nullptr)
    {
        return {};
    }
    auto& cache = ActiveGPU().tex_cache;
    const auto w = static_cast<unsigned>(src_w);
    const auto h = static_cast<unsigned>(src_h);
    const auto up_w = static_cast<unsigned>(src_w * scale);
    const auto up_h = static_cast<unsigned>(src_h * scale);
    // Finish allocating before the upload. A texture creation can force a command submission.
    auto* src = EnsureComputeScratchTex(cache.compute_src, w, h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    auto* dst =
        EnsureComputeScratchTex(cache.compute_out, up_w, up_h, TextureComputePipeline::kUsage);
    auto* mid = scale > kPassScale
                    ? EnsureComputeScratchTex(cache.compute_mid, up_w / kPassScale,
                                              up_h / kPassScale, TextureComputePipeline::kUsage)
                    : nullptr;
    if (!src || !dst || (scale > kPassScale && !mid))
    {
        return {};
    }
    // Keep cached upscaled textures SAMPLER-only so AMD RADV retains DCC compression.
    GPUTextureHandle out = CreateRgbaTexture(up_w, up_h, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!out || !UploadPixelsToTexture(AcquireCmd(), src, w, h, src_px))
    {
        return {};
    }
    FlushTextureUploadBatch();
    const bool ok = RunMmpxPasses(
        src_w, src_h, scale, twin,
        [&](int width, int height, const TexWindowParams& window, bool to_dst)
        {
            auto* next = to_dst ? dst : mid;
            const auto ubo = MakeComputeUbo(width, height, kPassScale, window);
            const bool dispatched = DispatchUpscalePass(
                pipe, src, next, ubo, static_cast<unsigned>(width), static_cast<unsigned>(height));
            src = next;
            return dispatched;
        });
    if (!ok)
    {
        return {};
    }
    const ScopedCopyPass copy(AcquireCmd());
    if (!copy)
    {
        return {};
    }
    const SDL_GPUTextureLocation copy_src{dst, 0U, 0U, 0U, 0U, 0U};
    const SDL_GPUTextureLocation copy_dst{out.Get(), 0U, 0U, 0U, 0U, 0U};
    SDL_CopyGPUTextureToTexture(copy.Get(), &copy_src, &copy_dst, up_w, up_h, 1U, false);
    return out;
}

GPUTextureHandle BuildCPUUpscaledTexture(GPUContext& gpu, const ITextureUpscaler& upscaler,
                                         const TexWindowParams& twin_params,
                                         const SDL_Rect& texel_rect, int scale)
{
    const auto dst_pixels = static_cast<std::size_t>(texel_rect.w * scale) *
                            static_cast<std::size_t>(texel_rect.h * scale);
    gpu.tex_cache.tex_scale_dst_scratch.resize(dst_pixels);
    const std::size_t scratch_pixels = upscaler.ScratchPixels(texel_rect.w, texel_rect.h, scale);
    std::span<std::uint32_t> mid_scratch{};
    if (scratch_pixels > 0U)
    {
        gpu.tex_cache.tex_scale_mid_scratch.resize(scratch_pixels);
        mid_scratch = std::span<std::uint32_t>(gpu.tex_cache.tex_scale_mid_scratch)
                          .subspan(0U, scratch_pixels);
    }
    upscaler.Upscale({.src = gpu.tex_cache.tex_scale_src_scratch,
                      .width = texel_rect.w,
                      .height = texel_rect.h,
                      .scale = scale,
                      .twin = twin_params,
                      .dst = gpu.tex_cache.tex_scale_dst_scratch,
                      .scratch = mid_scratch});
    return CreateAndUploadUpscaledTexture(static_cast<unsigned>(texel_rect.w * scale),
                                          static_cast<unsigned>(texel_rect.h * scale),
                                          gpu.tex_cache.tex_scale_dst_scratch);
}

} // namespace

GPUTextureHandle GenerateUpscaledTexture(const ITextureUpscaler& upscaler,
                                         const TexWindowParams& window, const SDL_Rect& rect,
                                         int scale)
{
    auto& gpu = ActiveGPU();
    auto texture = BuildGPUComputeUpscaledTexture(upscaler.ComputeKind(), window, rect.w, rect.h,
                                                  scale, gpu.tex_cache.tex_scale_src_scratch);
    if (!texture)
    {
        texture = BuildCPUUpscaledTexture(gpu, upscaler, window, rect, scale);
    }
    return texture;
}

GPUTextureHandle CreateAndUploadUpscaledTexture(unsigned w, unsigned h,
                                                std::span<const std::uint32_t> pixels,
                                                TextureLevels chain)
{
    const auto levels =
        chain == TextureLevels::Full ? static_cast<unsigned>(std::bit_width(std::max(w, h))) : 1U;
    auto usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if (levels > 1U)
    {
        usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    }
    auto tex = CreateRgbaTexture(w, h, usage, levels);
    if (!tex || !UploadPixelsToTexture(AcquireCmd(), tex.Get(), w, h, pixels, levels > 1U))
    {
        return {};
    }
    return tex;
}

void WarmUpscaleComputePipes()
{
    // Compile the compute upscaler at startup so first use does not stall gameplay.
    (void)EnsureUpscaleComputePipe(UpscalerComputeKind::Mmpx);
}

void ResetTexScaleTransferCursor() noexcept
{
    ActiveGPU().tex_cache.tex_scale_transfer_used = 0U;
    ActiveGPU().tex_cache.tex_scale_transfer_cycle = true;
    ActiveGPU().tex_cache.tex_scale_frame_misses = 0U;
}

void FlushTextureUploadBatch(SDL_GPUCommandBuffer* cmd) noexcept
{
    auto& tex_cache = ActiveGPU().tex_cache;
    auto& batch = tex_cache.upload_batch;
    if (batch.uploads.empty())
    {
        batch.cmd = nullptr;
        return;
    }
    SDL_GPUCommandBuffer* target_cmd = batch.cmd != nullptr ? batch.cmd : cmd;
    SDL_GPUTransferBuffer* transfer = tex_cache.tex_scale_transfer.Get();
    if (target_cmd != nullptr && transfer != nullptr)
    {
        if (const ScopedCopyPass copy(target_cmd); copy)
        {
            for (const PendingTextureUpload& upload : batch.uploads)
            {
                const SDL_GPUTextureTransferInfo src{transfer, upload.offset, upload.width,
                                                     upload.height};
                const SDL_GPUTextureRegion dst{upload.texture, 0, 0, 0, 0, 0, upload.width,
                                               upload.height,  1};
                SDL_UploadToGPUTexture(copy.Get(), &src, &dst, false);
            }
        }
        // SDL requires all copy passes to finish before generating a mip chain.
        for (const PendingTextureUpload& upload : batch.uploads)
        {
            if (upload.generate_mips)
            {
                SDL_GenerateMipmapsForGPUTexture(target_cmd, upload.texture);
            }
        }
    }
    batch.uploads.clear();
    batch.cmd = nullptr;
}

bool UploadMoviePixels(SDL_GPUTexture* texture, const MovieFrame& frame)
{
    const auto bytes = static_cast<Uint32>(frame.pixels.size_bytes());
    if (!EnsureTexScaleTransfer(bytes))
    {
        return false;
    }
    const auto cmd = AcquireCmd();
    if (cmd == nullptr ||
        !UploadPixelsToTexture(cmd, texture, frame.width, frame.height, frame.pixels))
    {
        return false;
    }
    FlushTextureUploadBatch(cmd);
    return true;
}
} // namespace platform::gfx::detail
