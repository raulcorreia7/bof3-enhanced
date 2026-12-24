#include "platform/video/gpu_frame_replay.h"

#include "console/gpu/video.h"

#include "platform/video/sdl/internal.h"

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>

namespace platform::gfx::detail
{

void CFrameReplayLog::Segment::Reset(bool at_display_frame) noexcept
{
    commands.clear();
    words.clear();
    starts_at_display_frame = at_display_frame;
    overflowed = false;
}

std::span<const std::uint32_t>
CFrameReplayLog::Segment::WordsOf(const ReplayCommand& command) const noexcept
{
    return std::visit(
        [this](const auto& c) -> std::span<const std::uint32_t>
        {
            if constexpr (requires { c.words; })
            {
                return std::span(words).subspan(c.words.offset, c.words.count);
            }
            else
            {
                return {};
            }
        },
        command);
}

void CFrameReplayLog::Clear() noexcept
{
    m_previous.Reset(false);
    m_current.Reset(false);
    m_draw_state.fill(std::nullopt);
}

void CFrameReplayLog::BeginDisplayFrame()
{
    std::swap(m_previous, m_current);
    m_current.Reset(true);
    for (const std::optional<ReplayCommand>& state : m_draw_state)
    {
        if (state)
        {
            m_current.commands.push_back(*state);
        }
    }
}

void CFrameReplayLog::Record(ReplayCommand command, std::span<const std::uint32_t> words)
{
    if (command.index() < kDrawStateCommandCount)
    {
        m_draw_state[command.index()] = command;
    }
    Segment& segment = m_current;
    if (segment.overflowed)
    {
        return;
    }
    if (segment.commands.size() >= kMaxSegmentCommands ||
        segment.words.size() + words.size() > kMaxSegmentWords)
    {
        segment.Reset(segment.starts_at_display_frame);
        segment.overflowed = true;
        return;
    }
    std::visit(
        [&segment, words](auto& c)
        {
            if constexpr (requires { c.words; })
            {
                c.words = {static_cast<std::uint32_t>(segment.words.size()),
                           static_cast<std::uint32_t>(words.size())};
            }
        },
        command);
    segment.words.insert(segment.words.end(), words.begin(), words.end());
    segment.commands.push_back(command);
}

bool CFrameReplayLog::CanReplay() const noexcept
{
    return m_previous.starts_at_display_frame && !m_previous.overflowed && !m_current.overflowed;
}

namespace
{

struct ReplayVisitor
{
    std::span<const std::uint32_t> words;

    void operator()(const TexpageCommand& c) const { Draw_SetTexpageMode(&c.mode); }

    void operator()(const TextureWindowCommand& c) const
    {
        Draw_SetTextureWindow(c.mask_x, c.mask_y, c.off_x, c.off_y);
    }

    void operator()(const AreaStartCommand& c) const { Draw_SetAreaStart(c.x, c.y); }

    void operator()(const AreaEndCommand& c) const { Draw_SetAreaEnd(c.x, c.y); }

    void operator()(const OffsetCommand& c) const { Draw_SetOffset(c.x, c.y); }

    void operator()(const MaskCommand& c) const { Draw_SetMask(c.set_mask, c.check_mask); }

    void operator()(const ViewportClipCommand& c) const { SetViewportClipNow(c.enabled); }

    void operator()(const SceneLayerCommand& c) const { SetSceneLayerNow(c.layer, c.environment); }

    void operator()(const DrawBucketCommand& c) const { SetDrawBucketNow(c.bucket); }

    void operator()(const ClearCommand& c) const { Draw_ClearImage(&c.rect, c.r, c.g, c.b); }

    void operator()(const LoadCommand& c) const { Draw_LoadImage(&c.rect, words.data()); }

    void operator()(const MoveCommand& c) const { Draw_MoveImage(&c.rect, c.dst_x, c.dst_y); }

    void operator()(const PrimCommand& c) const
    {
        ActiveGPU().motion_state.motion.owner = {.anchor_y = c.anchor_y,
                                                 .anchored = c.anchored,
                                                 .raised = c.raised,
                                                 .battle_role = c.battle_role,
                                                 .offset = c.offset};
        (void)Draw_PushPrim(words.data(), static_cast<int>(words.size()), c.item_key);
    }
};

void ReplayCommandNow(const ReplayCommand& command, std::span<const std::uint32_t> words)
{
    std::visit(ReplayVisitor{words}, command);
}

}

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
    if (!gpu.motion_state.frame_replay.CanReplay() || !gpu.res.device || !gpu.res.init_ok)
    {
        return;
    }
    Draw_FlushBuffer();
    gpu.present.scene_layer = psx::SceneLayer::Inactive;
    gpu.present.draw_bucket = psx::DrawBucket::Unknown;
    ClearLightPages();
    gpu.present.scene_fade = 1.0F;
    gpu.present.scene_fade_valid = false;
    gpu.motion_state.replay_dirty = false;
    gpu.motion_state.motion.tracking = false;
    gpu.motion_state.motion.rendering = false;
    gpu.motion_state.frame_replay.ForEachReplayCommand(ReplayCommandNow);
    Draw_FlushBuffer();
}

}
