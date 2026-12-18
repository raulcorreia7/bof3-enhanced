#include "engine/update.h"

#include <cstdio>
#include <string>
#include <string_view>

namespace
{
int g_failures = 0;

void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::fprintf(stderr, "update_test:%d: FAILED: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)
}

int main()
{
    CHECK(engine::CompareVersions("0.3.0", "0.3.0") == 0);
    CHECK(engine::CompareVersions("0.3.0", "v0.3.0") == 0);
    CHECK(engine::CompareVersions("0.3.0", "0.4.0") < 0);
    CHECK(engine::CompareVersions("1.2.0", "1.10.0") < 0);
    CHECK(engine::CompareVersions("0.3.0-rc.1", "0.3.0") < 0);
    CHECK(engine::CompareVersions("0.3.0", "0.3.0-rc.1") > 0);

    std::string tag;
    CHECK(engine::ParseLatestReleaseTag(
        R"({"name":"Enhanced 0.4.0","tag_name":"v0.4.0","prerelease":false})", tag));
    CHECK(tag == "v0.4.0");
    CHECK(!engine::ParseLatestReleaseTag(R"({"name":"no tag"})", tag));
    CHECK(!engine::ParseLatestReleaseTag(R"({"tag_name":"../evil"})", tag));

    std::string hash;
    constexpr std::string_view kSums =
        "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4  a.tar.gz\n"
        "AC790F93B1AB0C880A1DCA56AEC38E18C38B7FCC05BA3DBD4F73B9D348218D7E *b.tar.gz\n";
    CHECK(engine::ParseChecksumForAsset(kSums, "b.tar.gz", hash));
    CHECK(hash == "ac790f93b1ab0c880a1dca56aec38e18c38b7fcc05ba3dbd4f73b9d348218d7e");
    CHECK(!engine::ParseChecksumForAsset(kSums, "c.tar.gz", hash));
    CHECK(!engine::ParseChecksumForAsset("not-a-hash  a.tar.gz\n", "a.tar.gz", hash));

    CHECK(engine::ReleaseAssetName("0.4.0", "linux-x64") == "bof3-enhanced-0.4.0-linux-x64.tar.gz");
    CHECK(engine::ReleaseAssetName("v0.4.0", "macos-arm64") ==
          "bof3-enhanced-0.4.0-macos-arm64.tar.gz");
    CHECK(engine::ReleaseAssetName("0.4.0", "windows-x64") ==
          "bof3-enhanced-0.4.0-windows-x64.zip");
    return g_failures == 0 ? 0 : 1;
}
