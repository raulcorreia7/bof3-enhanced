#include "base/build_info.h"

#include <doctest.h>

TEST_CASE("build info: FormatDisplayVersion formats stable, prerelease, and commit variants")
{
    CHECK(runtime::FormatDisplayVersion("0.8.0", "a1b2c3d") == "v0.8.0 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("v0.8.0", "a1b2c3d") == "v0.8.0 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("V0.8.0", "a1b2c3d") == "v0.8.0 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-rc.1", "a1b2c3d") == "v0.8.0 RC 1 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-rc2", "a1b2c3d") == "v0.8.0 RC 2 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-rc", "a1b2c3d") == "v0.8.0 RC (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("v0.8.0-beta.2", "a1b2c3d") == "v0.8.0 Beta 2 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-alpha.3", "a1b2c3d") == "v0.8.0 Alpha 3 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-dev.4", "a1b2c3d") == "v0.8.0 Dev 4 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0-nightly", "a1b2c3d") == "v0.8.0 nightly (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0+build.9", "a1b2c3d") == "v0.8.0 (a1b2c3d)");
    CHECK(runtime::FormatDisplayVersion("0.8.0", "unknown") == "v0.8.0");
    CHECK(runtime::FormatDisplayVersion("0.8.0-rc.1", "UNKNOWN") == "v0.8.0 RC 1");
    CHECK(runtime::FormatDisplayVersion("0.8.0", "") == "v0.8.0");
    CHECK(runtime::FormatDisplayVersion("", "unknown").empty());
}

TEST_CASE("build info: ParseVersionDisplay separates base version, badge, and commit")
{
    const runtime::ParsedVersionDisplay parsed =
        runtime::ParseVersionDisplay("v0.8.0-rc.3+meta", "deadbee");
    CHECK(parsed.base_version == "v0.8.0");
    CHECK(parsed.badge == "RC 3");
    CHECK(parsed.short_commit == "deadbee");

    const runtime::ParsedVersionDisplay no_commit =
        runtime::ParseVersionDisplay("0.8.0-beta1", "unknown");
    CHECK(no_commit.base_version == "v0.8.0");
    CHECK(no_commit.badge == "Beta 1");
    CHECK(no_commit.short_commit.empty());
}

TEST_CASE("build info: ResolveBuildCommits falls back to engine build commits when empty")
{
    const runtime::BuildInfo build{
        .version = "0.8.0",
        .git_commit = "1111111",
        .git_commit_full = "1111111111111111",
        .decomp_git_commit = "2222222",
        .decomp_git_commit_full = "2222222222222222",
        .build_type = "Debug",
        .compiler = "GCC",
        .target = "linux-x64",
    };
    const runtime::RuntimeModuleInfo empty_mod{};
    const runtime::ResolvedBuildCommits fallback = runtime::ResolveBuildCommits(build, empty_mod);
    CHECK(fallback.module_commit == "1111111");
    CHECK(fallback.decomp_commit == "2222222");

    const runtime::ResolvedBuildCommits fallback_full =
        runtime::ResolveBuildCommits(build, empty_mod, true);
    CHECK(fallback_full.module_commit == "1111111111111111");
    CHECK(fallback_full.decomp_commit == "2222222222222222");

    const runtime::RuntimeModuleInfo custom_mod{
        .id = "bof3-test",
        .version = "0.8.0",
        .git_commit = "aaaaaaa",
        .git_commit_full = "aaaaaaaaaaaaaaaa",
        .decomp_git_commit = "bbbbbbb",
        .decomp_git_commit_full = "bbbbbbbbbbbbbbbb",
        .abi_version = 1U,
        .edition = "enhanced",
        .path = {},
    };
    const runtime::ResolvedBuildCommits custom = runtime::ResolveBuildCommits(build, custom_mod);
    CHECK(custom.module_commit == "aaaaaaa");
    CHECK(custom.decomp_commit == "bbbbbbb");
}
