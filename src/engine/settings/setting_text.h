#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

struct Settings;

[[nodiscard]] std::string FormatSettingValue(const Settings& settings, std::string_view id);

bool ApplySettingText(Settings& settings, std::string_view id, std::string_view value,
                      std::string& error_out);

[[nodiscard]] std::vector<std::string_view> MatchingSettingIds(std::string_view prefix);

[[nodiscard]] std::vector<std::string_view> SearchSettingIds(std::string_view query);

} // namespace runtime
