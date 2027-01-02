#include "engine/platform/video/gpu_frame_replay.h"

#include "compat/psx/gpu/video.h"
#include "engine/platform/video/sdl/internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace platform::gfx::detail
{

void FrameReplayLog::Segment::Reset(bool at_display_frame) noexcept
{
    records.clear();
    words.clear();
    sprites.Begin();
    starts_at_display_frame = at_display_frame;
    overflowed = false;
    if (at_display_frame)
    {
        records.reserve(kInitialSegmentCommands);
        words.reserve(kInitialSegmentWords);
    }
}

std::span<const std::uint32_t>
FrameReplayLog::Segment::WordsOf(const ReplayRecord& record) const noexcept
{
    if (record.words.count == 0U)
    {
        return {};
    }
    return std::span(words).subspan(record.words.offset, record.words.count);
}

void FrameReplayLog::Clear() noexcept
{
    m_previous.Reset(false);
    m_current.Reset(false);
    m_draw_state.fill(std::nullopt);
}

void FrameReplayLog::BeginDisplayFrame()
{
    std::swap(m_previous, m_current);
    m_current.Reset(true);
    for (const std::optional<ReplayRecord>& state : m_draw_state)
    {
        if (state)
        {
            m_current.records.push_back(*state);
        }
    }
}

void FrameReplayLog::RecordSubstitution(const BattlePose& pose, float depth, std::uint64_t revision)
{
    if (m_current.overflowed)
    {
        return;
    }
    m_current.sprites.pending = {.revision = revision, .suppress = true};
    if (!pose.emitted)
    {
        auto& snapshot =
            m_current.sprites.poses.emplace_back(std::make_unique<ReplayPose>(pose.cells, depth));
        m_current.sprites.pending.pose = snapshot.get();
    }
}

ReplaySprites::ReplaySprites() = default;
ReplaySprites::~ReplaySprites() = default;
ReplaySprites::ReplaySprites(ReplaySprites&&) noexcept = default;
ReplaySprites& ReplaySprites::operator=(ReplaySprites&&) noexcept = default;

void ReplaySprites::Begin() noexcept
{
    used = 0;
    bytes = 0;
    pending = {};
    poses.clear();
}

bool ReplaySprites::Save(PrimCommand& command)
{
    command.substitution = std::exchange(pending, {});
    auto& cells = command.owner.sprite.cells;
    if (cells.empty())
    {
        return true;
    }
    if (!used || !std::ranges::equal(tables[used - 1], cells))
    {
        constexpr auto kMaxBytes = FrameReplayLog::kMaxSegmentWords * sizeof(std::uint32_t);
        if (cells.size() > kMaxBytes - bytes)
        {
            return false;
        }
        if (used == tables.size())
        {
            tables.emplace_back();
        }
        tables[used++].assign(cells.begin(), cells.end());
        bytes += cells.size();
    }
    cells = tables[used - 1];
    return true;
}

ReplayRecord* FrameReplayLog::Segment::Append(const ReplayRecord& record, std::size_t count)
{
    if (overflowed) [[unlikely]]
    {
        return nullptr;
    }
    if (records.size() >= kMaxSegmentCommands || count > kMaxSegmentWords - words.size())
        [[unlikely]]
    {
        overflowed = true;
        return nullptr;
    }
    auto& stored = records.emplace_back(record);
    stored.words = {static_cast<std::uint32_t>(words.size()), static_cast<std::uint32_t>(count)};
    return &stored;
}

void FrameReplayLog::Record(const ReplayRecord& record, std::span<const std::uint32_t> words)
{
    const auto kind_idx = static_cast<std::size_t>(record.kind);
    if (kind_idx < kDrawStateCommandCount)
    {
        m_draw_state[kind_idx] = record;
    }
    if (auto* stored = m_current.Append(record, words.size()))
    {
        if (record.kind == ReplayCommandKind::Prim && !m_current.sprites.Save(stored->data.prim))
        {
            m_current.overflowed = true;
            return;
        }
        m_current.words.insert(m_current.words.end(), words.begin(), words.end());
    }
}

// Store the large scene snapshot only on layer changes, outside the per-primitive union.
static_assert(std::is_trivially_copyable_v<FieldEnvironment>);
constexpr auto kEnvironmentWords =
    (sizeof(FieldEnvironment) + sizeof(std::uint32_t) - 1U) / sizeof(std::uint32_t);

void FrameReplayLog::Record(const SceneLayerCommand& command, std::span<const std::uint32_t> words)
{
    ReplayRecord record{ReplayCommandKind::SceneLayer};
    record.data.scene_layer = command.layer;
    if (const auto* stored = m_current.Append(record, kEnvironmentWords + words.size()))
    {
        auto& payload = m_current.words;
        payload.resize(payload.size() + kEnvironmentWords);
        std::memcpy(payload.data() + stored->words.offset, &command.environment,
                    sizeof(FieldEnvironment));
        payload.insert(payload.end(), words.begin(), words.end());
    }
}

void FrameReplayLog::Record(const ReplayCommand& command, std::span<const std::uint32_t> words)
{
    std::visit([this, words](const auto& c) { Record(c, words); }, command);
}

void FrameReplayLog::RecordLoadImage(const psx::VideoRect& rect,
                                     std::span<const std::uint16_t> pixels)
{
    if (pixels.empty()) [[unlikely]]
    {
        return;
    }
    const auto count = (pixels.size() + 1U) / 2U;
    if (const auto* stored = m_current.Append(ReplayRecord::From(LoadCommand{rect}), count))
    {
        m_current.words.resize(m_current.words.size() + count);
        std::memcpy(m_current.words.data() + stored->words.offset, pixels.data(),
                    pixels.size_bytes());
    }
}

bool FrameReplayLog::CanReplay() const noexcept
{
    return m_previous.starts_at_display_frame && !m_previous.overflowed && !m_current.overflowed;
}

namespace
{

void ReplaySceneLayer(psx::SceneLayer layer, std::span<const std::uint32_t> words)
{
    if (words.size() < kEnvironmentWords)
    {
        return;
    }
    FieldEnvironment environment;
    std::memcpy(&environment, words.data(), sizeof(environment));
    words = words.subspan(kEnvironmentWords);
    auto& auras = ActiveGPU().present.staging_auras;
    auras.Clear();
    if (words.size() >= 2U)
    {
        const auto payload = words.subspan(2);
        if (payload.size_bytes() <= sizeof(auras.samples) &&
            payload.size_bytes() % sizeof(EngineAuraSample) == 0U)
        {
            std::memcpy(&auras.serial, words.data(), sizeof(auras.serial));
            auras.count = payload.size_bytes() / sizeof(EngineAuraSample);
            std::memcpy(auras.samples.data(), payload.data(), payload.size_bytes());
        }
    }
    ActiveGPU().motion_state.replay_world_layer = layer == psx::SceneLayer::World;
    SetSceneLayerNow(layer, environment);
}

void ReplayPrimitive(const PrimCommand& c, std::span<const std::uint32_t> words)
{
    auto& gpu = ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    motion.owner = c.owner;
    motion.replay_suppress = c.substitution.suppress &&
                             c.substitution.revision == gpu.spell_source.revision &&
                             !gpu.present.light_controls.reduced_motion;
    motion.replay_pose = motion.replay_suppress ? c.substitution.pose : nullptr;
    (void)Draw_PushPrim(words.data(), static_cast<int>(words.size()), c.item_key);
    motion.owner.sprite.cells = {};
    motion.replay_pose = nullptr;
    motion.replay_suppress = false;
}

void ReplayRecordNow(const ReplayRecord& record, std::span<const std::uint32_t> words)
{
    switch (record.kind)
    {
    case ReplayCommandKind::Texpage:
        Draw_SetTexpageMode(&record.data.texpage.mode);
        break;
    case ReplayCommandKind::TextureWindow:
        Draw_SetTextureWindow(record.data.texture_window.mask_x, record.data.texture_window.mask_y,
                              record.data.texture_window.off_x, record.data.texture_window.off_y);
        break;
    case ReplayCommandKind::AreaStart:
        Draw_SetAreaStart(record.data.area_start.x, record.data.area_start.y);
        break;
    case ReplayCommandKind::AreaEnd:
        Draw_SetAreaEnd(record.data.area_end.x, record.data.area_end.y);
        break;
    case ReplayCommandKind::Offset:
        Draw_SetOffset(record.data.offset.x, record.data.offset.y);
        break;
    case ReplayCommandKind::Mask:
        Draw_SetMask(record.data.mask.set_mask, record.data.mask.check_mask);
        break;
    case ReplayCommandKind::ViewportClip:
        SetViewportClipNow(record.data.viewport_clip.enabled);
        break;
    case ReplayCommandKind::SceneLayer:
        ReplaySceneLayer(record.data.scene_layer, words);
        break;
    case ReplayCommandKind::DrawBucket:
        SetDrawBucketNow(record.data.draw_bucket.bucket);
        break;
    case ReplayCommandKind::Clear:
        Draw_ClearImage(&record.data.clear.rect, record.data.clear.r, record.data.clear.g,
                        record.data.clear.b);
        break;
    case ReplayCommandKind::Load:
        Draw_LoadImage(&record.data.load.rect, words.data());
        break;
    case ReplayCommandKind::Move:
        Draw_MoveImage(&record.data.move.rect, record.data.move.dst_x, record.data.move.dst_y);
        break;
    case ReplayCommandKind::Prim:
        ReplayPrimitive(record.data.prim, words);
        break;
    }
}

} // namespace

RasterSettings CurrentRasterSettings() noexcept
{
    const GPUContext& gpu = ActiveGPU();
    return RasterSettings{
        .internal_res = gpu.present.internal_res,
        .display_scale = gpu.targets.display_nx_scale,
        .msaa_samples = gpu.targets.msaa_samples,
        .wide_scale = gpu.targets.wide_target ? gpu.targets.wide_target_scale : 0U,
        .extra_cols = psx::WidescreenHostExtraCols(),
        .aa_mode = gpu.present.aa_mode,
        .tex_3d_filter = gpu.present.tex_3d_filter,
        .texture_policy = gpu.present.texture_policy,
        .texture_scale = gpu.present.texture_scale,
        .texture_scale_algo = gpu.present.texture_scale_algo,
        .dither_setting = gpu.present.dither_setting,
        .color_24bit = gpu.present.color_24bit,
        .lighting_enabled = gpu.LightingEnabled(),
        .scene_effects_enabled = gpu.SceneEffectsEnabled(),
        .field_effects = gpu.present.field_effects,
    };
}

void ReplayRecordedFrames()
{
    GPUContext& gpu = ActiveGPU();
    if (!gpu.motion_state.frame_replay.CanReplay() || !gpu.res.IsDeviceReady())
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.scene_layer = psx::SceneLayer::Inactive;
    gpu.present.draw_bucket = psx::DrawBucket::Unknown;
    ClearLightPages();
    gpu.motion_state.replay_dirty = false;
    gpu.motion_state.motion.tracking = false;
    gpu.motion_state.motion.rendering = false;
    const bool world = std::exchange(gpu.motion_state.replay_world_layer, false);
    gpu.motion_state.replaying = true;
    gpu.motion_state.frame_replay.ForEachReplayCommand(ReplayRecordNow);
    Draw_FlushBuffer();
    gpu.motion_state.replay_world_layer = world;
    gpu.motion_state.replaying = false;
}

} // namespace platform::gfx::detail
