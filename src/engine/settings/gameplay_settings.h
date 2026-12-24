#pragma once

#include "console/spu/audio.h"

#include "api/runtime/gameplay.h"

#include <array>
#include <cstddef>
#include <string>

namespace runtime
{

inline constexpr unsigned kUncappedFastForwardSpeed = 0U;
inline constexpr unsigned kDefaultFastForwardSpeed = 4U;
inline constexpr unsigned kMinFastForwardSpeed = 1U;
inline constexpr unsigned kMaxFastForwardSpeed = 100U;
inline constexpr unsigned kMaxFastForwardPreset = 32U;
inline constexpr int kInstantMessageSpeed = 0;
inline constexpr int kMaxMessageSpeed = 64;
inline constexpr int kDefaultRewindMemoryMb = 32;
inline constexpr int kMinRewindMemoryMb = 0;
inline constexpr int kMaxRewindMemoryMb = 4096;
inline constexpr int kMinRewindMemoryUiMb = 8;
inline constexpr int kMaxRewindMemoryUiMb = 256;
inline constexpr int kMinCrashBackupMinutes = 0;
inline constexpr int kMaxCrashBackupMinutes = 1440;
inline constexpr int kMaxCrashBackupUiMinutes = 60;
inline constexpr int kFastForwardAudioTimeStretch =
    static_cast<int>(psx::FastForwardAudioMode::TimeStretch);
inline constexpr int kFastForwardAudioPitchShift =
    static_cast<int>(psx::FastForwardAudioMode::PitchShift);
inline constexpr int kFastForwardAudioMute = static_cast<int>(psx::FastForwardAudioMode::Mute);
inline constexpr std::size_t kRadialSlotCount = 6UZ;
inline constexpr std::array<int, runtime::kMaxSortLists> kDefaultSortOrders = []() constexpr
{
    std::array<int, runtime::kMaxSortLists> values{};
    values.fill(runtime::kSortOrderNone);
    return values;
}();

struct GameplaySettings
{
    unsigned fast_forward_speed = kDefaultFastForwardSpeed;
    bool fast_forward_toggle = false;
    bool battle_fast_forward = false;
    int fast_forward_audio = kFastForwardAudioTimeStretch;
    bool rewind_enabled = false;
    int rewind_memory_mb = kDefaultRewindMemoryMb;
    int glyph_style = 0;
    int vibration_strength = 0;
    bool vibration_combat = true;
    bool vibration_field = true;
    bool vibration_ui = true;
    int screen_shake = 0;
    bool feedback_audio_ducking = false;
    bool turbo_confirm = false;
    int touch_opacity = 65;
    int touch_scale = 100;
    int touch_layout = 1;
    int touch_stick_mode = 0;
    bool touch_haptics = true;
    bool touch_auto_dim = true;
    bool input_display = false;
    bool info_panel = false;
    bool master_alert = false;
    bool suspend_on_quit = false;
    bool auto_save_area = false;
    bool skip_logo = false;
    int opening_movie_tier = 0;
    bool title_settings_shortcut = true;
    int crash_backup_minutes = 0;
    bool fast_cd_load = false;
    bool loading_turbo = false;
    bool asset_cache = true;
    bool async_texture_decode = true;
    bool async_rewind = true;
    int message_speed = 1;
    bool quick_title = true;
    bool fix_desert_notes = false;
    runtime::RngMode rng_mode = runtime::RngMode::Original;
    bool fix_item_rollback = false;
    bool intro_fade = false;
    std::string memcard_slot1 = "card1.mcr";
    std::string memcard_slot2 = "card2.mcr";
#if defined(ENHANCED_SAVE_STATES) && ENHANCED_SAVE_STATES
    std::array<std::string, kRadialSlotCount> radial_slots = {
        "save", "load", "rewind", "fast_forward", "fast_story", "menu",
    };
#else
    std::array<std::string, kRadialSlotCount> radial_slots = {
        "card_save", "screenshot", "pause", "fast_forward", "fast_story", "menu",
    };
#endif
    std::array<int, runtime::kMaxSortLists> sort_orders = kDefaultSortOrders;
};

} // namespace runtime
