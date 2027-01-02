#pragma once

#include "engine/feedback/feedback.h"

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
    using MusicDuckFn = void (*)(float gain) noexcept;

    void BindInput(IHostInput* input) noexcept { m_rumble.Bind(input); }

    void BindMusicDuck(MusicDuckFn fn) noexcept { m_music_duck = fn; }

    bool SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept override;
    bool SetTriggers(std::uint16_t left, std::uint16_t right, std::uint32_t ms) noexcept override;
    void SetShake(float dx_norm, float dy_norm) noexcept override;
    void SetAudioDuckGain(float gain) noexcept override;
    void StopAll() noexcept override;

private:
    GamepadRumbleSink m_rumble;
    ScreenShakeSink m_shake;
    MusicDuckFn m_music_duck = nullptr;
};

} // namespace runtime
