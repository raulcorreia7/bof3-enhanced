#pragma once

#include "engine/platform/video/texture_source.h"
#include "sdk/runtime/feedback.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace platform::gfx
{
struct RenderLightImpulse;
}

namespace runtime
{
class FeedbackMixer;
struct SpellPhase;

struct SpellOutput
{
    FeedbackMixer* mixer = nullptr;
    std::uint64_t now_ms = 0;
    bool lights = false;
    bool particles = false;
    bool hitstop = false;
};

class SpellPlayback
{
public:
    void Begin(std::uint64_t tick, const platform::gfx::SpellSource& source);
    // A replacement consumes only the modern accents for this event.
    [[nodiscard]] bool Trigger(const FeedbackEvent& event);
    void Step(const SpellOutput& output);
    void Reset() noexcept;

    [[nodiscard]] bool Active() const noexcept { return m_source.battle; }

private:
    using Recipe = std::shared_ptr<const SpellRecipe>;

    class FlashWindow
    {
    public:
        void Emit(std::uint64_t now_ms, platform::gfx::RenderLightImpulse impulse);

    private:
        std::array<std::uint64_t, 3> m_available{};
        std::size_t m_next = 0;
    };

    struct Action
    {
        Recipe owner;
        const SpellPhase* phase;
        std::uint64_t due;
        std::int16_t x;
        std::int16_t y;
        std::uint8_t slot;
    };

    void ObserveImpact(const FeedbackEvent& event) noexcept;
    void Schedule(const FeedbackEvent& event, const Recipe& recipe);
    void Dispatch(const Action& action, const SpellOutput& output);

    platform::gfx::SpellSource m_source;
    std::optional<FeedbackEvent> m_cast;
    Recipe m_cast_recipe;
    std::vector<Action> m_pending;
    // Keep the last guest time across Reset() to detect a subsequent seek.
    std::uint64_t m_elapsed = 0;
    FlashWindow m_live_flashes;
    FlashWindow m_capture_flashes;
};
} // namespace runtime
