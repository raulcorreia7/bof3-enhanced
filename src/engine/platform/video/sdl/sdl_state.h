#pragma once

#include "engine/platform/video/sdl/sdl_handles.h"
#include "engine/platform/video/shader_hot_reload.h"

namespace platform::gfx
{

namespace detail
{

struct FieldMotion
{
    struct PreProjVertex
    {
        float view_x = 0.0F;
        float view_y = 0.0F;
        float view_z = 0.0F;
        float focal = 0.0F;
        float cx = 0.0F;
        float cy = 0.0F;
        bool valid = false;
    };

    // Indices survive vector growth. Zero ends a bucket chain. A page is
    // written once, then consumed by the following page's motion search.
    struct Surface
    {
        std::array<GPUVertex, kQuadVertices> vertices;
        std::array<PreProjVertex, kQuadVertices> preproj{};
        std::uint32_t key;
        std::size_t next;
        std::size_t count;
        std::uint64_t name = 0;
        std::uint32_t part = 0;
        bool matched = false;

        std::span<const GPUVertex> Points() const { return {vertices.data(), count}; }
    };

    struct Anchor
    {
        std::uint64_t name = 0;
        float x = 0.0F;
        float y = 0.0F;
        float world_x = 0.0F;
        float world_y = 0.0F;
        float world_z = 0.0F;
        bool has_world_pos = false;
    };

    struct Page
    {
        struct Corner
        {
            std::uint64_t key;
            std::size_t next;
            std::size_t surface;
            unsigned index;
            std::uint32_t space; // Zero for shared terrain, otherwise the owning model.
        };

        std::vector<Corner> corners;
        std::vector<std::size_t> corner_heads;
        std::vector<Surface> surfaces;
        std::vector<std::size_t> heads;
        std::vector<Anchor> anchors;
        std::size_t remaining = 0;

        void Begin()
        {
            constexpr std::size_t kTypicalSurfaces = 2048U;
            constexpr std::size_t kBucketCount = 2048U;
            corners.clear();
            corners.reserve(kTypicalSurfaces * kQuadVertices);
            corner_heads.assign(kBucketCount, 0U);
            surfaces.clear();
            surfaces.reserve(kTypicalSurfaces);
            heads.assign(kBucketCount, 0U);
            anchors.clear();
            remaining = 0;
        }
    };

    struct MotionDelta
    {
        float from_x = 0.0F;
        float from_y = 0.0F;
        float from_depth = 0.0F;
        float to_x = 0.0F;
        float to_y = 0.0F;
        float to_depth = 0.0F;
        PreProjVertex from_preproj{};
        PreProjVertex to_preproj{};
        float anchor_from_wx = 0.0F;
        float anchor_from_wy = 0.0F;
        float anchor_from_wz = 0.0F;
        float anchor_to_wx = 0.0F;
        float anchor_to_wy = 0.0F;
        float anchor_to_wz = 0.0F;
        bool has_world_anchor = false;
        bool is_overlay = false;
        bool matched = false;
    };

    struct MotionBatch
    {
        std::size_t first_vertex = 0;
        std::size_t vertex_count = 0;
        std::size_t first_index = 0;
        std::size_t index_count = 0;
        std::size_t first_run = 0;
        std::size_t run_count = 0;
        std::size_t first_tex_run = 0;
        std::size_t tex_run_count = 0;
        std::size_t first_actor_run = 0;
        std::size_t actor_run_count = 0;
        SDL_Rect scissor{0, 0, kVRAMWidth, kVRAMHeight};
        int draw_offset_x = 0;
        int draw_offset_y = 0;
        psx::SceneLayer scene_layer = psx::SceneLayer::Inactive;
        bool needs_dst = false;
        bool use_upscaled = false;
        bool clip_to_viewport = false;
        bool set_mask = false;
        bool check_mask = false;
    };

    struct FractionalFrame
    {
        bool valid = false;
        bool has_light_mask = false;
        std::uint8_t clear_r = 0;
        std::uint8_t clear_g = 0;
        std::uint8_t clear_b = 0;
        int extra_cols = 0;
        std::uint64_t tex_cache_gen = 0;
        std::vector<GPUVertex> vertices;
        std::vector<MotionDelta> deltas;
        std::vector<std::uint16_t> indices;
        std::vector<BatchDrawRun> runs;
        std::vector<BatchTexRun> tex_runs;
        std::vector<BattleActorRun> battle_actor_runs;
        std::vector<MotionBatch> batches;
        std::vector<GPUVertex> scratch_vertices;
    };

    // Each camera update prepares packets for the next page flip.
    std::uint64_t draw_tick = 0;
    std::uint64_t queued_tick = 0;
    std::uint64_t last_draw_stride = 2U;
    std::uint64_t last_stride_draw_tick = 0U;
    psx::FieldCameraSnapshot queued_camera{};
    psx::FieldCameraSnapshot prev_camera{};
    psx::FieldCameraSnapshot cur_camera{};
    std::uint64_t prev_epoch = 0U;
    std::uint64_t cur_epoch = 0U;
    bool queued_continuous = false;
    bool tracking = false;
    bool rendering = false;
    bool in_overlay_layer = false;
    bool spell_active = false;
    int page = -1;
    unsigned width = 0;
    unsigned scale = 0;
    std::array<std::uint64_t, kQuadVertices> sources{};
    std::array<PreProjVertex, kQuadVertices> pending_preproj{};
    float pending_sprite_depth = 0.0F;
    psx::PrimitiveOwner owner;
    std::uint32_t owner_part = 0;
    Page previous;
    Page current;
    std::size_t tracked = 0;
    std::size_t matched = 0;
    std::size_t moved = 0;
    std::vector<GPUVertex> vertices;
    std::vector<MotionDelta> batch_deltas;
    FractionalFrame fractional;
    float pending_alpha = 0.0F;
    float rendered_alpha = -1.0F;
    bool fractional_present = true;
    bool target_is_midpoint = false;
    GPUTextureHandle target;
    GPUTextureHandle dst;
    GPUTextureHandle msaa_target;
    GPUTextureHandle msaa_dst;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    SDL_Rect msaa_dirty_rect{0, 0, 0, 0};
    bool msaa_needs_resolve = false;
};

struct ClearVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
};

struct VertexUbo
{
    static constexpr std::uint32_t kSpriteCells = 1U;
    static constexpr std::uint32_t kPerspective = 2U;
    static constexpr std::uint32_t kPoseTextures = 4U;

    float draw_offset_x = 0.0F;
    float draw_offset_y = 0.0F;
    float half_pixel_x = 0.0F;
    float half_pixel_y = 0.0F;
    float target_width = 0.0F;
    float target_height = 0.0F;
    float poly_shift_x = 0.0F;
    float poly_shift_y = 0.0F;
    std::uint32_t canonical = 0U;
    std::uint32_t projection_flags = 0U;
    float motion_lag = 0.0F;
    float mask_pixels_per_unit = 0.0F;
};

struct FragUbo
{
    std::uint32_t set_mask = 0;
    std::uint32_t check_mask = 0;
    std::uint32_t flags = 0;
    std::uint32_t dither_scale = 1;
    std::int32_t tex_origin_u = 0;
    std::int32_t tex_origin_v = 0;
    std::int32_t tex_width = 0;
    std::int32_t tex_height = 0;
    GlowColors brightmap_keys = {-1, -1, -1, -1};
};

struct ClearUbo
{
    float target_width = 0.0F;
    float target_height = 0.0F;
    float pad0 = 0.0F;
    float pad1 = 0.0F;
};

struct PresentUbo
{
    bool operator==(const PresentUbo&) const = default;
    float src_x = 0.0F;
    float src_y = 0.0F;
    float src_w = 0.0F;
    float src_h = 0.0F;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float dst_w = 0.0F;
    float dst_h = 0.0F;
    float preset = 0.0F;
    float disp_h = 0.0F;
    float disp_w = 0.0F;
    float pad = 0.0F;
};

struct FieldUbo
{
    PresentUbo base{};
    float extra_x = 0.0F;
    float extra_y = 0.0F;
    float extra_z = 0.0F;
    float extra_w = 0.0F;
};

struct FieldEffectsUbo
{
    FieldUbo field{};
    std::array<float, 4> projection{};
    SceneCamera camera{};
};

static_assert(sizeof(FieldEffectsUbo) == 10 * 4 * sizeof(float));

struct ReadbackEntry
{
    std::uint32_t offset = 0;
    int w = 0;
    int h = 0;
    GPUPacketWord* dst = nullptr;
};

}

struct TexWindowParams;
class ITextureUpscaler;

namespace detail
{
// Storage precision and signal encoding are independent. The classic path also
// uses FP16 targets for over-white game RGB on HDR displays.
enum class SceneColor : std::uint8_t
{
    GameRgb,
    Linear,
    DisplayRgb,
};

struct PassSource
{
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect rect{0, 0, 0, 0};
    unsigned tex_w = 0;
    unsigned tex_h = 0;
    SceneColor color = SceneColor::GameRgb;
    bool facet_alpha = false;

    [[nodiscard]] bool Linear() const noexcept { return color == SceneColor::Linear; }
};

using DecodePsxFn = void (*)(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                             int bpp, std::uint16_t clut, int reg_x, int reg_y, int reg_w,
                             int reg_h, std::span<std::uint32_t> dst);
using ResolveUpscalerFn = const ITextureUpscaler* (*)(TextureScaleAlgo algo) noexcept;

// A frame can span several submissions when SDL Vulkan relocates textures.
// Retain the live command slot across allocations. Only pass a raw buffer to
// operations that finish recording before the next allocation.
class FrameCommands
{
public:
    explicit FrameCommands(SDL_GPUCommandBuffer*& current) noexcept : m_current(current) {}

    [[nodiscard]] operator SDL_GPUCommandBuffer*() const noexcept { return m_current; }

private:
    SDL_GPUCommandBuffer* const& m_current;
};

using PostFilterFn = bool (*)(FrameCommands cmd, PassSource& cur, SDL_GPUTexture* target_tex,
                              SDL_GPUTextureFormat target_fmt, const SDL_Rect& dst_rect,
                              PostAaMode post_aa, DisplayEffect disp_effect, int& output_filter,
                              const SDL_Rect& orig_src_rect, int page_y, bool midpoint);
}

enum class SurfaceLifecycleState : std::uint8_t
{
    Active = 0,
    Backgrounded = 1,
    ResumePending = 2,
};

enum class DeviceInitState : std::uint8_t
{
    Uninitialized = 0,
    Failed = 1,
    Ready = 2,
};

struct GPUDeviceResources
{
    detail::GpuExecutionPolicy policy{};
    detail::TextureComputePipeline light_occupancy_pipe, sole_contact_pipe;
    std::optional<detail::CompiledShaderCache> shader_overrides;
    SDL_Window* window = nullptr;
    platform::gfx::detail::GPUDeviceHandle device;
    platform::gfx::detail::GPUWindowClaimHandle window_claim;
    std::atomic<SurfaceLifecycleState> surface_lifecycle{SurfaceLifecycleState::Active};
    bool swapchain_acquire_warned = false;
    bool headless_mode = false;
    bool swiftshader = false;
    DeviceInitState init_state = DeviceInitState::Uninitialized;

    [[nodiscard]] bool IsReady() const noexcept { return init_state == DeviceInitState::Ready; }

    [[nodiscard]] bool IsDeviceReady() const noexcept { return device && IsReady(); }

    platform::gfx::detail::GPUSamplerHandle sampler;
    platform::gfx::detail::GPUSamplerHandle linear_sampler;
    platform::gfx::detail::GPUSamplerHandle linear_aniso_sampler;
    platform::gfx::detail::GPUBufferHandle vbuf;
    platform::gfx::detail::GPUBufferHandle ibuf;
    platform::gfx::detail::GPUBufferHandle clear_vbuf;
    platform::gfx::detail::GPUTransferBufferHandle vtx_transfer;
    platform::gfx::detail::GPUTransferBufferHandle upload_transfer;
    platform::gfx::detail::GPUTransferBufferHandle download_transfer;
    std::uint32_t upload_used = 0;
    bool upload_needs_cycle = true;
    std::uint32_t vtx_transfer_used = 0;
    bool vtx_transfer_cycle = true;
    std::uint32_t vbuf_used = 0;
    bool vbuf_cycle = true;
    std::uint32_t ibuf_used = 0;
    bool ibuf_cycle = true;
    std::uint32_t batch_vbuf_offset = 0;
    std::uint32_t batch_ibuf_offset = 0;

    SDL_GPUTextureFormat linear_light_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_Rect clear_vbuf_area{0, 0, 0, 0};
    std::uint32_t clear_vbuf_rgb = 0xFFFFFFFFU;
    std::array<platform::gfx::detail::GPUPipelineHandle, platform::gfx::detail::kPsxBlendPipeCount>
        psx_pipes{};
    std::array<platform::gfx::detail::GPUPipelineHandle, platform::gfx::detail::kPsxBlendPipeCount>
        psx_msaa_pipes{};
    // 5 exact PS1 affine-transmittance pipelines (RGBA16F) for isolated GameUI / TopFade layers:
    // 0=Opaque, 1=Mix50 (ABR 0), 2=Add (ABR 1), 3=Sub (ABR 2), 4=Add25 (ABR 3).
    std::array<platform::gfx::detail::GPUPipelineHandle, 5U> psx_layer_pipes{};
    platform::gfx::detail::GPUBufferHandle weather_vbuf;
    platform::gfx::detail::GPUBufferHandle weather_ibuf;
    platform::gfx::detail::GPUTransferBufferHandle weather_vtx_transfer;
    platform::gfx::detail::GPUPipelineHandle weather_pipe;
    SDL_GPUTextureFormat weather_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    platform::gfx::detail::GPUPipelineHandle psx_msaa_blend_pipe;
    platform::gfx::detail::GPUPipelineHandle msaa_seed_pipe;
    SDL_GPUSampleCount msaa_pipe_samples = SDL_GPU_SAMPLECOUNT_1;
    platform::gfx::detail::GPUPipelineHandle clear_pipe;
    platform::gfx::detail::GPUPipelineHandle clear_depth_pipe;
    std::array<platform::gfx::detail::GPUPipelineHandle,
               platform::gfx::detail::kPresentPipelineCacheCount>
        present_pipes{};
    std::array<SDL_GPUTextureFormat, platform::gfx::detail::kPresentPipelineCacheCount>
        present_pipe_formats{};
    std::array<platform::gfx::detail::PostPassResource, platform::gfx::detail::kPostSlotCount>
        post_passes{};

    SDL_GPUCommandBuffer* cmd = nullptr;
    std::array<platform::gfx::detail::GPUFenceHandle, platform::gfx::detail::kMaxFramesInFlight>
        frame_fences{};
    std::size_t frame_fence_idx = 0;

    std::array<platform::gfx::detail::ReadbackEntry, platform::gfx::detail::kMaxPendingStores>
        readbacks{};
    std::size_t readback_count = 0;
    std::uint32_t readback_used = 0;
    platform::gfx::detail::GPUFenceHandle readback_fence;
};

struct GPUVramTargets
{
    platform::gfx::detail::GPUTextureHandle vram_1x;
    platform::gfx::detail::GPUTextureHandle vram_sample;
    platform::gfx::detail::GPUTextureHandle display_nx;
    platform::gfx::detail::GPUTextureHandle dst_nx;
    unsigned display_nx_scale = 0;
    platform::gfx::detail::GPUTextureHandle msaa_target;
    platform::gfx::detail::GPUTextureHandle msaa_dst;
    SDL_GPUSampleCount msaa_samples = SDL_GPU_SAMPLECOUNT_1;
    unsigned requested_nx_scale = 0;
    SDL_GPUSampleCount requested_samples = SDL_GPU_SAMPLECOUNT_1;
    SDL_Rect msaa_dirty_rect{0, 0, 0, 0};
    bool msaa_needs_resolve = false;

    platform::gfx::detail::GPUTextureHandle wide_target;
    platform::gfx::detail::GPUTextureHandle wide_dst;
    platform::gfx::detail::GPUTextureHandle light_mask_dst;
    unsigned light_mask_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle material_normal_dst;
    unsigned material_normal_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle battle_actor_dst;
    unsigned battle_actor_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle scene_depth_dst;
    unsigned scene_depth_dst_w = 0;
    platform::gfx::detail::GPUTextureHandle depth_fallback_tex;
    SDL_GPUTextureFormat scene_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool scene_depth_mrt_supported = false;
    platform::gfx::detail::GPUTextureHandle normal_fallback_tex;
    platform::gfx::detail::GPUTextureHandle white_fallback_tex;
    platform::gfx::detail::GPUTextureHandle light_occupancy;
    platform::gfx::detail::GPUTextureHandle wide_msaa_target;
    platform::gfx::detail::GPUTextureHandle wide_msaa_dst;
    SDL_Rect wide_msaa_dirty_rect{0, 0, 0, 0};
    bool wide_msaa_needs_resolve = false;
    unsigned wide_target_w = 0;
    unsigned wide_target_h = 0;
    unsigned wide_target_scale = 0;
    unsigned wide_requested_w = 0;
    unsigned wide_requested_h = 0;
    SDL_GPUSampleCount wide_requested_samples = SDL_GPU_SAMPLECOUNT_1;

    platform::gfx::detail::GPUTextureHandle present_tex;
    unsigned present_tex_w = 0;
    unsigned present_tex_h = 0;
    platform::gfx::detail::GPUTextureHandle rgb24_tex;
    unsigned rgb24_tex_w = 0;
    unsigned rgb24_tex_h = 0;
    platform::gfx::detail::GPUTextureHandle composite_tex;
    unsigned composite_tex_w = 0;
    unsigned composite_tex_h = 0;
    SDL_GPUTextureFormat composite_tex_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    platform::gfx::detail::GPUTextureHandle paused_scene_tex;
    unsigned paused_scene_w = 0;
    unsigned paused_scene_h = 0;
    SDL_GPUTextureFormat paused_scene_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint64_t paused_scene_gen = 1U;
    std::uint64_t paused_scene_cached_gen = 0U;
    platform::gfx::detail::GPUTextureHandle compare_ref_tex;
    unsigned compare_ref_w = 0U;
    unsigned compare_ref_h = 0U;
    SDL_GPUTextureFormat compare_ref_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool compare_ref_capture_pending = false;
    bool compare_split_active = false;
    float compare_split_x = 0.5F;
    std::uint64_t scene_content_gen = 1U;
    bool rgb24_dirty = true;
    std::vector<std::uint16_t> rgb24_shadow;
    bool rgb24_shadow_valid = false;

    std::vector<std::uint8_t> vram_rgba_scratch;
    std::array<platform::gfx::detail::VRAMUploadEntry, platform::gfx::detail::kVRAMUploadCacheSlots>
        upload_cache{};
    platform::gfx::detail::RegionIndex region_index{};
    // Only tiles untouched since snapshot load can still belong to the saved sector.
    std::optional<platform::gfx::detail::VRAMTileMask> restored_tiles;
    std::size_t upload_cache_hand = 0U;
    std::array<platform::gfx::detail::ShadowHashEntry, platform::gfx::detail::kShadowHashSlots>
        shadow_hashes{};
    static constexpr std::size_t kVRAMPageSlots = 32U;
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut_row_last_tick{};
    std::array<std::uint8_t, platform::gfx::detail::kVRAMHeight> clut_row_churn{};
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut16_all_stp_mask{};
    std::array<std::uint64_t, platform::gfx::detail::kVRAMHeight> clut16_all_non_stp_mask{};
    std::array<std::uint64_t, kVRAMPageSlots> page_upload_last_tick{};
    std::array<std::uint8_t, kVRAMPageSlots> page_upload_churn{};
    std::uint64_t upload_cache_clock = 0U;
    std::uint64_t upload_mutation_gen = 0U;
    std::uint64_t upload_total = 0U;
    std::uint64_t upload_skips = 0U;
    platform::gfx::detail::VRAMTileMask shadow_valid_tiles{};
};

// Midpoints are available as soon as the batch is recorded. Fractional
// frames keep indices into the same vertex stream as the depth mask.
struct FixtureMotion
{
    detail::FixturePose midpoint{};
    std::uint64_t draw_tick = 0;
    std::uint32_t first_vertex = 0;
    std::uint16_t count = 0;
    detail::FixtureKind kind = detail::FixtureKind::None;
    float sprite_depth = 0.0F;
    int offset_x = 0;
    int offset_y = 0;
};

// Only fixture geometry carrying a verified camera-space depth can cast local shadows.
// A lit panel may also supply a measured lower seam for bounced ground light.
struct ProjectedFixture
{
    std::uint32_t id = 0;
    std::uint32_t first_index = 0;
    float x = 0;
    float y = 0;
    float view_z = 0;
    float radius = 0;
    float strength = 0;
    std::uint32_t color = 0;
    // Original fixture family for grouping nearby facets before material overrides.
    std::uint32_t native_color = 0;
    detail::ProjectedPoint foot{};
    std::uint32_t post_owner = 0U;
    FixtureMotion motion{};
};

struct FixtureList
{
    static constexpr std::size_t kCapacity = 16;
    std::array<ProjectedFixture, kCapacity> lights{};
    std::size_t count = 0;
};

struct GPUBatchState
{
    // Texture runs resolve emissive panels at flush. Only lit, merged fixtures
    // count against the display page's light budget.
    std::vector<ProjectedFixture> fixtures;
    std::array<platform::gfx::detail::GPUVertex, platform::gfx::detail::kMaxVertices> vertices{};
    std::array<std::uint16_t, platform::gfx::detail::kMaxIndices> indices{};
    std::size_t vertex_count = 0;
    std::size_t index_count = 0;
    bool draw_wide = false;
    bool batch_has_texture = false;
    bool batch_has_sprite_ext = false;
    bool batch_has_semitrans = false;
    bool batch_has_textured_sub = false;
    bool batch_needs_dst = false;
    SDL_Rect pending_box{0, 0, 0, 0};
    SDL_Rect wide_pending_box{0, 0, 0, 0};
    SDL_Rect vram_dirty{0, 0, 0, 0};
    platform::gfx::detail::VRAMTileMask vram_dirty_tiles{};
    platform::gfx::detail::VRAMTileMask batch_sample_tiles{};
    platform::gfx::detail::VRAMTileMask pending_tiles{};
    platform::gfx::detail::VRAMTileMask wide_pending_tiles{};
    std::array<std::uint8_t, platform::gfx::detail::kHwDepthTileCount> hw_blend_depth{};
    SDL_Rect hw_blend_dirty_box{0, 0, 0, 0};
    SDL_Rect wide_hw_blend_dirty_box{0, 0, 0, 0};
    std::vector<platform::gfx::detail::BatchDrawRun> batch_runs;
    std::vector<platform::gfx::detail::BatchTexRun> batch_tex_runs;
    std::vector<platform::gfx::detail::BattleActorRun> battle_actor_runs;
    std::span<const platform::gfx::detail::BatchDrawRun> active_runs_override;
    std::span<const platform::gfx::detail::BatchTexRun> active_tex_runs_override;
    std::span<const platform::gfx::detail::BattleActorRun> active_actor_runs_override;
    bool use_run_spans = false;

    [[nodiscard]] std::span<const platform::gfx::detail::BatchDrawRun> ActiveRuns() const noexcept
    {
        return use_run_spans ? active_runs_override : std::span{batch_runs};
    }

    [[nodiscard]] std::span<const platform::gfx::detail::BatchTexRun> ActiveTexRuns() const noexcept
    {
        return use_run_spans ? active_tex_runs_override : std::span{batch_tex_runs};
    }

    [[nodiscard]] std::span<const platform::gfx::detail::BattleActorRun>
    ActiveActorRuns() const noexcept
    {
        return use_run_spans ? active_actor_runs_override : std::span{battle_actor_runs};
    }

    void ResetGeometry() noexcept
    {
        batch_runs.clear();
        batch_tex_runs.clear();
        battle_actor_runs.clear();
        fixtures.clear();
        vertex_count = index_count = 0;
        draw_wide = batch_has_texture = batch_has_sprite_ext = batch_has_semitrans =
            batch_has_textured_sub = batch_needs_dst = false;
        pending_box = wide_pending_box = {};
        batch_sample_tiles.fill(0ULL);
        pending_tiles.fill(0ULL);
        wide_pending_tiles.fill(0ULL);
    }

    bool clip_to_viewport = false;
    SDL_Rect scissor{0, 0, platform::gfx::detail::kVRAMWidth, platform::gfx::detail::kVRAMHeight};
};

struct GPUTexScaleCache
{
    ankerl::unordered_dense::map<platform::gfx::detail::TexScaleKey,
                                 platform::gfx::detail::TexScaleEntry,
                                 platform::gfx::detail::TexScaleKeyHash>
        tex_scale_cache;
    core::cache::CachePool<platform::gfx::detail::TexScaleKey> tex_scale_lru;
    std::uint64_t tex_scale_cache_bytes = 0U;
    std::uint64_t tex_scale_budget_bytes = platform::gfx::detail::kDefaultTexScaleCacheBudgetBytes;
    std::uint64_t tex_scale_clock = 0U;
    std::uint64_t tex_scale_hits = 0U;
    std::uint64_t tex_scale_misses = 0U;
    std::uint64_t tex_scale_evictions = 0U;
    std::uint64_t tex_scale_generation = 0U;
    double tex_scale_upload_us = 0.0;
    detail::TextureComputePipeline upscale_compute_pipe;
    platform::gfx::detail::UpscaleScratch compute_src;
    platform::gfx::detail::UpscaleScratch compute_mid;
    platform::gfx::detail::UpscaleScratch compute_out;
    platform::gfx::detail::GPUTransferBufferHandle tex_scale_transfer;
    platform::gfx::detail::TextureUploadBatch upload_batch;
    Uint32 tex_scale_transfer_bytes = 0U;
    Uint32 tex_scale_transfer_used = 0U;
    bool tex_scale_transfer_cycle = true;
    unsigned tex_scale_frame_misses = 0U;
    std::vector<std::uint32_t> tex_scale_src_scratch;
    std::vector<std::uint32_t> tex_scale_mid_scratch;
    std::vector<std::uint32_t> tex_scale_dst_scratch;
    std::vector<std::uint32_t> tex_scale_normal_scratch;
    std::vector<std::uint32_t> tex_scale_orm_scratch;
    ankerl::unordered_dense::map<platform::gfx::detail::SpriteExtCacheKey,
                                 platform::gfx::detail::SpriteExtCacheEntry,
                                 platform::gfx::detail::SpriteExtCacheKeyHash>
        sprite_ext_cache;
    std::uint64_t sprite_ext_revision = 0U;
};

enum class RadianceLightMode : std::uint8_t
{
    Off = 0,
    Curated = 1,
    AllLighting = 2,
};

struct PendingBattleReveal
{
    bool active = false;
    bool midpoint = false;
    std::size_t page = 0U;
    BattleOcclusionMode mode = BattleOcclusionMode::Off;
    gfx::detail::PresentUbo ubo{};
    SDL_GPUTexture* mask = nullptr;
};

struct RenderPassPlanInputs
{
    bool can_light_scene = false;
    bool has_light_sources = false;
    bool has_dynamic_lights = false;
    bool has_material_overrides = false;
    bool has_eye_candy = false;
    bool water_backdrop = false; // Translucent tiles share the emission mask with spells.
    bool is_battle_region = false;
    bool has_battle_actor_page = false;
    bool has_weather_particles = false;
    bool rgb24_video = false;
    bool debug_show_vram = false;
    bool can_ssaa_downsample = false;
    bool chroma_smooth = false;
    bool deband = false;
    EffectiveRenderFeatures features{};
    RadianceLightMode radiance_mode = RadianceLightMode::Off;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Off;
    DisplayEffect display_effect = DisplayEffect::None;
    OutputFilter output_filter = OutputFilter::Nearest;
    bool has_layer_overlays = false;
};

struct RenderPassPlan
{
    bool run_composite_lighting = false;
    bool run_field_effects = false;
    bool run_weather_particles = false;
    bool run_ssaa_downsample = false;
    bool run_chroma_smooth = false;
    bool run_deband = false;
    int bloom_level = 0;
    int dof_level = 0;
    DisplayEffect world_stylistic_effect = DisplayEffect::None;
    BattleOcclusionMode battle_occlusion_mode = BattleOcclusionMode::Off;
    PostAaMode post_aa_mode = PostAaMode::None;
    bool run_layer_composite = false;
    DisplayEffect screen_display_effect = DisplayEffect::None;
    bool run_fsr1 = false;
};

[[nodiscard]] constexpr bool IsWorldStylisticDisplayEffect(DisplayEffect effect) noexcept
{
    return effect == DisplayEffect::CoolShadows || effect == DisplayEffect::SelectiveGlow;
}

[[nodiscard]] constexpr RadianceLightMode ResolveRadianceLightMode(int radiance_cascades,
                                                                   bool all_lighting) noexcept
{
    if (radiance_cascades == 0)
    {
        return RadianceLightMode::Off;
    }
    return all_lighting ? RadianceLightMode::AllLighting : RadianceLightMode::Curated;
}

[[nodiscard]] constexpr RenderPassPlan
ResolveSimplePassPlan(const RenderPassPlanInputs& in) noexcept
{
    RenderPassPlan plan{};
    plan.run_chroma_smooth = in.rgb24_video && in.chroma_smooth;
    plan.run_layer_composite = in.has_layer_overlays;
    if (!IsWorldStylisticDisplayEffect(in.display_effect))
    {
        plan.screen_display_effect = in.display_effect;
    }
    plan.run_fsr1 =
        plan.screen_display_effect == DisplayEffect::None && in.output_filter == OutputFilter::Fsr1;
    return plan;
}

[[nodiscard]] constexpr bool ShouldRunCompositeLighting(const RenderPassPlanInputs& in) noexcept
{
    const bool overrides = in.has_dynamic_lights || in.has_material_overrides;
    if (!in.can_light_scene || (in.water_backdrop && !overrides))
    {
        return false;
    }
    const auto& fx = in.features;
    return overrides || in.has_eye_candy || in.radiance_mode == RadianceLightMode::AllLighting ||
           (in.radiance_mode != RadianceLightMode::Off && in.has_light_sources) ||
           fx.soft_shadows != 0 || fx.ambient_occlusion != 0 || fx.rim_lighting != 0 ||
           fx.surface_sheen != 0;
}

[[nodiscard]] constexpr RenderPassPlan
ResolveRenderPassPlan(const RenderPassPlanInputs& in) noexcept
{
    if (in.rgb24_video || in.debug_show_vram)
    {
        return ResolveSimplePassPlan(in);
    }
    RenderPassPlan plan{};
    plan.run_composite_lighting = ShouldRunCompositeLighting(in);
    plan.run_field_effects = in.can_light_scene;
    plan.run_weather_particles = in.has_weather_particles;
    plan.run_ssaa_downsample = in.can_ssaa_downsample;
    plan.run_deband = in.deband;
    plan.bloom_level = in.features.bloom;
    plan.dof_level = in.features.depth_of_field;
    const bool world_fx = IsWorldStylisticDisplayEffect(in.display_effect);
    plan.world_stylistic_effect = world_fx ? in.display_effect : DisplayEffect::None;
    plan.screen_display_effect = world_fx ? DisplayEffect::None : in.display_effect;
    plan.battle_occlusion_mode =
        (in.can_light_scene && in.is_battle_region && in.has_battle_actor_page)
            ? in.battle_occlusion_mode
            : BattleOcclusionMode::Off;
    plan.post_aa_mode = in.features.post_aa_mode;
    plan.run_layer_composite = in.has_layer_overlays;
    plan.run_fsr1 =
        plan.screen_display_effect == DisplayEffect::None && in.output_filter == OutputFilter::Fsr1;
    return plan;
}
} // namespace platform::gfx
