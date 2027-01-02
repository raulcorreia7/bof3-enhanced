#include "../test_util.h"
#include "doctest.h"
#include "engine/platform/window/bundled_packs.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
struct InstalledPacks
{
    test_util::ScopedTempDir directory{"bundled-packs"};
    const std::filesystem::path& root = directory.path();
    std::string stamp = "3:1000";
    std::optional<std::vector<std::string>> index;
    std::map<std::string, std::string, std::less<>> files;
    int opens = 0;

    bool Sync()
    {
        return platform::SyncBundledPacks(
            root,
            {
                .read_stamp = [&] { return stamp; },
                .list_packs = [&] { return index; },
                .read_pack = [&](std::string_view path) -> std::optional<std::vector<std::uint8_t>>
                {
                    ++opens;
                    const auto it = files.find(path);
                    if (it == files.end())
                    {
                        return std::nullopt;
                    }
                    return std::vector<std::uint8_t>(it->second.begin(), it->second.end());
                },
            });
    }
};
} // namespace

TEST_CASE("bundled languages and mods are disjoint")
{
    for (const auto* name :
         {"languages.zip", "languages.pk4", "bof3-locale-es.zip", "bof3-locale-fr.pk4"})
    {
        CHECK(platform::IsLanguagePackName(name));
        CHECK_FALSE(platform::IsModPackName(name));
    }
    for (const auto* name : {"balance.zip", "balance.pk4"})
    {
        CHECK(platform::IsModPackName(name));
        CHECK_FALSE(platform::IsLanguagePackName(name));
    }
    CHECK_FALSE(platform::IsModPackName("readme.txt"));
}

TEST_CASE_FIXTURE(InstalledPacks, "bundled packs refresh only on a changed or incomplete install")
{
    index = {"languages/languages.zip", "languages/ignored.txt", "mods/alpha.zip",
             "mods/languages.zip", "mods/beta.pk4"};
    files = {{"languages/languages.zip", "lang-v1"},
             {"mods/alpha.zip", "alpha-v1"},
             {"mods/beta.pk4", "beta-v1"}};
    CHECK(Sync());
    CHECK(test_util::ReadText(root / "languages/languages.zip") == "lang-v1");
    CHECK(test_util::ReadText(root / "bundled-mods/alpha.zip") == "alpha-v1");
    CHECK(test_util::ReadText(root / "bundled-mods/beta.pk4") == "beta-v1");
    CHECK_FALSE(Sync());
    CHECK(opens == 3);

    stamp = "4:2000";
    index = {"languages/languages.zip", "mods/alpha.zip"};
    files["mods/alpha.zip"] = "alpha-v2";
    CHECK(Sync());
    CHECK(opens == 5);
    CHECK(test_util::ReadText(root / "bundled-mods/alpha.zip") == "alpha-v2");
    CHECK_FALSE(std::filesystem::exists(root / "bundled-mods/beta.pk4"));
    CHECK(std::filesystem::remove(root / "languages/languages.zip"));
    CHECK(Sync());
    CHECK(test_util::ReadText(root / "languages/languages.zip") == "lang-v1");
}

TEST_CASE_FIXTURE(InstalledPacks, "a failed language upgrade keeps the installed pack and retries")
{
    const auto custom = root / "languages/bof3-locale-custom.zip";
    const auto previous = root / "languages/bof3-locale-es.pk4";
    const auto next = root / "languages/bof3-locale-es.zip";
    CHECK(test_util::WriteText(custom, "user"));
    index = {"languages/bof3-locale-es.pk4", "mods/bof3-locale-es.pk4"};
    files["languages/bof3-locale-es.pk4"] = "es";
    CHECK(Sync());
    CHECK_FALSE(std::filesystem::exists(root / "bundled-mods/bof3-locale-es.pk4"));

    stamp = "4:2000";
    index.reset();
    CHECK_FALSE(Sync());
    index = {"languages/bof3-locale-es.zip"};
    CHECK_FALSE(Sync());
    CHECK(test_util::ReadText(previous) == "es");

    files[index->front()] = "nuevo";
    CHECK(Sync());
    CHECK(test_util::ReadText(next) == "nuevo");
    CHECK_FALSE(std::filesystem::exists(previous));
    stamp = "5:3000";
    index->clear();
    CHECK(Sync());
    CHECK_FALSE(std::filesystem::exists(next));
    CHECK(test_util::ReadText(custom) == "user");
}
