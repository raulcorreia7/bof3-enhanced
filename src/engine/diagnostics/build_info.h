#pragma once

namespace engine
{

inline constexpr char kEnhancedCommand[] = "bof3-enhanced";

struct BuildInfo
{
    const char* version;
    const char* git_commit;
    const char* build_type;
    const char* compiler;
};

[[nodiscard]] const BuildInfo& GetBuildInfo() noexcept;

}
