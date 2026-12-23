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

#include <array>
#include <cctype>
#include <cstddef>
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

struct PrereleaseLabel
{
    std::string_view token;
    std::string_view label;
};

constexpr std::array<PrereleaseLabel, 4> kPrereleaseLabels{{
    {"rc", "RC"},
    {"alpha", "Alpha"},
    {"beta", "Beta"},
    {"dev", "Dev"},
}};

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb))
        {
            return false;
        }
    }
    return true;
}

std::string_view TrimLeadingSeparators(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == '.' || text.front() == '-' || text.front() == '_'))
    {
        text.remove_prefix(1U);
    }
    return text;
}

std::string NormalizeCommit(std::string_view short_commit)
{
    if (short_commit.empty() || EqualsIgnoreCase(short_commit, "unknown"))
    {
        return {};
    }
    return std::string(short_commit);
}

std::string FormatPrereleaseBadge(std::string_view prerelease)
{
    if (prerelease.empty())
    {
        return {};
    }
    for (const PrereleaseLabel& entry : kPrereleaseLabels)
    {
        if (prerelease.size() < entry.token.size() ||
            !EqualsIgnoreCase(prerelease.substr(0U, entry.token.size()), entry.token))
        {
            continue;
        }
        const std::string_view suffix =
            TrimLeadingSeparators(prerelease.substr(entry.token.size()));
        if (suffix.empty())
        {
            return std::string(entry.label);
        }
        const std::string_view sep_before = prerelease.substr(entry.token.size());
        const bool has_sep =
            !sep_before.empty() &&
            (sep_before.front() == '.' || sep_before.front() == '-' || sep_before.front() == '_');
        const bool starts_digit = std::isdigit(static_cast<unsigned char>(suffix.front())) != 0;
        if (has_sep || starts_digit)
        {
            return std::format("{} {}", entry.label, suffix);
        }
    }
    return std::string(prerelease);
}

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

ResolvedBuildCommits ResolveBuildCommits(const BuildInfo& build, const RuntimeModuleInfo& mod,
                                         bool full) noexcept
{
    const std::string_view mod_raw = full ? mod.git_commit_full : mod.git_commit;
    const std::string_view build_raw =
        full ? std::string_view(build.git_commit_full) : std::string_view(build.git_commit);
    const std::string_view mod_decomp = full ? mod.decomp_git_commit_full : mod.decomp_git_commit;
    const std::string_view build_decomp = full ? std::string_view(build.decomp_git_commit_full)
                                               : std::string_view(build.decomp_git_commit);
    return {
        .module_commit = mod_raw.empty() ? build_raw : mod_raw,
        .decomp_commit = mod_decomp.empty() ? build_decomp : mod_decomp,
    };
}

ParsedVersionDisplay ParseVersionDisplay(std::string_view version, std::string_view short_commit)
{
    ParsedVersionDisplay out;
    out.short_commit = NormalizeCommit(short_commit);
    if (version.empty())
    {
        return out;
    }
    if (version.front() == 'v' || version.front() == 'V')
    {
        version.remove_prefix(1U);
    }
    const std::size_t plus = version.find('+');
    if (plus != std::string_view::npos)
    {
        version = version.substr(0U, plus);
    }
    if (version.empty())
    {
        return out;
    }
    const std::size_t dash = version.find('-');
    const std::string_view core =
        dash == std::string_view::npos ? version : version.substr(0U, dash);
    const std::string_view prerelease =
        dash == std::string_view::npos ? std::string_view{} : version.substr(dash + 1U);
    out.base_version = std::format("v{}", core);
    out.badge = FormatPrereleaseBadge(prerelease);
    return out;
}

std::string FormatDisplayVersion(std::string_view version, std::string_view short_commit)
{
    const ParsedVersionDisplay parsed = ParseVersionDisplay(version, short_commit);
    std::string out = parsed.base_version;
    if (!parsed.badge.empty())
    {
        if (!out.empty())
        {
            out += ' ';
        }
        out += parsed.badge;
    }
    if (!parsed.short_commit.empty())
    {
        if (!out.empty())
        {
            out += ' ';
        }
        out += std::format("({})", parsed.short_commit);
    }
    return out;
}

std::string VersionText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    const RuntimeModuleInfo mod = GetActiveGameModuleInfo();
    const ResolvedBuildCommits commits = ResolveBuildCommits(build, mod);
    return std::format("{} {} ({})\nGame module: {} {} ({}, ABI {})\nDecomp: {}\n", command,
                       FormatDisplayVersion(build.version, build.git_commit), build.build_type,
                       mod.id, mod.version, commits.module_commit, mod.abi_version,
                       commits.decomp_commit);
}

std::string BuildInfoText(std::string_view command)
{
    const BuildInfo& build = GetBuildInfo();
    const RuntimeModuleInfo mod = GetActiveGameModuleInfo();
    const ResolvedBuildCommits commits = ResolveBuildCommits(build, mod, true);
    std::string out = std::format("{} {}\nCommit: {}\nGame module: {} {} ({}, ABI {})\n", command,
                                  FormatDisplayVersion(build.version), build.git_commit_full,
                                  mod.id, mod.version, commits.module_commit, mod.abi_version);
    if (!mod.path.empty())
    {
        out += std::format("Game module path: {}\n", mod.path);
    }
    out += std::format("Decomp commit: {}\nBuild type: {}\nCompiler: {}\nTarget: {}\n",
                       commits.decomp_commit, build.build_type, build.compiler, build.target);
    return out;
}

} // namespace runtime
