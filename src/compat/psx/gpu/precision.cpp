#include "compat/psx/gpu/precision.h"

#include "compat/psx/psyq/_abi.h"
#include "compat/psx/psyq/_backend.h"
#include "compat/psx/psyq/inline_c.h" // NOLINT(misc-include-cleaner)
#include "compat/psx/psyq/libgte.h"
#include "compat/psx/psyq/precision.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace
{
constexpr unsigned kAxes = 3;
constexpr unsigned kDepthShift = 32U;
constexpr unsigned kSxy = 12;
constexpr float kCenter = 0.5F;
constexpr std::size_t kFifoSize = 3U;
constexpr std::size_t kTriVerts = 3U;
constexpr std::size_t kQuadVerts = 4U;
constexpr std::size_t kQuadLastIdx = 3U;
constexpr std::size_t kCacheSize = 32768U;
constexpr std::size_t kCacheMask = kCacheSize - 1U;
constexpr std::size_t kMaxProbe = 8U;
constexpr unsigned kHashShift1 = 30U;
constexpr unsigned kHashShift2 = 27U;
constexpr unsigned kHashShift3 = 31U;
constexpr std::uint64_t kMixMul1 = 0xBF58476D1CE4E5B9ULL;
constexpr std::uint64_t kMixMul2 = 0x94D049BB133111EBULL;

struct CacheEntry
{
    std::uintptr_t addr = 0;
    std::uint32_t gen = 0;
    PreciseVertex vertex{};
};

psx::ProjectionHooks s_hooks;
bool s_enabled = false;
bool s_tracking = false;
std::array<PreciseVertex, kAxes + 1> s_screen{};
std::array<PreciseVertex, kFifoSize> s_fifo{};
std::array<CacheEntry, kCacheSize> s_cache{};
std::uint32_t s_gen = 1U;

std::size_t HashAddr(std::uintptr_t addr) noexcept
{
    auto h = static_cast<std::uint64_t>(addr >> 2U);
    h ^= h >> kHashShift1;
    h *= kMixMul1;
    h ^= h >> kHashShift2;
    h *= kMixMul2;
    h ^= h >> kHashShift3;
    return static_cast<std::size_t>(h) & kCacheMask;
}

bool IsStale(const CacheEntry& entry) noexcept
{
    return entry.addr == 0U || (s_gen - entry.gen) > 1U;
}

void CacheVertex(const void* dst, PreciseVertex v) noexcept
{
    if (!s_tracking || dst == nullptr || v.depth <= 0.0F || !std::isfinite(v.x) ||
        !std::isfinite(v.y) || !std::isfinite(v.depth))
    {
        return;
    }
    v.source = 0U;
    const auto addr = reinterpret_cast<std::uintptr_t>(dst);
    const std::size_t base = HashAddr(addr);
    std::size_t target = base;
    bool found_slot = false;
    std::uint32_t oldest_age = 0U;
    for (std::size_t i = 0; i < kMaxProbe; ++i)
    {
        const std::size_t idx = (base + i) & kCacheMask;
        CacheEntry& entry = s_cache[idx];
        if (entry.addr == addr)
        {
            entry.gen = s_gen;
            entry.vertex = v;
            return;
        }
        if (!found_slot && IsStale(entry))
        {
            target = idx;
            found_slot = true;
        }
        else if (!found_slot)
        {
            const std::uint32_t age = s_gen - entry.gen;
            if (age > oldest_age)
            {
                oldest_age = age;
                target = idx;
            }
        }
    }
    s_cache[target] = {addr, s_gen, v};
}

const PreciseVertex* LookupCachedVertex(const void* dst) noexcept
{
    if (!s_tracking || dst == nullptr)
    {
        return nullptr;
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(dst);
    const std::size_t base = HashAddr(addr);
    for (std::size_t i = 0; i < kMaxProbe; ++i)
    {
        const CacheEntry& entry = s_cache[(base + i) & kCacheMask];
        if (entry.addr == addr && (s_gen - entry.gen) <= 1U && entry.vertex.depth > 0.0F)
        {
            return &entry.vertex;
        }
    }
    return nullptr;
}

PreciseVertex ProjectVec(const MATRIX& matrix, const SVECTOR& v, float focal, float cx,
                         float cy) noexcept
{
    constexpr float kInvOne = 1.0F / static_cast<float>(ONE);
    std::array<float, kAxes> view{};
    for (unsigned j = 0; j < kAxes; ++j)
    {
        const auto* row = matrix.m[j];
        const float rotation = static_cast<float>(row[0] * v.vx) +
                               static_cast<float>(row[1] * v.vy) +
                               static_cast<float>(row[2] * v.vz);
        view[j] = static_cast<float>(matrix.t[j]) + (rotation * kInvOne);
    }
    if (view[2] <= focal * kCenter)
    {
        return {};
    }
    const float x = cx + (view[0] * focal / view[2]);
    const float y = cy + (view[1] * focal / view[2]);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(view[2]))
    {
        return {};
    }
    return {x, y, view[2], 0, 0, view[0], view[1], focal, cx, cy};
}

PreciseVertex Project(const MATRIX& matrix, unsigned index, float focal, float cx, float cy)
{
    const auto xy = PsxBackend_GteDataRead(index * 2U);
    const auto z = PsxBackend_GteDataRead((index * 2U) + 1U);
    return psx::ProjectSource(matrix, xy, static_cast<std::uint16_t>(z), focal, cx, cy);
}

void CacheProjectedVertices(const SVECTOR* verts, int32_t* const* sxys, std::size_t count)
{
    if (!s_tracking || verts == nullptr || sxys == nullptr || count == 0U || count > kQuadVerts)
    {
        return;
    }
    MATRIX matrix{};
    ReadRotMatrix(&matrix);
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    ReadGeomOffset(&cx, &cy);
    const auto focal = static_cast<float>(ReadGeomScreen());
    const float fcx = static_cast<float>(cx) - kCenter;
    const float fcy = static_cast<float>(cy) - kCenter;
    std::array<PreciseVertex, kQuadVerts> projected{};
    for (std::size_t i = 0; i < count; ++i)
    {
        PreciseVertex v = ProjectVec(matrix, verts[i], focal, fcx, fcy);
        if (sxys[i] != nullptr)
        {
            std::memcpy(&v.packed, sxys[i], sizeof(v.packed));
            v.source = 0U;
            CacheVertex(sxys[i], v);
        }
        projected[i] = v;
    }
    if (count == 1U)
    {
        s_fifo[0] = s_fifo[1];
        s_fifo[1] = s_fifo[2];
        s_fifo[2] = projected[0];
    }
    else if (count == kFifoSize)
    {
        s_fifo[0] = projected[0];
        s_fifo[1] = projected[1];
        s_fifo[2] = projected[2];
    }
    else if (count == kQuadVerts)
    {
        s_fifo[0] = projected[1];
        s_fifo[1] = projected[2];
        s_fifo[2] = projected[kQuadLastIdx];
    }
}
} // namespace

extern "C" void CaptureProjection(unsigned count)
{
    if (!s_tracking || (count != 1U && count != kAxes))
    {
        return;
    }
    MATRIX matrix{};
    ReadRotMatrix(&matrix);
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    ReadGeomOffset(&cx, &cy);
    const auto focal = static_cast<float>(ReadGeomScreen());
    for (unsigned i = 0; i < count; ++i)
    {
        auto& point = s_screen[count == 1U ? 0 : i + 1U];
        point = Project(matrix, i, focal, static_cast<float>(cx) - kCenter,
                        static_cast<float>(cy) - kCenter);
        if (count == 1U)
        {
            point.packed = PsxBackend_GteDataRead(kSxy + 2U);
            s_fifo[0] = s_fifo[1];
            s_fifo[1] = s_fifo[2];
            s_fifo[2] = point;
        }
        else
        {
            point.packed = PsxBackend_GteDataRead(kSxy + i);
            s_fifo[i] = point;
        }
    }
}

extern "C" void StoreProjection(const void* first)
{
    if (s_tracking && s_hooks.store)
    {
        s_hooks.store(first, s_screen.data());
    }
}

extern "C" void StoreProjectionSingle(const void* dst, unsigned fifo_index)
{
    if (!s_tracking || dst == nullptr || fifo_index >= kFifoSize)
    {
        return;
    }
    PreciseVertex v = s_fifo[fifo_index];
    if (v.depth <= 0.0F)
    {
        return;
    }
    std::memcpy(&v.packed, dst, sizeof(v.packed));
    v.source = 0U;
    CacheVertex(dst, v);
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" psx_long_t PsxPrecision_RotTransPers(SVECTOR* v0, int32_t* sxy, int32_t* p,
                                                int32_t* flag)
{
    const SVECTOR sv = *v0;
    const psx_long_t ret = RotTransPers(v0, sxy, p, flag);
    if (s_tracking)
    {
        int32_t* const sxys[1]{sxy};
        CacheProjectedVertices(&sv, sxys, 1U);
    }
    return ret;
}

extern "C" psx_long_t PsxPrecision_RotTransPers3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2,
                                                 int32_t* sxy0, int32_t* sxy1, int32_t* sxy2,
                                                 int32_t* p, int32_t* flag)
{
    const std::array<SVECTOR, kTriVerts> sv{*v0, *v1, *v2};
    const psx_long_t ret = RotTransPers3(v0, v1, v2, sxy0, sxy1, sxy2, p, flag);
    if (s_tracking)
    {
        int32_t* const sxys[kTriVerts]{sxy0, sxy1, sxy2};
        CacheProjectedVertices(sv.data(), sxys, kTriVerts);
    }
    return ret;
}

extern "C" psx_long_t PsxPrecision_RotTransPers4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3,
                                                 int32_t* sxy0, int32_t* sxy1, int32_t* sxy2,
                                                 int32_t* sxy3, int32_t* p, int32_t* flag)
{
    const std::array<SVECTOR, kQuadVerts> sv{*v0, *v1, *v2, *v3};
    const psx_long_t ret = RotTransPers4(v0, v1, v2, v3, sxy0, sxy1, sxy2, sxy3, p, flag);
    if (s_tracking)
    {
        int32_t* const sxys[kQuadVerts]{sxy0, sxy1, sxy2, sxy3};
        CacheProjectedVertices(sv.data(), sxys, kQuadVerts);
    }
    return ret;
}

extern "C" psx_long_t PsxPrecision_RotAverage3(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, int32_t* sxy0,
                                               int32_t* sxy1, int32_t* sxy2, int32_t* p,
                                               int32_t* flag)
{
    const std::array<SVECTOR, kTriVerts> sv{*v0, *v1, *v2};
    const psx_long_t ret = RotAverage3(v0, v1, v2, sxy0, sxy1, sxy2, p, flag);
    if (s_tracking)
    {
        int32_t* const sxys[kTriVerts]{sxy0, sxy1, sxy2};
        CacheProjectedVertices(sv.data(), sxys, kTriVerts);
    }
    return ret;
}

extern "C" psx_long_t PsxPrecision_RotAverage4(SVECTOR* v0, SVECTOR* v1, SVECTOR* v2, SVECTOR* v3,
                                               int32_t* sxy0, int32_t* sxy1, int32_t* sxy2,
                                               int32_t* sxy3, int32_t* p, int32_t* flag)
{
    const std::array<SVECTOR, kQuadVerts> sv{*v0, *v1, *v2, *v3};
    const psx_long_t ret = RotAverage4(v0, v1, v2, v3, sxy0, sxy1, sxy2, sxy3, p, flag);
    if (s_tracking)
    {
        int32_t* const sxys[kQuadVerts]{sxy0, sxy1, sxy2, sxy3};
        CacheProjectedVertices(sv.data(), sxys, kQuadVerts);
    }
    return ret;
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
PreciseVertex ProjectSource(const MATRIX& matrix, std::uint32_t xy, std::uint16_t z, float focal,
                            float cx, float cy) noexcept
{
    const SVECTOR sv{
        static_cast<std::int16_t>(xy),
        static_cast<std::int16_t>(xy >> 16U),
        static_cast<std::int16_t>(z),
        0,
    };
    PreciseVertex point = ProjectVec(matrix, sv, focal, cx, cy);
    if (point.depth <= 0.0F)
    {
        return {};
    }
    point.source = kFieldCoordinateTag | (static_cast<std::uint64_t>(z) << kDepthShift) | xy;
    return point;
}

void InvalidateTransientProjections() noexcept
{
    if (s_gen >= std::numeric_limits<std::uint32_t>::max() - 1U)
    {
        s_gen = 2U;
        s_cache.fill({});
        return;
    }
    ++s_gen;
}

void InvalidateProjection() noexcept
{
    s_screen = {};
    s_fifo = {};
    if (s_gen >= std::numeric_limits<std::uint32_t>::max() - 2U)
    {
        s_cache.fill({});
        s_gen = 2U;
    }
    else
    {
        s_gen += 2U;
    }
    if (s_hooks.store)
    {
        s_hooks.store(nullptr, nullptr);
    }
}

void SetProjectionHooks(ProjectionHooks hooks) noexcept
{
    s_hooks = hooks;
    InvalidateProjection();
}

void SetPrecision(bool enabled, bool track_motion) noexcept
{
    const bool tracking = enabled || track_motion;
    if (s_tracking != tracking || s_enabled != enabled)
    {
        InvalidateProjection();
    }
    s_tracking = tracking;
    s_enabled = enabled;
}

bool PrecisionEnabled() noexcept
{
    return s_enabled;
}

const PreciseVertex* FindProjection(const void* packet, FieldProjection* field) noexcept
{
    if (field)
    {
        *field = {};
        if (s_tracking && s_hooks.field)
        {
            if (const auto* corners = s_hooks.field(packet, *field))
            {
                return corners;
            }
        }
    }
    return s_tracking && s_hooks.lookup ? s_hooks.lookup(packet) : nullptr;
}

bool FindProjectedVertices(const void* const* xy_addrs, std::size_t count,
                           PreciseVertex* out) noexcept
{
    if (!s_tracking || xy_addrs == nullptr || out == nullptr || count == 0U)
    {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        const PreciseVertex* v = LookupCachedVertex(xy_addrs[i]);
        if (v == nullptr)
        {
            return false;
        }
        out[i] = *v;
    }
    return true;
}
} // namespace psx
