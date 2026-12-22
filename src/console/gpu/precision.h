#pragma once

#include "console/psyq/precision.h"

#include <cstddef>

namespace psx
{
struct ProjectionHooks
{
    void (*store)(const void*, const PreciseVertex*) = nullptr;
    const PreciseVertex* (*lookup)(const void*) = nullptr;
};

void SetProjectionHooks(ProjectionHooks hooks) noexcept;
void InvalidateProjection() noexcept;
void InvalidateTransientProjections() noexcept;
void SetPrecision(bool enabled, bool track_motion = false) noexcept;
bool PrecisionEnabled() noexcept;
const PreciseVertex* FindProjection(const void* packet) noexcept;
bool FindProjectedVertices(const void* const* xy_addrs, std::size_t count,
                           PreciseVertex* out) noexcept;
}
