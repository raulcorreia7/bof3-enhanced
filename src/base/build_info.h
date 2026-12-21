#pragma once

#include <string>
#include <string_view>

namespace engine
{

inline constexpr char kEnhancedCommand[] = "bof3-enhanced";

struct BuildInfo
{
    const char* version;
    const char* git_commit;
    const char* git_commit_full;
    const char* build_type;
    const char* compiler;
    const char* target;
};

[[nodiscard]] const BuildInfo& GetBuildInfo() noexcept;

[[nodiscard]] std::string VersionText(std::string_view command);
[[nodiscard]] std::string BuildInfoText(std::string_view command);

}
