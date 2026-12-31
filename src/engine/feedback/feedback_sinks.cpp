#include "engine/feedback/feedback_sinks.h"

#include "engine/input/host_input.h"
#include "engine/platform/audio/null_audio.h"
#include "engine/platform/video/video.h"

#include <cstdint>

namespace runtime
{

bool GamepadRumbleSink::SetMotors(std::uint16_t low, std::uint16_t high, std::uint32_t ms) noexcept
{
    return m_input != nullptr && m_input->Rumble(low, high, ms);
}

bool GamepadRumbleSink::SetTriggers(std::uint16_t left, std::uint16_t right,
                                    std::uint32_t ms) noexcept
{
    return m_input != nullptr && m_input->RumbleTriggers(left, right, ms);
}

void GamepadRumbleSink::StopAll() noexcept
{
    if (m_input != nullptr)
    {
        m_input->StopRumble();
    }
}

void ScreenShakeSink::SetShake(float dx_norm, float dy_norm) noexcept
{
    platform::gfx::SetScreenShakeOffset(dx_norm, dy_norm);
}

void ScreenShakeSink::StopAll() noexcept
{
    platform::gfx::SetScreenShakeOffset(0.0F, 0.0F);
}

bool CompositeFeedbackSink::SetMotors(std::uint16_t low, std::uint16_t high,
                                      std::uint32_t ms) noexcept
{
    return m_rumble.SetMotors(low, high, ms);
}

bool CompositeFeedbackSink::SetTriggers(std::uint16_t left, std::uint16_t right,
                                        std::uint32_t ms) noexcept
{
    return m_rumble.SetTriggers(left, right, ms);
}

void CompositeFeedbackSink::SetShake(float dx_norm, float dy_norm) noexcept
{
    m_shake.SetShake(dx_norm, dy_norm);
}

void CompositeFeedbackSink::SetAudioDuckGain(float gain) noexcept
{
    if (m_audio != nullptr)
    {
        m_audio->SetDuckGain(gain);
    }
}

void CompositeFeedbackSink::StopAll() noexcept
{
    m_rumble.StopAll();
    m_shake.StopAll();
    if (m_audio != nullptr)
    {
        m_audio->SetDuckGain(1.0F);
    }
}

} // namespace runtime
