#pragma once

#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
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

struct BattlePose;
struct ReplayPose;

// A held actor substitutes its pose once, then hides its remaining display cells.
struct SpriteSubstitution
{
    const ReplayPose* pose = nullptr;
    std::uint64_t revision = 0;
    bool suppress = false;
};

struct PrimCommand
{
    psx::PrimitiveOwner owner{};
    std::uint16_t item_key = 0;
    SpriteSubstitution substitution{};
};

using ReplayCommand =
    std::variant<TexpageCommand, TextureWindowCommand, AreaStartCommand, AreaEndCommand,
                 OffsetCommand, MaskCommand, ViewportClipCommand, SceneLayerCommand,
                 DrawBucketCommand, ClearCommand, LoadCommand, MoveCommand, PrimCommand>;

enum class ReplayCommandKind : std::uint8_t
{
    Texpage = 0,
    TextureWindow = 1,
    AreaStart = 2,
    AreaEnd = 3,
    Offset = 4,
    Mask = 5,
    ViewportClip = 6,
    SceneLayer = 7,
    DrawBucket = 8,
    Clear = 9,
    Load = 10,
    Move = 11,
    Prim = 12,
};

struct ReplayRecord
{
    ReplayCommandKind kind = ReplayCommandKind::Texpage;
    ReplayWords words{};

    union Payload
    {
        TexpageCommand texpage;
        TextureWindowCommand texture_window;
        AreaStartCommand area_start;
        AreaEndCommand area_end;
        OffsetCommand offset;
        MaskCommand mask;
        ViewportClipCommand viewport_clip;
        psx::SceneLayer scene_layer;
        DrawBucketCommand draw_bucket;
        ClearCommand clear;
        LoadCommand load;
        MoveCommand move;
        PrimCommand prim;

        constexpr Payload() noexcept : texpage{} {}
    } data{};

    [[nodiscard]] static constexpr ReplayRecord From(const TexpageCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Texpage};
        r.data.texpage = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const TextureWindowCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::TextureWindow};
        r.data.texture_window = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const AreaStartCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::AreaStart};
        r.data.area_start = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const AreaEndCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::AreaEnd};
        r.data.area_end = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const OffsetCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Offset};
        r.data.offset = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const MaskCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Mask};
        r.data.mask = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const ViewportClipCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::ViewportClip};
        r.data.viewport_clip = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const DrawBucketCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::DrawBucket};
        r.data.draw_bucket = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const ClearCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Clear};
        r.data.clear = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const LoadCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Load};
        r.data.load = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const MoveCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Move};
        r.data.move = c;
        return r;
    }

    [[nodiscard]] static constexpr ReplayRecord From(const PrimCommand& c) noexcept
    {
        ReplayRecord r{ReplayCommandKind::Prim};
        r.data.prim = c;
        return r;
    }
};

static_assert(std::is_trivially_copyable_v<ReplayRecord>);

inline constexpr std::size_t kDrawStateCommandCount = 7U;

[[nodiscard]] constexpr std::size_t LoadImageWordCount(const psx::VideoRect& rect) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
    return (pixels + 1U) / 2U;
}

// Consecutive joints usually share a pose. Keep each table stable across
// packet-buffer growth and reuse the table allocations on the next page flip.
struct ReplaySprites
{
    // Recorded commands borrow the cells and held poses owned by their segment.
    ReplaySprites();
    ~ReplaySprites();
    ReplaySprites(const ReplaySprites&) = delete;
    ReplaySprites& operator=(const ReplaySprites&) = delete;
    ReplaySprites(ReplaySprites&&) noexcept;
    ReplaySprites& operator=(ReplaySprites&&) noexcept;

    std::vector<std::vector<std::uint8_t>> tables;
    std::size_t used = 0;
    std::size_t bytes = 0;
    std::vector<std::unique_ptr<const ReplayPose>> poses;
    SpriteSubstitution pending{};

    void Begin() noexcept;
    bool Save(PrimCommand& command);
};

class FrameReplayLog
{
public:
    static constexpr std::size_t kMaxSegmentWords = std::size_t{1} << 21U;
    static constexpr std::size_t kMaxSegmentCommands = std::size_t{1} << 18U;
    static constexpr std::size_t kInitialSegmentCommands = 4096U;
    static constexpr std::size_t kInitialSegmentWords = 32768U;

    void Clear() noexcept;
    void BeginDisplayFrame();
    void Record(const ReplayRecord& record, std::span<const std::uint32_t> words = {});
    void Record(const SceneLayerCommand& command, std::span<const std::uint32_t> words = {});
    void Record(const ReplayCommand& command, std::span<const std::uint32_t> words = {});
    void RecordLoadImage(const psx::VideoRect& rect, std::span<const std::uint16_t> pixels);
    void RecordSubstitution(const BattlePose& pose, float depth, std::uint64_t revision);

    template <typename Cmd>
        requires(!std::is_same_v<std::remove_cvref_t<Cmd>, ReplayRecord> &&
                 !std::is_same_v<std::remove_cvref_t<Cmd>, ReplayCommand>)
    void Record(const Cmd& command, std::span<const std::uint32_t> words = {})
    {
        Record(ReplayRecord::From(command), words);
    }

    [[nodiscard]] bool CanReplay() const noexcept;

    template <typename Fn> void ForEachReplayCommand(Fn&& fn) const
    {
        if (!CanReplay())
        {
            return;
        }
        for (const Segment* segment : {&m_previous, &m_current})
        {
            for (const ReplayRecord& rec : segment->records)
            {
                fn(rec, segment->WordsOf(rec));
            }
        }
    }

private:
    struct Segment
    {
        std::vector<ReplayRecord> records;
        std::vector<std::uint32_t> words;
        ReplaySprites sprites;
        bool starts_at_display_frame = false;
        bool overflowed = false;

        ReplayRecord* Append(const ReplayRecord& record, std::size_t word_count);
        void Reset(bool at_display_frame) noexcept;
        [[nodiscard]] std::span<const std::uint32_t>
        WordsOf(const ReplayRecord& record) const noexcept;
    };

    Segment m_previous;
    Segment m_current;
    std::array<std::optional<ReplayRecord>, kDrawStateCommandCount> m_draw_state{};
};

} // namespace platform::gfx::detail
