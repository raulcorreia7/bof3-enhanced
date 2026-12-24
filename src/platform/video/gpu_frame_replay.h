#pragma once

#include "console/gpu/scene.h"
#include "console/gpu/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace platform::gfx::detail
{

struct ReplayWords
{
    std::uint32_t offset = 0;
    std::uint32_t count = 0;
};

struct TexpageCommand
{
    psx::VideoTexpageMode mode{};
};

struct TextureWindowCommand
{
    unsigned int mask_x = 0;
    unsigned int mask_y = 0;
    unsigned int off_x = 0;
    unsigned int off_y = 0;
};

struct AreaStartCommand
{
    int x = 0;
    int y = 0;
};

struct AreaEndCommand
{
    int x = 0;
    int y = 0;
};

struct OffsetCommand
{
    int x = 0;
    int y = 0;
};

struct MaskCommand
{
    int set_mask = 0;
    int check_mask = 0;
};

struct ViewportClipCommand
{
    bool enabled = false;
};

struct SceneLayerCommand
{
    psx::SceneLayer layer{};
    FieldEnvironment environment{};
};

struct DrawBucketCommand
{
    psx::DrawBucket bucket = psx::DrawBucket::Unknown;
};

struct ClearCommand
{
    psx::VideoRect rect{};
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};

struct LoadCommand
{
    psx::VideoRect rect{};
    ReplayWords words{};
};

struct MoveCommand
{
    psx::VideoRect rect{};
    unsigned int dst_x = 0;
    unsigned int dst_y = 0;
};

struct PrimCommand
{
    ReplayWords words{};
    std::int16_t anchor_y = 0;
    bool anchored = false;
    bool raised = false;
    std::uint8_t battle_role = 0;
    psx::SpriteOffset offset{};
    std::uint16_t item_key = 0;
};

using ReplayCommand =
    std::variant<TexpageCommand, TextureWindowCommand, AreaStartCommand, AreaEndCommand,
                 OffsetCommand, MaskCommand, ViewportClipCommand, SceneLayerCommand,
                 DrawBucketCommand, ClearCommand, LoadCommand, MoveCommand, PrimCommand>;

inline constexpr std::size_t kDrawStateCommandCount = 7U;

[[nodiscard]] constexpr std::size_t LoadImageWordCount(const psx::VideoRect& rect) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
    return (pixels + 1U) / 2U;
}

class CFrameReplayLog
{
public:
    static constexpr std::size_t kMaxSegmentWords = std::size_t{1} << 21U;
    static constexpr std::size_t kMaxSegmentCommands = std::size_t{1} << 18U;

    void Clear() noexcept;
    void BeginDisplayFrame();
    void Record(ReplayCommand command, std::span<const std::uint32_t> words = {});

    [[nodiscard]] bool CanReplay() const noexcept;

    template <typename Fn> void ForEachReplayCommand(Fn&& fn) const
    {
        if (!CanReplay())
        {
            return;
        }
        for (const Segment* segment : {&m_previous, &m_current})
        {
            for (const ReplayCommand& command : segment->commands)
            {
                fn(command, segment->WordsOf(command));
            }
        }
    }

private:
    struct Segment
    {
        std::vector<ReplayCommand> commands;
        std::vector<std::uint32_t> words;
        bool starts_at_display_frame = false;
        bool overflowed = false;

        void Reset(bool at_display_frame) noexcept;
        [[nodiscard]] std::span<const std::uint32_t>
        WordsOf(const ReplayCommand& command) const noexcept;
    };

    Segment m_previous;
    Segment m_current;
    std::array<std::optional<ReplayCommand>, kDrawStateCommandCount> m_draw_state{};
};

}
