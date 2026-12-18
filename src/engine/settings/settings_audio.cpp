#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <array>
#include <span>

namespace engine::settings_detail
{
namespace
{

constexpr std::array<ChoiceOption, 3> kAudioCharacterChoices = {{
    {"off", "Off", 0},
    {"warm", "Warm", 1},
    {"clear", "Clear", 2},
}};

constexpr std::array<ChoiceOption, 3> kAudioLatencyChoices = {{
    {"low", "Low (45 ms)", 0},
    {"balanced", "Balanced (55 ms)", 1},
    {"safe", "Safe (75 ms)", 2},
}};

constexpr auto kAudioSettings = std::to_array<SettingSpec>({
    {
        .id = "audio.volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Master Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Master output volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::volume>,
        .set_float = &SetFloatField<&Settings::volume>,
    },
    {
        .id = "audio.music_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "music_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Music Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Music (BGM / XA) volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::music_volume>,
        .set_float = &SetFloatField<&Settings::music_volume>,
    },
    {
        .id = "audio.sfx_volume",
        .type = SettingType::FloatRange,
        .section = "audio",
        .key = "sfx_volume",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Effects Volume",
        .apply_mode = ApplyMode::Immediate,
        .help = "Sound effects volume",
        .default_float = 1.0F,
        .float_min = 0.0F,
        .float_max = 1.0F,
        .float_step = 0.05F,
        .unit = "%",
        .get_float = &GetFloatField<&Settings::sfx_volume>,
        .set_float = &SetFloatField<&Settings::sfx_volume>,
    },
    {
        .id = "audio.muted",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "muted",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Basic,
        .label = "Mute",
        .apply_mode = ApplyMode::Immediate,
        .help = "Silence all audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::muted>,
        .set_bool = &SetBoolField<&Settings::muted>,
    },
    {
        .id = "audio.latency",
        .type = SettingType::Choice,
        .section = "audio",
        .key = "latency",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Latency Target",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio output latency target (clamped to a safe minimum for the device)",
        .default_int = 1,
        .choices = kAudioLatencyChoices,
        .get_int = &GetIntField<&Settings::audio_latency_mode>,
        .set_int = &SetIntField<&Settings::audio_latency_mode>,
    },
    {
        .id = "audio.low_pass",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "low_pass",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Low-Pass Filter",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Gentle analog-style low-pass filter on audio output",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::audio_low_pass>,
        .set_bool = &SetBoolField<&Settings::audio_low_pass>,
    },
    {
        .id = "audio.character",
        .type = SettingType::Choice,
        .section = "audio",
        .key = "character",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Sound Character",
        .apply_mode = ApplyMode::Immediate,
        .vanilla_off = true,
        .help = "Warm softens treble, Clear brings out detail (off, warm, or clear)",
        .default_int = 0,
        .choices = kAudioCharacterChoices,
        .get_int = &GetIntField<&Settings::audio_character>,
        .set_int = &SetIntField<&Settings::audio_character>,
    },
    {
        .id = "audio.device",
        .type = SettingType::String,
        .section = "audio",
        .key = "device",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Output Device",
        .apply_mode = ApplyMode::Immediate,
        .help = "Audio playback device name (empty uses system default)",
        .has_dynamic_choices = true,
        .get_string = &GetStrField<&Settings::audio_device>,
        .set_string = &SetStrField<&Settings::audio_device>,
    },
    {
        .id = "audio.mute_output",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_output",
        .cli_flag = "--mute-audio",
        .cli_usage = "--mute-audio",
        .cli_group = "Settings",
        .menu_page = SettingPage::Developer,
        .menu_tier = SettingTier::Basic,
        .label = "Mute System Audio Output",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute system audio output while still running the SPU mixer and --audio-out "
                "([audio] mute_output)",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_output>,
        .set_bool = &SetBoolField<&Settings::mute_output>,
    },
    {
        .id = "audio.mute_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "mute_on_focus_loss",
        .menu_page = SettingPage::Sound,
        .menu_tier = SettingTier::Advanced,
        .label = "Mute When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Mute audio when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::mute_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::mute_on_focus_loss>,
    },
    {
        .id = "audio.pause_on_focus_loss",
        .type = SettingType::Bool,
        .section = "audio",
        .key = "pause_on_focus_loss",
        .menu_page = SettingPage::Game,
        .menu_tier = SettingTier::Basic,
        .label = "Pause When Unfocused",
        .apply_mode = ApplyMode::Immediate,
        .help = "Pause simulation when the window loses focus",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::pause_on_focus_loss>,
        .set_bool = &SetBoolField<&Settings::pause_on_focus_loss>,
    },
});

}

std::span<const SettingSpec> AudioSettings() noexcept
{
    return kAudioSettings;
}

}
