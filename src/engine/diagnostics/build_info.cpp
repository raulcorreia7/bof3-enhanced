#include "engine/diagnostics/build_info.h"

#ifndef BOF3_VERSION
  #define BOF3_VERSION "0.0.0"
#endif

#ifndef BOF3_GIT_COMMIT
  #define BOF3_GIT_COMMIT "unknown"
#endif

#ifndef BOF3_GIT_COMMIT_FULL
  #define BOF3_GIT_COMMIT_FULL "unknown"
#endif

#ifndef BOF3_BUILD_TYPE
  #define BOF3_BUILD_TYPE "unknown"
#endif

#ifndef BOF3_COMPILER
  #define BOF3_COMPILER "unknown"
#endif

#ifndef BOF3_BUILD_TARGET
  #define BOF3_BUILD_TARGET "unknown"
#endif

#include <format>
#include <string>
#include <string_view>

namespace engine
{

const BuildInfo& GetBuildInfo() noexcept
{
    static constexpr BuildInfo kInfo{
        .version = BOF3_VERSION,
        .git_commit = BOF3_GIT_COMMIT,
        .git_commit_full = BOF3_GIT_COMMIT_FULL,
        .build_type = BOF3_BUILD_TYPE,
        .compiler = BOF3_COMPILER,
        .target = BOF3_BUILD_TARGET,
    };
    return kInfo;
}

std::string VersionText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    return std::format("{} {} ({} {})\n", command, build.version, build.git_commit,
                       build.build_type);
}

std::string BuildInfoText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    return std::format("{} {}\nCommit: {}\nBuild type: {}\nCompiler: {}\nTarget: {}\n", command,
                       build.version, build.git_commit_full, build.build_type, build.compiler,
                       build.target);
}

}
