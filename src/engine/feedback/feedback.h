#pragma once

#include "api/runtime/feedback.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace runtime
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

struct HapticEnvelope
{
    static constexpr std::size_t kMaxKeyframes = 8U;

    std::array<FeedbackStep, kMaxKeyframes> keyframes{};
    std::uint8_t keyframe_count = 0U;
    std::uint8_t priority = 3U;
    std::uint32_t cooldown_ms = 50U;
    runtime::FeedbackCategory category = runtime::FeedbackCategory::Mod;
    float intensity_scale = 1.0F;
    bool duck_background = false;

    [[nodiscard]] std::uint32_t TotalDurationMs() const noexcept;
    [[nodiscard]] FeedbackStep SampleAt(std::uint64_t elapsed_ms,
                                        float scale = 1.0F) const noexcept;
};

enum class HapticProfileID : std::uint8_t
{
    FireCrackle = 0,
    ThunderSnap,
    FrostCrystalline,
    EarthSeismic,
    HolyHarmonic,
    DragonRoar,
    CritThump,
    ParryMetallic,
    MissWhisper,
    FishingNibble,
    FishingBite,
    UITick,
    WindGust,
    PsionicPulse,
    BreathSwell,
    Count,
};

struct HapticProfileRegistry
{
    static constexpr std::size_t kProfileCount = static_cast<std::size_t>(HapticProfileID::Count);
    static constexpr std::size_t kCueCount =
        static_cast<std::size_t>(runtime::FeedbackCueID::Count);

    std::array<HapticEnvelope, kProfileCount> profiles{};
    std::array<HapticEnvelope, kCueCount> cue_overrides{};
    std::array<bool, kCueCount> has_cue_override{};

    void LoadDefaults() noexcept;
    [[nodiscard]] const HapticEnvelope* FindProfile(std::string_view name) const noexcept;
    [[nodiscard]] const HapticEnvelope& GetProfile(HapticProfileID id) const noexcept;
};

[[nodiscard]] const HapticEnvelope& GetDefaultHapticProfile(HapticProfileID id) noexcept;
[[nodiscard]] const HapticEnvelope* FindDefaultHapticProfile(std::string_view name) noexcept;
[[nodiscard]] bool LoadHapticProfilesTOML(std::string_view text, HapticProfileRegistry& out,
                                          std::string* error = nullptr);

struct FeedbackPattern
{
    runtime::FeedbackCategory category = runtime::FeedbackCategory::Combat;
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

    virtual bool SetWaveform(std::span<const std::uint32_t> /*durations_ms*/,
                             std::span<const std::uint8_t> /*amplitudes*/) noexcept
    {
        return false;
    }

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
    bool audio_ducking = false;
};

[[nodiscard]] FeedbackPattern GetFeedbackPattern(runtime::FeedbackCueID cue) noexcept;

class CFeedbackMixer
{
public:
    static constexpr std::size_t kCueCount =
        static_cast<std::size_t>(runtime::FeedbackCueID::Count);

    void SetSink(IFeedbackSink* sink) noexcept { m_sink = sink; }

    void Configure(const FeedbackSettings& settings) noexcept;

    void SetProfiles(const HapticProfileRegistry* profiles) noexcept { m_profiles = profiles; }

    [[nodiscard]] const FeedbackSettings& Settings() const noexcept { return m_settings; }

    [[nodiscard]] std::uint32_t ActiveCategoryMask() const noexcept;

    [[nodiscard]] bool IsActive() const noexcept { return m_impact.active || m_bed.active; }

    [[nodiscard]] std::uint8_t ActivePriority() const noexcept;

    [[nodiscard]] float ActiveDuckGain() const noexcept { return m_duck_gain; }

    bool Trigger(const runtime::FeedbackEvent& event, std::uint64_t now_ms) noexcept;
    bool TriggerProfile(std::string_view name, float intensity, std::uint8_t priority_override,
                        std::uint64_t now_ms) noexcept;
    bool TriggerEnvelope(const HapticEnvelope& env, float intensity, std::uint64_t now_ms) noexcept;
    bool TriggerCustom(float low, float high, std::uint32_t ms, std::uint8_t priority,
                       std::uint64_t now_ms) noexcept;
    bool Preview(std::uint64_t now_ms) noexcept;
    void Step(std::uint64_t now_ms) noexcept;
    void StopAll() noexcept;

private:
    struct ChannelState
    {
        std::span<const FeedbackStep> steps{};
        std::size_t step_index = 0U;
        std::uint64_t step_start_ms = 0U;
        std::uint64_t envelope_start_ms = 0U;
        std::uint8_t priority = 0U;
        std::uint8_t style = 0U;
        float intensity = 1.0F;
        std::uint32_t shake_seed = 0U;
        bool duck_background = false;
        bool active = false;
    };

    struct AdvanceResult
    {
        bool any_advanced = false;
        bool any_expired = false;
    };

    [[nodiscard]] bool CategoryEnabled(runtime::FeedbackCategory category) const noexcept;
    [[nodiscard]] bool IsTriggerEligible(const runtime::FeedbackEvent& event,
                                         std::uint64_t now_ms) const noexcept;
    [[nodiscard]] bool IsChannelBlocked(const ChannelState& channel, bool is_impact,
                                        runtime::FeedbackCueID cue, const FeedbackPattern& pattern,
                                        std::uint64_t now_ms) const noexcept;
    float ApplyOutgoingComboStreak(float intensity, std::uint64_t now_ms) noexcept;
    static void MixChannelOutput(const ChannelState& ch, float master_scale, std::uint64_t now_ms,
                                 std::uint16_t& low, std::uint16_t& high, std::uint16_t& trig_l,
                                 std::uint16_t& trig_r, std::uint32_t& ms) noexcept;
    void StartChannel(ChannelState& channel, std::span<const FeedbackStep> steps,
                      std::uint8_t priority, float intensity, std::uint8_t style,
                      std::uint64_t now_ms) noexcept;
    AdvanceResult AdvanceChannels(std::uint64_t now_ms) noexcept;
    void FlushOutput(std::uint64_t now_ms, bool force_motors) noexcept;
    void ApplyCompositeShake(std::uint64_t now_ms) noexcept;
    void UpdateDuckGain(std::uint64_t now_ms) noexcept;
    void ClearChannelsAndStopSink() noexcept;

    IFeedbackSink* m_sink = nullptr;
    const HapticProfileRegistry* m_profiles = nullptr;
    FeedbackSettings m_settings{};

    std::array<std::uint64_t, kCueCount> m_last_cue_ms{};
    std::array<bool, kCueCount> m_cue_fired{};
    std::uint64_t m_last_custom_ms = 0U;
    bool m_custom_fired = false;

    std::uint64_t m_last_outgoing_hit_ms = 0U;
    bool m_outgoing_hit_seen = false;
    std::uint8_t m_combo_streak = 0U;

    ChannelState m_impact{};
    ChannelState m_bed{};
    FeedbackStep m_custom_step{};
    std::array<FeedbackStep, HapticEnvelope::kMaxKeyframes> m_custom_envelope{};
    std::array<FeedbackStep, HapticEnvelope::kMaxKeyframes> m_bed_envelope{};
    std::uint32_t m_trigger_counter = 1U;

    std::uint16_t m_last_low = 0U;
    std::uint16_t m_last_high = 0U;
    std::uint16_t m_last_trig_l = 0U;
    std::uint16_t m_last_trig_r = 0U;
    bool m_last_output_valid = false;
    bool m_shake_nonzero = false;
    float m_duck_gain = 1.0F;
    std::uint64_t m_last_duck_ms = 0U;
    bool m_duck_clock_valid = false;
};

} // namespace runtime
