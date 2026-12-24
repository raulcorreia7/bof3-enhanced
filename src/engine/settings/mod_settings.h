#pragma once

#include <string>
#include <vector>

namespace runtime
{

struct ModSettings
{
    bool achievements_enabled = false;
    bool achievements_hardcore = false;
    bool achievements_notifications = true;
    std::string achievements_username{};
    bool update_check_automatically = true;
    std::string update_skip_version{};
    std::string update_channel = "stable";
    std::string update_target = "auto";
    std::string update_repository = "raulcorreia7/bof3-enhanced";
    std::string update_feed_url{};
    std::string update_download_base{};
    bool update_allow_custom_source = false;
    bool update_prompt_enabled = true;
    bool update_auto_apply = false;
    bool update_show_changelog = true;
    int update_prompt_timeout_seconds = 10;
    int update_check_frequency_hours = 0;
    bool content_enabled = true;
    bool content_auto_update = false;
    bool content_allow_custom_source = false;
    std::string content_manifest_url{};
    std::string content_manifest_file{};
    bool allow_native_mods = false;
    std::vector<std::string> mod_catalog_urls{};
};

} // namespace runtime
