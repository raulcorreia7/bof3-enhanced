#include "engine/platform/video/gpu_frame_replay.h"

#include "compat/psx/gpu/video.h"
#include "engine/platform/video/sdl/internal.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace platform::gfx::detail
{

void FrameReplayLog::Segment::EnsureReserved()
{
    if (records.capacity() < kInitialSegmentCommands)
    {
        records.reserve(kInitialSegmentCommands);
    }
    if (words.capacity() < kInitialSegmentWords)
    {
        words.reserve(kInitialSegmentWords);
    }
}

void FrameReplayLog::Segment::Reset(bool at_display_frame) noexcept
{
    records.clear();
    words.clear();
    starts_at_display_frame = at_display_frame;
    overflowed = false;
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
    m_current.EnsureReserved();
    for (const std::optional<ReplayRecord>& state : m_draw_state)
    {
        if (state)
        {
            m_current.records.push_back(*state);
        }
    }
}

void FrameReplayLog::Record(const ReplayRecord& record, std::span<const std::uint32_t> words)
{
    const auto kind_idx = static_cast<std::size_t>(record.kind);
    if (kind_idx < kDrawStateCommandCount)
    {
        m_draw_state[kind_idx] = record;
    }
    Segment& segment = m_current;
    if (segment.overflowed) [[unlikely]]
    {
        return;
    }
    if (segment.records.size() >= kMaxSegmentCommands ||
        segment.words.size() + words.size() > kMaxSegmentWords) [[unlikely]]
    {
        segment.Reset(segment.starts_at_display_frame);
        segment.overflowed = true;
        return;
    }
    ReplayRecord stored = record;
    if (!words.empty())
    {
        const std::size_t old_size = segment.words.size();
        stored.words = {static_cast<std::uint32_t>(old_size),
                        static_cast<std::uint32_t>(words.size())};
        segment.words.insert(segment.words.end(), words.begin(), words.end());
    }
    segment.records.push_back(stored);
}

void FrameReplayLog::Record(const ReplayCommand& command, std::span<const std::uint32_t> words)
{
    std::visit([this, words](const auto& c) { Record(ReplayRecord::From(c), words); }, command);
}

void FrameReplayLog::RecordLoadImage(const psx::VideoRect& rect,
                                     std::span<const std::uint16_t> pixels)
{
    if (pixels.empty()) [[unlikely]]
    {
        return;
    }
    Segment& segment = m_current;
    if (segment.overflowed) [[unlikely]]
    {
        return;
    }
    const std::size_t word_count = (pixels.size() + 1U) / 2U;
    if (segment.records.size() >= kMaxSegmentCommands ||
        segment.words.size() + word_count > kMaxSegmentWords) [[unlikely]]
    {
        segment.Reset(segment.starts_at_display_frame);
        segment.overflowed = true;
        return;
    }
    ReplayRecord stored = ReplayRecord::From(LoadCommand{rect});
    const std::size_t old_size = segment.words.size();
    stored.words = {static_cast<std::uint32_t>(old_size), static_cast<std::uint32_t>(word_count)};
    segment.words.resize(old_size + word_count);
    segment.words.back() = 0U;
    std::memcpy(segment.words.data() + old_size, pixels.data(), pixels.size_bytes());
    segment.records.push_back(stored);
}

bool FrameReplayLog::CanReplay() const noexcept
{
    return m_previous.starts_at_display_frame && !m_previous.overflowed && !m_current.overflowed;
}

namespace
{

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
    {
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
        SetSceneLayerNow(record.data.scene_layer.layer, record.data.scene_layer.environment);
        break;
    }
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
    {
        const PrimCommand& c = record.data.prim;
        ActiveGPU().motion_state.motion.owner = {.anchor_y = c.anchor_y,
                                                 .anchored = c.anchored,
                                                 .raised = c.raised,
                                                 .battle_role = c.battle_role,
                                                 .combatant_slot = c.combatant_slot,
                                                 .offset = c.offset,
                                                 .pose = c.pose,
                                                 .painted_shadow = c.painted_shadow};
        (void)Draw_PushPrim(words.data(), static_cast<int>(words.size()), c.item_key);
        break;
    }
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
    gpu.motion_state.frame_replay.ForEachReplayCommand(ReplayRecordNow);
    Draw_FlushBuffer();
}

} // namespace platform::gfx::detail
