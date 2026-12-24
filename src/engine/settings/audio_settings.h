#pragma once

#include <string>

namespace runtime
{

struct AudioSettings
{
    float volume = 1.0F;
    float music_volume = 1.0F;
    float sfx_volume = 1.0F;
    int audio_latency_mode = 1;
    bool audio_low_pass = false;
    int audio_character = 0;
    int audio_voice_interpolation = 0;
    int audio_mix_quality = 0;
    float audio_stereo_width = 1.0F;
    bool muted = false;
    bool mute_output = false;
    bool mute_on_focus_loss = false;
    bool pause_on_focus_loss = true;
    std::string audio_device{};
};

} // namespace runtime
