#pragma once

#include "engine/core/clock.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
struct Game;
class PackSet;

inline constexpr int kDefaultHangTimeoutSec = 20;

enum class OpeningTier : std::uint16_t
{
    Auto = 0,
    Native = 1,
    Small = 720,
    Hd = 1080,
    Qhd = 1440,
};

struct ShotPresentSize
{
    int width = 0;
    int height = 0;
};

struct Options
{
    OpeningTier opening_tier = OpeningTier::Auto;
    bool opening_tier_given = false;
    std::filesystem::path disc;
    std::string disc_url{};
    std::string vfs_url{};
    std::filesystem::path config;
    std::filesystem::path save_dir;
    std::filesystem::path shader_dir;
    std::filesystem::path update_dir;
    std::filesystem::path replay_config_dir;
    std::filesystem::path trace_file;
    std::filesystem::path frametime_log;
    std::vector<std::filesystem::path> packs;
    std::shared_ptr<const PackSet> pack_files;
    std::optional<std::string> packed_config;
    std::filesystem::path asset_pack;
    std::filesystem::path texture_dump;
    std::filesystem::path log_file;
    std::string log_level{};
    std::string log_channels{};
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool version = false;
    bool build_info = false;
    bool doctor = false;
    bool check_update = false;
    bool update_on_next_launch = false;
    bool force_update = false;
    std::string update_channel;
    bool load_only = false;
    bool list_missing = false;
    std::string save_cmd;
    std::filesystem::path save_mcr;
    std::filesystem::path save_io;
    int save_slot = 0;
    std::string save_format;
    std::vector<core::clock::VBlankAnchor> dump_at;
    std::string dump_path;
    unsigned internal_res = 0;
    bool internal_res_given = false;
    std::uint32_t soak_seed = 0;
    std::filesystem::path mods_dir;
    bool watch_mods = false;
    bool hot_reload = false;
    bool allow_native_mods = false;
    bool unrestricted_mods = false;
    std::filesystem::path game_module;
    std::vector<std::string> mod_ids;
    std::vector<std::string> mod_sources;
    bool plugin = false;
    std::uint32_t victory_seed = 0;
    std::filesystem::path input_script;
    std::filesystem::path dev_script;
    std::vector<std::string> dev_cmds;
    bool dev_ipc = false;
    std::filesystem::path dev_report;

    bool headless = false;
    bool offscreen = false;
    bool mute_audio = false;
    bool unthrottled = false;
    bool fast_cd_load = false;
    bool vanilla = false;
    bool safe_mode = false;
    bool dev_mode = false;
    bool gpu_debug = false;
    unsigned turbo = 0;
    std::string ui_open;
    std::string open_menu;
    std::string lang;
    std::string renderer;
    std::int64_t frames = 0;
    std::string until_image;
    std::vector<core::clock::VBlankAnchor> shots;
    std::optional<ShotPresentSize> shot_present;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path export_text;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::filesystem::path digest_log;
    std::filesystem::path crash_dir;
    std::filesystem::path decode_crash;
    std::filesystem::path replay_crash;
    std::filesystem::path record_input;
    std::filesystem::path load_snapshot;
    std::filesystem::path save_snapshot;
    std::filesystem::path sim_setup;
    int hang_timeout = kDefaultHangTimeoutSec;
    std::optional<bool> fullscreen_override;
    std::optional<int> frame_limit_override;
    std::vector<std::string> set_overrides;
    std::string parse_error;
};

[[nodiscard]] std::optional<bool> ParseBoolText(std::string_view text);
[[nodiscard]] bool ExpandPresetOverrides(std::string_view preset_name,
                                         std::vector<std::string>& out_assignments,
                                         std::string& error_out);
std::string HelpText(bool all, const runtime::Game& game, std::string_view command = {});
Options ParseOptions(int argc, char** argv);

#ifdef ENHANCED_PK4
using PackLoaderFn = void (*)(Options&);
void SetPackLoader(PackLoaderFn fn) noexcept;
void LoadPacks(Options& options);
#endif

} // namespace runtime
