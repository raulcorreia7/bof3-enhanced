#include "engine/diagnostics/build_info.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
#endif

#ifndef ENHANCED_GIT_COMMIT
  #define ENHANCED_GIT_COMMIT "unknown"
#endif

#ifndef ENHANCED_GIT_COMMIT_FULL
  #define ENHANCED_GIT_COMMIT_FULL "unknown"
#endif

#ifndef ENHANCED_BUILD_TYPE
  #define ENHANCED_BUILD_TYPE "unknown"
#endif

#ifndef ENHANCED_COMPILER
  #define ENHANCED_COMPILER "unknown"
#endif

#ifndef ENHANCED_BUILD_TARGET
  #define ENHANCED_BUILD_TARGET "unknown"
#endif

#include <format>
#include <string>
#include <string_view>

namespace engine
{

const BuildInfo& GetBuildInfo() noexcept
{
    static constexpr BuildInfo kInfo{
        .version = ENHANCED_VERSION,
        .git_commit = ENHANCED_GIT_COMMIT,
        .git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .build_type = ENHANCED_BUILD_TYPE,
        .compiler = ENHANCED_COMPILER,
        .target = ENHANCED_BUILD_TARGET,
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
