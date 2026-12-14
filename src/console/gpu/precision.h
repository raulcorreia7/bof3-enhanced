#pragma once

#include "console/psyq/precision.h"

namespace psx
{
struct ProjectionHooks
{
    void (*store)(const void*, const PreciseVertex*) = nullptr;
    const PreciseVertex* (*lookup)(const void*) = nullptr;
};

void SetProjectionHooks(ProjectionHooks hooks) noexcept;
void InvalidateProjection() noexcept;
void SetPrecision(bool enabled, bool track_motion = false) noexcept;
bool PrecisionEnabled() noexcept;
const PreciseVertex* FindProjection(const void* packet) noexcept;
}
