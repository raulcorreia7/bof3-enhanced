#pragma once

#include "games/bof3/field/field_camera.h"

#include <cmath>
#include <cstdint>
#include <numeric>
#include <optional>

namespace bof3
{

struct CameraSample
{
    Bof3FieldCamera pose{};
    std::uint64_t vblank = 0;
};

// Presentation-only history. The caller must reset it when the scene or timeline changes.
class CameraHistory
{
public:
    void Reset() noexcept
    {
        m_previous.reset();
        m_current.reset();
        ++m_epoch;
    }

    void Record(CameraSample sample) noexcept
    {
        m_previous = m_current;
        m_current = sample;
        if (m_previous && !Continuous(*m_previous, sample))
        {
            m_previous.reset();
            ++m_epoch;
        }
    }

    [[nodiscard]] bool HasPair() const noexcept { return m_previous.has_value(); }

    [[nodiscard]] std::uint64_t Epoch() const noexcept { return m_epoch; }

    [[nodiscard]] const std::optional<CameraSample>& Previous() const noexcept
    {
        return m_previous;
    }

    [[nodiscard]] const std::optional<CameraSample>& Current() const noexcept { return m_current; }

    [[nodiscard]] std::optional<Bof3FieldCamera> At(std::uint64_t vblank) const noexcept
    {
        if (!m_current)
        {
            return std::nullopt;
        }
        if (!m_previous || vblank >= m_current->vblank)
        {
            return m_current->pose;
        }
        if (vblank <= m_previous->vblank)
        {
            return m_previous->pose;
        }
        // Only a two-VBlank pair can have an interior sample.
        const auto& a = m_previous->pose;
        auto b = m_current->pose;
        b.x = std::midpoint(a.x, b.x);
        b.y = std::midpoint(a.y, b.y);
        b.height = std::midpoint(a.height, b.height);
        b.pitch = MidAngle(a.pitch, b.pitch);
        b.roll = MidAngle(a.roll, b.roll);
        b.yaw = MidAngle(a.yaw, b.yaw);
        b.offset_x = std::midpoint(a.offset_x, b.offset_x);
        b.offset_y = std::midpoint(a.offset_y, b.offset_y);
        b.offset_z = std::midpoint(a.offset_z, b.offset_z);
        return b;
    }

private:
    static constexpr int kTurn = 4096;
    static constexpr int kHalfTurn = kTurn / 2;

    static int AngleDelta(int from, int to) noexcept
    {
        return ((to - from + kHalfTurn) & (kTurn - 1)) - kHalfTurn;
    }

    static std::int16_t MidAngle(int from, int to) noexcept
    {
        return static_cast<std::int16_t>((from + (AngleDelta(from, to) / 2)) & (kTurn - 1));
    }

    static bool Continuous(const CameraSample& from, const CameraSample& to) noexcept
    {
        const auto& a = from.pose;
        const auto& b = to.pose;
        if (a.area != b.area || a.scene != b.scene || b.frame != a.frame + 1U ||
            to.vblank <= from.vblank || to.vblank - from.vblank > 2U)
        {
            return false;
        }
        // Reject abrupt moves of more than one 0x200 ring refill or a sixteenth turn.
        constexpr int kMaxStep = 0x200;
        constexpr int kMaxAngle = kTurn / 16;
        const auto near = [](std::int64_t x, std::int64_t y)
        { return std::abs(x - y) <= kMaxStep; };
        return near(a.x, b.x) && near(a.y, b.y) && near(a.height, b.height) &&
               near(a.offset_x, b.offset_x) && near(a.offset_y, b.offset_y) &&
               near(a.offset_z, b.offset_z) &&
               std::abs(AngleDelta(a.pitch, b.pitch)) <= kMaxAngle &&
               std::abs(AngleDelta(a.roll, b.roll)) <= kMaxAngle &&
               std::abs(AngleDelta(a.yaw, b.yaw)) <= kMaxAngle;
    }

    std::optional<CameraSample> m_previous;
    std::optional<CameraSample> m_current;
    std::uint64_t m_epoch = 1U;
};

} // namespace bof3
