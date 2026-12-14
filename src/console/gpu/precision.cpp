#include "console/gpu/precision.h"

#include "console/psyq/_backend.h"
#include "console/psyq/inline_c.h"
#include "console/psyq/libgte.h"
#include "console/psyq/precision.h"

#include <array>
#include <cstdint>

namespace
{
constexpr unsigned kAxes = 3;
constexpr unsigned kDepthShift = 32U;
constexpr unsigned kSourceTagShift = 48U;
constexpr unsigned kSxy = 12;
constexpr float kCenter = 0.5F;
psx::ProjectionHooks s_hooks;
bool s_enabled = false;
bool s_tracking = false;
std::array<PreciseVertex, kAxes + 1> s_screen{};

PreciseVertex Project(const MATRIX& matrix, unsigned index, float focal, float cx, float cy)
{
    const auto xy = PsxBackend_GteDataRead(index * 2U);
    const auto z = PsxBackend_GteDataRead((index * 2U) + 1U);
    const auto vx = static_cast<std::int16_t>(xy);
    const auto vy = static_cast<std::int16_t>(xy >> 16U);
    const auto vz = static_cast<std::int16_t>(z);
    std::array<float, kAxes> view{};
    for (unsigned j = 0; j < kAxes; ++j)
    {
        const auto* row = matrix.m[j];
        const float rotation = static_cast<float>(row[0] * vx) + static_cast<float>(row[1] * vy) +
                               static_cast<float>(row[2] * vz);
        view[j] = static_cast<float>(matrix.t[j]) + rotation / ONE;
    }
    if (view[2] <= focal * kCenter)
    {
        return {};
    }
    return {cx + (view[0] * focal / view[2]), cy + (view[1] * focal / view[2]), view[2], 0,
            (std::uint64_t{1} << kSourceTagShift) |
                (static_cast<std::uint64_t>(static_cast<std::uint16_t>(z)) << kDepthShift) | xy};
}
}

extern "C" void CaptureProjection(unsigned count)
{
    if (!s_tracking || !s_hooks.store || (count != 1U && count != kAxes))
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
            gte_stsxy(&point.packed);
        }
        else
        {
            point.packed = PsxBackend_GteDataRead(kSxy + i);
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

namespace psx
{
void InvalidateProjection() noexcept
{
    s_screen = {};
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

const PreciseVertex* FindProjection(const void* packet) noexcept
{
    return s_tracking && s_hooks.lookup ? s_hooks.lookup(packet) : nullptr;
}
}
