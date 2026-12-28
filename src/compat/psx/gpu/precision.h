#pragma once

#include "compat/psx/psyq/libgte.h"
#include "compat/psx/psyq/precision.h"

#include <cstddef>
#include <cstdint>

namespace psx
{
// Terrain and its detail quads share signed 16-bit field coordinates even
// when different draw records own them. Model-local indices have no tag.
inline constexpr auto kFieldCoordinateTag = std::uint64_t{1} << 48U;

// Only overlays following a field surface need this projection metadata.
struct FieldProjection
{
    // Fractional V offset and advance per field update, in 1/256 texel units.
    std::uint8_t phase = 0U;
    std::uint8_t step = 0U;
    // A flat sprite has a single projected depth and no polygon corners.
    float sprite_depth = 0.0F;
};

struct ProjectionHooks
{
    void (*store)(const void*, const PreciseVertex*) = nullptr;
    const PreciseVertex* (*lookup)(const void*) = nullptr;
    const PreciseVertex* (*field)(const void*, FieldProjection&) = nullptr;
};

void SetProjectionHooks(ProjectionHooks hooks) noexcept;
void InvalidateProjection() noexcept;
void InvalidateTransientProjections() noexcept;
void SetPrecision(bool enabled, bool track_motion = false) noexcept;
bool PrecisionEnabled() noexcept;
// A retained terrain packet carries the same signed input triplet as an RTPS/RTPT.
[[nodiscard]] PreciseVertex ProjectSource(const MATRIX& matrix, std::uint32_t xy, std::uint16_t z,
                                          float focal, float cx, float cy) noexcept;
const PreciseVertex* FindProjection(const void* packet, FieldProjection* field = nullptr) noexcept;
bool FindProjectedVertices(const void* const* xy_addrs, std::size_t count,
                           PreciseVertex* out) noexcept;
}
