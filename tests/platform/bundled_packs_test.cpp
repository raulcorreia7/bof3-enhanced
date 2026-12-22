#include "base/fs.h"
#include "platform/window/bundled_packs.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

std::vector<std::uint8_t> Bytes(std::string_view text)
{
    const auto* p = reinterpret_cast<const std::uint8_t*>(text.data());
    return {p, p + text.size()};
}

std::string ReadText(const std::filesystem::path& path)
{
    const auto data = core::ReadFileBytes(path);
    if (!data)
    {
        Check(false);
        return {};
    }
    return {reinterpret_cast<const char*>(data->data()), data->size()};
}

void TestPackNameFilters()
{
    Check(platform::IsLanguagePackName("languages.pk4"));
    Check(!platform::IsLanguagePackName("mod.pk4"));
    Check(platform::IsModPackName("balance.pk4"));
    Check(!platform::IsModPackName("languages.pk4"));
    Check(!platform::IsModPackName("readme.txt"));
}

void TestPackSyncAndPruning()
{
    std::error_code ec;
    const std::filesystem::path root =
        std::filesystem::temp_directory_path(ec) / "bof3_bundled_packs_test";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    Check(!ec);

    std::string stamp = "3:1000";
    std::vector<std::string> manifest = {
        "languages/languages.pk4", "languages/ignored.txt", "mods/alpha.pk4",
        "mods/languages.pk4",      "mods/beta.pk4",
    };
    std::map<std::string, std::vector<std::uint8_t>, std::less<>> files = {
        {"languages/languages.pk4", Bytes("lang-v1")},
        {"mods/alpha.pk4", Bytes("alpha-v1")},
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

    Check(platform::SyncBundledPacks(root, source));
    Check(opens.load() == 3);
    Check(ReadText(root / "languages/languages.pk4") == "lang-v1");
    Check(ReadText(root / "bundled-mods/alpha.pk4") == "alpha-v1");
    Check(ReadText(root / "bundled-mods/beta.pk4") == "beta-v1");

    Check(!platform::SyncBundledPacks(root, source));
    Check(opens.load() == 3);

    stamp = "4:2000";
    manifest = {"languages/languages.pk4", "mods/alpha.pk4"};
    files["mods/alpha.pk4"] = Bytes("alpha-v2");
    Check(platform::SyncBundledPacks(root, source));
    Check(opens.load() == 5);
    Check(ReadText(root / "bundled-mods/alpha.pk4") == "alpha-v2");
    Check(!std::filesystem::exists(root / "bundled-mods/beta.pk4", ec));

    std::filesystem::remove_all(root, ec);
}

} // namespace

int main()
{
    TestPackNameFilters();
    TestPackSyncAndPruning();
    return 0;
}
