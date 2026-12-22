#include "app/classic/build_info.h"

#include "build_commit.h"

#ifndef BOF3_CLASSIC_VERSION
  #define BOF3_CLASSIC_VERSION "0.0.0"
#endif
#ifndef BOF3_CLASSIC_BUILD_TYPE
  #define BOF3_CLASSIC_BUILD_TYPE "unknown"
#endif
#ifndef BOF3_CLASSIC_COMPILER
  #define BOF3_CLASSIC_COMPILER "unknown"
#endif
#ifndef BOF3_CLASSIC_BUILD_TARGET
  #define BOF3_CLASSIC_BUILD_TARGET "unknown"
#endif

#include <format>
#include <string>
#include <string_view>

namespace runtime
{

const ClassicBuildInfo& GetBuildInfo() noexcept
{
    static constexpr ClassicBuildInfo kInfo{
        .version = BOF3_CLASSIC_VERSION,
        .git_commit = ENHANCED_GIT_COMMIT,
        .git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .build_type = BOF3_CLASSIC_BUILD_TYPE,
        .compiler = BOF3_CLASSIC_COMPILER,
        .target = BOF3_CLASSIC_BUILD_TARGET,
    };
    return kInfo;
}

std::string VersionText(std::string_view command)
{
    const ClassicBuildInfo& build = GetBuildInfo();
    return std::format("{} {} ({} {})\n", command, build.version, build.git_commit,
                       build.build_type);
}

std::string BuildInfoText(std::string_view command)
{
    const ClassicBuildInfo& build = GetBuildInfo();
    return std::format("{} {}\nCommit: {}\nBuild type: {}\nCompiler: {}\nTarget: {}\n", command,
                       build.version, build.git_commit_full, build.build_type, build.compiler,
                       build.target);
}

} // namespace classic
