#pragma once

#include "engine/feedback/feedback.h"

namespace platform::audio
{
class IAudioOutput;
}

namespace runtime
{

class IHostInput;

class GamepadRumbleSink final : public IFeedbackSink
{
public:
    void Bind(IHostInput* input) noexcept { m_input = input; }

    bool SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept override;
    bool SetTriggers(std::uint16_t left, std::uint16_t right, std::uint32_t ms) noexcept override;

    void SetShake(float /*dx_norm*/, float /*dy_norm*/) noexcept override {}

    void StopAll() noexcept override;

private:
    IHostInput* m_input = nullptr;
};

class ScreenShakeSink final : public IFeedbackSink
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

    void SetShake(float dx_norm, float dy_norm) noexcept override;
    void StopAll() noexcept override;
};

class CompositeFeedbackSink final : public IFeedbackSink
{
public:
    void BindInput(IHostInput* input) noexcept { m_rumble.Bind(input); }

    void BindAudio(platform::audio::IAudioOutput* audio) noexcept { m_audio = audio; }

    bool SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept override;
    bool SetTriggers(std::uint16_t left, std::uint16_t right, std::uint32_t ms) noexcept override;
    void SetShake(float dx_norm, float dy_norm) noexcept override;
    void SetAudioDuckGain(float gain) noexcept override;
    void StopAll() noexcept override;

private:
    GamepadRumbleSink m_rumble;
    ScreenShakeSink m_shake;
    platform::audio::IAudioOutput* m_audio = nullptr;
};

} // namespace runtime
