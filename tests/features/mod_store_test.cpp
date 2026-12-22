#include "features/mods/mod_store.h"
#include "platform/net/http_client.h"
#include <picosha2.h>

#include <cstddef>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <zip.h>

namespace
{

std::vector<std::byte> BuildTestPk4(std::string_view id)
{
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / ("bof3_store_test_" + std::string(id) + ".pk4");
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    int err = 0;
    zip_t* z = zip_open(tmp.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    CHECK(z != nullptr);
    if (z != nullptr)
    {
        const std::string manifest =
            "api_version = 1\napi = 1\nid = \"" + std::string(id) +
            "\"\nname = \"Test Pack\"\ndescription = \"Offline test pack.\"\nversion = \"1.0.0\"\n"
            "author = \"Test\"\n";
        const std::string script = "mods.on(\"battle_start\", function() end)\n";
        zip_source_t* s1 = zip_source_buffer(z, manifest.data(), manifest.size(), 0);
        zip_source_t* s2 = zip_source_buffer(z, script.data(), script.size(), 0);
        CHECK(s1 != nullptr);
        CHECK(s2 != nullptr);
        if (s1 != nullptr && s2 != nullptr)
        {
            CHECK(zip_file_add(z, "mod.toml", s1, ZIP_FL_ENC_UTF_8) >= 0);
            CHECK(zip_file_add(z, "scripts/control.luau", s2, ZIP_FL_ENC_UTF_8) >= 0);
        }
        CHECK(zip_close(z) == 0);
    }

    std::ifstream in(tmp, std::ios::binary | std::ios::ate);
    std::vector<std::byte> bytes;
    if (in)
    {
        const auto sz = in.tellg();
        in.seekg(0);
        bytes.resize(static_cast<std::size_t>(sz));
        in.read(reinterpret_cast<char*>(bytes.data()), sz);
    }
    std::filesystem::remove(tmp, ec);
    return bytes;
}

TEST_CASE("mod_store: custom catalog sources")
{
    CHECK(platform::net::IsAllowedUserSourceURL("https://example.org/mods/catalog.toml"));
    CHECK(!platform::net::IsAllowedUserSourceURL("http://example.org/catalog.toml"));
    CHECK(!platform::net::IsAllowedUserSourceURL("https://user@example.org/catalog.toml"));
    CHECK(!platform::net::IsAllowedUserSourceURL("https://example.org/../catalog.toml"));

    constexpr std::string_view kCustomCatalog = R"(
version = 1

[[packs]]
id = "custom-pack"
name = "Custom Pack"
description = "Hosted by a user-added source."
url = "https://example.org/mods/custom-pack.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 512
)";
    const auto strict = runtime::ParseModCatalog(kCustomCatalog);
    CHECK(strict.ok);
    CHECK(strict.entries.empty());
    const auto custom = runtime::ParseModCatalog(kCustomCatalog, true);
    CHECK(custom.ok);
    CHECK(custom.entries.size() == 1U);
    if (custom.entries.size() == 1U)
    {
        CHECK(custom.entries[0].custom_source);
    }
}

TEST_CASE("mod_store: url allowlist")
{
    CHECK(platform::net::IsAllowedModStoreURL(runtime::kDefaultModCatalogURL));
    CHECK(platform::net::IsAllowedReleaseURL(runtime::kDefaultModCatalogURL));
    CHECK(platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://github.com/raulcorreia7/bof3-enhanced/releases/latest/download/SHA256SUMS.txt"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://api.github.com/repos/raulcorreia7/bof3-enhanced/releases/latest"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://objects.githubusercontent.com/github-production-release-asset-2e65be/test"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://release-assets.githubusercontent.com/github-production-release-asset/test"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://github-releases.githubusercontent.com/github-production-release-asset/test"));
    CHECK(!platform::net::IsAllowedReleaseURL(
        "https://api.github.com/repos/other/bof3-enhanced/releases/latest"));
    CHECK(!platform::net::IsAllowedReleaseURL(
        "https://api.github.com/repos/raulcorreia7/bof3-enhanced/issues"));
    CHECK(!platform::net::IsAllowedReleaseURL(
        "https://github.com/raulcorreia7/bof3-enhanced/issues"));
    CHECK(!platform::net::IsAllowedReleaseURL(
        "https://github.com/raulcorreia7/other/releases/download/v1/file.pk4"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "http://github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml"));
    CHECK(!platform::net::IsAllowedModStoreURL("https://evil.example/bof3-mods/catalog.toml"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/other/repo/releases/download/v1/bad.pk4"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/../secret"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://user@github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/latest/download/catalog.toml\n"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/%2e%2e/secret"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/%2fsecret"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/%5csecret"));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/%00secret"));
}

TEST_CASE("mod_store: pack id validation")
{
    CHECK(runtime::IsValidStorePackID("second-wind"));
    CHECK(runtime::IsValidStorePackID("field-triage"));
    CHECK(runtime::IsValidStorePackID("a1"));
    CHECK(!runtime::IsValidStorePackID(""));
    CHECK(!runtime::IsValidStorePackID("../evil"));
    CHECK(!runtime::IsValidStorePackID("Upper"));
    CHECK(!runtime::IsValidStorePackID("-leading"));
    CHECK(!runtime::IsValidStorePackID("trailing-"));
    CHECK(!runtime::IsValidStorePackID("a/b"));
    CHECK(!runtime::IsValidStorePackID("bad--id"));
}

TEST_CASE("mod_store: catalog parsing")
{
    constexpr std::string_view kGoodCatalog = R"(
version = 1

[[packs]]
id = "second-wind"
name = "Second Wind"
description = "Comeback recovery."
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 1024

[[packs]]
id = "../bad"
name = "Bad"
url = "https://evil.example/bad.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 128
)";
    const auto parsed = runtime::ParseModCatalog(kGoodCatalog);
    CHECK(parsed.ok);
    CHECK(parsed.entries.size() == 1U);
    if (parsed.entries.size() == 1U)
    {
        CHECK(parsed.entries.front().id == "second-wind");
        CHECK(parsed.entries.front().bytes == 1024U);
    }

    const auto bad_ver = runtime::ParseModCatalog("version = 2\npacks = []\n");
    CHECK(!bad_ver.ok);

    constexpr std::string_view kDupCatalog = R"(
version = 1

[[packs]]
id = "second-wind"
name = "Second Wind"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 1024

[[packs]]
id = "second-wind"
name = "Duplicate"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 2048
)";
    const auto dup = runtime::ParseModCatalog(kDupCatalog);
    CHECK(dup.ok);
    CHECK(dup.entries.size() == 1U);
    if (dup.entries.size() == 1U)
    {
        CHECK(dup.entries.front().bytes == 1024U);
    }
}

TEST_CASE("mod_store: offline install and remove")
{
    const std::vector<std::byte> pk4 = BuildTestPk4("second-wind");
    CHECK(!pk4.empty());
    const auto* begin = reinterpret_cast<const unsigned char*>(pk4.data());
    const std::string digest = picosha2::hash256_hex_string(begin, begin + pk4.size());

    const std::filesystem::path mods_dir =
        std::filesystem::temp_directory_path() / "bof3_mod_store_test_dir";
    std::error_code ec;
    std::filesystem::remove_all(mods_dir, ec);

    runtime::StorePackEntry entry{
        .id = "second-wind",
        .name = "Second Wind",
        .description = "Test",
        .url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4",
        .sha256 = digest,
        .bytes = pk4.size(),
    };

    runtime::StorePackEntry wrong_size = entry;
    wrong_size.bytes = pk4.size() + 1U;
    CHECK(!runtime::InstallModFromBytes(wrong_size, pk4, mods_dir).ok);

    runtime::StorePackEntry wrong_sha = entry;
    wrong_sha.sha256 = std::string(64U, '0');
    CHECK(!runtime::InstallModFromBytes(wrong_sha, pk4, mods_dir).ok);

    const std::vector<std::byte> garbage(32U, std::byte{0x41});
    const auto* g_begin = reinterpret_cast<const unsigned char*>(garbage.data());
    runtime::StorePackEntry bad_zip = entry;
    bad_zip.bytes = garbage.size();
    bad_zip.sha256 = picosha2::hash256_hex_string(g_begin, g_begin + garbage.size());
    CHECK(!runtime::InstallModFromBytes(bad_zip, garbage, mods_dir).ok);

    const auto installed = runtime::InstallModFromBytes(entry, pk4, mods_dir);
    CHECK(installed.ok);
    CHECK(std::filesystem::exists(mods_dir / "second-wind.pk4"));
    CHECK(!std::filesystem::exists(mods_dir / ".second-wind.pk4.tmp"));

    const auto removed = runtime::RemoveInstalledMod("second-wind", mods_dir);
    CHECK(removed.ok);
    CHECK(!std::filesystem::exists(mods_dir / "second-wind.pk4"));

    std::filesystem::remove_all(mods_dir, ec);
}

TEST_CASE("mod_store: semver and update status")
{
    const auto a = runtime::ParseSemVer("1.0.0-alpha");
    const auto a1 = runtime::ParseSemVer("1.0.0-alpha.1");
    const auto b = runtime::ParseSemVer("1.0.0-beta");
    const auto rel = runtime::ParseSemVer("v1.0.0+build.5");
    const auto next = runtime::ParseSemVer("1.1.0");
    CHECK(a.has_value());
    CHECK(a1.has_value());
    CHECK(b.has_value());
    CHECK(rel.has_value());
    CHECK(next.has_value());
    if (a && a1 && b && rel && next)
    {
        CHECK(runtime::CompareSemVer(*a, *a1) < 0);
        CHECK(runtime::CompareSemVer(*a1, *b) < 0);
        CHECK(runtime::CompareSemVer(*b, *rel) < 0);
        CHECK(runtime::CompareSemVer(*rel, *next) < 0);
    }
    CHECK(!runtime::ParseSemVer("01.0.0").has_value());
    CHECK(!runtime::ParseSemVer("1.0.0-").has_value());
    CHECK(!runtime::ParseSemVer("invalid").has_value());

    constexpr std::string_view kSemVerCatalog = R"(
version = 1
[[packs]]
id = "haptic-feedback"
name = "Haptic Feedback"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.1.0/haptic-feedback.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 512
version = "1.1.0"
api_version = 1
min_engine_version = "0.2.0"
)";
    const auto parsed = runtime::ParseModCatalog(kSemVerCatalog);
    CHECK(parsed.ok);
    CHECK(parsed.entries.size() == 1U);
    if (parsed.entries.size() == 1U)
    {
        const auto& entry = parsed.entries.front();
        const auto upd = runtime::CheckModUpdateStatus(entry, "1.0.0", true, "", 1, "0.5.0");
        CHECK(upd.state == runtime::ModUpdateState::UpdateAvailable);
        CHECK(upd.badge == "Update Available");
        CHECK(runtime::CheckModUpdateStatus(entry, "1.1.0", true, "", 1, "0.5.0").state ==
              runtime::ModUpdateState::UpToDate);
        runtime::StorePackEntry future_entry = entry;
        future_entry.api_version = 2;
        CHECK(runtime::CheckModUpdateStatus(future_entry, "1.0.0", true, "", 1, "0.5.0").state ==
              runtime::ModUpdateState::Incompatible);
        CHECK(runtime::CheckModUpdateStatus(entry, "1.0.0", true, "", 2, "0.5.0").state ==
              runtime::ModUpdateState::UpdateAvailable);
        CHECK(runtime::CheckModUpdateStatus(entry, "1.0.0", true, "", 1, "0.1.9").state ==
              runtime::ModUpdateState::Incompatible);
        CHECK(runtime::CheckModUpdateStatus(entry, "", false, "", 1, "0.5.0").state ==
              runtime::ModUpdateState::NotInstalled);
    }

    constexpr std::string_view kMovieCatalog = R"(
schema = 1
[[packs]]
id = "opening-60fps"
name = "Opening Movie 60fps"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/opening-60fps.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 1024
version = "1.0.0"
category = "movie"
schema = 1
)";
    const auto movie_parsed = runtime::ParseModCatalog(kMovieCatalog);
    CHECK(movie_parsed.ok);
    CHECK(movie_parsed.entries.size() == 1U);
    if (movie_parsed.entries.size() == 1U)
    {
        const auto& movie = movie_parsed.entries.front();
        CHECK(movie.category == "movie");
        CHECK(movie.restart_required);
        CHECK(movie.api_version == 1);
    }
    CHECK_FALSE(runtime::ParseModCatalog("schema = 2\n[[packs]]\n").ok);
}

TEST_CASE("mod_store: remove prefixed pack name")
{
    const std::filesystem::path mods_dir =
        std::filesystem::temp_directory_path() / "bof3_mod_store_prefixed_test";
    std::error_code ec;
    std::filesystem::remove_all(mods_dir, ec);
    std::filesystem::create_directories(mods_dir, ec);
    const std::filesystem::path prefixed = mods_dir / "bof3-sample-pack.pk4";
    {
        std::ofstream out(prefixed, std::ios::binary);
        out << "stub";
    }
    CHECK(std::filesystem::exists(prefixed));
    const auto removed = runtime::RemoveInstalledMod("sample-pack", mods_dir);
    CHECK(removed.ok);
    CHECK_FALSE(std::filesystem::exists(prefixed));
    std::filesystem::remove_all(mods_dir, ec);
}

}

TEST_CASE("mod_store: async worker lifecycle")
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3_mod_worker_test_dir";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        runtime::ModStoreWorker worker(dir, {});
        CHECK(!worker.Busy());
        CHECK(!worker.RequestInstall("missing-pack"));
        CHECK(worker.Poll().empty());
    }
    std::filesystem::remove_all(dir, ec);
}
