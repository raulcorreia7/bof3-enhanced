#include "engine/core/math/bits.h"
#include "engine/core/math/math.h"
#include "gpu_tag.h"
#include "psx/bus/address_space.h"
#include "psx/bus/console.h"
#include "psx/gpu/precision.h"
#include "psx/gpu/scene.h"
#include "psx/gpu/video.h"
#include "psx/kernel/vsync.h"
#include "psx/psyq/libetc.h"
#include "psx/psyq/libgpu.h"
#include "psx/psyq/libgte.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace
{
using psx::GPUDecodePtr;
using psx::GPUEncodePtr;
using psx::GPULoadTag;
using psx::GPUPayloadWords;
using psx::GPUSetAddr;
using psx::GPUSetLen;
using psx::kGPULenShift;
using psx::kGPUTermAddr;
constexpr int kVRAMWidth = static_cast<int>(psx::kCanonicalVRAMWidth);
constexpr int kVRAMHeight = static_cast<int>(psx::kCanonicalVRAMHeight);

constexpr std::uint32_t kMaxPackets = 1U << 20U;
constexpr int kNtscDitherFieldLines = 256;
constexpr int kPalDitherFieldLines = 288;

constexpr std::uint32_t kGp0ClearCache = 0x01000000U;
constexpr std::uint32_t kGp0FillRect = 0x02000000U;
constexpr std::uint32_t kGp0VRAMCopy = 0x80000000U;
constexpr std::uint32_t kGp0DrawMode = 0xE1000000U;
constexpr std::uint32_t kGp0TexWindow = 0xE2000000U;
constexpr std::uint32_t kGp0AreaTopLeft = 0xE3000000U;
constexpr std::uint32_t kGp0AreaBottomRight = 0xE4000000U;
constexpr std::uint32_t kGp0DrawOffset = 0xE5000000U;
constexpr std::uint32_t kGp0MaskBit = 0xE6000000U;

constexpr std::uint8_t kOpNop = 0x00U;
constexpr std::uint8_t kOpClearCache = 0x01U;
constexpr std::uint8_t kOpFillRect = 0x02U;
constexpr std::uint8_t kOpPrimMin = 0x20U;
constexpr std::uint8_t kOpPrimMax = 0x80U;
constexpr std::uint8_t kOpVRAMCopy = 0x80U;
constexpr std::uint8_t kOpDrawMode = 0xE1U;
constexpr std::uint8_t kOpTexWindow = 0xE2U;
constexpr std::uint8_t kOpAreaStart = 0xE3U;
constexpr std::uint8_t kOpAreaEnd = 0xE4U;
constexpr std::uint8_t kOpDrawOffset = 0xE5U;
constexpr std::uint8_t kOpMaskBit = 0xE6U;

constexpr std::uint32_t kDrawModeDitherBit = 0x0200U;
constexpr std::uint32_t kDrawModeDisplayAreaBit = 0x0400U;
constexpr std::uint32_t kDrawModeTpageMask = 0x09FFU;
constexpr std::uint16_t kDefaultTpage = 0x000AU;

constexpr std::uint32_t kTexWindowByteMask = 0xFFU;
constexpr unsigned kTexWindowStepShift = 3U;
constexpr unsigned kTexWindowMaskYShift = 5U;
constexpr unsigned kTexWindowOffXShift = 10U;
constexpr unsigned kTexWindowOffYShift = 15U;
constexpr std::uint32_t kTexWindow5Mask = 0x1FU;

constexpr std::uint32_t kAreaCoordMask = 0x3FFU;
constexpr std::uint32_t kAreaYMask = 0x1FFU;
constexpr unsigned kAreaYShift = 10U;
constexpr std::uint32_t kOffsetCoordMask = 0x7FFU;
constexpr unsigned kOffsetCoordBits = 11U;
constexpr unsigned kOffsetYShift = 11U;

constexpr unsigned kColorGreenShift = 8U;
constexpr unsigned kColorBlueShift = 16U;
constexpr unsigned kCoordHighShift = 16U;
constexpr unsigned kOpcodeShift = 24U;
constexpr std::uint32_t kGpuByteMask = 0xFFU;
constexpr std::uint32_t kHalfMask = 0xFFFFU;

constexpr std::uint32_t kDrawMoveWords = 5U;
constexpr std::size_t kDrawMoveSrcWord = 3;
constexpr std::size_t kDrawMoveDstWord = 4;
constexpr std::size_t kDrawMoveSizeWord = 5;
constexpr std::size_t kMaxPendingStoreTracking = 64U;

constexpr int kScreenHorizBase = 0x260;
constexpr int kScreenHorizScale = 10;
constexpr int kScreenHorizDefault = 2560;
constexpr int kScreenHorizMin = 500;
constexpr int kScreenHorizMax = 3290;
constexpr int kScreenHorizMinSpan = 0x50;
constexpr int kScreenVertNtscBase = 0x10;
constexpr int kScreenVertPalBase = 0x13;
constexpr int kScreenVertDefault = 240;
constexpr int kScreenVertNtscMax = 256;
constexpr int kScreenVertPalMax = 310;
constexpr int kDispWidth280 = 280;
constexpr int kDispWidth352 = 352;
constexpr int kDispWidth400 = 400;
constexpr int kDispWidth560 = 560;
constexpr int kClut256Width = 256;
constexpr int kClut16Width = 16;
constexpr int kTPage4BppDiv = 4;
constexpr int kResetModeMask = 7;
constexpr int kResetModeQuick = 3;
constexpr int kResetModeAlt = 5;
constexpr int kMaxDrawLoadWords = 12;
constexpr int kDrawLoadHeaderWords = 4;
constexpr std::uint32_t kGp0LoadImage = 0xA0000000U;
constexpr std::uint32_t kGPUPrimSetupCycles = 40U;
constexpr std::uint32_t kGPUPrimWordCycles = 16U;
constexpr std::uint32_t kGPUNopCycles = 4U;
constexpr std::uint32_t kGPUStateOpCycles = 8U;
constexpr std::uint8_t kOpSemiTransBit = 0x02U;
constexpr std::uint32_t kFillRectWords = 3U;
constexpr std::uint32_t kVRAMCopyWords = 4U;
constexpr std::size_t kVRAMCopySizeWord = 3U;

struct PendingStoreRange
{
    const std::uint8_t* ptr = nullptr;
    std::size_t bytes = 0;
};

using DrawSyncCbFn = void (*)();
DrawSyncCbFn s_draw_sync_cb = nullptr;

psx::CallbackAllowlist<DrawSyncCbFn>& DrawSyncAllowlist() noexcept
{
    static psx::CallbackAllowlist<DrawSyncCbFn> s_allowlist;
    return s_allowlist;
}

psx::Gp0PacketObserverFn s_gp0_observer = nullptr;
psx::IVideo* s_active_video = nullptr;
psx::OrderingTableClipFn s_ordering_table_clip = nullptr;
psx::OrderingTableWorldEndFn s_world_end = nullptr;
psx::OrderingTableBucketsFn s_ot_buckets = nullptr;
psx::PrimitiveOwnerFn s_primitive_owner = nullptr;
psx::SceneOwnerHooks s_owner_hooks{};

std::array<PendingStoreRange, kMaxPendingStoreTracking> s_pending_stores{};
std::size_t s_pending_store_count = 0U;
bool s_gpu_busy = false;
int s_graph_debug = 0;
DRAWENV s_draw_env{};
DISPENV s_disp_env{};

// Native terrain keeps two interleaved draw banks and a depth-sorted list of cells.
// The fixed GPU tail also exists in snapshots taken before scene capture was added.
constexpr std::uint8_t kScenePacketVersion = 1U;
constexpr std::size_t kDrawBankPair = 2 * sizeof(POLY_FT4);

struct SceneRegisters
{
    MATRIX view{};
    MATRIX light{};
    MATRIX color{};
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    std::int32_t focal = 0;
    std::uint16_t keys = 0;
    std::uint16_t pairs = 0;

    // PsyZ keeps the background and far colors in the light and color translations
    // with four fractional bits. A matrix setter writes only its 3 by 3 coefficients.
    void Apply()
    {
        constexpr int kFraction = 16;
        SetRotMatrix(&view);
        SetTransMatrix(&view);
        SetLightMatrix(&light);
        SetColorMatrix(&color);
        SetBackColor(light.t[0] / kFraction, light.t[1] / kFraction, light.t[2] / kFraction);
        SetFarColor(color.t[0] / kFraction, color.t[1] / kFraction, color.t[2] / kFraction);
        SetGeomOffset(cx, cy);
        SetGeomScreen(focal);
    }
};

static_assert(std::is_trivially_copyable_v<SceneRegisters>);

struct GPUGlobalsPod
{
    DRAWENV draw_env{};
    DISPENV disp_env{};
    std::uint32_t draw_sync_cb_guest = 0U;
    std::int32_t graph_debug = 0;
    std::uint8_t gpu_busy = 0U;
    std::uint8_t scene_packets = 0U;
    std::uint16_t reserved = 0U;
};

static_assert(std::is_trivially_copyable_v<GPUGlobalsPod>);

psx::ScenePackets CurrentScenePackets() noexcept
{
    return s_owner_hooks.packets ? s_owner_hooks.packets() : psx::ScenePackets{};
}

bool PortableSceneQuads(std::span<const std::uint8_t> bytes) noexcept
{
    constexpr auto kWords = (sizeof(POLY_FT4) - sizeof(std::uint64_t)) / sizeof(std::uint32_t);
    for (std::size_t i = 0; i < bytes.size(); i += sizeof(POLY_FT4))
    {
        const auto tag = GPULoadTag(bytes.data() + i);
        const auto size = tag >> psx::kGPULenShift;
        const auto next = tag & kGPUTermAddr;
        if (size != 0 && size != kWords)
        {
            return false;
        }
        if (next != 0 && next != kGPUTermAddr &&
            (next > UINT32_MAX ||
             psx::ResolveGuestByte(static_cast<std::uint32_t>(next)) == nullptr))
        {
            return false;
        }
    }
    return true;
}

std::uint32_t PackXY(int x, int y) noexcept
{
    return (static_cast<std::uint32_t>(y) << kCoordHighShift) | static_cast<std::uint16_t>(x);
}

std::uint32_t DrawModeWord(int dfe, int dtd, int tpage) noexcept
{
    return kGp0DrawMode | (dtd != 0 ? kDrawModeDitherBit : 0U) |
           (dfe != 0 ? kDrawModeDisplayAreaBit : 0U) |
           (static_cast<std::uint32_t>(tpage) & kDrawModeTpageMask);
}

std::uint32_t TexWindowWord(const RECT* tw) noexcept
{
    if (tw == nullptr)
    {
        return 0;
    }
    const std::uint32_t mask_x =
        (static_cast<std::uint32_t>(-tw->w) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t mask_y =
        (static_cast<std::uint32_t>(-tw->h) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t off_x =
        (static_cast<std::uint32_t>(tw->x) & kTexWindowByteMask) >> kTexWindowStepShift;
    const std::uint32_t off_y =
        (static_cast<std::uint32_t>(tw->y) & kTexWindowByteMask) >> kTexWindowStepShift;
    return kGp0TexWindow | (off_y << kTexWindowOffYShift) | (off_x << kTexWindowOffXShift) |
           (mask_y << kTexWindowMaskYShift) | mask_x;
}

std::uint32_t CoordPairWord(std::uint32_t opcode, int x, int y, std::uint32_t mask,
                            unsigned shift) noexcept
{
    return opcode | ((static_cast<std::uint32_t>(y) & mask) << shift) |
           (static_cast<std::uint32_t>(x) & mask);
}

void ClearLinearOrderingTable(std::uint8_t* base, std::size_t count, std::uint64_t first,
                              bool reverse) noexcept
{
    if (reverse)
    {
        psx::GPUStoreTag(base, kGPUTermAddr);
        for (std::size_t i = 1U; i < count; ++i)
        {
            psx::GPUStoreTag(base + (i * sizeof(OT_TYPE)),
                             first + (static_cast<std::uint64_t>(i - 1U) * sizeof(OT_TYPE)));
        }
        return;
    }
    for (std::size_t i = 0U; i + 1U < count; ++i)
    {
        psx::GPUStoreTag(base + (i * sizeof(OT_TYPE)),
                         first + (static_cast<std::uint64_t>(i + 1U) * sizeof(OT_TYPE)));
    }
    psx::GPUStoreTag(base + ((count - 1U) * sizeof(OT_TYPE)), kGPUTermAddr);
}

void ClearGeneralOrderingTable(std::uint8_t* base, std::size_t count, bool reverse) noexcept
{
    if (reverse)
    {
        for (std::size_t idx = count - 1U; idx > 0U; --idx)
        {
            psx::GPUStoreTag(base + (idx * sizeof(OT_TYPE)),
                             GPUEncodePtr(base + ((idx - 1U) * sizeof(OT_TYPE))));
        }
        psx::GPUStoreTag(base, kGPUTermAddr);
        return;
    }
    for (std::size_t idx = 0U; idx + 1U < count; ++idx)
    {
        psx::GPUStoreTag(base + (idx * sizeof(OT_TYPE)),
                         GPUEncodePtr(base + ((idx + 1U) * sizeof(OT_TYPE))));
    }
    psx::GPUStoreTag(base + ((count - 1U) * sizeof(OT_TYPE)), kGPUTermAddr);
}

OT_TYPE* ClearOrderingTable(OT_TYPE* ot, int n, bool reverse) noexcept
{
    if (n <= 0)
    {
        return ot;
    }
    auto* base = reinterpret_cast<std::uint8_t*>(ot);
    const auto count = static_cast<std::size_t>(n);
    const std::uint64_t first = GPUEncodePtr(base);
    const std::uint64_t last =
        count > 1U ? GPUEncodePtr(base + ((count - 1U) * sizeof(OT_TYPE))) : first;
    const bool linear =
        count == 1U || (last >= first &&
                        (last - first) == static_cast<std::uint64_t>(count - 1U) * sizeof(OT_TYPE));
    if (linear) [[likely]]
    {
        ClearLinearOrderingTable(base, count, first, reverse);
    }
    else
    {
        ClearGeneralOrderingTable(base, count, reverse);
    }
    return ot;
}

std::uint32_t EncodeDrawEnvWords(const DRAWENV& env, std::uint32_t* out) noexcept
{
    const RECT& c = env.clip;
    std::uint32_t count = 0;
    out[count++] = CoordPairWord(kGp0AreaTopLeft, c.x, c.y, kAreaCoordMask, kAreaYShift);
    out[count++] = CoordPairWord(kGp0AreaBottomRight, c.x + c.w - 1, c.y + c.h - 1, kAreaCoordMask,
                                 kAreaYShift);
    out[count++] =
        CoordPairWord(kGp0DrawOffset, env.ofs[0], env.ofs[1], kOffsetCoordMask, kOffsetYShift);
    out[count++] = DrawModeWord(env.dfe, env.dtd, env.tpage);
    out[count++] = TexWindowWord(&env.tw);
    out[count++] = kGp0MaskBit;
    if (env.isbg != 0)
    {
        out[count++] = kGp0FillRect | (std::uint32_t{env.b0} << kColorBlueShift) |
                       (std::uint32_t{env.g0} << kColorGreenShift) | env.r0;
        out[count++] = PackXY(c.x, c.y);
        out[count++] = PackXY(c.w, c.h);
    }
    return count;
}

void SyncPendingStores()
{
    if (psx::IVideo* video = psx::ActiveVideo())
    {
        video->ExequeSync();
    }
    s_pending_store_count = 0U;
}

std::size_t TransferBytes(const RECT& rect) noexcept
{
    const std::size_t pixels = static_cast<std::size_t>(std::max<int>(0, rect.w)) *
                               static_cast<std::size_t>(std::max<int>(0, rect.h));
    return ((pixels + 1U) & ~std::size_t{1U}) * sizeof(std::uint16_t);
}

bool OverlapsPendingStore(const RECT& rect, const std::uint32_t* data) noexcept
{
    const auto* p = reinterpret_cast<const std::uint8_t*>(data);
    const std::size_t bytes = TransferBytes(rect);
    for (std::size_t i = 0; i < s_pending_store_count; ++i)
    {
        const PendingStoreRange& r = s_pending_stores[i];
        if (p < r.ptr + r.bytes && r.ptr < p + bytes)
        {
            return true;
        }
    }
    return false;
}

psx::VideoTexpageMode DecodeTexpageMode(std::uint32_t op) noexcept
{
    constexpr unsigned kTexYShift = 4U;
    constexpr unsigned kSemiShift = 5U;
    constexpr unsigned kGpuBppShift = 7U;
    constexpr unsigned kDitherShift = 9U;
    constexpr unsigned kDfeShift = 10U;
    constexpr unsigned kExtraVRAMShift = 11U;
    constexpr unsigned kFlipXShift = 12U;
    constexpr unsigned kFlipYShift = 13U;
    constexpr std::uint32_t kMask4 = 0xFU;
    constexpr std::uint32_t kMask2 = 0x3U;
    return psx::VideoTexpageMode{
        .tex_x = op & kMask4,
        .tex_y = (op >> kTexYShift) & 1U,
        .semi_transparency = (op >> kSemiShift) & kMask2,
        .bpp = (op >> kGpuBppShift) & kMask2,
        .dither = (op >> kDitherShift) & 1U,
        .dfe = (op >> kDfeShift) & 1U,
        .tex_y_extra_vram = (op >> kExtraVRAMShift) & 1U,
        .tex_flip_x = (op >> kFlipXShift) & 1U,
        .tex_flip_y = (op >> kFlipYShift) & 1U,
    };
}

std::uint32_t DispatchGp0StateOp(psx::IVideo& video, std::uint8_t code, std::uint32_t op)
{
    switch (code)
    {
    case kOpDrawMode:
        video.SetTexpageMode(DecodeTexpageMode(op));
        return 1U;
    case kOpTexWindow:
        video.SetTextureWindow(op & kTexWindow5Mask, (op >> kTexWindowMaskYShift) & kTexWindow5Mask,
                               (op >> kTexWindowOffXShift) & kTexWindow5Mask,
                               (op >> kTexWindowOffYShift) & kTexWindow5Mask);
        return 1U;
    case kOpAreaStart:
        video.SetAreaStart(static_cast<int>(op & kAreaCoordMask),
                           static_cast<int>((op >> kAreaYShift) & kAreaYMask));
        return 1U;
    case kOpAreaEnd:
        video.SetAreaEnd(static_cast<int>(op & kAreaCoordMask),
                         static_cast<int>((op >> kAreaYShift) & kAreaYMask));
        return 1U;
    case kOpDrawOffset:
        video.SetOffset(core::math::SignExtend<kOffsetCoordBits>(op),
                        core::math::SignExtend<kOffsetCoordBits>(op >> kOffsetYShift));
        return 1U;
    case kOpMaskBit:
        video.SetMask((op & 1U) != 0U ? 1 : 0, (op & 2U) != 0U ? 1 : 0);
        return 1U;
    default:
        return 1U;
    }
}

void FillVRAM(psx::IVideo& video, const psx::VideoRect& rect, std::array<std::uint8_t, 3> color)
{
    psx::NoteGPUCycles(
        static_cast<std::uint32_t>(std::max<int>(0, rect.w) * std::max<int>(0, rect.h)) / 2U);
    if (rect.x == 0 && rect.y == 0 && rect.w == kVRAMWidth && rect.h == kVRAMHeight)
    {
        video.Pages().Invalidate();
    }
    video.ClearImage(rect, color[0], color[1], color[2]);
}

void CopyVRAM(psx::IVideo& video, const psx::VideoRect& rect, int x, int y)
{
    psx::NoteGPUCycles(
        static_cast<std::uint32_t>(std::max<int>(0, rect.w) * std::max<int>(0, rect.h)) * 2U);
    video.Pages().Copy(rect, x, y);
    video.MoveImage(rect, static_cast<unsigned int>(x), static_cast<unsigned int>(y));
}

std::uint32_t DispatchGp0Command(psx::IVideo& video, const std::uint32_t* words,
                                 std::uint32_t remaining)
{
    const std::uint32_t op = words[0];
    const auto code = static_cast<std::uint8_t>((op >> kOpcodeShift) & kGpuByteMask);
    if (code >= kOpPrimMin && code < kOpPrimMax)
    {
        const int consumed = video.PushPrim(words, static_cast<int>(remaining));
        const std::uint32_t n = consumed > 0 ? static_cast<std::uint32_t>(consumed) : 1U;
        psx::NoteGPUCycles((kGPUPrimSetupCycles + (n * kGPUPrimWordCycles)) *
                           ((code & kOpSemiTransBit) != 0U ? 2U : 1U));
        return n;
    }
    if (code == kOpNop || code == kOpClearCache)
    {
        psx::NoteGPUCycles(kGPUNopCycles);
        return 1U;
    }
    if (code == kOpFillRect && remaining >= kFillRectWords)
    {
        const psx::VideoRect rect{
            static_cast<std::int16_t>(words[1] & kHalfMask),
            static_cast<std::int16_t>((words[1] >> kCoordHighShift) & kHalfMask),
            static_cast<std::int16_t>(words[2] & kHalfMask),
            static_cast<std::int16_t>((words[2] >> kCoordHighShift) & kHalfMask)};
        FillVRAM(video, rect,
                 {static_cast<std::uint8_t>(op & kGpuByteMask),
                  static_cast<std::uint8_t>((op >> kColorGreenShift) & kGpuByteMask),
                  static_cast<std::uint8_t>((op >> kColorBlueShift) & kGpuByteMask)});
        return kFillRectWords;
    }
    if (code == kOpVRAMCopy && remaining >= kVRAMCopyWords)
    {
        const psx::VideoRect rect{
            static_cast<std::int16_t>(words[1] & kHalfMask),
            static_cast<std::int16_t>((words[1] >> kCoordHighShift) & kHalfMask),
            static_cast<std::int16_t>(words[kVRAMCopySizeWord] & kHalfMask),
            static_cast<std::int16_t>((words[kVRAMCopySizeWord] >> kCoordHighShift) & kHalfMask)};
        CopyVRAM(video, rect, static_cast<int>(words[2] & kHalfMask),
                 static_cast<int>((words[2] >> kCoordHighShift) & kHalfMask));
        return kVRAMCopyWords;
    }
    constexpr std::uint8_t kOpLoadImage = 0xA0U;
    if (code == kOpLoadImage)
    {
        if (remaining < 3U)
        {
            return remaining;
        }
        const psx::VideoRect rect{
            static_cast<std::int16_t>(words[1] & kHalfMask),
            static_cast<std::int16_t>((words[1] >> kCoordHighShift) & kHalfMask),
            static_cast<std::int16_t>(words[2] & kHalfMask),
            static_cast<std::int16_t>((words[2] >> kCoordHighShift) & kHalfMask)};
        const std::size_t pixel_words =
            (rect.w > 0 && rect.h > 0)
                ? (((static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h)) + 1U) /
                   2U)
                : 0U;
        if (pixel_words > static_cast<std::size_t>(remaining) - 3U)
        {
            return remaining;
        }
        if (pixel_words > 0U)
        {
            psx::NoteGPUCycles(static_cast<std::uint32_t>(pixel_words));
            video.LoadImage(rect, words + 3U);
        }
        return static_cast<std::uint32_t>(3U + pixel_words);
    }
    psx::NoteGPUCycles(kGPUStateOpCycles);
    return DispatchGp0StateOp(video, code, op);
}

void DispatchGp0Words(const std::uint32_t* words, std::uint32_t count)
{
    if (words == nullptr || count == 0U)
    {
        return;
    }
    if (s_gp0_observer != nullptr)
    {
        s_gp0_observer({words, count});
        return;
    }
    psx::IVideo* video = psx::ActiveVideo();
    if (video == nullptr)
    {
        return;
    }
    s_gpu_busy = true;
    std::uint32_t i = 0U;
    while (i < count)
    {
        i += DispatchGp0Command(*video, words + i, count - i);
    }
}

void DispatchPacketWords(psx::IVideo* video, const std::uint32_t* words, std::uint32_t len)
{
    if (s_gp0_observer != nullptr) [[unlikely]]
    {
        s_gp0_observer({words, len});
        return;
    }
    if (video == nullptr) [[unlikely]]
    {
        return;
    }
    s_gpu_busy = true;
    std::uint32_t i = 0U;
    while (i < len)
    {
        i += DispatchGp0Command(*video, words + i, len - i);
    }
}

void ApplyDisplayRanges(const DISPENV& env, int video_mode)
{
    const bool is_pal = video_mode == MODE_PAL;
    int h_start = (env.screen.x * kScreenHorizScale) + kScreenHorizBase;
    int v_start = env.screen.y + (is_pal ? kScreenVertPalBase : kScreenVertNtscBase);
    int h_end =
        h_start + (env.screen.w != 0 ? (env.screen.w * kScreenHorizScale) : kScreenHorizDefault);
    int v_end = v_start + (env.screen.h != 0 ? env.screen.h : kScreenVertDefault);
    h_start = core::math::Clamp(h_start, kScreenHorizMin, kScreenHorizMax);
    h_end = core::math::Clamp(h_end, std::min(h_start + kScreenHorizMinSpan, kScreenHorizMax),
                              kScreenHorizMax);
    const int v_max = is_pal ? kScreenVertPalMax : kScreenVertNtscMax;
    v_start = core::math::Clamp(v_start, kScreenVertNtscBase, v_max);
    v_end = core::math::Clamp(v_end, v_start + 2, v_max + 2);
    if (psx::IVideo* video = psx::ActiveVideo())
    {
        video->DisplayHorizontalRange(static_cast<unsigned int>(h_start),
                                      static_cast<unsigned int>(h_end));
        video->DisplayVerticalRange(static_cast<unsigned int>(v_start),
                                    static_cast<unsigned int>(v_end));
    }
}

psx::VideoDisplayMode BuildDisplayMode(const DISPENV& env, int video_mode) noexcept
{
    psx::VideoDisplayMode mode{};
    mode.pal = (video_mode == MODE_PAL) ? 1U : 0U;
    mode.rgb24 = env.isrgb24 != 0 ? 1U : 0U;
    mode.interlaced = env.isinter != 0 ? 1U : 0U;
    constexpr unsigned int kHorizRes640 = 3U;
    if (env.disp.w > kDispWidth560)
    {
        mode.horizontal_resolution = kHorizRes640;
    }
    else if (env.disp.w > kDispWidth400)
    {
        mode.horizontal_resolution = 2U;
    }
    else if (env.disp.w > kDispWidth352)
    {
        mode.horizontal_resolution_384 = 1U;
    }
    else if (env.disp.w > kDispWidth280)
    {
        mode.horizontal_resolution = 1U;
    }
    const int field_h = (video_mode == MODE_PAL) ? kPalDitherFieldLines : kNtscDitherFieldLines;
    if (env.disp.h > field_h)
    {
        mode.vertical_resolution = 1U;
        mode.interlaced = 1U;
    }
    return mode;
}

struct OrderingBucketIndex
{
    psx::OrderingTableBuckets buckets{};
    std::uintptr_t min_head = 0U;
    std::uintptr_t span = 0U;
    bool has_range = false;

    void BuildRange() noexcept
    {
        if (!buckets.valid)
        {
            return;
        }
        std::uintptr_t lo = std::numeric_limits<std::uintptr_t>::max();
        std::uintptr_t hi = 0U;
        for (const void* head : buckets.heads)
        {
            if (head != nullptr)
            {
                const auto addr = reinterpret_cast<std::uintptr_t>(head);
                lo = std::min(lo, addr);
                hi = std::max(hi, addr);
            }
        }
        if (lo <= hi)
        {
            min_head = lo;
            span = hi - lo;
            has_range = true;
        }
    }
};

void UpdateDrawBucketForNode(psx::IVideo* video, const void* cur, const OrderingBucketIndex& index,
                             psx::DrawBucket& current)
{
    if (!index.has_range)
    {
        return;
    }
    // Single unsigned range check rejects >99% of non-header OT packets in O(1).
    if ((reinterpret_cast<std::uintptr_t>(cur) - index.min_head) > index.span)
    {
        return;
    }
    // Check next expected bucket downward (Backdrop 7 -> TopFade 0) first for O(1) common case.
    const auto idx_start = current == psx::DrawBucket::Unknown
                               ? static_cast<int>(psx::kDrawBucketCount) - 1
                               : static_cast<int>(current) - 1;
    if (idx_start >= 0 && cur == index.buckets.heads[static_cast<std::size_t>(idx_start)])
    {
        current = static_cast<psx::DrawBucket>(idx_start);
        video->SetDrawBucket(current);
        return;
    }
    for (int i = static_cast<int>(psx::kDrawBucketCount) - 1; i >= 0; --i)
    {
        if (cur == index.buckets.heads[static_cast<std::size_t>(i)])
        {
            const auto next = static_cast<psx::DrawBucket>(i);
            if (next != current)
            {
                current = next;
                video->SetDrawBucket(current);
            }
            return;
        }
    }
}

void AdvanceOrderingNode(psx::IVideo* video, void* cur, const void* world_end, const void* begin,
                         const void* end, const OrderingBucketIndex& index, psx::DrawBucket& bucket,
                         bool& clipped, bool& saw_overlay)
{
    UpdateDrawBucketForNode(video, cur, index, bucket);
    if (cur == world_end)
    {
        saw_overlay = true;
        video->SetSceneLayer(psx::SceneLayer::Overlay, {});
    }
    if (cur == begin || cur == end)
    {
        clipped = cur == begin;
        video->SetViewportClip(clipped);
    }
}

void FinishOrderingTable(psx::IVideo* video, const void* world_end, psx::DrawBucket bucket,
                         bool saw_overlay, bool clipped)
{
    if (video == nullptr)
    {
        return;
    }
    if (bucket != psx::DrawBucket::Unknown)
    {
        video->SetDrawBucket(psx::DrawBucket::Unknown);
    }
    if (world_end != nullptr && !saw_overlay)
    {
        video->SetSceneLayer(psx::SceneLayer::Overlay, {});
    }
    if (clipped)
    {
        video->SetViewportClip(false);
    }
}

void DispatchOrderingTable(psx::IVideo* video, void* root, const void* begin, const void* end)
{
    const void* world_end = nullptr;
    if (video != nullptr)
    {
        video->BeginSceneAuraStaging();
        FieldEnvironment environment{};
        world_end = s_world_end ? s_world_end(root, &environment) : nullptr;
        video->SetSceneLayer(world_end ? psx::SceneLayer::World : psx::SceneLayer::Inactive,
                             environment);
    }
    OrderingBucketIndex bucket_index{};
    if (video != nullptr && s_ot_buckets != nullptr)
    {
        bucket_index.buckets.valid = s_ot_buckets(root, &bucket_index.buckets);
        if (bucket_index.buckets.valid)
        {
            video->Pages().Submit(s_draw_env.clip.y);
        }
        bucket_index.BuildRange();
    }
    psx::DrawBucket bucket = psx::DrawBucket::Unknown;
    bool clipped = false;
    bool saw_overlay = false;
    void* cur = root;
    for (std::uint32_t n = 0; cur != nullptr && n < kMaxPackets; ++n)
    {
        AdvanceOrderingNode(video, cur, world_end, begin, end, bucket_index, bucket, clipped,
                            saw_overlay);
        const std::uint64_t tag = GPULoadTag(cur);
        const auto len = static_cast<std::uint32_t>(tag >> kGPULenShift);
        if (len > 0U)
        {
            DispatchPacketWords(video, GPUPayloadWords(cur), len);
        }
        const std::uint64_t next = tag & kGPUTermAddr;
        if (next == kGPUTermAddr)
        {
            break;
        }
        cur = GPUDecodePtr(next);
    }
    FinishOrderingTable(video, world_end, bucket, saw_overlay, clipped);
}

}

namespace psx
{
void SetOrderingTableWorldEnd(OrderingTableWorldEndFn query) noexcept
{
    s_world_end = query;
}

void SetOrderingTableBuckets(OrderingTableBucketsFn query) noexcept
{
    s_ot_buckets = query;
}

void SetOrderingTableClip(OrderingTableClipFn query) noexcept
{
    s_ordering_table_clip = query;
}

void AppendSceneOwners(std::vector<std::uint8_t>& data)
{
    if (s_owner_hooks.capture)
    {
        const auto start = data.size();
        data.resize(start + s_owner_hooks.capture(nullptr));
        s_owner_hooks.capture(data.data() + start);
    }
}

bool ValidateSceneOwners(std::span<const std::uint8_t> data)
{
    return s_owner_hooks.validate && s_owner_hooks.validate(data.data(), data.size());
}

void RestoreSceneOwners(std::span<const std::uint8_t> data)
{
    if (s_owner_hooks.restore)
    {
        s_owner_hooks.restore(data.data(), data.size());
    }
}

void SetPrimitiveOwner(PrimitiveOwnerFn query, SceneOwnerHooks hooks) noexcept
{
    s_owner_hooks = hooks;
    s_primitive_owner = query;
}

std::uint64_t SpriteStepKey(const void* packet, bool& mirror) noexcept
{
    return s_owner_hooks.sprite_key ? s_owner_hooks.sprite_key(packet, &mirror) : 0U;
}

std::uint16_t ItemIconKey(const void* packet) noexcept
{
    return s_owner_hooks.item_key ? s_owner_hooks.item_key(packet) : 0U;
}

namespace
{
void PopulateAnchoredOwner(const void* packet, const std::int16_t* anchor,
                           PrimitiveOwner& owner) noexcept
{
    owner.anchor_x = anchor[0];
    owner.anchor_y = anchor[1];
    owner.anchored = true;
    if (s_owner_hooks.sprite_placement != nullptr)
    {
        s_owner_hooks.sprite_placement(packet, &owner);
    }
}
} // namespace

std::size_t CompleteSprite(std::uint16_t pose, const SpriteCell& parent,
                           std::span<SpriteCell> cells) noexcept
{
    return s_owner_hooks.sprite_cells
               ? std::min(cells.size(), s_owner_hooks.sprite_cells(pose, parent, cells))
               : 0U;
}

SpritePoseView QuerySpritePose(std::uint16_t pose, const SpriteCell& parent) noexcept
{
    return s_owner_hooks.sprite_pose ? s_owner_hooks.sprite_pose(pose, parent) : SpritePoseView{};
}

std::size_t CompleteSpriteFiltered(std::uint16_t pose, const SpriteCell& parent,
                                   std::span<SpriteCell> cells,
                                   std::uint8_t suppress_sides) noexcept
{
    if (s_owner_hooks.sprite_cells_filtered)
    {
        return std::min(cells.size(),
                        s_owner_hooks.sprite_cells_filtered(pose, parent, cells, suppress_sides));
    }
    return suppress_sides == 0U ? CompleteSprite(pose, parent, cells) : 0U;
}

PrimitiveOwner FindPrimitiveOwner(const void* packet) noexcept
{
    PrimitiveOwner owner{};
    if (s_primitive_owner == nullptr)
    {
        return owner;
    }
    const std::int16_t* anchor = nullptr;
    owner.name = s_primitive_owner(packet, &anchor);
    if (anchor != nullptr)
    {
        PopulateAnchoredOwner(packet, anchor, owner);
    }
    else if (owner.name != 0U && s_owner_hooks.raised != nullptr)
    {
        owner.raised = s_owner_hooks.raised(owner.name);
    }
    if (owner.name != 0U && s_owner_hooks.battle_role != nullptr)
    {
        owner.battle_role = s_owner_hooks.battle_role(owner.name);
    }
    if (owner.name != 0U && s_owner_hooks.combatant_slot != nullptr)
    {
        owner.combatant_slot = s_owner_hooks.combatant_slot(owner.name);
    }
    return owner;
}

void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept
{
    s_gp0_observer = observer;
}

IVideo* ActiveVideo() noexcept
{
    return s_active_video;
}

IVideo* SetActiveVideo(IVideo* video) noexcept
{
    IVideo* prev = s_active_video;
    s_active_video = video;
    return prev;
}

void ResetGPUGlobals() noexcept
{
    InvalidateProjection();
    s_draw_sync_cb = nullptr;
    s_pending_stores.fill({});
    s_pending_store_count = 0U;
    s_gpu_busy = false;
    s_graph_debug = 0;
    s_draw_env = {};
    s_disp_env = {};
}

bool HasPendingGPUStores() noexcept
{
    return s_pending_store_count != 0U;
}

void RegisterAllowedDrawSyncCallback(void (*fn)()) noexcept
{
    DrawSyncAllowlist().Register(fn);
}

bool CaptureGPUGlobalsSnapshot(std::vector<std::uint8_t>& out)
{
    std::uint32_t cb_guest = 0U;
    if (s_draw_sync_cb != nullptr)
    {
        cb_guest = PackableGuestAddress(
            reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(s_draw_sync_cb)));
        if (cb_guest == 0U)
        {
            return false;
        }
    }
    const auto packets = CurrentScenePackets();
    SceneRegisters scene{};
    scene.keys = packets.cell_count ? *packets.cell_count : 0U;
    if (scene.keys > packets.cell_keys.size() || packets.active_bytes > packets.extended.size() ||
        packets.active_bytes % kDrawBankPair != 0 ||
        packets.active_bytes / kDrawBankPair > UINT16_MAX)
    {
        return false;
    }
    scene.pairs = static_cast<std::uint16_t>(packets.active_bytes / kDrawBankPair);
    ReadRotMatrix(&scene.view);
    ReadLightMatrix(&scene.light);
    ReadColorMatrix(&scene.color);
    ReadGeomOffset(&scene.cx, &scene.cy);
    scene.focal = static_cast<std::int32_t>(ReadGeomScreen());

    const GPUGlobalsPod pod{
        .draw_env = s_draw_env,
        .disp_env = s_disp_env,
        .draw_sync_cb_guest = cb_guest,
        .graph_debug = s_graph_debug,
        .gpu_busy = static_cast<std::uint8_t>(s_gpu_busy ? 1U : 0U),
        .scene_packets = kScenePacketVersion,
    };
    const auto keys = packets.cell_keys.first(scene.keys);
    out.resize(sizeof(scene) + keys.size_bytes() + packets.active_bytes + sizeof(pod));
    std::memcpy(out.data(), &scene, sizeof(scene));
    auto* next = out.data() + sizeof(scene);
    if (!keys.empty())
    {
        std::memcpy(next, keys.data(), keys.size_bytes());
        next += keys.size_bytes();
    }
    if (packets.active_bytes)
    {
        std::memcpy(next, packets.extended.data(), packets.active_bytes);
        if (!PortableSceneQuads({next, packets.active_bytes}))
        {
            return false;
        }
    }
    std::memcpy(next + packets.active_bytes, &pod, sizeof(pod));
    return true;
}

bool ValidateGPUGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept
{
    if (data.size() < sizeof(GPUGlobalsPod))
    {
        return false;
    }
    GPUGlobalsPod pod{};
    std::memcpy(&pod, data.last(sizeof(pod)).data(), sizeof(pod));
    DrawSyncCbFn resolved = nullptr;
    if (!DrawSyncAllowlist().Resolve(pod.draw_sync_cb_guest, resolved))
    {
        return false;
    }
    data = data.first(data.size() - sizeof(pod));
    if (pod.scene_packets == 0)
    {
        return data.empty();
    }
    if (pod.scene_packets != kScenePacketVersion || data.size() < sizeof(SceneRegisters))
    {
        return false;
    }
    SceneRegisters scene{};
    std::memcpy(&scene, data.data(), sizeof(scene));
    const auto packets = CurrentScenePackets();
    const auto quad_bytes = scene.pairs * kDrawBankPair;
    return (scene.keys == 0 || packets.cell_count) && scene.keys <= packets.cell_keys.size() &&
           quad_bytes <= packets.extended.size() &&
           data.size() == sizeof(scene) + scene.keys * sizeof(std::uint32_t) + quad_bytes &&
           PortableSceneQuads(data.last(quad_bytes));
}

bool RestoreGPUGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept
{
    if (!ValidateGPUGlobalsSnapshot(data))
    {
        return false;
    }
    GPUGlobalsPod pod{};
    InvalidateProjection();
    std::memcpy(&pod, data.last(sizeof(pod)).data(), sizeof(pod));
    SceneRegisters scene{};
    const auto packets = CurrentScenePackets();
    if (pod.scene_packets != 0)
    {
        std::memcpy(&scene, data.data(), sizeof(scene));
        scene.Apply();
        data = data.subspan(sizeof(scene));
        const auto keys = packets.cell_keys.first(scene.keys);
        if (!keys.empty())
        {
            std::memcpy(keys.data(), data.data(), keys.size_bytes());
        }
        if (scene.pairs)
        {
            std::memcpy(packets.extended.data(), data.data() + keys.size_bytes(),
                        scene.pairs * kDrawBankPair);
        }
    }
    if (packets.cell_count)
    {
        *packets.cell_count = scene.keys;
    }
    s_draw_env = pod.draw_env;
    s_disp_env = pod.disp_env;
    DrawSyncCbFn resolved = nullptr;
    (void)DrawSyncAllowlist().Resolve(pod.draw_sync_cb_guest, resolved);
    s_draw_sync_cb = resolved;
    s_graph_debug = pod.graph_debug;
    s_gpu_busy = pod.gpu_busy != 0U;
    s_pending_stores.fill({});
    s_pending_store_count = 0U;
    return true;
}
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int ResetGraph(int mode)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
        }
        SyncPendingStores();
        s_gpu_busy = false;
        const int kind = mode & kResetModeMask;
        if (kind == 0 || kind == kResetModeQuick || kind == kResetModeAlt)
        {
            s_draw_env = {};
            s_disp_env = {};
            if (psx::IVideo* video = psx::ActiveVideo())
            {
                video->Pages().Invalidate();
                video->Reset();
            }
        }
        return 0;
    }

    int SetGraphDebug(int level)
    {
        const int prev = s_graph_debug;
        s_graph_debug = level;
        return prev;
    }

    int GetGraphType(void)
    {
        return 0;
    }

    int GetGraphDebug(void)
    {
        return s_graph_debug;
    }

    int GetODE(void)
    {
        return 0;
    }

    void SetDispMask(int mask)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->DisplayEnable(mask != 0);
        }
    }

    int ClearImage(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        if (rect == nullptr)
        {
            return -1;
        }
        RECT clamped = *rect;
        clamped.w = static_cast<std::int16_t>(core::math::Clamp<int>(clamped.w, 0, kVRAMWidth));
        clamped.h = static_cast<std::int16_t>(core::math::Clamp<int>(clamped.h, 0, kVRAMHeight));
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            FillVRAM(*video, {clamped.x, clamped.y, clamped.w, clamped.h}, {r, g, b});
        }
        return 0;
    }

    int ClearImage2(RECT* rect, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        return ClearImage(rect, r, g, b);
    }

    int LoadImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            if (OverlapsPendingStore(*rect, p))
            {
                SyncPendingStores();
            }
            psx::NoteGPUCycles(
                static_cast<std::uint32_t>(std::max<int>(0, rect->w) * std::max<int>(0, rect->h)));
            video->LoadImage({rect->x, rect->y, rect->w, rect->h}, p);
        }
        return 0;
    }

    int StoreImage(RECT* rect, std::uint32_t* p)
    {
        if (rect == nullptr || p == nullptr)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            if (s_pending_store_count == s_pending_stores.size())
            {
                SyncPendingStores();
            }
            psx::NoteGPUCycles(
                static_cast<std::uint32_t>(std::max<int>(0, rect->w) * std::max<int>(0, rect->h)));
            video->StoreImage({rect->x, rect->y, rect->w, rect->h}, p);
            s_pending_stores[s_pending_store_count++] = {reinterpret_cast<const std::uint8_t*>(p),
                                                         TransferBytes(*rect)};
            if (!s_gpu_busy)
            {
                SyncPendingStores();
            }
        }
        return 0;
    }

    int MoveImage(RECT* rect, int x, int y)
    {
        if (rect == nullptr || rect->w <= 0 || rect->h <= 0)
        {
            return -1;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            CopyVRAM(*video, {rect->x, rect->y, rect->w, rect->h}, x, y);
        }
        return 0;
    }

    OT_TYPE* ClearOTag(OT_TYPE* ot, int n)
    {
        return ClearOrderingTable(ot, n, false);
    }

    OT_TYPE* ClearOTagR(OT_TYPE* ot, int n)
    {
        return ClearOrderingTable(ot, n, true);
    }

    void DrawPrim(void* p)
    {
        if (p == nullptr)
        {
            return;
        }
        const auto len = static_cast<std::uint32_t>(GPULoadTag(p) >> kGPULenShift);
        DispatchGp0Words(GPUPayloadWords(p), len);
    }

    void DrawOTag(OT_TYPE* p)
    {
        if (p == nullptr)
        {
            return;
        }
        psx::IVideo* const video = (s_gp0_observer == nullptr) ? psx::ActiveVideo() : nullptr;
        const void* begin = nullptr;
        const void* end = nullptr;
        if (video && s_ordering_table_clip && psx::WidescreenHostExtraCols() > 0)
        {
            s_ordering_table_clip(p, &begin, &end);
        }
        DispatchOrderingTable(video, p, begin, end);
    }

    void DrawOTag2(OT_TYPE* p)
    {
        DrawOTag(p);
    }

    void AddPrim(void* ot, void* p)
    {
        GPUSetAddr(p, GPULoadTag(ot));
        GPUSetAddr(ot, GPUEncodePtr(p));
    }

    void AddPrims(void* ot, void* p0, void* p1)
    {
        GPUSetAddr(p1, GPULoadTag(ot));
        GPUSetAddr(ot, GPUEncodePtr(p0));
    }

    void CatPrim(void* p0, void* p1)
    {
        GPUSetAddr(p0, GPUEncodePtr(p1));
    }

    void TermPrim(void* p)
    {
        GPUSetAddr(p, kGPUTermAddr);
    }

    int DrawSync(int mode)
    {
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
        }
        SyncPendingStores();
        s_gpu_busy = false;
        if (mode == 0 && s_draw_sync_cb != nullptr)
        {
            s_draw_sync_cb();
        }
        return 0;
    }

    std::uintptr_t DrawSyncCallback(void (*func)())
    {
        psx::RegisterAllowedDrawSyncCallback(func);
        DrawSyncCbFn prev = s_draw_sync_cb;
        s_draw_sync_cb = func;
        return reinterpret_cast<std::uintptr_t>(prev);
    }

    DRAWENV* PutDrawEnv(DRAWENV* env)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        constexpr std::size_t kMaxDrawEnvWords = 9U;
        std::array<std::uint32_t, kMaxDrawEnvWords> words{};
        const std::uint32_t count = EncodeDrawEnvWords(*env, words.data());
        DispatchGp0Words(words.data(), count);
        s_draw_env = *env;
        return env;
    }

    DISPENV* PutDispEnv(DISPENV* env)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        if (psx::IVideo* video = psx::ActiveVideo())
        {
            video->FlushBuffer();
            const int video_mode = static_cast<int>(GetVideoMode());
            video->DisplayArea(static_cast<unsigned int>(env->disp.x) & kAreaCoordMask,
                               static_cast<unsigned int>(env->disp.y) & kAreaCoordMask);
            ApplyDisplayRanges(*env, video_mode);
            const psx::VideoDisplayMode mode = BuildDisplayMode(*env, video_mode);
            video->SetDisplayMode(mode);
        }
        s_disp_env = *env;
        return env;
    }

    DRAWENV* GetDrawEnv(DRAWENV* env)
    {
        if (env != nullptr)
        {
            *env = s_draw_env;
        }
        return env;
    }

    DISPENV* GetDispEnv(DISPENV* env)
    {
        if (env != nullptr)
        {
            *env = s_disp_env;
        }
        return env;
    }

    void SetDrawEnv(DR_ENV* dr_env, DRAWENV* env)
    {
        if (dr_env == nullptr || env == nullptr)
        {
            return;
        }
        const std::uint32_t count = EncodeDrawEnvWords(*env, dr_env->code);
        GPUSetLen(dr_env, count);
    }

    void DrawOTagEnv(OT_TYPE* p, DRAWENV* env)
    {
        PutDrawEnv(env);
        DrawOTag(p);
    }

    DRAWENV* SetDefDrawEnv(DRAWENV* env, int x, int y, int w, int h)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        env->clip = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        env->ofs[0] = static_cast<std::int16_t>(x);
        env->ofs[1] = static_cast<std::int16_t>(y);
        env->tw = {};
        env->tpage = kDefaultTpage;
        env->dtd = 1;
        const int max_h = GetVideoMode() == MODE_PAL ? kPalDitherFieldLines : kNtscDitherFieldLines;
        env->dfe = h <= max_h ? 1 : 0;
        env->isbg = 0;
        env->r0 = env->g0 = env->b0 = 0;
        return env;
    }

    DISPENV* SetDefDispEnv(DISPENV* env, int x, int y, int w, int h)
    {
        if (env == nullptr)
        {
            return nullptr;
        }
        env->disp = {static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                     static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        env->screen = {};
        env->isinter = 0;
        env->isrgb24 = 0;
        env->pad0 = 0;
        env->pad1 = 0;
        return env;
    }

    std::uint16_t GetTPage(int tp, int abr, int x, int y)
    {
        return getTPage(tp, abr, x, y);
    }

    std::uint16_t GetClut(int x, int y)
    {
        return getClut(x, y);
    }

    std::uint16_t LoadTPage(std::uint32_t* pix, int tp, int abr, int x, int y, int w, int h)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
                  static_cast<std::int16_t>(w), static_cast<std::int16_t>(h)};
        if (tp == 0)
        {
            rect.w = static_cast<std::int16_t>(w / kTPage4BppDiv);
        }
        else if (tp == 1)
        {
            rect.w = static_cast<std::int16_t>(w / 2);
        }
        LoadImage(&rect, pix);
        return GetTPage(tp, abr, x, y);
    }

    static std::uint16_t LoadClutImpl(std::uint32_t* clut, int x, int y, std::int16_t w)
    {
        RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), w, 1};
        LoadImage(&rect, clut);
        return GetClut(x, y);
    }

    static void SetDraw2(void* p, std::uint32_t w0, std::uint32_t w1)
    {
        GPUSetLen(p, 2);
        std::uint32_t* code = GPUPayloadWords(p);
        code[0] = w0;
        code[1] = w1;
    }

    std::uint16_t LoadClut(std::uint32_t* clut, int x, int y)
    {
        return LoadClutImpl(clut, x, y, kClut256Width);
    }

    std::uint16_t LoadClut2(std::uint32_t* clut, int x, int y)
    {
        return LoadClutImpl(clut, x, y, kClut16Width);
    }

    void SetDrawMode(DR_MODE* p, int dfe, int dtd, int tpage, RECT* tw)
    {
        SetDraw2(p, DrawModeWord(dfe, dtd, tpage), TexWindowWord(tw));
    }

    void SetTexWindow(DR_TWIN* p, RECT* tw)
    {
        SetDraw2(p, TexWindowWord(tw), 0);
    }

    void SetDrawArea(DR_AREA* p, RECT* r)
    {
        SetDraw2(p, CoordPairWord(kGp0AreaTopLeft, r->x, r->y, kAreaCoordMask, kAreaYShift),
                 CoordPairWord(kGp0AreaBottomRight, r->x + r->w - 1, r->y + r->h - 1,
                               kAreaCoordMask, kAreaYShift));
    }

    void SetDrawOffset(DR_OFFSET* p, std::uint16_t* ofs)
    {
        SetDraw2(p, CoordPairWord(kGp0DrawOffset, ofs[0], ofs[1], kOffsetCoordMask, kOffsetYShift),
                 0);
    }

    void SetDrawMove(DR_MOVE* p, RECT* rect, int x, int y)
    {
        if (rect->w == 0 || rect->h == 0)
        {
            GPUSetLen(p, 0);
            return;
        }
        GPUSetLen(p, kDrawMoveWords);
        std::uint32_t* code = GPUPayloadWords(p);
        code[0] = kGp0ClearCache;
        code[1] = kGp0VRAMCopy;
        code[kDrawMoveSrcWord - 1U] = PackXY(rect->x, rect->y);
        code[kDrawMoveDstWord - 1U] = PackXY(x, y);
        code[kDrawMoveSizeWord - 1U] = PackXY(rect->w, rect->h);
    }

    void SetDrawLoad(DR_LOAD* p, RECT* rect)
    {
        if (p == nullptr || rect == nullptr)
        {
            return;
        }
        const int words = (rect->w > 0 && rect->h > 0) ? (((rect->w * rect->h) + 1) / 2) : -1;
        const int len =
            (words > 0 && words <= kMaxDrawLoadWords) ? (words + kDrawLoadHeaderWords) : 0;
        GPUSetLen(p, static_cast<std::uint32_t>(len));
        if (len <= 0)
        {
            return;
        }
        std::uint32_t* code = GPUPayloadWords(p);
        code[0] = kGp0LoadImage;
        code[1] = PackXY(rect->x, rect->y);
        code[2] = PackXY(rect->w, rect->h);
        code[len - 1] = kGp0ClearCache;
    }

    void SetDrawStp(DR_STP* p, int pbw)
    {
        SetDraw2(p, kGp0MaskBit | (pbw != 0 ? 1U : 0U), 0);
    }
}
// NOLINTEND(readability-identifier-naming)
