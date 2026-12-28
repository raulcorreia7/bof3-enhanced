#include "compat/psx/gpu/video.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/psyq/libgte.h"
#include "engine/core/log/log.h"
#include "engine/core/log/log_core.h"
#include "engine/platform/os/os.h"
#include "games/bof3/field/camera_history.h"
#include "games/bof3/field/field_camera.h"
#include "games/bof3/hooks/hook_internal.h"

#include <cstdint>
#include <string_view>

namespace
{
using bof3::detail::ActiveFieldCameraHost;
using bof3::detail::ActiveHookRegistry;

bof3::CameraHistory s_camera;
std::uint32_t s_last_field_camera_frame = 0U;
bool s_last_field_camera_valid = false;

bool TraceCamera()
{
    const char* value = core::GetEnv("ENHANCED_CAMERA_TRACE");
    return value != nullptr && std::string_view(value) == "1";
}

psx::FieldCameraSnapshot BuildFieldCameraSnapshot(const Bof3FieldCamera& pose,
                                                  std::uint64_t epoch) noexcept
{
    std::int32_t cx = 0;
    std::int32_t cy = 0;
    ReadGeomOffset(&cx, &cy);
    constexpr float kPixelCenter = 0.5F;
    return psx::FieldCameraSnapshot{
        .x = pose.x,
        .y = pose.y,
        .height = pose.height,
        .pitch = pose.pitch,
        .roll = pose.roll,
        .yaw = pose.yaw,
        .offset_x = pose.offset_x,
        .offset_y = pose.offset_y,
        .offset_z = pose.offset_z,
        .focal = static_cast<float>(ReadGeomScreen()),
        .cx = static_cast<float>(cx) - kPixelCenter,
        .cy = static_cast<float>(cy) - kPixelCenter,
        .epoch = epoch,
        .valid = true,
    };
}

void LogFieldCameraTrace(bool env_trace, std::uint64_t tick, const Bof3FieldCamera& pose) noexcept
{
    const auto preview = s_camera.At(tick == 0U ? 0U : tick - 1U).value_or(pose);
    const core::LogLevel level = env_trace ? core::LogLevel::Info : core::LogLevel::Trace;
    core::Log::Print(level, "camera",
                     "vblank={} frame={} area={} scene={} position={},{},{} angle={},{},{} "
                     "offset={},{},{} pair={} previous_tick={},{},{},{}",
                     tick, pose.frame, pose.area, pose.scene, pose.x, pose.y, pose.height,
                     pose.pitch, pose.roll, pose.yaw, pose.offset_x, pose.offset_y, pose.offset_z,
                     s_camera.HasPair(), preview.x, preview.y, preview.height, preview.yaw);
}
} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int Port_ViewportLeft(void)
    {
        return -psx::WidescreenHostExtraCols();
    }

    int Port_ViewportRight(void)
    {
        return psx::kRetailViewportWidth + psx::WidescreenHostExtraCols();
    }

    int Port_WorldMapCloudDepth(int otz, int cue)
    {
        // Vanilla classified clouds by their fog cue, including a zero cue in clear air.
        return !ActiveHookRegistry().vanilla && psx::WorldMapDepthCulling() ? otz : cue;
    }

    int Port_RingInset(int inset)
    {
        const int margin = psx::WidescreenHostExtraCols();
        if (margin <= 0)
        {
            if (ActiveHookRegistry().vanilla)
            {
                return inset;
            }
            // Expand the 4:3 terrain ring slightly so diagonal yaw and pitch rotations do not
            // clip corner cells; original g_AreaRingInset still drives plume RNG.
            constexpr int kRotationRingGuardCells = 2;
            return inset > kRotationRingGuardCells ? inset - kRotationRingGuardCells : 0;
        }
        // Always expand the terrain culling ring whenever widescreen columns are active so
        // explicit --vanilla + widescreen cannot cull side terrain into jagged black voids.
        constexpr int kRingOverdrawMarginPx = 128;
        constexpr int kPixelsPerCell = 20;
        const int cells = (margin + kRingOverdrawMarginPx + (kPixelsPerCell - 1)) / kPixelsPerCell;
        return inset > cells ? inset - cells : 0;
    }

    void Port_OnPanorama(void)
    {
        const auto& host = ActiveFieldCameraHost();
        if (host.mark_widescreen_world != nullptr)
        {
            host.mark_widescreen_world(psx::VSyncCount());
        }
    }

    void Port_ResetFieldCamera(void)
    {
        s_camera.Reset();
        Port_ClearFieldCameraFrame();
        const auto& host = ActiveFieldCameraHost();
        if (host.mark_widescreen_world != nullptr)
        {
            host.mark_widescreen_world(psx::VSyncCount());
        }
        if (host.reset_field_motion != nullptr)
        {
            host.reset_field_motion();
        }
    }

    int Port_HasRecentFieldCameraFrame(std::uint32_t frame)
    {
        return s_last_field_camera_valid && (frame - s_last_field_camera_frame) <= 1U ? 1 : 0;
    }

    void Port_ClearFieldCameraFrame(void)
    {
        s_last_field_camera_valid = false;
    }

    void Port_OnFieldCamera(Bof3FieldCamera pose)
    {
        s_last_field_camera_frame = pose.frame;
        s_last_field_camera_valid = true;
        const auto tick = psx::VSyncCount();
        const auto& host = ActiveFieldCameraHost();
        if (host.mark_widescreen_world != nullptr)
        {
            host.mark_widescreen_world(tick);
        }
        static const bool s_env_trace = TraceCamera();
        const bool log_trace = s_env_trace || core::Log::ShouldLog(core::LogLevel::Trace, "camera");
        const bool motion_enabled =
            host.motion_interpolation_enabled != nullptr && host.motion_interpolation_enabled();
        if (!log_trace && !motion_enabled)
        {
            return;
        }
        s_camera.Record({pose, tick});
        if (host.queue_field_motion != nullptr)
        {
            const psx::FieldCameraSnapshot snapshot =
                BuildFieldCameraSnapshot(pose, s_camera.Epoch());
            host.queue_field_motion(tick, s_camera.HasPair(), &snapshot);
        }
        if (log_trace)
        {
            LogFieldCameraTrace(s_env_trace, tick, pose);
        }
    }
}
// NOLINTEND(readability-identifier-naming)
