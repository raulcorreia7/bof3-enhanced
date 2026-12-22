#pragma once

#include <string>
#include <string_view>

namespace runtime
{

struct ClassicBuildInfo
{
    const char* version;
    const char* git_commit;
    const char* git_commit_full;
    const char* build_type;
    const char* compiler;
    const char* target;
};

[[nodiscard]] const ClassicBuildInfo& GetBuildInfo() noexcept;

[[nodiscard]] std::string VersionText(std::string_view command = "bof3-classic");
[[nodiscard]] std::string BuildInfoText(std::string_view command = "bof3-classic");

} // namespace classic
