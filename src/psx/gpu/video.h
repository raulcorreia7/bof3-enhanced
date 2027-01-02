#pragma once

#include "engine/core/math/math.h"
#include "psx/gpu/scene.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace psx
{

inline constexpr std::size_t kCanonicalVRAMWidth = 1024U;
inline constexpr std::size_t kCanonicalVRAMHeight = 512U;
inline constexpr std::size_t kCanonicalVRAMBytes =
    kCanonicalVRAMWidth * kCanonicalVRAMHeight * sizeof(std::uint16_t);
inline constexpr int kRetailViewportWidth = 320;
inline constexpr int kMaxWidescreenExtraCols = 368;
inline constexpr int kWidescreenRenderGuardCols = 48;
inline constexpr int kMaxWidescreenRenderExtraCols =
    kMaxWidescreenExtraCols + kWidescreenRenderGuardCols;

void SetWidescreenHostExtraCols(int extra_cols) noexcept;
[[nodiscard]] int WidescreenHostExtraCols() noexcept;
void SetWidescreenVisibleExtraCols(int extra_cols) noexcept;
[[nodiscard]] int WidescreenVisibleExtraCols() noexcept;
void SetWideBossFraming(bool enabled) noexcept;
[[nodiscard]] bool WideBossFraming() noexcept;
void SetWorldMapDepthCulling(bool enabled) noexcept;
[[nodiscard]] bool WorldMapDepthCulling() noexcept;

struct TextureRegion
{
    int page = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct TextureOverride
{
    TextureRegion region;
    std::shared_ptr<const std::vector<std::uint8_t>> rgba;
    int scale;

    [[nodiscard]] bool Contains(const TextureRegion& sample) const noexcept
    {
        return region.page == sample.page && sample.x >= region.x && sample.y >= region.y &&
               sample.x + sample.width <= region.x + region.width &&
               sample.y + sample.height <= region.y + region.height;
    }
};

struct FrameInfo
{
    int display_x = 0;
    int display_y = 0;
    int display_w = kRetailViewportWidth;
    int display_h = 240;
    bool color_24bit = false;
    bool display_on = false;
    std::uint64_t vsync = 0;
};

struct VideoTexpageMode
{
    std::uint32_t tex_x = 0;
    std::uint32_t tex_y = 0;
    std::uint32_t semi_transparency = 0;
    std::uint32_t bpp = 0;
    std::uint32_t dither = 0;
    std::uint32_t dfe = 0;
    std::uint32_t tex_y_extra_vram = 0;
    std::uint32_t tex_flip_x = 0;
    std::uint32_t tex_flip_y = 0;
};

struct VideoDisplayMode
{
    unsigned int horizontal_resolution = 0;
    unsigned int vertical_resolution = 0;
    unsigned int pal = 0;
    unsigned int rgb24 = 0;
    unsigned int interlaced = 0;
    unsigned int horizontal_resolution_384 = 0;
    unsigned int reversed = 0;
};

// GPUS v1 registers shared by both video backends. Presentation resources stay local.
struct GPURegisters
{
    static constexpr int kDefaultWidth = 256;
    static constexpr int kDefaultHeight = 240;
    static constexpr std::uint32_t kDefaultWindow = 0x0000FFFFU;

    std::int32_t disp_x = 0;
    std::int32_t disp_y = 0;
    std::int32_t disp_w = kDefaultWidth;
    std::int32_t disp_h = kDefaultHeight;
    std::int32_t disp_horiz = kDefaultWidth;
    std::int32_t draw_offset_x = 0;
    std::int32_t draw_offset_y = 0;
    std::int32_t area_start_x = 0;
    std::int32_t area_start_y = 0;
    std::int32_t area_end_x = kCanonicalVRAMWidth - 1;
    std::int32_t area_end_y = kCanonicalVRAMHeight - 1;
    std::uint32_t cur_twin = kDefaultWindow;
    std::uint16_t cur_tpage = 0;
    bool disp_on = false;
    bool display_rgb24 = false;
    bool tex_flip_x = false;
    bool tex_flip_y = false;
    bool dither_flag = false;
    bool set_mask = false;
    bool check_mask = false;

    void SetDisplayMode(const VideoDisplayMode& mode) noexcept;
    void SetHorizontalRange(unsigned int start, unsigned int end) noexcept;
    void SetTexpageMode(const VideoTexpageMode& mode) noexcept;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) noexcept;

    [[nodiscard]] FrameInfo Frame() const noexcept
    {
        return {disp_x, disp_y, disp_w, disp_h, display_rgb24, disp_on, 0U};
    }

    [[nodiscard]] bool Encode(std::vector<std::uint8_t>& gpu) const;
    [[nodiscard]] static std::optional<GPURegisters>
    Decode(std::span<const std::uint8_t> vram, std::span<const std::uint8_t> gpu) noexcept;
};

struct VideoRect
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t w = 0;
    std::int16_t h = 0;
};

using Gp0PacketObserverFn = void (*)(std::span<const std::uint32_t> words);

// Titles can designate a range of ordering-table layers that must retain
// their original horizontal clip even when scenery uses overscan.
using OrderingTableClipFn = void (*)(const void* root, const void** begin, const void** end);
void SetOrderingTableClip(OrderingTableClipFn query) noexcept;

using OrderingTableWorldEndFn = const void* (*)(const void* root, FieldEnvironment* environment);
void SetOrderingTableWorldEnd(OrderingTableWorldEndFn query) noexcept;

inline constexpr std::size_t kDrawBucketCount = 8U;

// Exact retail PS1 ordering-table buckets (g_GfxCurrentBuffer->ot[0..7]).
enum class DrawBucket : std::uint8_t
{
    TopFade = 0,
    GameUI = 1,
    EffectFront = 2,
    Effect = 3,
    BattleScene = 4,
    SceneBack = 5,
    FieldScene = 6,
    Backdrop = 7,
    Unknown = 255,
};

struct OrderingTableBuckets
{
    std::array<const void*, kDrawBucketCount> heads{};
    bool valid = false;
};

using OrderingTableBucketsFn = bool (*)(const void* root, OrderingTableBuckets* out);
void SetOrderingTableBuckets(OrderingTableBucketsFn query) noexcept;

enum class SceneLayer : std::uint8_t
{
    Inactive,
    World,
    Overlay,
};

struct SpriteOffset
{
    std::int8_t x = 0;
    std::int8_t y = 0;
};

struct FieldCameraSnapshot
{
    std::int32_t x = 0;
    std::uint32_t y = 0;
    std::int32_t height = 0;
    std::int16_t pitch = 0;
    std::int16_t roll = 0;
    std::int16_t yaw = 0;
    std::int16_t offset_x = 0;
    std::int16_t offset_y = 0;
    std::int16_t offset_z = 0;
    float focal = 0.0F;
    float cx = 0.0F;
    float cy = 0.0F;
    std::uint64_t epoch = 0U;
    bool valid = false;

    bool operator==(const FieldCameraSnapshot&) const noexcept = default;
};

// Upper bound for the pieces submitted by one sprite joint.
inline constexpr std::size_t kMaxSpriteAttachments = 96;
inline constexpr std::size_t kMaxSpriteExtensions = 16;

enum class SpriteLayer : std::uint8_t
{
    Behind,
    Replace,
    Front,
    Overlay,
};

// Guest state sampled when the actor submits its cells. Host presents never advance a track.
struct SpriteState
{
    std::uint32_t tick = 0;
    std::uint16_t area = 0;
    std::uint16_t section = 0;
    std::uint16_t pose = 0;
    std::uint16_t encounter = 0;
    std::uint8_t action = 0;
    std::uint8_t actor_state = 0;
    std::uint8_t step_tick = 0;
    bool active = false;
    std::span<const std::uint8_t> cells{};
};

// A mod-pack sprite extension rendered in place of or alongside procedural cells.
struct SpriteExtensionTile
{
    std::uint32_t id = 0;
    std::int16_t rel_x = 0;
    std::int16_t rel_y = 0;
    std::uint16_t w = 0;
    std::uint16_t h = 0;
    std::uint8_t side = 0; // 0 = unspecified, 1 = front, 2 = back
    SpriteLayer layer = SpriteLayer::Front;
    bool indexed = false;
};

struct SpriteComposition
{
    std::vector<SpriteExtensionTile> tiles;
    bool suppress = false;
    std::uint8_t covered_sides = 0;
};

// Anchor offsets use unflipped cell space, with the far edge exclusive.
[[nodiscard]] constexpr int SpriteAnchor(int extent, int offset, int width, bool flipped) noexcept
{
    return flipped ? extent - offset - width : offset;
}

// Raw 5-byte cell array for the active pose of a framed sprite.
struct SpritePoseView
{
    std::uint16_t area = 0;
    std::span<const std::uint8_t> cells{};
    std::size_t origin_index = 0;
};

// A presentation cell uses the same texture page and palette as its parent.
// The complete pose can extend past the signed byte offsets in the original cells.
struct SpriteCell
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::uint8_t u = 0;
    std::uint8_t v = 0;
    std::uint8_t w = 0;
    std::uint8_t h = 0;
};

// A scaled FT4 can extend one dot beyond the next cell's rounded origin.
// Corrections are in screen pixels and never alter the emulated packet.
struct SpriteEdges
{
    std::int8_t left = 0;
    std::int8_t right = 0;
    std::int8_t bottom = 0;

    [[nodiscard]] constexpr bool Empty() const noexcept
    {
        return left == 0 && right == 0 && bottom == 0;
    }
};

// Up to two inclusive ranges of palette entries to leave out of the presented scene. Entry 0 is
// never opaque in the original art, so a range that starts there is empty.
struct HiddenSlots
{
    std::uint8_t first = 0;
    std::uint8_t last = 0;
    std::uint8_t second_first = 0;
    std::uint8_t second_last = 0;

    [[nodiscard]] constexpr bool Contains(unsigned slot) const noexcept
    {
        return (first != 0U && slot >= first && slot <= last) ||
               (second_first != 0U && slot >= second_first && slot <= second_last);
    }

    [[nodiscard]] constexpr bool Empty() const noexcept
    {
        return first == 0U && second_first == 0U;
    }

    bool operator==(const HiddenSlots&) const = default;
};

// A temporary palette keeps the source colours and the unclipped RGB change in 5-bit units.
struct SpriteFade
{
    std::uint16_t source_clut = 0;
    std::uint16_t count = 0;
    std::array<std::int8_t, 3> offset{};

    bool operator==(const SpriteFade&) const = default;
};

struct PrimitiveOwner
{
    std::uint64_t name = 0;
    std::int16_t anchor_x = 0;
    std::int16_t anchor_y = 0;
    float sub_x = 0.0F;
    float sub_y = 0.0F;
    float world_x = 0.0F;
    float world_y = 0.0F;
    float world_z = 0.0F;
    bool has_world_pos = false;
    bool anchored = false;
    bool raised = false;
    std::uint8_t battle_role = 0U;
    std::uint8_t combatant_slot = 0U;
    SpriteOffset offset{};
    std::uint16_t pose = 0;
    SpriteEdges edges{};
    SpriteFade fade{};
    HiddenSlots painted_shadow{};
    SpriteState sprite{};
};

using PrimitiveOwnerFn = std::uint64_t (*)(const void* packet, const std::int16_t** anchor);
using RaisedSurfaceFn = bool (*)(std::uint64_t name);
using BattleRoleFn = std::uint8_t (*)(std::uint64_t name);
using CombatantSlotFn = std::uint8_t (*)(std::uint64_t name);

// The native viewport owns a sorted cell list and two interleaved draw banks.
// The live prefix can be far smaller than the space reserved for wide scenes.
struct ScenePackets
{
    std::span<std::uint32_t> cell_keys{};
    std::uint16_t* cell_count = nullptr;
    std::span<std::byte> extended{};
    std::size_t active_bytes = 0;
};

struct SceneOwnerHooks
{
    RaisedSurfaceFn raised = nullptr;
    BattleRoleFn battle_role = nullptr;
    CombatantSlotFn combatant_slot = nullptr;
    std::size_t (*capture)(std::uint8_t*) = nullptr;
    bool (*validate)(const std::uint8_t*, std::size_t) = nullptr;
    void (*restore)(const std::uint8_t*, std::size_t) = nullptr;
    std::uint16_t (*item_key)(const void* packet) = nullptr;
    std::uint64_t (*sprite_key)(const void* packet, bool* mirror) = nullptr;
    void (*sprite_placement)(const void* packet, PrimitiveOwner* placement) = nullptr;
    std::size_t (*sprite_cells)(std::uint16_t pose, const SpriteCell& parent,
                                std::span<SpriteCell> cells) noexcept = nullptr;
    SpritePoseView (*sprite_pose)(std::uint16_t pose, const SpriteCell& parent) noexcept = nullptr;
    std::size_t (*sprite_cells_filtered)(std::uint16_t pose, const SpriteCell& parent,
                                         std::span<SpriteCell> cells,
                                         std::uint8_t suppress_sides) noexcept = nullptr;
    ScenePackets (*packets)() noexcept = nullptr;
};

[[nodiscard]] std::size_t CompleteSprite(std::uint16_t pose, const SpriteCell& parent,
                                         std::span<SpriteCell> cells) noexcept;
[[nodiscard]] SpritePoseView QuerySpritePose(std::uint16_t pose, const SpriteCell& parent) noexcept;
[[nodiscard]] std::size_t CompleteSpriteFiltered(std::uint16_t pose, const SpriteCell& parent,
                                                 std::span<SpriteCell> cells,
                                                 std::uint8_t suppress_sides) noexcept;
void SetPrimitiveOwner(PrimitiveOwnerFn query, SceneOwnerHooks hooks = {}) noexcept;
void AppendSceneOwners(std::vector<std::uint8_t>& data);
[[nodiscard]] bool ValidateSceneOwners(std::span<const std::uint8_t> data);
void RestoreSceneOwners(std::span<const std::uint8_t> data);
[[nodiscard]] std::uint64_t SpriteStepKey(const void* packet, bool& mirror) noexcept;
[[nodiscard]] std::uint16_t ItemIconKey(const void* packet) noexcept;
[[nodiscard]] PrimitiveOwner FindPrimitiveOwner(const void* packet) noexcept;
void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;
void ResetGPUGlobals() noexcept;
[[nodiscard]] bool HasPendingGPUStores() noexcept;
void RegisterAllowedDrawSyncCallback(void (*fn)()) noexcept;
[[nodiscard]] bool CaptureGPUGlobalsSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool ValidateGPUGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept;
[[nodiscard]] bool RestoreGPUGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept;

// Track the guest ordering table that produced each scanout page. Host presentation
// data follows these submissions and does not participate in guest snapshots.
class DisplayPages final
{
public:
    using Id = std::uint64_t;
    static constexpr std::size_t kPageCount = 2;

    [[nodiscard]] Id Pending() const noexcept { return m_pending; }

    [[nodiscard]] Id At(int y) const noexcept { return m_pages[Index(y)]; }

    [[nodiscard]] bool Contains(Id id) const noexcept
    {
        return id != 0 && std::ranges::contains(m_pages, id);
    }

    void Submit(int y) noexcept { m_pages[Index(y)] = m_pending++; }

    void Copy(const VideoRect& source, int x, int y) noexcept;

    void Invalidate() noexcept
    {
        m_pages.fill(0);
        ++m_pending;
    }

    [[nodiscard]] static constexpr std::size_t Index(int y) noexcept
    {
        return y < GPURegisters::kDefaultHeight ? 0U : 1U;
    }

private:
    std::array<Id, kPageCount> m_pages{};
    Id m_pending = 1;
};

class IVideo
{
public:
    virtual ~IVideo() = default;

    [[nodiscard]] DisplayPages& Pages() noexcept { return m_pages; }

    [[nodiscard]] const DisplayPages& Pages() const noexcept { return m_pages; }

    virtual void Reset() = 0;
    virtual void HardReset() = 0;
    virtual void DisplayEnable(bool on) = 0;
    virtual void DisplayArea(unsigned int x, unsigned int y) = 0;
    virtual void DisplayHorizontalRange(unsigned int start, unsigned int end) = 0;
    virtual void DisplayVerticalRange(unsigned int start, unsigned int end) = 0;
    virtual void SetDisplayMode(const VideoDisplayMode& mode) = 0;
    virtual void SetTexpageMode(const VideoTexpageMode& mode) = 0;
    virtual void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y) = 0;

    virtual void BeginSceneAuraStaging() noexcept {}

    virtual void SetSceneLayer(SceneLayer, FieldEnvironment) {}

    virtual void SetDrawBucket(DrawBucket /*bucket*/) {}

    virtual void CaptureScene(std::vector<std::uint8_t>& out) { out.clear(); }

    virtual void RestoreScene(std::span<const std::uint8_t>) {}

    virtual void SetViewportClip(bool /*enabled*/) {}

    virtual void SetAreaStart(int x, int y) = 0;
    virtual void SetAreaEnd(int x, int y) = 0;
    virtual void SetOffset(int x, int y) = 0;
    virtual void SetMask(int set_mask, int check_mask) = 0;
    virtual void ClearImage(const VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b) = 0;
    virtual void LoadImage(const VideoRect& rect, const std::uint32_t* pixels) = 0;
    virtual void StoreImage(const VideoRect& rect, std::uint32_t* pixels) = 0;
    virtual void MoveImage(const VideoRect& rect, unsigned int dst_x, unsigned int dst_y) = 0;
    virtual int PushPrim(const std::uint32_t* packets, int max_len) = 0;
    virtual void FlushBuffer() = 0;
    virtual int ExequeSync() = 0;

    [[nodiscard]] virtual FrameInfo GetFrameInfo() const = 0;
    [[nodiscard]] virtual bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                               std::vector<std::uint8_t>& gpu_out) = 0;

    // Backends must recognize their own serialized state before the machine can commit.
    [[nodiscard]] virtual bool ValidateSnapshot(std::span<const std::uint8_t>,
                                                std::span<const std::uint8_t>) const noexcept
    {
        return false;
    }

    // A failed restore must preserve the live registers and VRAM.
    [[nodiscard]] virtual bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                               std::span<const std::uint8_t> gpu_in) = 0;

private:
    DisplayPages m_pages;
};

[[nodiscard]] std::unique_ptr<IVideo> MakeHeadlessVideo();
[[nodiscard]] const std::uint16_t* ResolveLoadImagePointer(const std::uint32_t* p) noexcept;
[[nodiscard]] IVideo* ActiveVideo() noexcept;
IVideo* SetActiveVideo(IVideo* video) noexcept;

} // namespace psx
