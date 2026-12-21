#pragma once

#include "api/runtime/feedback.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine
{

struct FeedbackStep
{
    float low = 0.0F;
    float high = 0.0F;
    float trigger_left = 0.0F;
    float trigger_right = 0.0F;
    float shake_amp = 0.0F;
    std::uint32_t ms = 0U;
};

struct FeedbackPattern
{
    machine::FeedbackCategory category = machine::FeedbackCategory::Combat;
    std::uint8_t priority = 0U;
    std::uint32_t cooldown_ms = 0U;
    std::span<const FeedbackStep> steps{};
};

class IFeedbackSink
{
public:
    virtual ~IFeedbackSink() = default;

    virtual bool SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept = 0;
    virtual bool SetTriggers(std::uint16_t left, std::uint16_t right,
                             std::uint32_t ms) noexcept = 0;
    virtual void SetShake(float dx_norm, float dy_norm) noexcept = 0;
    virtual void StopAll() noexcept = 0;
};

class NullFeedbackSink final : public IFeedbackSink
{
public:
    bool SetMotors(std::uint16_t /*low*/, std::uint16_t /*high*/,
                   std::uint32_t /*ms*/) noexcept override
    {
        return false;
    }

    bool SetTriggers(std::uint16_t /*left*/, std::uint16_t /*right*/,
                     std::uint32_t /*ms*/) noexcept override
    {
        return false;
    }

    void SetShake(float /*dx_norm*/, float /*dy_norm*/) noexcept override {}

    void StopAll() noexcept override {}
};

struct FeedbackSettings
{
    int master_strength = 0;
    int screen_shake = 0;
    bool combat = true;
    bool field = true;
    bool menu_ui = true;
};

[[nodiscard]] FeedbackPattern GetFeedbackPattern(machine::FeedbackCueId cue) noexcept;

class CFeedbackMixer
{
public:
    static constexpr std::size_t kCueCount =
        static_cast<std::size_t>(machine::FeedbackCueId::Count);

    void SetSink(IFeedbackSink* sink) noexcept { m_sink = sink; }

    void Configure(const FeedbackSettings& settings) noexcept;

    [[nodiscard]] const FeedbackSettings& Settings() const noexcept { return m_settings; }

    [[nodiscard]] std::uint32_t ActiveCategoryMask() const noexcept;

    [[nodiscard]] bool IsActive() const noexcept { return m_active; }

    [[nodiscard]] std::uint8_t ActivePriority() const noexcept { return m_active_priority; }

    bool Trigger(const machine::FeedbackEvent& event, std::uint64_t now_ms) noexcept;
    bool TriggerCustom(float low, float high, std::uint32_t ms, std::uint8_t priority,
                       std::uint64_t now_ms) noexcept;
    bool Preview(std::uint64_t now_ms) noexcept;
    void Step(std::uint64_t now_ms) noexcept;
    void StopAll() noexcept;

private:
    [[nodiscard]] bool CategoryEnabled(machine::FeedbackCategory category) const noexcept;
    void StartEnvelope(std::span<const FeedbackStep> steps, std::uint8_t priority, float intensity,
                       std::uint64_t now_ms) noexcept;
    void ApplyCurrentStep(std::uint64_t elapsed_ms) noexcept;
    void ApplyStepMotors(const FeedbackStep& step) noexcept;
    void ApplyStepShake(const FeedbackStep& step, std::uint64_t elapsed_ms) noexcept;

    IFeedbackSink* m_sink = nullptr;
    FeedbackSettings m_settings{};

    std::array<std::uint64_t, kCueCount> m_last_cue_ms{};
    std::array<bool, kCueCount> m_cue_fired{};
    std::uint64_t m_last_custom_ms = 0U;
    bool m_custom_fired = false;

    std::span<const FeedbackStep> m_active_steps{};
    FeedbackStep m_custom_step{};
    std::size_t m_step_index = 0U;
    std::uint64_t m_step_start_ms = 0U;
    std::uint8_t m_active_priority = 0U;
    float m_active_intensity = 1.0F;
    std::uint32_t m_shake_seed = 0U;
    std::uint32_t m_trigger_counter = 1U;
    bool m_active = false;
    bool m_shake_nonzero = false;
};

} // namespace engine
