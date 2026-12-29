#include "doctest.h"
#include "engine/core/fs/fs.h"
#include "engine/platform/window/bundled_packs.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{

std::vector<std::uint8_t> Bytes(std::string_view text)
{
    const auto* p = reinterpret_cast<const std::uint8_t*>(text.data());
    return {p, p + text.size()};
}

std::string ReadText(const std::filesystem::path& path)
{
    const auto data = core::fs::ReadFileBytes(path);
    CHECK(data.has_value());
    if (!data)
    {
        return {};
    }
    return {reinterpret_cast<const char*>(data->data()), data->size()};
}

} // namespace

TEST_CASE("bundled packs name filters")
{
    CHECK(platform::IsLanguagePackName("languages.zip"));
    CHECK(platform::IsLanguagePackName("languages.pk4"));
    CHECK(!platform::IsLanguagePackName("mod.zip"));
    CHECK(!platform::IsLanguagePackName("mod.pk4"));
    CHECK(platform::IsModPackName("balance.zip"));
    CHECK(platform::IsModPackName("balance.pk4"));
    CHECK(!platform::IsModPackName("languages.zip"));
    CHECK(!platform::IsModPackName("languages.pk4"));
    CHECK(!platform::IsModPackName("readme.txt"));
}

TEST_CASE("bundled packs sync and pruning")
{
    std::error_code ec;
    const std::filesystem::path root =
        std::filesystem::temp_directory_path(ec) / "bof3_bundled_packs_test";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    CHECK(!ec);

    std::string stamp = "3:1000";
    std::vector<std::string> manifest = {
        "languages/languages.zip", "languages/ignored.txt", "mods/alpha.zip",
        "mods/languages.zip",      "mods/beta.pk4",
    };
    std::map<std::string, std::vector<std::uint8_t>, std::less<>> files = {
        {"languages/languages.zip", Bytes("lang-v1")},
        {"mods/alpha.zip", Bytes("alpha-v1")},
        {"mods/beta.pk4", Bytes("beta-v1")},
    };
    std::atomic<int> opens{0};

    const platform::BundledPackSource source{
        .read_stamp = [&] { return stamp; },
        .list_packs = [&] { return manifest; },
        .read_pack = [&](std::string_view asset_path) -> std::optional<std::vector<std::uint8_t>>
        {
            opens.fetch_add(1);
            const auto it = files.find(asset_path);
            return it == files.end() ? std::nullopt : std::optional(it->second);
        },
    };

    CHECK(platform::SyncBundledPacks(root, source));
    CHECK(opens.load() == 3);
    CHECK(ReadText(root / "languages/languages.zip") == "lang-v1");
    CHECK(ReadText(root / "bundled-mods/alpha.zip") == "alpha-v1");
    CHECK(ReadText(root / "bundled-mods/beta.pk4") == "beta-v1");

    CHECK(!platform::SyncBundledPacks(root, source));
    CHECK(opens.load() == 3);

    stamp = "4:2000";
    manifest = {"languages/languages.zip", "mods/alpha.zip"};
    files["mods/alpha.zip"] = Bytes("alpha-v2");
    CHECK(platform::SyncBundledPacks(root, source));
    CHECK(opens.load() == 5);
    CHECK(ReadText(root / "bundled-mods/alpha.zip") == "alpha-v2");
    CHECK(!std::filesystem::exists(root / "bundled-mods/beta.pk4", ec));

    std::filesystem::remove_all(root, ec);
}
