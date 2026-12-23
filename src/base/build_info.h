#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace runtime
{

inline constexpr char kEnhancedCommand[] = "bof3-enhanced";

struct BuildInfo
{
    const char* version;
    const char* git_commit;
    const char* git_commit_full;
    const char* decomp_git_commit;
    const char* decomp_git_commit_full;
    const char* build_type;
    const char* compiler;
    const char* target;
};

struct RuntimeModuleInfo
{
    std::string id;
    std::string version;
    std::string git_commit;
    std::string git_commit_full;
    std::string decomp_git_commit;
    std::string decomp_git_commit_full;
    std::uint32_t abi_version = 0U;
    std::string edition;
    std::string path;
};

struct ParsedVersionDisplay
{
    std::string base_version;
    std::string badge;
    std::string short_commit;
};

struct ResolvedBuildCommits
{
    std::string_view module_commit;
    std::string_view decomp_commit;
};

[[nodiscard]] const BuildInfo& GetBuildInfo() noexcept;
void SetActiveGameModuleInfo(RuntimeModuleInfo info);
[[nodiscard]] RuntimeModuleInfo GetActiveGameModuleInfo();

[[nodiscard]] ResolvedBuildCommits ResolveBuildCommits(const BuildInfo& build,
                                                       const RuntimeModuleInfo& mod,
                                                       bool full = false) noexcept;

[[nodiscard]] ParsedVersionDisplay ParseVersionDisplay(std::string_view version,
                                                       std::string_view short_commit = {});
[[nodiscard]] std::string FormatDisplayVersion(std::string_view version,
                                               std::string_view short_commit = {});

[[nodiscard]] std::string VersionText(std::string_view command);
[[nodiscard]] std::string BuildInfoText(std::string_view command);

} // namespace runtime
