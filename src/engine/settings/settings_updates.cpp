#include "engine/settings/options.h"
#include "engine/settings/settings_detail.h"
#include "engine/settings/settings_table.h"

#include <array>
#include <span>

namespace engine::settings_detail
{
namespace
{

constexpr auto kUpdatesSettings = std::to_array<SettingSpec>({
    {
        .id = "updates.check_automatically",
        .type = SettingType::Bool,
        .section = "updates",
        .key = "check_automatically",
        .menu_page = SettingPage::None,
        .label = "Check for Updates Automatically",
        .apply_mode = ApplyMode::Immediate,
        .help = "Check the update feed before the startup movie without blocking startup or play",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::update_check_automatically>,
        .set_bool = &SetBoolField<&Settings::update_check_automatically>,
    },
    {
        .id = "updates.channel",
        .type = SettingType::String,
        .section = "updates",
        .key = "channel",
        .menu_page = SettingPage::None,
        .label = "Update Channel",
        .apply_mode = ApplyMode::Restart,
        .help = "Release channel: stable (latest release) or prerelease (newest release)",
        .default_string = "stable",
        .get_string = &GetStrField<&Settings::update_channel>,
        .set_string = &SetStrField<&Settings::update_channel>,
    },
    {
        .id = "updates.target",
        .type = SettingType::String,
        .section = "updates",
        .key = "target",
        .menu_page = SettingPage::None,
        .label = "Update Target",
        .apply_mode = ApplyMode::Restart,
        .help = "Release target triple; auto matches this platform",
        .default_string = "auto",
        .get_string = &GetStrField<&Settings::update_target>,
        .set_string = &SetStrField<&Settings::update_target>,
    },
    {
        .id = "updates.repository",
        .type = SettingType::String,
        .section = "updates",
        .key = "repository",
        .menu_page = SettingPage::None,
        .label = "Update Repository",
        .apply_mode = ApplyMode::Restart,
        .help = "GitHub owner/repository for the default feed and download base",
        .default_string = "raulcorreia7/bof3-enhanced",
        .get_string = &GetStrField<&Settings::update_repository>,
        .set_string = &SetStrField<&Settings::update_repository>,
    },
    {
        .id = "updates.feed_url",
        .type = SettingType::String,
        .section = "updates",
        .key = "feed_url",
        .menu_page = SettingPage::None,
        .label = "Update Feed URL",
        .apply_mode = ApplyMode::Restart,
        .help = "Release API JSON URL; empty uses the official GitHub feed for the repository",
        .default_string = "",
        .get_string = &GetStrField<&Settings::update_feed_url>,
        .set_string = &SetStrField<&Settings::update_feed_url>,
    },
    {
        .id = "updates.download_base",
        .type = SettingType::String,
        .section = "updates",
        .key = "download_base",
        .menu_page = SettingPage::None,
        .label = "Update Download Base",
        .apply_mode = ApplyMode::Restart,
        .help = "Release asset URL prefix ending with /; empty uses the official GitHub URL",
        .default_string = "",
        .get_string = &GetStrField<&Settings::update_download_base>,
        .set_string = &SetStrField<&Settings::update_download_base>,
    },
    {
        .id = "updates.allow_custom_source",
        .type = SettingType::Bool,
        .section = "updates",
        .key = "allow_custom_source",
        .menu_page = SettingPage::None,
        .label = "Allow Custom Update Source",
        .apply_mode = ApplyMode::Restart,
        .help = "Explicitly allow HTTPS update sources outside the official GitHub repository",
        .default_bool = false,
        .get_bool = &GetBoolField<&Settings::update_allow_custom_source>,
        .set_bool = &SetBoolField<&Settings::update_allow_custom_source>,
    },
    {
        .id = "updates.skip_version",
        .type = SettingType::String,
        .section = "updates",
        .key = "skip_version",
        .menu_page = SettingPage::None,
        .label = "Skipped Update Version",
        .apply_mode = ApplyMode::Immediate,
        .help = "Release version skipped by automatic update prompts",
        .default_string = "",
        .get_string = &GetStrField<&Settings::update_skip_version>,
        .set_string = &SetStrField<&Settings::update_skip_version>,
    },
});

}

std::span<const SettingSpec> UpdatesSettings() noexcept
{
    return kUpdatesSettings;
}

}
