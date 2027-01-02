#pragma once

#include "engine/platform/video/sdl/sdl_handles.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace platform::gfx
{
namespace detail
{

struct BattlePose
{
    // Axis-aligned sprite cells need only one corner and the opposite extent.
    // Never retain guest cell spans or borrowed textures across submissions.
    struct Cell
    {
        GPUVertex origin;
        std::int16_t width;
        std::int16_t height;
        float projected_width;
        float projected_height;
        SpriteDraw sprite;
        bool semi;
    };

    std::uint8_t slot = 0;
    std::uint64_t start = 0;
    std::uint64_t ticks = 0;
    std::uint64_t owner = 0;
    std::uint16_t area = 0;
    std::uint16_t encounter = 0;
    bool ready = false;
    bool emitted = false;
    VRAMTileMask atlas{};
    std::vector<Cell> cells{};
};

struct ReplayPose
{
    std::vector<BattlePose::Cell> cells;
    float depth;
};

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
    std::vector<BattlePose> holds;
    const ReplayPose* replay_pose = nullptr;
    bool replay_suppress = false;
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

    void BeginBattlePoses(const FieldEnvironment& field) noexcept;
    void InvalidateBattlePoses(const SDL_Rect& dirty) noexcept;
};

enum class FixtureKind : std::uint8_t
{
    None,
    Wick,
    Post,
    Lamp,
    Camp,
    Brazier,
    Campfire,
    Hearth,
    Sconce,
    SplitSconce,
    Beacon,
    Lantern,
    Chrysm,
    Shard,
    Seal,
    Cage,
};

// Radius of the light in units of the glass half-width. A cage reaches
// the landing below it even when the adjacent timber wall has no post.
inline constexpr float kCageRange = 15.0F;

struct FixturePose
{
    ProjectedPoint source{};
    ProjectedPoint foot{};
    float radius = 0.0F;
};

} // namespace detail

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

} // namespace platform::gfx
