#include "base/build_info.h"

#include "build_commit.h"

#ifndef ENHANCED_VERSION
  #define ENHANCED_VERSION "0.0.0"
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

#ifndef DECOMP_GIT_COMMIT
  #define DECOMP_GIT_COMMIT "unknown"
#endif

#ifndef DECOMP_GIT_COMMIT_FULL
  #define DECOMP_GIT_COMMIT_FULL "unknown"
#endif

#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace runtime
{
namespace
{
std::mutex s_module_info_mutex;
RuntimeModuleInfo s_module_info;
bool s_has_module_info = false;

RuntimeModuleInfo DefaultModuleInfo()
{
    const BuildInfo& build = GetBuildInfo();
    return RuntimeModuleInfo{
        .id = "bof3-enhanced-game",
        .version = build.version,
        .git_commit = build.git_commit,
        .git_commit_full = build.git_commit_full,
        .decomp_git_commit = build.decomp_git_commit,
        .decomp_git_commit_full = build.decomp_git_commit_full,
        .abi_version = 1U,
        .edition = "enhanced",
        .path = {},
    };
}
} // namespace

const BuildInfo& GetBuildInfo() noexcept
{
    static constexpr BuildInfo kInfo{
        .version = ENHANCED_VERSION,
        .git_commit = ENHANCED_GIT_COMMIT,
        .git_commit_full = ENHANCED_GIT_COMMIT_FULL,
        .decomp_git_commit = DECOMP_GIT_COMMIT,
        .decomp_git_commit_full = DECOMP_GIT_COMMIT_FULL,
        .build_type = ENHANCED_BUILD_TYPE,
        .compiler = ENHANCED_COMPILER,
        .target = ENHANCED_BUILD_TARGET,
    };
    return kInfo;
}

void SetActiveGameModuleInfo(RuntimeModuleInfo info)
{
    const std::scoped_lock lock(s_module_info_mutex);
    s_module_info = std::move(info);
    s_has_module_info = true;
}

RuntimeModuleInfo GetActiveGameModuleInfo()
{
    const std::scoped_lock lock(s_module_info_mutex);
    if (s_has_module_info)
    {
        return s_module_info;
    }
    return DefaultModuleInfo();
}

std::string VersionText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    const RuntimeModuleInfo mod = GetActiveGameModuleInfo();
    const std::string_view mod_commit = mod.git_commit.empty() ? std::string_view(build.git_commit)
                                                               : std::string_view(mod.git_commit);
    const std::string_view decomp_commit = mod.decomp_git_commit.empty()
                                               ? std::string_view(build.decomp_git_commit)
                                               : std::string_view(mod.decomp_git_commit);
    return std::format("{} {} ({} {})\nGame module: {} {} ({}, ABI {})\nDecomp: {}\n", command,
                       build.version, build.git_commit, build.build_type, mod.id, mod.version,
                       mod_commit, mod.abi_version, decomp_commit);
}

std::string BuildInfoText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    const RuntimeModuleInfo mod = GetActiveGameModuleInfo();
    const std::string_view mod_commit = mod.git_commit_full.empty()
                                            ? std::string_view(build.git_commit_full)
                                            : std::string_view(mod.git_commit_full);
    const std::string_view decomp_commit = mod.decomp_git_commit_full.empty()
                                               ? std::string_view(build.decomp_git_commit_full)
                                               : std::string_view(mod.decomp_git_commit_full);
    std::string out =
        std::format("{} {}\nCommit: {}\nGame module: {} {} ({}, ABI {})\n", command, build.version,
                    build.git_commit_full, mod.id, mod.version, mod_commit, mod.abi_version);
    if (!mod.path.empty())
    {
        out += std::format("Game module path: {}\n", mod.path);
    }
    out += std::format("Decomp commit: {}\nBuild type: {}\nCompiler: {}\nTarget: {}\n",
                       decomp_commit, build.build_type, build.compiler, build.target);
    return out;
}

}
