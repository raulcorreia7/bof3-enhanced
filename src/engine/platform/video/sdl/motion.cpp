#include "compat/psx/gpu/precision.h"
#include "compat/psx/gpu/video.h"
#include "engine/core/math/math.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "scene_lights.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace platform::gfx::detail
{
namespace
{

bool SameSurfaceUvAndTwin(std::span<const GPUVertex> a, std::span<const GPUVertex> b) noexcept
{
    // A projected seam may collapse or reopen between frames. Its high UV bytes
    // are a sampling correction, not part of the original texture coordinates.
    const bool seam = ((a.front().tpage | b.front().tpage) & kTpageTileSeamBit) != 0U;
    const int uv_mask = seam ? static_cast<int>(kByteMask) : -1;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if ((a[i].u & uv_mask) != (b[i].u & uv_mask) || (a[i].v & uv_mask) != (b[i].v & uv_mask) ||
            a[i].twin != b[i].twin)
        {
            return false;
        }
    }
    return true;
}

bool AxisAligned(std::span<const GPUVertex> q)
{
    return q.size() == kQuadVertices && q[0].x == q[2].x && q[0].y == q[1].y &&
           q[1].x == q.back().x && q[2].y == q.back().y;
}

int UltrawideMotionTravelLimit(int base_travel) noexcept
{
    constexpr float kCeilEpsilon = 1e-4F;
    const float scale = WidescreenMotionTravelScale(WideLogicalWidth());
    return static_cast<int>(std::ceil((static_cast<float>(base_travel) * scale) - kCeilEpsilon));
}

bool IsCameraRotating(const psx::FieldCameraSnapshot& prev_cam,
                      const psx::FieldCameraSnapshot& cur_cam) noexcept
{
    return prev_cam.valid && cur_cam.valid &&
           (prev_cam.yaw != cur_cam.yaw || prev_cam.pitch != cur_cam.pitch ||
            prev_cam.roll != cur_cam.roll);
}

struct SurfaceLimits
{
    int max_travel = 0;
    int max_warp = 0;
};

SurfaceLimits ComputeSurfaceLimits(bool flat_2d, bool camera_rotating,
                                   int travel_boost = 0) noexcept
{
    // Flat 2D tiles keep tight thresholds for 16 px disambiguation at 1x speed; non-axis-aligned
    // 3D perspective polygons scale allowed travel and warp with the viewport. Rotation travel
    // applies only to perspective surfaces so neighboring flat tiles stay distinct.
    constexpr int kFlatMaxTravel = 15;
    constexpr int kFlatMaxWarp = 3;
    constexpr int kPerspBaseTravel = 22;
    constexpr int kPerspRotTravel = 34;
    constexpr int kPerspBaseWarp = 6;
    constexpr int kPerspRotWarp = 10;
    constexpr int kWarpBoostDiv = 4;
    const int boost = flat_2d && camera_rotating ? 0 : std::max(0, travel_boost);
    const int warp_boost = boost / kWarpBoostDiv;
    if (flat_2d)
    {
        return {kFlatMaxTravel + boost, kFlatMaxWarp + warp_boost};
    }
    return {
        UltrawideMotionTravelLimit(camera_rotating ? kPerspRotTravel : kPerspBaseTravel) + boost,
        UltrawideMotionTravelLimit(camera_rotating ? kPerspRotWarp : kPerspBaseWarp) + warp_boost};
}

bool SameSurface(std::span<const GPUVertex> a, std::span<const GPUVertex> b, bool camera_rotating,
                 int travel_boost = 0)
{
    if (a.size() != b.size() || a.front().a != b.front().a)
    {
        return false;
    }
    const SurfaceLimits limits =
        ComputeSurfaceLimits(AxisAligned(a) || AxisAligned(b), camera_rotating, travel_boost);
    const int dx = a.front().x - b.front().x;
    const int dy = a.front().y - b.front().y;
    if (std::abs(dx) > limits.max_travel || std::abs(dy) > limits.max_travel ||
        !SameSurfaceUvAndTwin(a, b))
    {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::abs(a[i].x - b[i].x - dx) > limits.max_warp ||
            std::abs(a[i].y - b[i].y - dy) > limits.max_warp)
        {
            return false;
        }
    }
    return true;
}

bool FractionalModeActive() noexcept
{
    return ActiveGPU().motion_state.motion_interpolation_mode >=
           static_cast<int>(MotionInterpolationMode::Smooth);
}

constexpr float kMidpointAlpha = 0.5F;

struct Vec3d
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

constexpr std::size_t kMatDim = 3U;

struct Mat3d
{
    std::array<std::array<double, kMatDim>, kMatDim> m{};
};

struct Quatd
{
    double w = 1.0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct CameraTransform
{
    Quatd orientation{};
    Mat3d r{};
    Vec3d t{};
    Vec3d origin{};
    Vec3d offset{};
    float focal = 0.0F;
    float cx = 0.0F;
    float cy = 0.0F;
    bool valid = false;
};

constexpr double kPsxTurn = 4096.0;
constexpr double kPsxAngleToRad = (2.0 * std::numbers::pi) / kPsxTurn;
constexpr double kFieldCameraBaseZ = 4500.0; // camera_update.c adds 0x1194 to t[2]
constexpr double kHalf = 0.5;
constexpr double kTwo = 2.0;
constexpr float kHalfPixelScale = 2.0F;
constexpr unsigned kModelOwnerShift = 32U;

Vec3d MulMatVec(const Mat3d& m, Vec3d v) noexcept
{
    return {
        (m.m[0][0] * v.x) + (m.m[0][1] * v.y) + (m.m[0][2] * v.z),
        (m.m[1][0] * v.x) + (m.m[1][1] * v.y) + (m.m[1][2] * v.z),
        (m.m[2][0] * v.x) + (m.m[2][1] * v.y) + (m.m[2][2] * v.z),
    };
}

Vec3d MulMatTransposeVec(const Mat3d& m, Vec3d v) noexcept
{
    return {
        (m.m[0][0] * v.x) + (m.m[1][0] * v.y) + (m.m[2][0] * v.z),
        (m.m[0][1] * v.x) + (m.m[1][1] * v.y) + (m.m[2][1] * v.z),
        (m.m[0][2] * v.x) + (m.m[1][2] * v.y) + (m.m[2][2] * v.z),
    };
}

Quatd NormalizeQuat(Quatd q) noexcept
{
    const double len = std::sqrt((q.w * q.w) + (q.x * q.x) + (q.y * q.y) + (q.z * q.z));
    if (len <= 0.0 || !std::isfinite(len))
    {
        return {};
    }
    const double inv = 1.0 / len;
    return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

Mat3d QuatToMat3(Quatd q) noexcept
{
    const double xx = q.x * q.x;
    const double yy = q.y * q.y;
    const double zz = q.z * q.z;
    const double xy = q.x * q.y;
    const double xz = q.x * q.z;
    const double yz = q.y * q.z;
    const double wx = q.w * q.x;
    const double wy = q.w * q.y;
    const double wz = q.w * q.z;
    return Mat3d{{{{1.0 - (kTwo * (yy + zz)), kTwo * (xy - wz), kTwo * (xz + wy)},
                   {kTwo * (xy + wz), 1.0 - (kTwo * (xx + zz)), kTwo * (yz - wx)},
                   {kTwo * (xz - wy), kTwo * (yz + wx), 1.0 - (kTwo * (xx + yy))}}}};
}

Quatd CameraOrientation(const psx::FieldCameraSnapshot& cam) noexcept
{
    // PsyQ RotMatrix composes Rx(pitch) * Ry(roll) * Rz(yaw).
    constexpr double kHalfAngle = kPsxAngleToRad * kHalf;
    const double sx = std::sin(cam.pitch * kHalfAngle);
    const double cx = std::cos(cam.pitch * kHalfAngle);
    const double sy = std::sin(cam.roll * kHalfAngle);
    const double cy = std::cos(cam.roll * kHalfAngle);
    const double sz = std::sin(cam.yaw * kHalfAngle);
    const double cz = std::cos(cam.yaw * kHalfAngle);
    return NormalizeQuat({cx * cy * cz - sx * sy * sz, sx * cy * cz + cx * sy * sz,
                          cx * sy * cz - sx * cy * sz, cx * cy * sz + sx * sy * cz});
}

Vec3d CameraTranslation(const Mat3d& rotation, Vec3d origin, Vec3d offset) noexcept
{
    const Vec3d rotated = MulMatVec(rotation, origin);
    return {rotated.x + offset.x, rotated.y + offset.y, rotated.z + offset.z};
}

CameraTransform BuildCameraTransform(const psx::FieldCameraSnapshot& cam) noexcept
{
    if (!cam.valid || cam.focal <= 0.0F)
    {
        return {};
    }
    const auto orientation = CameraOrientation(cam);
    const Mat3d r = QuatToMat3(orientation);
    const Vec3d view{
        static_cast<double>(static_cast<std::int16_t>(static_cast<std::uint32_t>(cam.x) >> 1U)),
        static_cast<double>(static_cast<std::int16_t>(cam.y >> 1U)),
        static_cast<double>(
            static_cast<std::int16_t>(static_cast<std::uint32_t>(cam.height) >> 1U)),
    };
    const Vec3d offset{static_cast<double>(cam.offset_x), static_cast<double>(cam.offset_y),
                       static_cast<double>(cam.offset_z) + kFieldCameraBaseZ};
    return CameraTransform{
        .orientation = orientation,
        .r = r,
        .t = CameraTranslation(r, view, offset),
        .origin = view,
        .offset = offset,
        .focal = cam.focal,
        .cx = cam.cx,
        .cy = cam.cy,
        .valid = true,
    };
}

Quatd SlerpQuat(Quatd a, Quatd b, double alpha) noexcept
{
    double dot = (a.w * b.w) + (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
    if (dot < 0.0)
    {
        dot = -dot;
        b = {-b.w, -b.x, -b.y, -b.z};
    }
    constexpr double kLinearThresh = 1.0 - std::numeric_limits<double>::epsilon();
    if (dot > kLinearThresh)
    {
        return NormalizeQuat({a.w + ((b.w - a.w) * alpha), a.x + ((b.x - a.x) * alpha),
                              a.y + ((b.y - a.y) * alpha), a.z + ((b.z - a.z) * alpha)});
    }
    const double theta = std::acos(std::clamp(dot, -1.0, 1.0));
    const double sin_theta = std::sin(theta);
    const double wa = std::sin((1.0 - alpha) * theta) / sin_theta;
    const double wb = std::sin(alpha * theta) / sin_theta;
    return NormalizeQuat({(wa * a.w) + (wb * b.w), (wa * a.x) + (wb * b.x), (wa * a.y) + (wb * b.y),
                          (wa * a.z) + (wb * b.z)});
}

Vec3d InterpolateVector(Vec3d a, Vec3d b, double t) noexcept
{
    return {a.x + ((b.x - a.x) * t), a.y + ((b.y - a.y) * t), a.z + ((b.z - a.z) * t)};
}

CameraTransform InterpolateCamera(const CameraTransform& a, const CameraTransform& b,
                                  float alpha) noexcept
{
    // Camera_Update rotates the world origin around the look target. A chord between
    // the two rotated translations would move that target by an origin-dependent amount.
    const auto t = static_cast<double>(alpha);
    const auto orientation = SlerpQuat(a.orientation, b.orientation, t);
    const Mat3d rotation = QuatToMat3(orientation);
    const Vec3d origin = InterpolateVector(a.origin, b.origin, t);
    const Vec3d offset = InterpolateVector(a.offset, b.offset, t);
    return CameraTransform{
        .orientation = orientation,
        .r = rotation,
        .t = CameraTranslation(rotation, origin, offset),
        .origin = origin,
        .offset = offset,
        .focal = a.focal + ((b.focal - a.focal) * alpha),
        .cx = a.cx + ((b.cx - a.cx) * alpha),
        .cy = a.cy + ((b.cy - a.cy) * alpha),
        .valid = a.valid && b.valid,
    };
}

Vec3d WorldFromView(const CameraTransform& cam, Vec3d view) noexcept
{
    return MulMatTransposeVec(cam.r, {view.x - cam.t.x, view.y - cam.t.y, view.z - cam.t.z});
}

Vec3d ViewFromWorld(const CameraTransform& cam, Vec3d world) noexcept
{
    const Vec3d rv = MulMatVec(cam.r, world);
    return {rv.x + cam.t.x, rv.y + cam.t.y, rv.z + cam.t.z};
}

bool ProjectViewPoint(Vec3d view, float focal, float cx, float cy, float& out_x, float& out_y,
                      float& out_depth) noexcept
{
    const double min_z = static_cast<double>(focal) * kHalf;
    if (focal <= 0.0F || view.z <= min_z || !std::isfinite(view.x) || !std::isfinite(view.y) ||
        !std::isfinite(view.z))
    {
        return false;
    }
    out_x = static_cast<float>(static_cast<double>(cx) +
                               (view.x * static_cast<double>(focal) / view.z));
    out_y = static_cast<float>(static_cast<double>(cy) +
                               (view.y * static_cast<double>(focal) / view.z));
    out_depth = static_cast<float>(view.z);
    return std::isfinite(out_x) && std::isfinite(out_y) && out_depth > 0.0F;
}

Mat3d MulMatMatTranspose(const Mat3d& a, const Mat3d& b) noexcept
{
    Mat3d out{};
    for (std::size_t row = 0; row < 3U; ++row)
    {
        for (std::size_t col = 0; col < 3U; ++col)
        {
            out.m[row][col] = (a.m[row][0] * b.m[col][0]) + (a.m[row][1] * b.m[col][1]) +
                              (a.m[row][2] * b.m[col][2]);
        }
    }
    return out;
}

struct CameraPairContext
{
    CameraTransform prev{};
    CameraTransform cur{};
    CameraTransform interp{};
    Mat3d cur_to_prev_r{};
    Vec3d cur_to_prev_t{};
    int travel_boost = 0;
    bool camera_rotating = false;
    bool valid = false;
};

int CameraTravelBoost(const CameraPairContext& cam) noexcept;

CameraPairContext BuildCameraPair(const psx::FieldCameraSnapshot& prev_snap,
                                  const psx::FieldCameraSnapshot& cur_snap, float alpha) noexcept
{
    if (!prev_snap.valid || !cur_snap.valid || prev_snap.epoch != cur_snap.epoch)
    {
        return {};
    }
    const CameraTransform prev = BuildCameraTransform(prev_snap);
    const CameraTransform cur = BuildCameraTransform(cur_snap);
    if (!prev.valid || !cur.valid)
    {
        return {};
    }
    const Mat3d rel_r = MulMatMatTranspose(prev.r, cur.r);
    const Vec3d rc = MulMatVec(rel_r, cur.t);
    CameraPairContext pair{
        .prev = prev,
        .cur = cur,
        .interp = InterpolateCamera(prev, cur, alpha),
        .cur_to_prev_r = rel_r,
        .cur_to_prev_t = {prev.t.x - rc.x, prev.t.y - rc.y, prev.t.z - rc.z},
        .travel_boost = 0,
        .camera_rotating = IsCameraRotating(prev_snap, cur_snap),
        .valid = true,
    };
    pair.travel_boost = CameraTravelBoost(pair);
    return pair;
}

struct PredictedSurface
{
    std::array<GPUVertex, kQuadVertices> vertices{};
    std::size_t count = 0U;
    bool valid = false;

    [[nodiscard]] std::span<const GPUVertex> Points() const noexcept
    {
        return {vertices.data(), count};
    }
};

PredictedSurface
PredictPreviousSurface(const CameraPairContext& cam, std::span<const GPUVertex> points,
                       std::span<const FieldMotion::PreProjVertex> cur_pre) noexcept
{
    PredictedSurface out{};
    if (!cam.valid || points.empty() || points.size() > kQuadVertices ||
        cur_pre.size() < points.size())
    {
        return out;
    }
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        if (!cur_pre[i].valid)
        {
            return {};
        }
        const Vec3d rv =
            MulMatVec(cam.cur_to_prev_r, {cur_pre[i].view_x, cur_pre[i].view_y, cur_pre[i].view_z});
        const Vec3d prev_view{rv.x + cam.cur_to_prev_t.x, rv.y + cam.cur_to_prev_t.y,
                              rv.z + cam.cur_to_prev_t.z};
        float px = 0.0F;
        float py = 0.0F;
        float pz = 0.0F;
        if (!ProjectViewPoint(prev_view, cam.prev.focal, cam.prev.cx, cam.prev.cy, px, py, pz))
        {
            return {};
        }
        GPUVertex v = points[i];
        v.x = static_cast<std::int16_t>(std::lround(px));
        v.y = static_cast<std::int16_t>(std::lround(py));
        out.vertices[i] = v;
    }
    out.count = points.size();
    out.valid = true;
    return out;
}

int CameraTravelBoost(const CameraPairContext& cam) noexcept
{
    if (!cam.valid || cam.cur.focal <= 0.0F)
    {
        return 0;
    }
    constexpr double kForegroundDepthScale = 0.65;
    const double ref_z =
        std::max(static_cast<double>(cam.cur.focal), kFieldCameraBaseZ * kForegroundDepthScale);
    // A turn around the optical axis can leave the center stationary. Include the
    // guard columns where new terrain first enters the rendered viewport.
    const double half_width = WideLogicalWidth() * kHalf;
    constexpr double kHalfHeight = (kWideBaseHeight / 2) * kHalf;
    const auto travel = [&](double x, double y)
    {
        const double scale = ref_z / cam.cur.focal;
        const Vec3d world = WorldFromView(cam.cur, {x * scale, y * scale, ref_z});
        const Vec3d prev_view = ViewFromWorld(cam.prev, world);
        float px = 0.0F;
        float py = 0.0F;
        float pz = 0.0F;
        if (!ProjectViewPoint(prev_view, cam.prev.focal, cam.prev.cx, cam.prev.cy, px, py, pz))
        {
            return 0.0;
        }
        return std::max(std::abs(px - cam.cur.cx - x), std::abs(py - cam.cur.cy - y));
    };
    double screen_travel = travel(0.0, 0.0);
    if (cam.camera_rotating)
    {
        for (const double x : {-half_width, half_width})
        {
            for (const double y : {-kHalfHeight, kHalfHeight})
            {
                screen_travel = std::max(screen_travel, travel(x, y));
            }
        }
    }
    constexpr int kNormalWalkThresholdPx = 12;
    constexpr int kMaxTravelBoostPx = 48;
    if (screen_travel <= kNormalWalkThresholdPx)
    {
        return 0;
    }
    return static_cast<int>(std::min(std::ceil(screen_travel) - kNormalWalkThresholdPx,
                                     static_cast<double>(kMaxTravelBoostPx)));
}

const CameraPairContext& GetCachedMidpointCamera(const FieldMotion& motion) noexcept
{
    struct Cache
    {
        psx::FieldCameraSnapshot prev{};
        psx::FieldCameraSnapshot cur{};
        CameraPairContext pair{};
        unsigned width = 0;
    };

    static thread_local Cache s_cache{};
    if (s_cache.width != motion.width || s_cache.prev != motion.prev_camera ||
        s_cache.cur != motion.cur_camera)
    {
        s_cache.prev = motion.prev_camera;
        s_cache.cur = motion.cur_camera;
        s_cache.pair = BuildCameraPair(motion.prev_camera, motion.cur_camera, kMidpointAlpha);
        s_cache.width = motion.width;
    }
    return s_cache.pair;
}

bool EvaluatePreProjPoint(const FieldMotion::MotionDelta& d, float alpha,
                          const CameraPairContext& cam, float& out_x, float& out_y,
                          float& out_depth) noexcept
{
    if (d.matched && d.from_preproj.valid && d.to_preproj.valid)
    {
        const Vec3d va{d.from_preproj.view_x, d.from_preproj.view_y, d.from_preproj.view_z};
        const Vec3d vb{d.to_preproj.view_x, d.to_preproj.view_y, d.to_preproj.view_z};
        const auto t = static_cast<double>(alpha);
        // For fixed rotation, view-space interpolation includes the camera translation.
        if (cam.valid && !cam.camera_rotating)
        {
            return ProjectViewPoint(InterpolateVector(va, vb, t), cam.interp.focal, cam.interp.cx,
                                    cam.interp.cy, out_x, out_y, out_depth);
        }
        if (cam.valid)
        {
            const Vec3d wa = WorldFromView(cam.prev, va);
            const Vec3d wb = WorldFromView(cam.cur, vb);
            const Vec3d wi = InterpolateVector(wa, wb, t);
            return ProjectViewPoint(ViewFromWorld(cam.interp, wi), cam.interp.focal, cam.interp.cx,
                                    cam.interp.cy, out_x, out_y, out_depth);
        }
        const Vec3d vi = InterpolateVector(va, vb, t);
        const float focal =
            d.from_preproj.focal + ((d.to_preproj.focal - d.from_preproj.focal) * alpha);
        const float cx = d.from_preproj.cx + ((d.to_preproj.cx - d.from_preproj.cx) * alpha);
        const float cy = d.from_preproj.cy + ((d.to_preproj.cy - d.from_preproj.cy) * alpha);
        return ProjectViewPoint(vi, focal, cx, cy, out_x, out_y, out_depth);
    }
    if (!d.matched && cam.valid && d.to_preproj.valid)
    {
        const Vec3d w =
            WorldFromView(cam.cur, {d.to_preproj.view_x, d.to_preproj.view_y, d.to_preproj.view_z});
        return ProjectViewPoint(ViewFromWorld(cam.interp, w), cam.interp.focal, cam.interp.cx,
                                cam.interp.cy, out_x, out_y, out_depth);
    }
    return false;
}

bool EvaluateAnchorPoint(const FieldMotion::MotionDelta& d, float alpha,
                         const CameraPairContext& cam, float& out_x, float& out_y,
                         float& out_depth) noexcept
{
    if (!d.has_world_anchor || !cam.valid)
    {
        return false;
    }
    const auto t = static_cast<double>(alpha);
    const Vec3d wi{d.anchor_from_wx + ((d.anchor_to_wx - d.anchor_from_wx) * t),
                   d.anchor_from_wy + ((d.anchor_to_wy - d.anchor_from_wy) * t),
                   d.anchor_from_wz + ((d.anchor_to_wz - d.anchor_from_wz) * t)};
    const Vec3d wt{d.anchor_to_wx, d.anchor_to_wy, d.anchor_to_wz};
    float ix = 0.0F;
    float iy = 0.0F;
    float iz = 0.0F;
    float tx = 0.0F;
    float ty = 0.0F;
    float tz = 0.0F;
    if (!ProjectViewPoint(ViewFromWorld(cam.interp, wi), cam.interp.focal, cam.interp.cx,
                          cam.interp.cy, ix, iy, iz) ||
        !ProjectViewPoint(ViewFromWorld(cam.cur, wt), cam.cur.focal, cam.cur.cx, cam.cur.cy, tx, ty,
                          tz))
    {
        return false;
    }
    constexpr float kSubpixelQuant = 16.0F;
    out_depth = iz;
    out_x = d.to_x + (std::round((ix - tx) * kSubpixelQuant) / kSubpixelQuant);
    out_y = d.to_y + (std::round((iy - ty) * kSubpixelQuant) / kSubpixelQuant);
    return true;
}

bool EvaluateMotionPoint(const FieldMotion::MotionDelta& d, float alpha,
                         const CameraPairContext& cam, float& out_x, float& out_y,
                         float& out_depth) noexcept
{
    if (d.is_overlay)
    {
        return false;
    }
    if (EvaluateAnchorPoint(d, alpha, cam, out_x, out_y, out_depth))
    {
        out_depth = d.to_depth < -1.0F ? -out_depth : d.to_depth;
        return true;
    }
    if (EvaluatePreProjPoint(d, alpha, cam, out_x, out_y, out_depth))
    {
        return true;
    }
    if (!d.matched)
    {
        return false;
    }
    out_x = d.from_x + ((d.to_x - d.from_x) * alpha);
    out_y = d.from_y + ((d.to_y - d.from_y) * alpha);
    out_depth = (d.from_depth > 0.0F && d.to_depth > 0.0F)
                    ? (d.from_depth + ((d.to_depth - d.from_depth) * alpha))
                    : std::min(-1.0F, d.to_depth);
    return true;
}

FieldMotion::MotionDelta MakeMatchedDelta(const GPUVertex& origin,
                                          const FieldMotion::PreProjVertex& origin_pre,
                                          const GPUVertex& current,
                                          const FieldMotion::PreProjVertex& current_pre,
                                          bool has_sub, bool has_persp) noexcept
{
    return FieldMotion::MotionDelta{
        .from_x = has_sub ? origin.projected.x : static_cast<float>(origin.x),
        .from_y = has_sub ? origin.projected.y : static_cast<float>(origin.y),
        .from_depth = has_persp ? origin.projected.depth : 0.0F,
        .to_x = has_sub ? current.projected.x : static_cast<float>(current.x),
        .to_y = has_sub ? current.projected.y : static_cast<float>(current.y),
        .to_depth = has_persp ? current.projected.depth : 0.0F,
        .from_preproj = origin_pre,
        .to_preproj = current_pre,
        .matched = true,
    };
}

FieldMotion::MotionDelta MakeStaticDelta(const GPUVertex& source,
                                         const FieldMotion::PreProjVertex& preproj,
                                         bool is_overlay) noexcept
{
    const bool has_sub = source.projected.depth != 0.0F;
    const bool has_depth = source.projected.depth > 0.0F || source.projected.depth < -1.0F;
    const float px = has_sub ? source.projected.x : static_cast<float>(source.x);
    const float py = has_sub ? source.projected.y : static_cast<float>(source.y);
    const float depth = has_depth ? source.projected.depth : 0.0F;
    return FieldMotion::MotionDelta{
        .from_x = px,
        .from_y = py,
        .from_depth = depth,
        .to_x = px,
        .to_y = py,
        .to_depth = depth,
        .from_preproj = is_overlay ? FieldMotion::PreProjVertex{} : preproj,
        .to_preproj = is_overlay ? FieldMotion::PreProjVertex{} : preproj,
        .is_overlay = is_overlay,
        .matched = false,
    };
}

// Ties must round in the same direction across x=0 in the widescreen playfield.
std::int16_t SnapMotionPixel(float value) noexcept
{
    return static_cast<std::int16_t>(std::floor(value + 0.5F));
}

std::int16_t MidpointCoord(std::int16_t from, std::int16_t to, bool snap) noexcept
{
    return static_cast<std::int16_t>(snap ? 2 * std::midpoint(from, to) : from + to);
}

// The lighting and reveal masks use integer XY at logical resolution.
// Keep both representations on one camera pose, with depth even at 1x.
void StoreMotionPoint(GPUVertex& vertex, const GPUVertex& current, float x, float y, float depth,
                      bool snap, float units) noexcept
{
    const auto pixel = [&](float v, float projected, std::int16_t original)
    {
        // A stationary plane keeps the GTE's integer rounding through a camera round trip.
        constexpr float kProjectionTolerance = 1.0F / 1024.0F;
        if (current.projected.depth > 0.0F && std::abs(v - projected) < kProjectionTolerance)
        {
            return static_cast<std::int16_t>(units * static_cast<float>(original));
        }
        return snap ? static_cast<std::int16_t>(units * static_cast<float>(SnapMotionPixel(v)))
                    : SnapMotionPixel(v * units);
    };
    vertex.x = pixel(x, current.projected.x, current.x);
    vertex.y = pixel(y, current.projected.y, current.y);
    vertex.projected = {x * units, y * units,
                        depth > 0.0F || depth < -1.0F ? depth : (snap ? 0.0F : -1.0F)};
}

void ApplyFallbackMidpoint(GPUVertex& vertex, const GPUVertex& origin, const GPUVertex& current,
                           bool snap, bool has_sub, bool has_persp) noexcept
{
    const auto& a = origin.projected;
    const auto& b = current.projected;
    vertex.x = MidpointCoord(origin.x, current.x, snap);
    vertex.y = MidpointCoord(origin.y, current.y, snap);
    if (!has_sub)
    {
        vertex.projected = {};
        return;
    }
    const float depth = has_persp ? std::midpoint(a.depth, b.depth) : -1.0F;
    vertex.projected = ProjectedPoint{a.x + b.x, a.y + b.y, depth};
}

bool DidMidpointMove(const GPUVertex& vertex, const GPUVertex& origin, const GPUVertex& current,
                     bool has_sub) noexcept
{
    const bool proj_moved = has_sub && (origin.projected.x != current.projected.x ||
                                        origin.projected.y != current.projected.y);
    const bool mid_moved = vertex.x != 2 * origin.x || vertex.y != 2 * origin.y;
    const bool pos_moved = origin.x != current.x || origin.y != current.y;
    return proj_moved || mid_moved || pos_moved;
}

bool WriteMidpointVertex(FieldMotion& motion, std::size_t index, const GPUVertex& origin,
                         const FieldMotion::PreProjVertex& origin_pre, const GPUVertex& current,
                         const FieldMotion::PreProjVertex& current_pre, bool corner_matched,
                         bool snap, bool record_frac, const CameraPairContext& cam) noexcept
{
    auto& vertex = motion.vertices[index];
    const bool has_persp = origin.projected.depth > 0.0F && current.projected.depth > 0.0F;
    const bool has_sub = origin.projected.depth != 0.0F && current.projected.depth != 0.0F;
    const FieldMotion::MotionDelta delta =
        corner_matched
            ? MakeMatchedDelta(origin, origin_pre, current, current_pre, has_sub, has_persp)
            : MakeStaticDelta(current, current_pre, false);
    const bool use_preproj = cam.valid || (delta.from_preproj.valid && delta.to_preproj.valid);
    float mx = 0.0F;
    float my = 0.0F;
    float mz = -1.0F;
    if (use_preproj && EvaluatePreProjPoint(delta, kMidpointAlpha, cam, mx, my, mz))
    {
        StoreMotionPoint(vertex, current, mx, my, mz, snap, kHalfPixelScale);
    }
    else if (corner_matched)
    {
        ApplyFallbackMidpoint(vertex, origin, current, snap, has_sub, has_persp);
    }
    if (record_frac && index < motion.batch_deltas.size())
    {
        motion.batch_deltas[index] = delta;
    }
    return corner_matched && DidMidpointMove(vertex, origin, current, has_sub);
}

void SetFieldMidpoint(FieldMotion& motion, std::span<const GPUVertex> origin,
                      std::span<const FieldMotion::PreProjVertex> origin_pre,
                      std::span<const GPUVertex> current,
                      std::span<const FieldMotion::PreProjVertex> current_pre,
                      std::span<const bool> corner_matched = {})
{
    // Use one rounding rule for every shared edge. At 1x stay on the pixel grid
    // to avoid filtering sprites. Scaled targets can represent half pixels.
    const bool snap = motion.scale == 1U;
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    const auto& cam = GetCachedMidpointCamera(motion);
    const std::size_t base = ActiveGPU().batch.vertex_count;
    bool moved = false;
    for (std::size_t i = 0; i < origin.size(); ++i)
    {
        const bool is_matched = i < corner_matched.size() ? corner_matched[i] : true;
        moved |= WriteMidpointVertex(motion, base + i, origin[i], origin_pre[i], current[i],
                                     current_pre[i], is_matched, snap, record_frac, cam);
    }
    if (moved)
    {
        ++motion.moved;
    }
}

int SurfaceTravel(std::span<const GPUVertex> a, std::span<const GPUVertex> b)
{
    int distance = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        distance = std::max({distance, std::abs(a[i].x - b[i].x), std::abs(a[i].y - b[i].y)});
    }
    return distance;
}

FieldMotion::Surface* FindPreviousSurface(FieldMotion::Page& previous, std::size_t bucket,
                                          std::uint32_t key, std::span<const GPUVertex> points,
                                          std::span<const GPUVertex> ref_points, bool predicted,
                                          bool camera_rotating, int travel_boost)
{
    FieldMotion::Surface* match = nullptr;
    constexpr int kNoMatch = std::numeric_limits<int>::max();
    int nearest = kNoMatch;
    int next = kNoMatch;
    const int match_boost = predicted ? 0 : travel_boost;
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        if (surface.matched || surface.name != 0U || surface.key != key ||
            !SameSurface(surface.Points(), ref_points, camera_rotating, match_boost))
        {
            continue;
        }
        const int distance = SurfaceTravel(surface.Points(), ref_points);
        if (distance < nearest)
        {
            next = nearest;
            nearest = distance;
            match = &surface;
        }
        else
        {
            next = std::min(next, distance);
        }
    }
    // Holding one repeated terrain tile still opens cracks as its neighbors scroll.
    // Resolve duplicates only when the nearest match is clearly closer than the runner-up.
    constexpr int kDisambigNum = 3;
    constexpr int kDisambigDen = 2;
    if (next != kNoMatch &&
        ((!predicted && AxisAligned(points)) || kDisambigNum * nearest >= kDisambigDen * next))
    {
        return nullptr;
    }
    return match;
}

bool IsNamedSurfaceCandidate(const FieldMotion::Surface& surface,
                             const FieldMotion::Surface& current,
                             std::span<const GPUVertex> ref_pts, int travel_boost,
                             int& out_distance)
{
    constexpr int kBaseNamedTravel = 28;
    const int max_named_travel =
        UltrawideMotionTravelLimit(kBaseNamedTravel) + std::max(0, travel_boost);
    if (surface.matched || surface.name != current.name || surface.count != current.count ||
        surface.key != current.key)
    {
        return false;
    }
    const auto prev_pts = surface.Points();
    if (!SameSurfaceUvAndTwin(prev_pts, ref_pts))
    {
        return false;
    }
    out_distance = SurfaceTravel(prev_pts, ref_pts);
    return out_distance <= max_named_travel;
}

FieldMotion::Surface* FindNamedSurface(FieldMotion::Page& previous, std::size_t bucket,
                                       const FieldMotion::Surface& current,
                                       std::span<const GPUVertex> ref_pts, int travel_boost)
{
    constexpr int kNoMatch = std::numeric_limits<int>::max();
    constexpr int kDisambigNum = 3;
    constexpr int kDisambigDen = 2;
    FieldMotion::Surface* nearest_match = nullptr;
    int nearest = kNoMatch;
    int next = kNoMatch;
    auto index = previous.heads[bucket];
    while (index != 0U)
    {
        auto& surface = previous.surfaces[index - 1U];
        index = surface.next;
        int distance = 0;
        if (!IsNamedSurfaceCandidate(surface, current, ref_pts, travel_boost, distance))
        {
            continue;
        }
        if (surface.part == current.part)
        {
            return &surface;
        }
        if (distance < nearest)
        {
            next = nearest;
            nearest = distance;
            nearest_match = &surface;
        }
        else
        {
            next = std::min(next, distance);
        }
    }
    return (next != kNoMatch && kDisambigNum * nearest >= kDisambigDen * next) ? nullptr
                                                                               : nearest_match;
}

void BindWorldAnchor(FieldMotion::MotionDelta& delta, const FieldMotion::Anchor& prev_anchor,
                     const psx::PrimitiveOwner& cur_owner) noexcept
{
    delta.anchor_from_wx = prev_anchor.world_x;
    delta.anchor_from_wy = prev_anchor.world_y;
    delta.anchor_from_wz = prev_anchor.world_z;
    delta.anchor_to_wx = cur_owner.world_x;
    delta.anchor_to_wy = cur_owner.world_y;
    delta.anchor_to_wz = cur_owner.world_z;
    delta.has_world_anchor = prev_anchor.has_world_pos && cur_owner.has_world_pos;
}

void ShiftAnchoredMotionVertex(FieldMotion& motion, std::size_t idx, float raw_dx, float raw_dy,
                               int dx, int dy, float shift_x, float shift_y, bool snap,
                               bool record_frac, const FieldMotion::Anchor& prev_anchor,
                               const psx::PrimitiveOwner& cur_owner) noexcept
{
    auto& vertex = motion.vertices[idx];
    if (!snap && vertex.projected.depth == 0.0F)
    {
        vertex.projected = {static_cast<float>(vertex.x), static_cast<float>(vertex.y), -1.0F};
    }
    // A stitched sprite uses projected edges even at logical resolution.
    vertex.projected.x -= snap ? static_cast<float>(dx) : shift_x;
    vertex.projected.y -= snap ? static_cast<float>(dy) : shift_y;
    vertex.x = static_cast<std::int16_t>(vertex.x - dx);
    vertex.y = static_cast<std::int16_t>(vertex.y - dy);
    if (record_frac && idx < motion.batch_deltas.size())
    {
        auto& delta = motion.batch_deltas[idx];
        delta.from_x = delta.to_x - raw_dx;
        delta.from_y = delta.to_y - raw_dy;
        delta.from_depth = delta.to_depth;
        delta.matched = true;
        BindWorldAnchor(delta, prev_anchor, cur_owner);
    }
}

void TrackAnchoredVertices(FieldMotion& motion, std::size_t count)
{
    constexpr float kAnchorMoveEps = 0.001F;
    const auto& owner = motion.owner;
    const float cur_x = static_cast<float>(owner.anchor_x) + owner.sub_x;
    const float cur_y = static_cast<float>(owner.anchor_y) + owner.sub_y;
    const FieldMotion::Anchor current{
        owner.name, cur_x, cur_y, owner.world_x, owner.world_y, owner.world_z, owner.has_world_pos};
    const auto named = [&owner](const FieldMotion::Anchor& anchor)
    { return anchor.name == owner.name; };
    if (std::ranges::none_of(motion.current.anchors, named))
    {
        motion.current.anchors.push_back(current);
    }
    ++motion.tracked;
    if (!motion.rendering)
    {
        return;
    }
    const auto& cam = GetCachedMidpointCamera(motion);
    const auto previous = std::ranges::find_if(motion.previous.anchors, named);
    const bool matched = previous != motion.previous.anchors.end();
    if (!matched && !(cam.camera_rotating && owner.has_world_pos))
    {
        return;
    }
    // A newly visible billboard has no earlier cel. Its world position still defines
    // a rigid camera arc for every part of the sprite, including the painted shadow.
    const auto& origin = matched ? *previous : current;
    motion.matched += static_cast<std::size_t>(matched);
    const float raw_dx = cur_x - origin.x;
    const float raw_dy = cur_y - origin.y;
    const bool world_moved =
        origin.has_world_pos && owner.has_world_pos &&
        (cam.camera_rotating || std::fabs(owner.world_x - origin.world_x) > kAnchorMoveEps ||
         std::fabs(owner.world_y - origin.world_y) > kAnchorMoveEps ||
         std::fabs(owner.world_z - origin.world_z) > kAnchorMoveEps);
    if (!world_moved && std::fabs(raw_dx) <= kAnchorMoveEps && std::fabs(raw_dy) <= kAnchorMoveEps)
    {
        return;
    }
    ++motion.moved;
    const std::size_t base = ActiveGPU().batch.vertex_count;
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    const bool snap = motion.scale == 1U;
    float shift_x = raw_dx;
    float shift_y = raw_dy;
    float depth = 0.0F;
    FieldMotion::MotionDelta anchor{.to_x = cur_x, .to_y = cur_y};
    BindWorldAnchor(anchor, origin, owner);
    float mx = 0.0F;
    float my = 0.0F;
    if (EvaluateAnchorPoint(anchor, kMidpointAlpha, cam, mx, my, depth))
    {
        shift_x = (cur_x - mx) * kHalfPixelScale;
        shift_y = (cur_y - my) * kHalfPixelScale;
    }
    const int unit = snap ? 2 : 1;
    const int dx = static_cast<int>(std::lround(shift_x)) / unit * unit;
    const int dy = static_cast<int>(std::lround(shift_y)) / unit * unit;
    for (std::size_t i = 0; i < count; ++i)
    {
        auto& z = motion.vertices[base + i].projected.depth;
        if (z < -1.0F && depth > 1.0F)
        {
            z = -depth;
        }
        ShiftAnchoredMotionVertex(motion, base + i, raw_dx, raw_dy, dx, dy, shift_x, shift_y, snap,
                                  record_frac, origin, owner);
    }
}

struct CornerRef
{
    const GPUVertex* vertex = nullptr;
    const FieldMotion::PreProjVertex* preproj = nullptr;
};

std::size_t BucketIndex(std::uint64_t key, std::size_t count) noexcept
{
    return static_cast<std::size_t>(((key * 0x9E3779B97F4A7C15ULL) >> 53U) & (count - 1U));
}

CornerRef PreviousCorner(const FieldMotion::Page& page, std::uint64_t key, std::uint32_t space)
{
    if (page.corner_heads.empty())
    {
        return {};
    }
    auto index = page.corner_heads[BucketIndex(key, page.corner_heads.size())];
    while (index != 0U)
    {
        const auto& corner = page.corners[index - 1U];
        if (corner.key == key && corner.space == space)
        {
            const auto& surf = page.surfaces[corner.surface];
            return {&surf.vertices[corner.index], &surf.preproj[corner.index]};
        }
        index = corner.next;
    }
    return {};
}

bool TrackCorners(FieldMotion& motion, std::span<const GPUVertex> points,
                  std::span<const FieldMotion::PreProjVertex> preproj)
{
    std::array<GPUVertex, kQuadVertices> origin{};
    std::array<FieldMotion::PreProjVertex, kQuadVertices> origin_pre{};
    std::array<bool, kQuadVertices> corner_matched{};
    auto& page = motion.current;
    const auto model = static_cast<std::uint32_t>(motion.owner.name >> kModelOwnerShift);
    bool all_matched = true;
    for (unsigned i = 0; i < points.size(); ++i)
    {
        const auto space = (motion.sources[i] & psx::kFieldCoordinateTag) != 0U ? 0U : model;
        const auto key = motion.sources[i] ^ space;
        auto& head = page.corner_heads[BucketIndex(key, page.corner_heads.size())];
        page.corners.push_back({key, head, page.surfaces.size() - 1U, i, space});
        head = page.corners.size();
        const CornerRef previous = PreviousCorner(motion.previous, key, space);
        if (previous.vertex != nullptr)
        {
            origin[i] = *previous.vertex;
            origin_pre[i] = *previous.preproj;
            corner_matched[i] = true;
        }
        else
        {
            origin[i] = points[i];
            origin_pre[i] = preproj[i];
            corner_matched[i] = false;
            all_matched = false;
        }
    }
    if (motion.rendering)
    {
        SetFieldMidpoint(motion, std::span{origin}.first(points.size()),
                         std::span{origin_pre}.first(points.size()), points, preproj,
                         std::span{corner_matched}.first(points.size()));
    }
    return all_matched;
}

std::uint32_t ComputeSurfaceKey(const GPUVertex& first) noexcept
{
    constexpr auto kProjectionFlags =
        kTpageTileSeamBit | kTpageSpriteQuadBit | kTpageSpriteQuadFlipUBit;
    const auto page = static_cast<std::uint32_t>(first.tpage & ~kProjectionFlags);
    constexpr auto kFlatSurface = static_cast<std::uint32_t>(kTpageNoTextureBit) << kHalfWordShift;
    return (first.tpage & kTpageNoTextureBit) != 0U
               ? kFlatSurface | (static_cast<std::uint32_t>(first.r) << kHalfWordShift) |
                     (static_cast<std::uint32_t>(first.g) << kByteShift) | first.b
               : (page << kHalfWordShift) | first.clut;
}

void TrackFieldSurface(FieldMotion& motion, std::span<const GPUVertex> points)
{
    const auto& first = points.front();
    const std::uint32_t key = ComputeSurfaceKey(first);
    // Only the low UV bytes are common to both normal and seam-corrected tiles.
    // The full surface comparison below still rejects collisions.
    const std::uint32_t uv = (static_cast<std::uint32_t>(first.u) & kByteMask) |
                             ((static_cast<std::uint32_t>(first.v) & kByteMask) << kByteShift);
    const std::uint64_t name = motion.owner.name;
    const std::uint32_t part = motion.owner_part++;
    const auto bucket = BucketIndex(name != 0U ? name : static_cast<std::uint64_t>(key ^ uv),
                                    motion.current.heads.size());
    auto& head = motion.current.heads[bucket];
    auto& surface = motion.current.surfaces.emplace_back(
        FieldMotion::Surface{{}, {}, key, head, points.size(), name, part});
    std::ranges::copy(points, surface.vertices.begin());
    const auto cur_pre = std::span{motion.pending_preproj}.first(points.size());
    std::ranges::copy(cur_pre, surface.preproj.begin());
    head = motion.current.surfaces.size();
    ++motion.current.remaining;
    ++motion.tracked;
    const bool shared = motion.sources.front() != 0;
    const bool all_matched = shared ? TrackCorners(motion, points, cur_pre) : false;
    if (!motion.rendering)
    {
        return;
    }
    const auto& cam = GetCachedMidpointCamera(motion);
    const bool camera_rotating = cam.camera_rotating;
    const PredictedSurface pred = PredictPreviousSurface(cam, points, cur_pre);
    const int travel_boost = cam.travel_boost;
    FieldMotion::Surface* match = nullptr;
    if (name != 0U)
    {
        if (pred.valid)
        {
            match = FindNamedSurface(motion.previous, bucket, surface, pred.Points(), 0);
        }
        if (match == nullptr)
        {
            match = FindNamedSurface(motion.previous, bucket, surface, points, travel_boost);
        }
    }
    else
    {
        if (pred.valid)
        {
            match = FindPreviousSurface(motion.previous, bucket, key, points, pred.Points(), true,
                                        camera_rotating, 0);
        }
        if (match == nullptr)
        {
            match = FindPreviousSurface(motion.previous, bucket, key, points, points, false,
                                        camera_rotating, travel_boost);
        }
    }
    if (match == nullptr)
    {
        if (shared && all_matched)
        {
            ++motion.matched;
        }
        return;
    }
    ++motion.matched;
    if (!shared)
    {
        SetFieldMidpoint(motion, match->Points(), std::span{match->preproj}.first(match->count),
                         points, cur_pre);
    }
    match->matched = true;
    --motion.previous.remaining;
}

void AppendHalfPixelVertices(FieldMotion& motion, std::span<const GPUVertex> verts, bool is_overlay,
                             bool allow_reproj)
{
    const bool record_frac = motion.fractional.valid && FractionalModeActive();
    const bool snap = motion.scale == 1U;
    const auto& cam = GetCachedMidpointCamera(motion);
    // Signed 11-bit positions fit in half-pixel units. Matched vertices overwrite their
    // slot later; unmatched 3D world vertices with pre-projection data reproject to cam.interp.
    for (std::size_t i = 0; i < verts.size(); ++i)
    {
        const auto& source = verts[i];
        auto& vertex = motion.vertices.emplace_back(source);
        const auto pre = allow_reproj && i < motion.pending_preproj.size()
                             ? motion.pending_preproj[i]
                             : FieldMotion::PreProjVertex{};
        const FieldMotion::MotionDelta static_delta = MakeStaticDelta(source, pre, is_overlay);
        float mx = 0.0F;
        float my = 0.0F;
        float mz = -1.0F;
        if (allow_reproj && cam.valid && pre.valid &&
            EvaluatePreProjPoint(static_delta, kMidpointAlpha, cam, mx, my, mz))
        {
            StoreMotionPoint(vertex, source, mx, my, mz, snap, kHalfPixelScale);
        }
        else
        {
            vertex.projected.x *= 2;
            vertex.projected.y *= 2;
            vertex.x = static_cast<std::int16_t>(vertex.x * 2);
            vertex.y = static_cast<std::int16_t>(vertex.y * 2);
        }
        if (record_frac)
        {
            motion.batch_deltas.push_back(static_delta);
        }
    }
}

bool StageMotionSlice(const GPUVertex* verts, std::size_t vert_count, const std::uint16_t* indices,
                      std::size_t idx_count, Uint32& out_vtx_xfer, Uint32& out_idx_xfer,
                      Uint32& out_vbuf_off, Uint32& out_ibuf_off, Uint32& out_vtx_bytes,
                      Uint32& out_idx_bytes, bool& out_vbuf_cycle, bool& out_ibuf_cycle)
{
    constexpr Uint32 kAlign = 16U;
    GPUContext& gpu = ActiveGPU();
    const auto vtx_bytes64 = static_cast<std::uint64_t>(vert_count) * sizeof(GPUVertex);
    const auto idx_bytes64 = static_cast<std::uint64_t>(idx_count) * sizeof(std::uint16_t);
    const std::uint64_t vtx_aligned64 =
        (vtx_bytes64 + kAlign - 1U) & ~static_cast<std::uint64_t>(kAlign - 1U);
    const std::uint64_t total_bytes64 =
        idx_bytes64 > 0U ? (vtx_aligned64 + idx_bytes64) : vtx_bytes64;
    if (vtx_bytes64 == 0U || vtx_bytes64 > kVbufRingBytes || idx_bytes64 > kIbufRingBytes ||
        total_bytes64 > kVtxTransferRingBytes)
    {
        return false;
    }
    out_vtx_bytes = static_cast<Uint32>(vtx_bytes64);
    out_idx_bytes = static_cast<Uint32>(idx_bytes64);
    const auto vtx_aligned = static_cast<Uint32>(vtx_aligned64);
    const auto total_bytes = static_cast<Uint32>(total_bytes64);
    bool xfer_cycle = true;
    AllocGPURingSlot(total_bytes, kVtxTransferRingBytes, gpu.res.vtx_transfer_used,
                     gpu.res.vtx_transfer_cycle, out_vtx_xfer, xfer_cycle);
    out_idx_xfer = out_vtx_xfer + vtx_aligned;
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out_vtx_xfer, verts, out_vtx_bytes);
    if (out_idx_bytes > 0U && indices != nullptr)
    {
        std::memcpy(mapped + out_idx_xfer, indices, out_idx_bytes);
    }
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());
    AllocGPURingSlot(out_vtx_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle,
                     out_vbuf_off, out_vbuf_cycle);
    if (out_idx_bytes > 0U)
    {
        AllocGPURingSlot(out_idx_bytes, kIbufRingBytes, gpu.res.ibuf_used, gpu.res.ibuf_cycle,
                         out_ibuf_off, out_ibuf_cycle);
    }
    return true;
}

bool StageMotionVertexSlice(Uint32& out_xfer_off, Uint32& out_vbuf_off, Uint32& out_bytes,
                            bool& out_vbuf_cycle)
{
    GPUContext& gpu = ActiveGPU();
    out_bytes = static_cast<Uint32>(gpu.motion_state.motion.vertices.size() * sizeof(GPUVertex));
    bool xfer_cycle = true;
    AllocGPURingSlot(out_bytes, kVtxTransferRingBytes, gpu.res.vtx_transfer_used,
                     gpu.res.vtx_transfer_cycle, out_xfer_off, xfer_cycle);
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get(), xfer_cycle));
    if (mapped == nullptr)
    {
        return false;
    }
    std::memcpy(mapped + out_xfer_off, gpu.motion_state.motion.vertices.data(), out_bytes);
    SDL_UnmapGPUTransferBuffer(gpu.res.device.get(), gpu.res.vtx_transfer.Get());
    AllocGPURingSlot(out_bytes, kVbufRingBytes, gpu.res.vbuf_used, gpu.res.vbuf_cycle, out_vbuf_off,
                     out_vbuf_cycle);
    return true;
}

// The canonical passes have already consumed the original geometry. Sub-allocate just the vertex
// slice for this extra pass and reuse the indices, texture samples and ordering of the batch.
void UploadFieldMidpointPass(SDL_GPUCommandBuffer* cmd, Uint32 xfer_off, Uint32 vbuf_off,
                             Uint32 bytes, bool vbuf_cycle, bool needs_dst, int extra,
                             const SDL_Rect& clip, int units_per_pixel)
{
    auto& gpu = ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    SDL_Rect dst_rect{};
    if (needs_dst)
    {
        dst_rect = ScaleRect(VerticesBoundsInClip(motion.vertices.data(), motion.vertices.size(),
                                                  extra, clip, units_per_pixel),
                             motion.scale);
        PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                          motion.msaa_dst.Get(), motion.width * motion.scale,
                          static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                          motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    }
    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return;
    }
    const SDL_GPUTransferBufferLocation src{gpu.res.vtx_transfer.Get(), xfer_off};
    const SDL_GPUBufferRegion dst{gpu.res.vbuf.Get(), vbuf_off, bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &src, &dst, vbuf_cycle);
    if (dst_src != nullptr)
    {
        CopyTextureRegion(copy.Get(), dst_src, dst_copy, dst_rect);
    }
}

struct StagedMotionSlice
{
    Uint32 vtx_xfer = 0U;
    Uint32 idx_xfer = 0U;
    Uint32 vbuf_off = 0U;
    Uint32 ibuf_off = 0U;
    Uint32 vtx_bytes = 0U;
    Uint32 idx_bytes = 0U;
    bool vbuf_cycle = true;
    bool ibuf_cycle = true;
};

struct ScopedBatchState
{
    explicit ScopedBatchState(GPUContext& ctx) noexcept
        : gpu(ctx), scissor(ctx.batch.scissor), idx_count(ctx.batch.index_count),
          vtx_count(ctx.batch.vertex_count), clip(ctx.batch.clip_to_viewport),
          off_x(ctx.draw_offset_x), off_y(ctx.draw_offset_y), set_mask(ctx.set_mask),
          check_mask(ctx.check_mask), layer(ctx.present.scene_layer),
          ibuf_off(ctx.res.batch_ibuf_offset)
    {
        gpu.batch.use_run_spans = true;
    }

    ScopedBatchState(const ScopedBatchState&) = delete;
    ScopedBatchState& operator=(const ScopedBatchState&) = delete;
    ScopedBatchState(ScopedBatchState&&) = delete;
    ScopedBatchState& operator=(ScopedBatchState&&) = delete;

    ~ScopedBatchState() noexcept
    {
        gpu.batch.use_run_spans = false;
        gpu.batch.active_runs_override = {};
        gpu.batch.active_tex_runs_override = {};
        gpu.batch.active_actor_runs_override = {};
        gpu.batch.scissor = scissor;
        gpu.batch.index_count = idx_count;
        gpu.batch.vertex_count = vtx_count;
        gpu.batch.clip_to_viewport = clip;
        gpu.draw_offset_x = off_x;
        gpu.draw_offset_y = off_y;
        gpu.set_mask = set_mask;
        gpu.check_mask = check_mask;
        gpu.present.scene_layer = layer;
        gpu.res.batch_ibuf_offset = ibuf_off;
    }

    GPUContext& gpu;
    SDL_Rect scissor;
    std::size_t idx_count;
    std::size_t vtx_count;
    bool clip;
    int off_x;
    int off_y;
    bool set_mask;
    bool check_mask;
    psx::SceneLayer layer;
    std::uint32_t ibuf_off;
};

void AppendFractionalPools(const GPUContext& gpu, FieldMotion& motion, bool draw_upscaled)
{
    auto& frac = motion.fractional;
    const auto vcount = static_cast<std::ptrdiff_t>(gpu.batch.vertex_count);
    const auto icount = static_cast<std::ptrdiff_t>(gpu.batch.index_count);
    frac.runs.insert(frac.runs.end(), gpu.batch.batch_runs.begin(), gpu.batch.batch_runs.end());
    if (draw_upscaled)
    {
        frac.tex_runs.insert(frac.tex_runs.end(), gpu.batch.batch_tex_runs.begin(),
                             gpu.batch.batch_tex_runs.end());
    }
    frac.battle_actor_runs.insert(frac.battle_actor_runs.end(), gpu.batch.battle_actor_runs.begin(),
                                  gpu.batch.battle_actor_runs.end());
    frac.vertices.insert(frac.vertices.end(), gpu.batch.vertices.begin(),
                         gpu.batch.vertices.begin() + vcount);
    frac.deltas.insert(frac.deltas.end(), motion.batch_deltas.begin(), motion.batch_deltas.end());
    frac.indices.insert(frac.indices.end(), gpu.batch.indices.begin(),
                        gpu.batch.indices.begin() + icount);
}

void RecordFractionalBatch(const GPUContext& gpu, FieldMotion& motion, bool needs_dst,
                           bool draw_upscaled)
{
    if (!motion.fractional.valid || !FractionalModeActive())
    {
        return;
    }
    if (motion.batch_deltas.size() != gpu.batch.vertex_count)
    {
        motion.fractional.valid = false;
        return;
    }
    constexpr std::size_t kMaxFractionalVertices = 262144U;
    auto& frac = motion.fractional;
    if (frac.vertices.size() + gpu.batch.vertex_count > kMaxFractionalVertices)
    {
        frac.valid = false;
        return;
    }
    const FieldMotion::MotionBatch batch{
        .first_vertex = frac.vertices.size(),
        .vertex_count = gpu.batch.vertex_count,
        .first_index = frac.indices.size(),
        .index_count = gpu.batch.index_count,
        .first_run = frac.runs.size(),
        .run_count = gpu.batch.batch_runs.size(),
        .first_tex_run = frac.tex_runs.size(),
        .tex_run_count = draw_upscaled ? gpu.batch.batch_tex_runs.size() : 0U,
        .first_actor_run = frac.battle_actor_runs.size(),
        .actor_run_count = gpu.batch.battle_actor_runs.size(),
        .scissor = gpu.batch.scissor,
        .draw_offset_x = gpu.draw_offset_x,
        .draw_offset_y = gpu.draw_offset_y,
        .scene_layer = gpu.present.scene_layer,
        .needs_dst = needs_dst,
        .use_upscaled = draw_upscaled,
        .clip_to_viewport = gpu.batch.clip_to_viewport,
        .set_mask = gpu.set_mask,
        .check_mask = gpu.check_mask,
    };
    AppendFractionalPools(gpu, motion, draw_upscaled);
    frac.has_light_mask =
        frac.has_light_mask || gpu.present.scene_layer != psx::SceneLayer::Inactive;
    frac.batches.push_back(batch);
}

bool MotionTargetReady(const GPUContext& gpu) noexcept
{
    constexpr std::size_t kMatchesPerMiss = 3U;
    const unsigned scale =
        WidePresentActive() ? gpu.targets.wide_target_scale : ActiveRenderScale();
    const auto& motion = gpu.motion_state.motion;
    const auto& cam = GetCachedMidpointCamera(motion);
    const bool camera_reproj = cam.valid && (cam.camera_rotating || motion.fractional.valid);
    const std::size_t misses = motion.tracked - motion.matched;
    const bool match_ok =
        camera_reproj
            ? (motion.matched > 0U && motion.matched * kMatchesPerMiss >= misses &&
               motion.matched * kMatchesPerMiss >= motion.previous.remaining)
            : (motion.matched > 0U &&
               (motion.matched >= misses * kMatchesPerMiss || motion.matched * 2U >= misses) &&
               motion.matched >= motion.previous.remaining);
    const bool size_ok = motion.scale == scale && std::cmp_equal(motion.width, WideLogicalWidth());
    const bool display_ok = !gpu.present.debug_show_vram && !gpu.display_rgb24 && gpu.disp_on &&
                            IsWidescreenScene() && motion.target;
    const bool target_ready = FractionalModeActive() || motion.target_is_midpoint;
    return motion.rendering && target_ready && motion.moved != 0U && match_ok && size_ok &&
           display_ok;
}

bool ResolveFractionalAlpha(const GPUContext& gpu, int mode, std::uint64_t dt,
                            float& out_alpha) noexcept
{
    const auto& motion = gpu.motion_state.motion;
    if (mode == static_cast<int>(MotionInterpolationMode::Standard) || !motion.fractional_present)
    {
        out_alpha = kMidpointAlpha;
        return dt == 2U;
    }
    if (dt == 0U)
    {
        return false;
    }
    const std::uint64_t stride = std::max<std::uint64_t>(2U, motion.last_draw_stride);
    const std::uint64_t max_dt = (stride * 5U) / 2U;
    if (dt > max_dt)
    {
        return false;
    }
    const float va = core::Clamp(motion.pending_alpha, 0.0F, 1.0F);
    const float raw =
        std::clamp((static_cast<float>(dt - 1U) + va) / static_cast<float>(stride), 0.0F, 1.0F);
    constexpr float kSkipMinAlpha = 0.005F;
    constexpr float kMaxAlpha = 0.999F;
    const bool has_frac = motion.fractional.valid &&
                          motion.fractional.tex_cache_gen == gpu.tex_cache.tex_scale_generation;
    if (!has_frac)
    {
        const bool has_rendered = motion.target_is_midpoint || motion.rendered_alpha >= 0.0F;
        if (!has_rendered || raw < kSkipMinAlpha)
        {
            return false;
        }
        const float clamped = std::min(raw, kMaxAlpha);
        constexpr float kMidEps = 0.05F;
        if (std::fabs(clamped - kMidpointAlpha) > kMidEps)
        {
            return false;
        }
        out_alpha = kMidpointAlpha;
        return true;
    }
    out_alpha = core::Clamp(raw, 0.0F, kMaxAlpha);
    return true;
}

void InterpolateSingleVertex(GPUVertex& v, const FieldMotion::MotionDelta& d, float alpha,
                             bool snap, const CameraPairContext& cam) noexcept
{
    float ix = 0.0F;
    float iy = 0.0F;
    float depth = -1.0F;
    if (!EvaluateMotionPoint(d, alpha, cam, ix, iy, depth))
    {
        return;
    }
    StoreMotionPoint(v, v, ix, iy, depth, snap, 1.0F);
}

CameraPairContext SampleCamera(const FieldMotion& motion, float alpha) noexcept
{
    auto cam = GetCachedMidpointCamera(motion);
    if (cam.valid && alpha != kMidpointAlpha)
    {
        cam.interp = InterpolateCamera(cam.prev, cam.cur, alpha);
    }
    return cam;
}

void InterpolateFractionalVertices(FieldMotion& motion, float alpha, bool snap)
{
    auto& frac = motion.fractional;
    const auto cam = SampleCamera(motion, alpha);
    const std::size_t vertex_count = frac.vertices.size();
    frac.scratch_vertices.resize(vertex_count);
    for (std::size_t i = 0; i < vertex_count; ++i)
    {
        frac.scratch_vertices[i] = frac.vertices[i];
        const auto& delta = frac.deltas[i];
        const bool can_move = !delta.is_overlay && (delta.matched || delta.has_world_anchor ||
                                                    (cam.valid && delta.to_preproj.valid));
        if (can_move)
        {
            InterpolateSingleVertex(frac.scratch_vertices[i], delta, alpha, snap, cam);
        }
    }
}

void ClearFractionalTargets(FieldMotion& motion)
{
    auto& gpu = ActiveGPU();
    const auto& frac = motion.fractional;
    constexpr int kPageHeight = kWideBaseHeight / 2;
    const auto page_idx = DisplayPageIndex(motion.page);
    const SDL_Rect clear_rect =
        ScaleRect(WideScissorRect({0, motion.page, kWideBaseWidth, kPageHeight}, frac.extra_cols),
                  motion.scale);
    FillTargetRect(motion.target.Get(), motion.width * motion.scale,
                   static_cast<unsigned>(kWideBaseHeight) * motion.scale, clear_rect, frac.clear_r,
                   frac.clear_g, frac.clear_b);
    motion.msaa_dirty_rect = motion.msaa_target ? clear_rect : SDL_Rect{0, 0, 0, 0};
    motion.msaa_needs_resolve = false;
    gpu.present.pages[page_idx].battle_reveal_midpoint = false;
    gpu.present.pages[page_idx].scene_depth_midpoint = false;
    if (!frac.has_light_mask)
    {
        return;
    }
    const SDL_Rect page_clear{0, motion.page, static_cast<int>(motion.width), kPageHeight};
    ClearPostPage(PostSlot::LightMidpoint, motion.width, page_clear);
    ClearPostPage(PostSlot::SurfaceAuxMidpoint, motion.width, page_clear);
    gpu.present.pages[page_idx].scene_depth_midpoint =
        ClearSceneDepthPage(PostSlot::SceneDepthMidpoint, motion.width, page_clear);
    if (auto* midpoint_mat = PostPass(PostSlot::MaterialNormalMidpoint).target.Get())
    {
        FillTargetRect(midpoint_mat, motion.width, kWideBaseHeight, page_clear, 128U, 128U, 217U);
    }
    if (gpu.present.BattleRevealEnabled() &&
        IsBattleRegion(gpu.present.pages[page_idx].environment.region))
    {
        ClearPostPage(PostSlot::BattleActorMidpoint, motion.width, page_clear);
    }
}

void UploadFractionalBatch(SDL_GPUCommandBuffer* cmd, GPUContext& gpu, FieldMotion& motion,
                           const FieldMotion::MotionBatch& batch, const GPUVertex* vptr,
                           const SDL_Rect& clip, const StagedMotionSlice& slice)
{
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    SDL_Rect dst_rect{};
    if (batch.needs_dst)
    {
        dst_rect = ScaleRect(
            VerticesBoundsInClip(vptr, batch.vertex_count, motion.fractional.extra_cols, clip, 1),
            motion.scale);
        PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                          motion.msaa_dst.Get(), motion.width * motion.scale,
                          static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                          motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    }
    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return;
    }
    const SDL_GPUTransferBufferLocation vsrc{gpu.res.vtx_transfer.Get(), slice.vtx_xfer};
    const SDL_GPUBufferRegion vdst{gpu.res.vbuf.Get(), slice.vbuf_off, slice.vtx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &vsrc, &vdst, slice.vbuf_cycle);
    const SDL_GPUTransferBufferLocation isrc{gpu.res.vtx_transfer.Get(), slice.idx_xfer};
    const SDL_GPUBufferRegion idst{gpu.res.ibuf.Get(), slice.ibuf_off, slice.idx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &isrc, &idst, slice.ibuf_cycle);
    if (dst_src != nullptr)
    {
        CopyTextureRegion(copy.Get(), dst_src, dst_copy, dst_rect);
    }
}

void RestoreMotionBatchState(GPUContext& gpu, const FieldMotion::FractionalFrame& frac,
                             const FieldMotion::MotionBatch& batch, Uint32 ibuf_off)
{
    gpu.batch.scissor = batch.scissor;
    gpu.batch.active_runs_override = std::span(frac.runs).subspan(batch.first_run, batch.run_count);
    gpu.batch.active_tex_runs_override =
        std::span(frac.tex_runs).subspan(batch.first_tex_run, batch.tex_run_count);
    gpu.batch.active_actor_runs_override =
        std::span(frac.battle_actor_runs).subspan(batch.first_actor_run, batch.actor_run_count);
    gpu.batch.index_count = batch.index_count;
    gpu.batch.vertex_count = batch.vertex_count;
    gpu.batch.clip_to_viewport = batch.clip_to_viewport;
    gpu.draw_offset_x = batch.draw_offset_x;
    gpu.draw_offset_y = batch.draw_offset_y;
    gpu.set_mask = batch.set_mask;
    gpu.check_mask = batch.check_mask;
    gpu.present.scene_layer = batch.scene_layer;
    gpu.res.batch_ibuf_offset = ibuf_off;
}

bool StageAndUploadFrameSlices(SDL_GPUCommandBuffer* cmd, GPUContext& gpu,
                               const FieldMotion::FractionalFrame& frac,
                               StagedMotionSlice& out_slice)
{
    constexpr Uint32 kAlign = 16U;
    const auto vtx_bytes =
        static_cast<std::uint64_t>(frac.scratch_vertices.size()) * sizeof(GPUVertex);
    const auto idx_bytes = static_cast<std::uint64_t>(frac.indices.size()) * sizeof(std::uint16_t);
    const std::uint64_t vtx_aligned =
        (vtx_bytes + kAlign - 1U) & ~static_cast<std::uint64_t>(kAlign - 1U);
    if (vtx_bytes == 0U || vtx_bytes > kVbufRingBytes || idx_bytes > kIbufRingBytes ||
        (vtx_aligned + idx_bytes) > kVtxTransferRingBytes)
    {
        return false;
    }
    if (!StageMotionSlice(frac.scratch_vertices.data(), frac.scratch_vertices.size(),
                          frac.indices.data(), frac.indices.size(), out_slice.vtx_xfer,
                          out_slice.idx_xfer, out_slice.vbuf_off, out_slice.ibuf_off,
                          out_slice.vtx_bytes, out_slice.idx_bytes, out_slice.vbuf_cycle,
                          out_slice.ibuf_cycle))
    {
        return false;
    }
    const ScopedCopyPass copy(cmd);
    if (!copy)
    {
        return false;
    }
    const SDL_GPUTransferBufferLocation vsrc{gpu.res.vtx_transfer.Get(), out_slice.vtx_xfer};
    const SDL_GPUBufferRegion vdst{gpu.res.vbuf.Get(), out_slice.vbuf_off, out_slice.vtx_bytes};
    SDL_UploadToGPUBuffer(copy.Get(), &vsrc, &vdst, out_slice.vbuf_cycle);
    if (out_slice.idx_bytes > 0U)
    {
        const SDL_GPUTransferBufferLocation isrc{gpu.res.vtx_transfer.Get(), out_slice.idx_xfer};
        const SDL_GPUBufferRegion idst{gpu.res.ibuf.Get(), out_slice.ibuf_off, out_slice.idx_bytes};
        SDL_UploadToGPUBuffer(copy.Get(), &isrc, &idst, out_slice.ibuf_cycle);
    }
    return true;
}

void UploadBatchDstCopyIfNeeded(SDL_GPUCommandBuffer* cmd, FieldMotion& motion,
                                const FieldMotion::MotionBatch& batch, const GPUVertex* vptr,
                                const SDL_Rect& clip)
{
    if (!batch.needs_dst)
    {
        return;
    }
    SDL_GPUTexture* dst_src = nullptr;
    SDL_GPUTexture* dst_copy = nullptr;
    const SDL_Rect dst_rect = ScaleRect(
        VerticesBoundsInClip(vptr, batch.vertex_count, motion.fractional.extra_cols, clip, 1),
        motion.scale);
    PlanSingleDstCopy(cmd, motion.target.Get(), motion.dst.Get(), motion.msaa_target.Get(),
                      motion.msaa_dst.Get(), motion.width * motion.scale,
                      static_cast<unsigned>(kWideBaseHeight) * motion.scale, dst_rect,
                      motion.msaa_dirty_rect, motion.msaa_needs_resolve, dst_src, dst_copy);
    if (dst_src == nullptr)
    {
        return;
    }
    const ScopedCopyPass copy(cmd);
    if (copy)
    {
        CopyTextureRegion(copy.Get(), dst_src, dst_copy, dst_rect);
    }
}

void DispatchMidpointAuxPasses(FrameCommands cmd, GPUContext& gpu, psx::SceneLayer scene_layer,
                               Uint32 vbuf_off, float units_per_pixel)
{
    const bool lighting = gpu.LightingEnabled();
    const bool battle_reveal = gpu.present.BattleRevealEnabled();
    if (scene_layer == psx::SceneLayer::Inactive || (!lighting && !battle_reveal))
    {
        return;
    }
    DispatchLightMask(cmd, PostSlot::LightMidpoint, vbuf_off, units_per_pixel);
    if (lighting)
    {
        DispatchMaterialNormal(cmd, PostSlot::MaterialNormalMidpoint, vbuf_off, units_per_pixel);
    }
    if (battle_reveal)
    {
        DispatchBattleActor(cmd, PostSlot::BattleActorMidpoint, vbuf_off, units_per_pixel);
    }
}

void DispatchFractionalBatchDraw(FrameCommands cmd, GPUContext& gpu, FieldMotion& motion,
                                 const FieldMotion::MotionBatch& batch, Uint32 vbuf_off,
                                 Uint32 ibuf_off, const SDL_Rect& clip)
{
    const auto& frac = motion.fractional;
    DrawBatchToTarget(cmd, {.target = motion.target.Get(),
                            .dst_tex = motion.dst.Get(),
                            .msaa_target = motion.msaa_target.Get(),
                            .msaa_dst_tex = motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &motion.msaa_needs_resolve,
                            .vbuf_offset = vbuf_off,
                            .ibuf_offset = ibuf_off,
                            .scale = motion.scale,
                            .offset_x_extra = frac.extra_cols,
                            .target_w = static_cast<int>(motion.width),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = clip,
                            .use_upscaled = batch.use_upscaled,
                            .canonical = !HasDisplayTarget() && !NeedsSceneTarget(frac.extra_cols),
                            .needs_dst = batch.needs_dst,
                            .motion_alpha = motion.rendered_alpha});
    DispatchMidpointAuxPasses(cmd, gpu, batch.scene_layer, vbuf_off, 1.0F);
}

bool ReplayFractionalBatch(FrameCommands cmd, GPUContext& gpu, FieldMotion& motion,
                           const FieldMotion::MotionBatch& batch)
{
    const auto& frac = motion.fractional;
    const GPUVertex* vptr = frac.scratch_vertices.data() + batch.first_vertex;
    const std::uint16_t* iptr = frac.indices.data() + batch.first_index;
    StagedMotionSlice slice{};
    if (!StageMotionSlice(vptr, batch.vertex_count, iptr, batch.index_count, slice.vtx_xfer,
                          slice.idx_xfer, slice.vbuf_off, slice.ibuf_off, slice.vtx_bytes,
                          slice.idx_bytes, slice.vbuf_cycle, slice.ibuf_cycle))
    {
        return false;
    }
    RestoreMotionBatchState(gpu, frac, batch, slice.ibuf_off);
    const auto clip = BatchWideClip(frac.extra_cols);
    UploadFractionalBatch(cmd, gpu, motion, batch, vptr, clip, slice);
    DispatchFractionalBatchDraw(cmd, gpu, motion, batch, slice.vbuf_off, slice.ibuf_off, clip);
    return true;
}

// The actor foot belongs to the draw camera even when the sprite is between poses.
void ReprojectFoot(const CameraPairContext& cam, std::int16_t& x, std::int16_t& y, float& depth)
{
    if (depth <= 0.0F)
    {
        return;
    }
    const double scale = static_cast<double>(depth) / cam.cur.focal;
    const Vec3d view{(x - cam.cur.cx) * scale, (y - cam.cur.cy) * scale, depth};
    const auto& to = cam.interp;
    const auto point = ViewFromWorld(to, WorldFromView(cam.cur, view));
    ProjectedPoint foot{};
    if (ProjectViewPoint(point, to.focal, to.cx, to.cy, foot.x, foot.y, foot.depth))
    {
        x = SnapMotionPixel(foot.x);
        y = SnapMotionPixel(foot.y);
        depth = foot.depth;
    }
}
}

FieldEnvironment SampleFieldEnvironment(const GPUContext& gpu, std::size_t page, bool interpolated,
                                        FieldLightCamera* sample)
{
    const auto& motion = gpu.motion_state.motion;
    auto field = gpu.present.pages[page].environment;
    if (!motion.tracking || !interpolated || motion.rendered_alpha < 0.0F)
    {
        return field;
    }
    const float alpha = motion.rendered_alpha;
    const auto cam = SampleCamera(motion, alpha);
    if (!cam.valid)
    {
        return field;
    }
    const auto& previous = gpu.present.pages[1U - page].environment;
    if (previous.area_id == field.area_id && previous.frame + 1U == field.frame)
    {
        field.cam_x = std::lerp(previous.cam_x, field.cam_x, alpha);
        field.cam_y = std::lerp(previous.cam_y, field.cam_y, alpha);
    }
    if (field.camera.focus_depth > 0.0F)
    {
        const auto& view = cam.interp;
        if (sample)
        {
            *sample = {view.focal, view.cx, view.cy, {view.t.x, view.t.y, view.t.z}};
        }
        const auto eye = WorldFromView(view, {});
        const std::array position{eye.x, eye.y, eye.z};
        for (std::size_t axis = 0; axis < position.size(); ++axis)
        {
            auto& row = field.camera.world_from_view[axis];
            std::ranges::transform(view.r.m, row,
                                   [axis](const auto& r) { return static_cast<float>(r[axis]); });
            row[3] = static_cast<float>(position[axis]);
        }
        field.camera.focus_depth = static_cast<float>(view.offset.z);
    }
    const auto same3 = [](Vec3d a, Vec3d b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (cam.camera_rotating)
    {
        field.cam_yaw = static_cast<float>(std::atan2(-cam.interp.r.m[0][1], cam.interp.r.m[0][0]));
    }
    else if (same3(cam.prev.origin, cam.cur.origin) && same3(cam.prev.offset, cam.cur.offset))
    {
        return field;
    }
    ReprojectFoot(cam, field.foot_x, field.foot_y, field.foot_view_z);
    ReprojectFoot(cam, field.active_actor_x, field.active_actor_y, field.active_actor_view_z);
    ReprojectFoot(cam, field.target_actor_x, field.target_actor_y, field.target_actor_view_z);
    for (auto& actor : std::span{field.combatants}.first(
             std::min<std::size_t>(field.combatant_count, std::size(field.combatants))))
    {
        ReprojectFoot(cam, actor.screen_x, actor.screen_y, actor.view_z);
    }
    return field;
}

void TrackFieldVertices(const GPUVertex* verts, std::size_t count, bool textured)
{
    auto& gpu = ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    if (!IsMainDisplayScissor(gpu.batch.scissor) || gpu.batch.scissor.y < motion.page ||
        gpu.batch.scissor.y + gpu.batch.scissor.h > motion.page + kWideBaseHeight / 2)
    {
        motion.rendering = false;
        return;
    }
    const bool world_poly_3d =
        (verts->tpage & kTpagePolygonBit) != 0U && motion.pending_preproj[0].valid;
    const auto bucket = gpu.present.draw_bucket;
    const bool projected_layer =
        world_poly_3d && motion.owner.name != 0U && !motion.owner.anchored &&
        (bucket == psx::DrawBucket::SceneBack || bucket == psx::DrawBucket::BattleScene);
    const bool is_overlay =
        !projected_layer &&
        (gpu.present.scene_layer == psx::SceneLayer::Overlay || motion.in_overlay_layer);
    const bool main_world_offset =
        !is_overlay && gpu.draw_offset_x == 0 && gpu.draw_offset_y == motion.page;
    const bool anchored = motion.owner.anchored && motion.owner.name != 0U;
    if (motion.rendering)
    {
        AppendHalfPixelVertices(motion, {verts, count}, is_overlay, main_world_offset && !anchored);
    }
    if (!main_world_offset)
    {
        return;
    }
    if (anchored)
    {
        TrackAnchoredVertices(motion, count);
        return;
    }
    const bool has_identity = motion.sources.front() != 0U || motion.owner.name != 0U;
    const bool spell_band = !textured && world_poly_3d && motion.spell_active;
    if ((count != kTriVertices && count != kQuadVertices) ||
        (verts->a != kOpaqueAlpha &&
         (spell_band || (!has_identity && (textured || !world_poly_3d)))))
    {
        return;
    }
    // A flat backing must follow the textured wall to keep it covered at the midpoint.
    constexpr auto kFlatPolygonMask = kTpagePolygonBit | kTpageCanDitherBit;
    const bool backing =
        (verts->tpage & kFlatPolygonMask) == kTpagePolygonBit && verts->a == kOpaqueAlpha;
    if (textured || backing || world_poly_3d || motion.sources.front() != 0U)
    {
        TrackFieldSurface(motion, {verts, count});
    }
}

void UpdateDrawStride(FieldMotion& motion) noexcept
{
    if (motion.draw_tick == motion.last_stride_draw_tick)
    {
        return;
    }
    motion.last_draw_stride =
        (motion.draw_tick > motion.last_stride_draw_tick && motion.last_stride_draw_tick > 0U)
            ? std::max<std::uint64_t>(2U, motion.draw_tick - motion.last_stride_draw_tick)
            : 2U;
    motion.last_stride_draw_tick = motion.draw_tick;
}

bool TryDeferFractionalMidpoint(GPUContext& gpu, FieldMotion& motion, bool needs_dst,
                                bool draw_upscaled)
{
    if (!FractionalModeActive())
    {
        return false;
    }
    if (motion.fractional.valid)
    {
        RecordFractionalBatch(gpu, motion, needs_dst, draw_upscaled);
        if (!motion.fractional.valid)
        {
            motion.rendering = false;
        }
        motion.rendered_alpha = -1.0F;
        motion.target_is_midpoint = false;
        return true;
    }
    // Earlier batches in this frame already skipped the midpoint pass.
    return !motion.target_is_midpoint && motion.rendered_alpha < 0.0F;
}

void DrawFieldMidpoint(FrameCommands cmd, bool needs_dst, bool draw_upscaled)
{
    auto& gpu = ActiveGPU();
    auto& motion = gpu.motion_state.motion;
    UpdateDrawStride(motion);
    if (TryDeferFractionalMidpoint(gpu, motion, needs_dst, draw_upscaled))
    {
        return;
    }
    constexpr int kHalfPixelUnits = 2;
    Uint32 xfer_off = 0U;
    Uint32 vbuf_off = 0U;
    Uint32 bytes = 0U;
    bool vbuf_cycle = true;
    if (!StageMotionVertexSlice(xfer_off, vbuf_off, bytes, vbuf_cycle))
    {
        motion.rendering = false;
        return;
    }
    const int extra = psx::WidescreenHostExtraCols();
    const auto clip = BatchWideClip(extra);
    UploadFieldMidpointPass(cmd, xfer_off, vbuf_off, bytes, vbuf_cycle, needs_dst, extra, clip,
                            kHalfPixelUnits);
    DrawBatchToTarget(cmd, {.target = motion.target.Get(),
                            .dst_tex = motion.dst.Get(),
                            .msaa_target = motion.msaa_target.Get(),
                            .msaa_dst_tex = motion.msaa_dst.Get(),
                            .msaa_dirty_rect = &motion.msaa_dirty_rect,
                            .msaa_needs_resolve = &motion.msaa_needs_resolve,
                            .vbuf_offset = vbuf_off,
                            .ibuf_offset = gpu.res.batch_ibuf_offset,
                            .scale = motion.scale,
                            .offset_x_extra = extra,
                            .target_w = WideLogicalWidth(),
                            .target_h = kWideBaseHeight,
                            .scissor_1x = clip,
                            .use_upscaled = draw_upscaled,
                            .canonical = !HasDisplayTarget() && !NeedsSceneTarget(extra),
                            .needs_dst = needs_dst,
                            .units_per_pixel = kHalfPixelUnits,
                            .motion_alpha = kMidpointAlpha});
    DispatchMidpointAuxPasses(cmd, gpu, gpu.present.scene_layer, vbuf_off, kHalfPixelUnits);
    motion.rendered_alpha = kMidpointAlpha;
    motion.target_is_midpoint = true;
}

bool CanPresentFieldMotion(const GPUContext& gpu, float& out_alpha) noexcept
{
    const int mode = gpu.motion_state.motion_interpolation_mode;
    if (mode <= static_cast<int>(MotionInterpolationMode::Off) || !MotionTargetReady(gpu))
    {
        return false;
    }
    const std::uint64_t tick = CurrentVideoTick();
    const std::uint64_t draw_tick = gpu.motion_state.motion.draw_tick;
    if (tick <= draw_tick)
    {
        return false;
    }
    return ResolveFractionalAlpha(gpu, mode, tick - draw_tick, out_alpha);
}

bool NeedsFractionalReplay(const FieldMotion& motion, float alpha) noexcept
{
    constexpr float kAlphaEps = 0.004F;
    const float rendered = motion.target_is_midpoint ? kMidpointAlpha : motion.rendered_alpha;
    return std::fabs(alpha - rendered) > kAlphaEps;
}

[[nodiscard]] bool ReplayFractionalBatches(FrameCommands cmd, GPUContext& gpu, FieldMotion& motion)
{
    const ScopedBatchState saved(gpu);
    auto& frac = motion.fractional;
    StagedMotionSlice frame_slice{};
    const bool coalesced = StageAndUploadFrameSlices(cmd, gpu, frac, frame_slice);
    bool drew_any = false;
    for (const auto& batch : frac.batches)
    {
        if (batch.vertex_count == 0U || batch.index_count == 0U)
        {
            continue;
        }
        if (batch.first_vertex > frac.scratch_vertices.size() ||
            batch.vertex_count > frac.scratch_vertices.size() - batch.first_vertex ||
            batch.first_index > frac.indices.size() ||
            batch.index_count > frac.indices.size() - batch.first_index)
        {
            return false;
        }
        if (!coalesced)
        {
            if (!ReplayFractionalBatch(cmd, gpu, motion, batch))
            {
                return false;
            }
            drew_any = true;
            continue;
        }
        const auto vbuf_off =
            frame_slice.vbuf_off + static_cast<Uint32>(batch.first_vertex * sizeof(GPUVertex));
        const auto ibuf_off =
            frame_slice.ibuf_off + static_cast<Uint32>(batch.first_index * sizeof(std::uint16_t));
        RestoreMotionBatchState(gpu, frac, batch, ibuf_off);
        const auto clip = BatchWideClip(frac.extra_cols);
        const GPUVertex* vptr = frac.scratch_vertices.data() + batch.first_vertex;
        UploadBatchDstCopyIfNeeded(cmd, motion, batch, vptr, clip);
        DispatchFractionalBatchDraw(cmd, gpu, motion, batch, vbuf_off, ibuf_off, clip);
        drew_any = true;
    }
    return drew_any;
}

void PrepareFractionalMotionForPresent(FrameCommands cmd)
{
    auto& gpu = ActiveGPU();
    float alpha = 0.0F;
    if (!FractionalModeActive() || !CanPresentFieldMotion(gpu, alpha))
    {
        return;
    }
    auto& motion = gpu.motion_state.motion;
    if (!NeedsFractionalReplay(motion, alpha))
    {
        return;
    }
    auto& frac = motion.fractional;
    const auto invalidate = [&]() noexcept
    {
        frac.valid = false;
        motion.rendering = false;
        motion.rendered_alpha = -1.0F;
        motion.target_is_midpoint = false;
    };
    const bool has_geometry =
        std::ranges::any_of(frac.batches, [](const FieldMotion::MotionBatch& batch) noexcept
                            { return batch.vertex_count > 0U && batch.index_count > 0U; });
    if (!frac.valid || frac.tex_cache_gen != gpu.tex_cache.tex_scale_generation ||
        frac.vertices.size() != frac.deltas.size() || !motion.target || !has_geometry)
    {
        invalidate();
        return;
    }
    if (frac.has_light_mask)
    {
        PrepareLightPipeline(PostPass(PostSlot::LightMask));
    }
    InterpolateFractionalVertices(motion, alpha, motion.scale == 1U);
    ClearFractionalTargets(motion);
    motion.rendered_alpha = alpha;
    if (!ReplayFractionalBatches(cmd, gpu, motion))
    {
        invalidate();
        return;
    }
    motion.target_is_midpoint = false;
    ++gpu.targets.scene_content_gen;
}

}
