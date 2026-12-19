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
        .help = "Check GitHub for a newer Enhanced release after startup without blocking play",
        .default_bool = true,
        .get_bool = &GetBoolField<&Settings::update_check_automatically>,
        .set_bool = &SetBoolField<&Settings::update_check_automatically>,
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
