#include "../test_util.h"
#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/layout/hud_layout.h"
#include "engine/modding/catalog_provider.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/mod_manager.h"
#include "engine/modding/mod_store.h"
#include "engine/platform/net/http_client.h"
#include "engine/platform/net/transport.h"
#include "engine/settings/options.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <zip.h>

namespace
{

void WriteTestPack(const std::filesystem::path& path,
                   const std::vector<std::pair<std::string, std::string>>& files)
{
    std::unique_ptr<zip_t, decltype(&zip_discard)> archive{
        zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, nullptr), zip_discard};
    CHECK(archive != nullptr);
    if (!archive)
    {
        return;
    }
    for (const auto& [name, content] : files)
    {
        auto* source = zip_source_buffer(archive.get(), content.data(), content.size(), 0);
        CHECK(source != nullptr);
        if (!source)
        {
            return;
        }
        if (zip_file_add(archive.get(), name.c_str(), source, ZIP_FL_ENC_UTF_8) < 0)
        {
            zip_source_free(source);
            FAIL("Cannot add fixture entry " << name);
            return;
        }
    }
    auto* handle = archive.release();
    if (zip_close(handle) < 0)
    {
        archive.reset(handle);
        FAIL("Cannot close fixture archive");
    }
}

std::vector<std::byte>
BuildTestPk4WithFiles(std::string_view id,
                      const std::vector<std::pair<std::string, std::string>>& files)
{
    const test_util::ScopedTempDir root("store-pack");
    const auto tmp = root.path() / (std::string(id) + ".zip");
    WriteTestPack(tmp, files);
    std::ifstream in(tmp, std::ios::binary | std::ios::ate);
    std::vector<std::byte> bytes;
    if (in)
    {
        const auto sz = in.tellg();
        in.seekg(0);
        bytes.resize(static_cast<std::size_t>(sz));
        in.read(reinterpret_cast<char*>(bytes.data()), sz);
    }
    return bytes;
}

std::vector<std::byte> BuildTestPk4(std::string_view id)
{
    const std::string manifest =
        "api_version = 1\napi = 1\nid = \"" + std::string(id) +
        "\"\nname = \"Test Pack\"\ndescription = \"Offline test pack.\"\nversion = \"1.0.0\"\n"
        "author = \"Test\"\n";
    const std::string script = "mods.on(\"battle_start\", function() end)\n";
    return BuildTestPk4WithFiles(id, {{"mod.toml", manifest}, {"scripts/control.luau", script}});
}

std::string HashBytesHex(const std::vector<std::byte>& data)
{
    return core::hash::Sha256::Hex(data);
}

std::vector<std::byte> ToByteVector(std::string_view text)
{
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    return {raw, raw + text.size()};
}

std::vector<modding::ModStoreResult> WaitForWorkerResults(modding::ModStoreWorker& worker,
                                                          std::size_t expected_count)
{
    std::vector<modding::ModStoreResult> out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (out.size() < expected_count && std::chrono::steady_clock::now() < deadline)
    {
        auto polled = worker.Poll();
        for (auto& item : polled)
        {
            out.push_back(std::move(item));
        }
        if (out.size() < expected_count)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return out;
}

class MockStoreTransport final : public platform::net::ITransport
{
public:
    std::map<std::string, std::vector<std::byte>> files;
    std::string gate_uri;
    mutable std::mutex gate_mutex;
    mutable std::condition_variable gate_cv;
    mutable bool gate_entered = false;
    bool gate_released = true;

    void ReleaseGate() noexcept
    {
        {
            std::lock_guard lock(gate_mutex);
            gate_released = true;
        }
        gate_cv.notify_all();
    }

    [[nodiscard]] bool Supports(platform::net::TransportScheme scheme) const noexcept override
    {
        return scheme != platform::net::TransportScheme::Unknown;
    }

    [[nodiscard]] platform::net::TransferResult
    Fetch(std::string_view uri, std::size_t max_bytes,
          platform::net::TransferPolicy policy) const override
    {
        if (!platform::net::IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "blocked by policy"};
        }
        const auto it = files.find(std::string(uri));
        if (it == files.end())
        {
            return {.ok = false, .body = {}, .error = "not found"};
        }
        if (it->second.size() > max_bytes)
        {
            return {.ok = false, .body = {}, .error = "too large"};
        }
        if (!gate_uri.empty() && uri == gate_uri)
        {
            std::unique_lock lock(gate_mutex);
            gate_entered = true;
            gate_cv.notify_all();
            gate_cv.wait(lock, [this] { return gate_released; });
        }
        return {.ok = true, .body = it->second, .error = {}};
    }
};

class BlockingCatalogProvider final : public modding::CatalogProvider
{
public:
    std::mutex mutex;
    std::condition_variable cv;
    bool release = false;
    mutable std::atomic<int> calls{0};

    [[nodiscard]] std::string_view Name() const noexcept override { return "blocking-test"; }

    [[nodiscard]] modding::StoreCatalogResult FetchCatalog() const override
    {
        calls.fetch_add(1, std::memory_order_acq_rel);
        auto* self = const_cast<BlockingCatalogProvider*>(this);
        std::unique_lock lock(self->mutex);
        self->cv.notify_all();
        self->cv.wait(lock, [self] { return self->release; });
        return {.ok = false, .entries = {}, .error = "stopped"};
    }

    [[nodiscard]] platform::net::TransferResult
    FetchPack(const modding::StorePackEntry& entry) const override
    {
        (void)entry;
        return {.ok = false, .body = {}, .error = "unused"};
    }
};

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
url = "https://example.org/mods/custom-pack.zip"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 512
)";
    const auto strict = modding::ParseModCatalog(kCustomCatalog);
    CHECK(strict.ok);
    CHECK(strict.entries.empty());
    const auto custom = modding::ParseModCatalog(kCustomCatalog, true);
    CHECK(custom.ok);
    CHECK(custom.entries.size() == 1U);
    if (custom.entries.size() == 1U)
    {
        CHECK(custom.entries[0].custom_source);
    }
}

TEST_CASE("mod_store: url allowlist")
{
    CHECK(platform::net::IsAllowedModStoreURL(modding::kDefaultModCatalogURL));
    CHECK(!platform::net::IsAllowedModStoreURL(
        "https://raw.githubusercontent.com/raulcorreia7/bof3-mods/main/catalog.toml"));
    CHECK(platform::net::IsAllowedReleaseURL(modding::kDefaultModCatalogURL));
    CHECK(platform::net::IsAllowedModStoreURL(
        "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.zip"));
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
    CHECK(modding::IsValidStorePackID("second-wind"));
    CHECK(modding::IsValidStorePackID("field-triage"));
    CHECK(modding::IsValidStorePackID("a1"));
    CHECK(!modding::IsValidStorePackID(""));
    CHECK(!modding::IsValidStorePackID("../evil"));
    CHECK(!modding::IsValidStorePackID("Upper"));
    CHECK(!modding::IsValidStorePackID("-leading"));
    CHECK(!modding::IsValidStorePackID("trailing-"));
    CHECK(!modding::IsValidStorePackID("a/b"));
    CHECK(!modding::IsValidStorePackID("bad--id"));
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
    const auto parsed = modding::ParseModCatalog(kGoodCatalog);
    CHECK(parsed.ok);
    CHECK(parsed.entries.size() == 1U);
    if (parsed.entries.size() == 1U)
    {
        CHECK(parsed.entries.front().id == "second-wind");
        CHECK(parsed.entries.front().bytes == 1024U);
    }

    std::string catalog = "schema = 1\n";
    for (std::size_t i = 0; i < 513U; ++i)
    {
        catalog += std::format(R"([[packs]]
id = "entry-{}"
name = "Tables"
description = "{}"
url = "https://example.org/tables.zip"
sha256 = "{}"
bytes = 268435457
)",
                               i, std::string(512, 'x'), std::string(64, 'a'));
    }
    const auto many = modding::ParseModCatalog(catalog, true);
    CHECK(many.ok);
    CHECK(many.entries.size() == 513U);

    std::string large(kGoodCatalog);
    large.replace(large.find("bytes = 1024"), std::string_view("bytes = 1024").size(),
                  "bytes = 268435457");
    CHECK(modding::ParseModCatalog(large).entries.size() == 1U);
    large.insert(large.find("bytes = "), "category = \"textures\"\n");
    const auto textures = modding::ParseModCatalog(large);
    CHECK(textures.entries.size() == 1U);
    if (!textures.entries.empty())
    {
        CHECK(textures.entries.front().TransferLimit() == 268435457U);
    }

    const auto bad_ver = modding::ParseModCatalog("version = 2\npacks = []\n");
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
    const auto dup = modding::ParseModCatalog(kDupCatalog);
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
    const std::string digest = core::hash::Sha256::Hex(pk4);

    const std::filesystem::path mods_dir =
        std::filesystem::temp_directory_path() / "bof3_mod_store_test_dir";
    std::error_code ec;
    std::filesystem::remove_all(mods_dir, ec);

    modding::StorePackEntry entry{
        .id = "second-wind",
        .name = "Second Wind",
        .description = "Test",
        .url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.2.1/second-wind.pk4",
        .sha256 = digest,
        .bytes = pk4.size(),
    };

    modding::StorePackEntry wrong_size = entry;
    wrong_size.bytes = pk4.size() + 1U;
    CHECK(!modding::InstallModFromBytes(wrong_size, pk4, mods_dir).ok);

    modding::StorePackEntry wrong_sha = entry;
    wrong_sha.sha256 = std::string(64U, '0');
    CHECK(!modding::InstallModFromBytes(wrong_sha, pk4, mods_dir).ok);

    const std::vector<std::byte> garbage(32U, std::byte{0x41});
    modding::StorePackEntry bad_zip = entry;
    bad_zip.bytes = garbage.size();
    bad_zip.sha256 = core::hash::Sha256::Hex(garbage);
    CHECK(!modding::InstallModFromBytes(bad_zip, garbage, mods_dir).ok);

    const auto installed = modding::InstallModFromBytes(entry, pk4, mods_dir);
    CHECK(installed.ok);
    CHECK(std::filesystem::exists(mods_dir / "second-wind.zip"));
    CHECK(!std::filesystem::exists(mods_dir / ".second-wind.zip.tmp"));

    // Installing over legacy .pk4 / bof3-*.pk4 / bof3-*.zip cleans them up.
    {
        std::ofstream(mods_dir / "second-wind.pk4", std::ios::binary) << "legacy";
        std::ofstream(mods_dir / "bof3-second-wind.pk4", std::ios::binary) << "legacy-prefixed";
        std::ofstream(mods_dir / "bof3-second-wind.zip", std::ios::binary) << "prefixed";
    }
    const auto reinstalled_clean = modding::InstallModFromBytes(entry, pk4, mods_dir);
    CHECK(reinstalled_clean.ok);
    CHECK(std::filesystem::exists(mods_dir / "second-wind.zip"));
    CHECK(!std::filesystem::exists(mods_dir / "second-wind.pk4"));
    CHECK(!std::filesystem::exists(mods_dir / "bof3-second-wind.pk4"));
    CHECK(!std::filesystem::exists(mods_dir / "bof3-second-wind.zip"));

    const auto removed = modding::RemoveInstalledMod("second-wind", mods_dir);
    CHECK(removed.ok);
    CHECK(!std::filesystem::exists(mods_dir / "second-wind.zip"));

    // Malicious Zip-Slip archives must be rejected by both PackArchive::Open and ModStore install.
    for (const std::string& bad_entry :
         {std::string("../escape.txt"), std::string("scripts/../../escape.luau"),
          std::string("/etc/passwd")})
    {
        const std::vector<std::byte> slip_bytes = BuildTestPk4WithFiles(
            "zipslip", {{"mod.toml", "api_version = 1\napi = 1\nid = \"zipslip\"\nname = \"Slip\"\n"
                                     "version = \"1.0.0\"\n"},
                        {bad_entry, "pwned"}});
        CHECK(!slip_bytes.empty());
        const std::filesystem::path slip_zip = mods_dir / "slip_probe.zip";
        std::filesystem::create_directories(mods_dir, ec);
        {
            std::ofstream out(slip_zip, std::ios::binary);
            out.write(reinterpret_cast<const char*>(slip_bytes.data()),
                      static_cast<std::streamsize>(slip_bytes.size()));
        }
        CHECK(runtime::PackArchive::Open(slip_zip) == nullptr);
        std::filesystem::remove(slip_zip, ec);

        modding::StorePackEntry slip_entry = entry;
        slip_entry.id = "zipslip";
        slip_entry.bytes = slip_bytes.size();
        slip_entry.sha256 = core::hash::Sha256::Hex(slip_bytes);
        CHECK(!modding::InstallModFromBytes(slip_entry, slip_bytes, mods_dir).ok);
        CHECK(!std::filesystem::exists(mods_dir / "zipslip.zip"));
    }

    std::filesystem::remove_all(mods_dir, ec);
}

TEST_CASE("mod_store: canonical presentation packs follow enabled order and masks")
{
    const test_util::ScopedTempDir root("presentation-mods");
    const auto archive = root.path() / "base.zip";
    const auto layer = root.path() / "accent";
    WriteTestPack(archive, {{"mod.toml", "schema = 1\nid = 'base'\nname = 'Base'\n"},
                            {"ASSETS/MATERIALS/areas/024/ground.MAT.TOML", "schema = 1\n"},
                            {"assets/textures/areas/024/ground.rgba", "rgba"}});
    CHECK(test_util::WriteText(layer / "mod.toml",
                               "schema = 1\nid = 'accent'\nname = 'Accent'\npriority = 2\n"));
    CHECK(test_util::WriteText(layer / "assets/lighting/area_024.toml", "schema = 1\n"));
    CHECK(test_util::WriteText(layer / "assets/textures/areas", ""));

    runtime::Options options;
    options.mods_dir = root.path();
    options.mod_ids = {"accent", "base"};
    options.headless = true;
    options.offscreen = true;
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{settings, settings};
    modding::ModManager manager;
    CHECK(manager.Open(options, root, {}, settings, overrides));
    const std::vector<std::filesystem::path> expected{archive, layer};
    const auto paths = manager.TexturePackPaths();
    CHECK(paths == expected);
    runtime::PackSet mounted;
    for (const auto& path : paths)
    {
        mounted.Add(path == archive ? runtime::PackArchive::Open(path)
                                    : runtime::PackArchive::OpenDirectory(path));
    }
    CHECK(mounted.Find("assets/materials/areas/024/ground.mat.toml") == runtime::PackEntry::File);
    CHECK(mounted.Find("assets/textures/areas/024/ground.rgba") == runtime::PackEntry::Hidden);
    CHECK(manager.Toggle(0, settings, overrides));
    CHECK(manager.TexturePackPaths() == std::vector<std::filesystem::path>{archive});

    options.vanilla = true;
    modding::ModManager vanilla;
    CHECK(vanilla.Open(options, root, {}, settings, overrides));
    CHECK(vanilla.TexturePackPaths().empty());
    CHECK(vanilla.SessionMediaPaths().empty());
}

TEST_CASE("mod_store: canonical documents and images are selectable without a legacy payload")
{
    const test_util::ScopedTempDir root("presentation-docs");
    const auto archive = root.path() / "mods" / "style.zip";
    CHECK(std::filesystem::create_directory(archive.parent_path()));
    const auto write = [&](const std::string& path, const std::string& data)
    {
        WriteTestPack(archive,
                      {{"mod.toml", "schema = 1\nid = 'style'\nname = 'Style'\n"}, {path, data}});
    };
    for (const auto* path : {"assets/materials/area/stone.mat.toml", "assets/lighting/global.toml",
                             "assets/spells/ability_091.vfx.toml"})
    {
        CAPTURE(path);
        write(path, "schema = 1\n");
        CHECK(modding::ReadModFile(archive).has_value());
        write(path, "schema = true\n");
        CHECK_FALSE(modding::ReadModFile(archive).has_value());
    }
    write("assets/spells/ability_091.toml", "schema = 1\n");
    CHECK_FALSE(modding::ReadModFile(archive).has_value());
    write("assets/textures/.rgba", "rgba");
    CHECK_FALSE(modding::ReadModFile(archive).has_value());
    write("assets/materials/stone/channel.ktx2", "");
    CHECK_FALSE(modding::ReadModFile(archive).has_value());
    for (const bool declared : {false, true})
    {
        std::string manifest = "schema = 1\nid = 'style'\nname = 'Style'\n";
        if (declared)
        {
            manifest += "textures = true\n";
        }
        WriteTestPack(archive, {{"mod.toml", manifest},
                                {"assets/lighting/global.toml", "schema = 1\n"},
                                {"media/render/8x12-0123456789abcdef.rgba",
                                 std::string(32U * 48U * 4U, 'x')}});
        CHECK(modding::ReadModFile(archive).has_value() == declared);
    }

    const std::string sprite = "assets/sprites/actors/hero/walk/front.rgba";
    write(sprite, "rgba");
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{settings, settings};
    const auto reopen = [&](bool toggle)
    {
        modding::ModManager manager;
        CHECK(manager.Open({}, root, root, settings, overrides));
        if (toggle)
        {
            CHECK(manager.TexturePackPaths().empty());
            CHECK(manager.Toggle(0, settings, overrides));
        }
        return manager.TexturePackPaths();
    };
    CHECK(reopen(true) == std::vector<std::filesystem::path>{archive});
    CHECK(reopen(false) == std::vector<std::filesystem::path>{archive});
    write(sprite, "bgra");
    CHECK(reopen(false).empty());
}

TEST_CASE("mod_store: semver and update status")
{
    const auto a = modding::ParseSemVer("1.0.0-alpha");
    const auto a1 = modding::ParseSemVer("1.0.0-alpha.1");
    const auto b = modding::ParseSemVer("1.0.0-beta");
    const auto rel = modding::ParseSemVer("v1.0.0+build.5");
    const auto next = modding::ParseSemVer("1.1.0");
    CHECK(a.has_value());
    CHECK(a1.has_value());
    CHECK(b.has_value());
    CHECK(rel.has_value());
    CHECK(next.has_value());
    if (a && a1 && b && rel && next)
    {
        CHECK(modding::CompareSemVer(*a, *a1) < 0);
        CHECK(modding::CompareSemVer(*a1, *b) < 0);
        CHECK(modding::CompareSemVer(*b, *rel) < 0);
        CHECK(modding::CompareSemVer(*rel, *next) < 0);
    }
    CHECK(!modding::ParseSemVer("01.0.0").has_value());
    CHECK(!modding::ParseSemVer("1.0.0-").has_value());
    CHECK(!modding::ParseSemVer("invalid").has_value());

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
    const auto parsed = modding::ParseModCatalog(kSemVerCatalog);
    CHECK(parsed.ok);
    CHECK(parsed.entries.size() == 1U);
    if (parsed.entries.size() == 1U)
    {
        const auto& entry = parsed.entries.front();
        const auto upd = modding::CheckModUpdateStatus(entry, "1.0.0", true, "", 1, "0.5.0");
        CHECK(upd.state == modding::ModUpdateState::UpdateAvailable);
        CHECK(upd.badge == "Update Available");
        CHECK(modding::CheckModUpdateStatus(entry, "1.1.0", true, "", 1, "0.5.0").state ==
              modding::ModUpdateState::UpToDate);
        modding::StorePackEntry future_entry = entry;
        future_entry.api_version = 2;
        CHECK(modding::CheckModUpdateStatus(future_entry, "1.0.0", true, "", 1, "0.5.0").state ==
              modding::ModUpdateState::Incompatible);
        CHECK(modding::CheckModUpdateStatus(entry, "1.0.0", true, "", 2, "0.5.0").state ==
              modding::ModUpdateState::UpdateAvailable);
        CHECK(modding::CheckModUpdateStatus(entry, "1.0.0", true, "", 1, "0.1.9").state ==
              modding::ModUpdateState::Incompatible);
        CHECK(modding::CheckModUpdateStatus(entry, "", false, "", 1, "0.5.0").state ==
              modding::ModUpdateState::NotInstalled);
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
    const auto movie_parsed = modding::ParseModCatalog(kMovieCatalog);
    CHECK(movie_parsed.ok);
    CHECK(movie_parsed.entries.size() == 1U);
    if (movie_parsed.entries.size() == 1U)
    {
        const auto& movie = movie_parsed.entries.front();
        CHECK(movie.category == "movie");
        CHECK(movie.restart_required);
        CHECK(movie.api_version == 1);
    }
    CHECK_FALSE(modding::ParseModCatalog("schema = 2\n[[packs]]\n").ok);
}

TEST_CASE("mod_store: remove prefixed pack name")
{
    const std::filesystem::path mods_dir =
        std::filesystem::temp_directory_path() / "bof3_mod_store_prefixed_test";
    std::error_code ec;
    std::filesystem::remove_all(mods_dir, ec);
    std::filesystem::create_directories(mods_dir, ec);
    const std::filesystem::path prefixed = mods_dir / "bof3-sample-pack.zip";
    const std::filesystem::path legacy = mods_dir / "sample-pack.pk4";
    const std::filesystem::path legacy_prefixed = mods_dir / "bof3-sample-pack.pk4";
    {
        std::ofstream(prefixed, std::ios::binary) << "stub";
        std::ofstream(legacy, std::ios::binary) << "legacy";
        std::ofstream(legacy_prefixed, std::ios::binary) << "legacy-prefixed";
    }
    CHECK(std::filesystem::exists(prefixed));
    CHECK(std::filesystem::exists(legacy));
    CHECK(std::filesystem::exists(legacy_prefixed));
    const auto removed = modding::RemoveInstalledMod("sample-pack", mods_dir);
    CHECK(removed.ok);
    CHECK_FALSE(std::filesystem::exists(prefixed));
    CHECK_FALSE(std::filesystem::exists(legacy));
    CHECK_FALSE(std::filesystem::exists(legacy_prefixed));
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
        modding::ModStoreWorker worker(dir, {});
        CHECK(!worker.Busy());
        CHECK(!worker.RequestInstall("missing-pack"));
        CHECK(worker.Poll().empty());
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("mod_store: default_enabled parsing")
{
    constexpr std::string_view kCatalog = R"(
schema = 1

[[packs]]
id = "omitted-flag"
name = "Omitted Flag"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/omitted.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 128

[[packs]]
id = "enabled-flag"
name = "Enabled Flag"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/enabled.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 256
default_enabled = true

[[packs]]
id = "disabled-flag"
name = "Disabled Flag"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/disabled.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 512
default_enabled = false

[[packs]]
id = "invalid-flag"
name = "Invalid Flag"
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/invalid.pk4"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
bytes = 512
default_enabled = "yes"
)";
    const auto parsed = modding::ParseModCatalog(kCatalog);
    CHECK(parsed.ok);
    CHECK(parsed.entries.size() == 3U);
    if (parsed.entries.size() != 3U)
    {
        return;
    }
    CHECK(parsed.entries[0].id == "omitted-flag");
    CHECK_FALSE(parsed.entries[0].default_enabled);
    CHECK(parsed.entries[1].id == "enabled-flag");
    CHECK(parsed.entries[1].default_enabled);
    CHECK(parsed.entries[2].id == "disabled-flag");
    CHECK_FALSE(parsed.entries[2].default_enabled);
}

TEST_CASE("mod_store: worker refresh, install, and reload")
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "bof3_mod_store_e2e_test_dir";
    const std::filesystem::path mods_dir = root / "mods";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const std::string script_manifest =
        "schema = 1\napi = 1\nid = \"script-default\"\nname = \"Script Default\"\n"
        "version = \"1.0.0\"\ndefault_enabled = true\n";
    const auto script_pk4 = BuildTestPk4WithFiles(
        "script-default", {{"mod.toml", script_manifest}, {"scripts/control.luau", "return\n"}});

    const std::string asset_manifest =
        "schema = 1\nid = \"widescreen-hud\"\nname = \"Widescreen HUD\"\nversion = \"1.0.0\"\n"
        "default_enabled = true\nui_layout = \"hud_layout.toml\"\n";
    const std::string hud_layout = "schema = 1\n[profiles.\"16:9\"]\ndialog_max_width = 0.66\n";
    const auto asset_pk4 = BuildTestPk4WithFiles(
        "widescreen-hud", {{"mod.toml", asset_manifest}, {"hud_layout.toml", hud_layout}});

    const std::string catalog_uri = "https://example.org/bof3/catalog.toml";
    const std::string catalog = std::format("schema = 1\n"
                                            "[[packs]]\n"
                                            "id = \"script-default\"\n"
                                            "name = \"Script Default\"\n"
                                            "url = \"script-default.zip\"\n"
                                            "sha256 = \"{}\"\n"
                                            "bytes = {}\n"
                                            "version = \"1.0.0\"\n"
                                            "default_enabled = true\n\n"
                                            "[[packs]]\n"
                                            "id = \"widescreen-hud\"\n"
                                            "name = \"Widescreen HUD\"\n"
                                            "url = \"widescreen-hud.zip\"\n"
                                            "sha256 = \"{}\"\n"
                                            "bytes = {}\n"
                                            "version = \"1.0.0\"\n"
                                            "default_enabled = true\n",
                                            HashBytesHex(script_pk4), script_pk4.size(),
                                            HashBytesHex(asset_pk4), asset_pk4.size());

    auto transport = std::make_shared<MockStoreTransport>();
    transport->files[catalog_uri] = ToByteVector(catalog);
    transport->files["https://example.org/bof3/script-default.zip"] = script_pk4;
    transport->files["https://example.org/bof3/widescreen-hud.zip"] = asset_pk4;

    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = catalog_uri, .label = "mock", .official = false}, transport);

    {
        modding::ModStoreWorker worker(mods_dir, modding::CatalogProviders({provider}));
        CHECK(worker.Status() == modding::CatalogStatus::Idle);
        CHECK(worker.RequestRefresh());
        const auto refreshed = WaitForWorkerResults(worker, 1U);
        CHECK(refreshed.size() == 1U);
        if (refreshed.size() != 1U)
        {
            std::filesystem::remove_all(root, ec);
            return;
        }
        CHECK(refreshed[0].task == modding::ModStoreTask::RefreshCatalog);
        CHECK(refreshed[0].ok);
        CHECK(refreshed[0].catalog_status == modding::CatalogStatus::Ready);
        CHECK(worker.Status() == modding::CatalogStatus::Ready);
        CHECK(refreshed[0].catalog.size() == 2U);
        if (refreshed[0].catalog.size() != 2U)
        {
            std::filesystem::remove_all(root, ec);
            return;
        }
        CHECK(refreshed[0].catalog[0].default_enabled);
        CHECK(refreshed[0].catalog[1].default_enabled);

        {
            std::lock_guard lock(transport->gate_mutex);
            transport->gate_uri = "https://example.org/bof3/script-default.zip";
            transport->gate_entered = false;
            transport->gate_released = false;
        }

        struct GateGuard
        {
            MockStoreTransport* t;

            ~GateGuard() { t->ReleaseGate(); }
        } gate_guard{transport.get()};

        CHECK(worker.RequestInstall("script-default"));
        CHECK_FALSE(worker.RequestInstall("script-default"));
        CHECK(worker.RequestInstall("widescreen-hud"));
        transport->ReleaseGate();
        const auto installed = WaitForWorkerResults(worker, 2U);
        CHECK(installed.size() == 2U);
        if (installed.size() != 2U)
        {
            std::filesystem::remove_all(root, ec);
            return;
        }
        for (const auto& res : installed)
        {
            CHECK(res.task == modding::ModStoreTask::InstallPack);
            CHECK(res.ok);
            CHECK(res.default_enabled);
            CHECK(res.pack_status == modding::PackStatus::Installed);
            CHECK(std::filesystem::exists(mods_dir / std::format("{}.zip", res.id)));
            CHECK_FALSE(std::filesystem::exists(mods_dir / std::format(".{}.zip.tmp", res.id)));
        }
        CHECK_FALSE(worker.Busy());
    }

    // DiscoverMods reloads both packs cleanly and classifies default_enabled eligibility.
    {
        const auto discovered = modding::DiscoverMods(mods_dir);
        CHECK(discovered.size() == 2U);
        bool saw_hud = false;
        bool saw_script = false;
        for (const auto& pack : discovered)
        {
            if (pack.id == "widescreen-hud")
            {
                saw_hud = true;
                CHECK(pack.default_enabled);
                CHECK_FALSE(pack.mod.has_value());
                CHECK(pack.scripts.empty());
                CHECK_FALSE(pack.native.has_value());
                CHECK_FALSE(pack.ui_layout.empty());
                CHECK(runtime::ApplyWidescreenHUDLayout(pack.ui_layout));
                CHECK(runtime::ActiveWidescreenHUDLayout() != nullptr);
                CHECK(runtime::ApplyWidescreenHUDLayout({}));
                CHECK(runtime::ActiveWidescreenHUDLayout() == nullptr);
            }
            else if (pack.id == "script-default")
            {
                saw_script = true;
                CHECK(pack.default_enabled);
                CHECK(pack.mod.has_value());
                CHECK_FALSE(pack.scripts.empty());
            }
        }
        CHECK(saw_hud);
        CHECK(saw_script);
    }

    // Staging invariant: CanAddMod rejects <id>.zip while present, allows once staged,
    // and renaming to bof3-<id>.zip preserves exactly two unique discovered packs.
    {
        CHECK_FALSE(modding::CanAddMod(mods_dir, "widescreen-hud"));
        for (const std::string_view id : {"script-default", "widescreen-hud"})
        {
            const auto raw_zip = mods_dir / std::format("{}.zip", id);
            const auto staged = mods_dir / std::format(".{}.zip.staging", id);
            std::filesystem::rename(raw_zip, staged, ec);
            CHECK_FALSE(ec);
            CHECK(modding::CanAddMod(mods_dir, id));
            const auto pack = modding::ReadModFile(staged);
            CHECK(pack.has_value());
            if (pack.has_value())
            {
                CHECK(pack->id == id);
            }
            const auto prefixed = mods_dir / std::format("bof3-{}.zip", id);
            std::filesystem::rename(staged, prefixed, ec);
            CHECK_FALSE(ec);
            CHECK_FALSE(std::filesystem::exists(raw_zip));
            CHECK(std::filesystem::exists(prefixed));
        }
        CHECK(modding::DiscoverMods(mods_dir).size() == 2U);
    }

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("mod_store: worker rejects corrupted sha256")
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "bof3_mod_store_corrupt_test_dir";
    const std::filesystem::path mods_dir = root / "mods";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto good_pk4 = BuildTestPk4("corrupt-pack");
    const std::string expected_sha = HashBytesHex(good_pk4);
    std::vector<std::byte> tampered = good_pk4;
    CHECK(!tampered.empty());
    if (tampered.empty())
    {
        return;
    }
    tampered.back() =
        static_cast<std::byte>(std::to_integer<unsigned char>(tampered.back()) ^ 0xFFU);

    const std::string catalog_uri = "https://example.org/bof3/catalog.toml";
    const std::string catalog = std::format("schema = 1\n"
                                            "[[packs]]\n"
                                            "id = \"corrupt-pack\"\n"
                                            "name = \"Corrupt Pack\"\n"
                                            "url = \"corrupt-pack.pk4\"\n"
                                            "sha256 = \"{}\"\n"
                                            "bytes = {}\n",
                                            expected_sha, good_pk4.size());

    auto transport = std::make_shared<MockStoreTransport>();
    transport->files[catalog_uri] = ToByteVector(catalog);
    transport->files["https://example.org/bof3/corrupt-pack.pk4"] = tampered;

    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = catalog_uri, .label = "mock", .official = false}, transport);

    {
        modding::ModStoreWorker worker(mods_dir, modding::CatalogProviders({provider}));
        CHECK(worker.RequestRefresh());
        const auto refreshed = WaitForWorkerResults(worker, 1U);
        CHECK(refreshed.size() == 1U);
        if (refreshed.size() != 1U)
        {
            std::filesystem::remove_all(root, ec);
            return;
        }
        CHECK(refreshed[0].ok);

        CHECK(worker.RequestInstall("corrupt-pack"));
        const auto installed = WaitForWorkerResults(worker, 1U);
        CHECK(installed.size() == 1U);
        if (installed.size() != 1U)
        {
            std::filesystem::remove_all(root, ec);
            return;
        }
        CHECK_FALSE(installed[0].ok);
        CHECK(installed[0].pack_status == modding::PackStatus::Failed);
        CHECK(installed[0].previous_status == modding::PackStatus::NotInstalled);
        CHECK(installed[0].message.contains("SHA-256"));
        CHECK_FALSE(std::filesystem::exists(mods_dir / "corrupt-pack.zip"));
        CHECK_FALSE(std::filesystem::exists(mods_dir / ".corrupt-pack.zip.tmp"));
        CHECK_FALSE(worker.Busy());
    }

    CHECK(modding::DiscoverMods(mods_dir).empty());

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("mod_store: catalog and pack state transitions")
{
    modding::CatalogState sync;
    CHECK(sync.Status() == modding::CatalogStatus::Idle);
    CHECK(sync.Revision() == 0U);
    CHECK(sync.Transition(modding::CatalogStatus::Refreshing));
    CHECK(sync.IsBusy());
    CHECK(sync.Revision() == 1U);
    CHECK_FALSE(sync.Transition(modding::CatalogStatus::Refreshing));
    CHECK(sync.Revision() == 1U);
    CHECK(sync.Transition(modding::CatalogStatus::Error, "offline"));
    CHECK(sync.Status() == modding::CatalogStatus::Error);
    CHECK(sync.Error() == "offline");
    CHECK(sync.Revision() == 2U);
    CHECK(sync.Transition(modding::CatalogStatus::Refreshing));
    CHECK(sync.Error().empty());
    CHECK(sync.Transition(modding::CatalogStatus::Ready));
    CHECK(sync.Status() == modding::CatalogStatus::Ready);
    CHECK(sync.Revision() == 4U);

    modding::PackState lc;
    CHECK(lc.Status() == modding::PackStatus::NotInstalled);
    CHECK_FALSE(lc.StartUpdate());
    CHECK_FALSE(lc.StartReinstall());
    CHECK_FALSE(lc.StartRemove());
    CHECK(lc.StartInstall());
    CHECK(lc.IsBusy());
    CHECK_FALSE(lc.StartInstall());
    CHECK_FALSE(lc.StartUpdate());
    CHECK_FALSE(lc.StartRemove());
    CHECK(lc.Fail("checksum mismatch"));
    CHECK(lc.Status() == modding::PackStatus::Failed);
    CHECK(lc.LastStable() == modding::PackStatus::NotInstalled);
    CHECK(lc.Error() == "checksum mismatch");
    CHECK_FALSE(lc.IsInstalled());
    CHECK(lc.StartInstall());
    CHECK(lc.Finish());
    CHECK(lc.Status() == modding::PackStatus::Installed);
    CHECK(lc.Error().empty());
    CHECK(lc.IsInstalled());

    CHECK(lc.StartUpdate());
    CHECK(lc.IsInstalled());
    CHECK_FALSE(lc.StartReinstall());
    CHECK(lc.Fail("network reset"));
    CHECK(lc.Status() == modding::PackStatus::Failed);
    CHECK(lc.LastStable() == modding::PackStatus::Installed);
    CHECK(lc.IsInstalled());
    CHECK(lc.Error() == "network reset");
    CHECK(lc.Revert());
    CHECK(lc.Status() == modding::PackStatus::Installed);
    CHECK(lc.Error() == "network reset");

    CHECK(lc.StartReinstall());
    CHECK(lc.Finish());
    CHECK(lc.Status() == modding::PackStatus::Installed);

    CHECK(lc.StartRemove());
    CHECK(lc.Finish());
    CHECK(lc.Status() == modding::PackStatus::NotInstalled);
    CHECK_FALSE(lc.IsInstalled());
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Idle);

    // TransferPhase updates revision and resets to Idle on Finish, Fail, Revert, and SetFailed.
    CHECK(modding::ToString(modding::PackTransferPhase::Idle) == "Idle");
    CHECK(modding::ToString(modding::PackTransferPhase::Checking) == "Checking...");
    CHECK(modding::ToString(modding::PackTransferPhase::Downloading) == "Downloading...");
    CHECK(modding::ToString(modding::PackTransferPhase::Verifying) == "Verifying...");
    CHECK(modding::ToString(modding::PackTransferPhase::Installing) == "Installing...");

    CHECK(lc.StartInstall());
    const std::uint64_t rev_before_phase = lc.Revision();
    lc.SetTransferPhase(modding::PackTransferPhase::Downloading);
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Downloading);
    CHECK(lc.Revision() == rev_before_phase + 1U);
    lc.SetTransferPhase(modding::PackTransferPhase::Downloading);
    CHECK(lc.Revision() == rev_before_phase + 1U);
    lc.SetTransferPhase(modding::PackTransferPhase::Verifying);
    lc.SetTransferPhase(modding::PackTransferPhase::Installing);
    CHECK(lc.Finish());
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Idle);

    CHECK(lc.StartUpdate());
    lc.SetTransferPhase(modding::PackTransferPhase::Downloading);
    CHECK(lc.Fail("timeout"));
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Idle);
    lc.SetTransferPhase(modding::PackTransferPhase::Checking);
    CHECK(lc.Revert());
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Idle);
    lc.SetTransferPhase(modding::PackTransferPhase::Verifying);
    CHECK(lc.SetFailed(modding::PackStatus::Installed, "corrupt"));
    CHECK(lc.TransferPhase() == modding::PackTransferPhase::Idle);
}

TEST_CASE("mod_store: transfer phase monotonic emission and idle reset")
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "bof3_mod_store_phase_test_dir";
    const std::filesystem::path mods_dir = root / "mods";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto good_pk4 = BuildTestPk4("phase-pack");
    const std::string good_sha = HashBytesHex(good_pk4);
    std::vector<std::byte> bad_pk4 = good_pk4;
    CHECK(!bad_pk4.empty());
    if (bad_pk4.empty())
    {
        return;
    }
    bad_pk4.back() = static_cast<std::byte>(std::to_integer<unsigned char>(bad_pk4.back()) ^ 0x55U);

    const std::string pack_url = "https://example.org/bof3/phase-pack.pk4";
    modding::StorePackEntry entry{
        .id = "phase-pack",
        .name = "Phase Pack",
        .description = "Phase test",
        .url = pack_url,
        .sha256 = good_sha,
        .bytes = good_pk4.size(),
        .version = "1.0.0",
        .custom_source = true,
    };

    auto transport = std::make_shared<MockStoreTransport>();
    transport->files[pack_url] = good_pk4;

    std::vector<modding::PackTransferPhase> ok_phases;
    const auto ok_res = modding::DownloadAndInstallMod(entry, mods_dir, transport.get(),
                                                       [&](modding::PackTransferPhase phase)
                                                       { ok_phases.push_back(phase); });
    CHECK(ok_res.ok);
    CHECK(ok_phases.size() == 3U);
    if (ok_phases.size() == 3U)
    {
        CHECK(ok_phases[0] == modding::PackTransferPhase::Downloading);
        CHECK(ok_phases[1] == modding::PackTransferPhase::Verifying);
        CHECK(ok_phases[2] == modding::PackTransferPhase::Installing);
    }

    transport->files[pack_url] = bad_pk4;
    std::vector<modding::PackTransferPhase> fail_phases;
    const auto fail_res = modding::DownloadAndInstallMod(entry, mods_dir, transport.get(),
                                                         [&](modding::PackTransferPhase phase)
                                                         { fail_phases.push_back(phase); });
    CHECK_FALSE(fail_res.ok);
    CHECK(fail_phases.size() == 2U);
    if (fail_phases.size() == 2U)
    {
        CHECK(fail_phases[0] == modding::PackTransferPhase::Downloading);
        CHECK(fail_phases[1] == modding::PackTransferPhase::Verifying);
    }

    const std::string catalog_uri = "https://example.org/bof3/catalog.toml";
    const std::string catalog = std::format("schema = 1\n"
                                            "[[packs]]\n"
                                            "id = \"phase-pack\"\n"
                                            "name = \"Phase Pack\"\n"
                                            "url = \"phase-pack.pk4\"\n"
                                            "sha256 = \"{}\"\n"
                                            "bytes = {}\n"
                                            "version = \"1.0.0\"\n",
                                            good_sha, good_pk4.size());
    transport->files[catalog_uri] = ToByteVector(catalog);
    transport->files[pack_url] = good_pk4;
    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = catalog_uri, .label = "mock", .official = false}, transport);

    modding::ModStoreWorker worker(mods_dir, modding::CatalogProviders({provider}));
    CHECK(worker.RequestRefresh());
    const auto refreshed = WaitForWorkerResults(worker, 1U);
    CHECK(refreshed.size() == 1U);
    if (refreshed.size() == 1U)
    {
        CHECK(refreshed[0].ok);
    }

    CHECK(worker.RequestInstall("phase-pack"));
    const auto installed = WaitForWorkerResults(worker, 1U);
    CHECK(installed.size() == 1U);
    if (installed.size() == 1U)
    {
        CHECK(installed[0].ok);
    }
    CHECK(worker.Pack("phase-pack").TransferPhase() == modding::PackTransferPhase::Idle);

    transport->files[pack_url] = bad_pk4;
    CHECK(worker.RequestInstall("phase-pack", modding::PackStatus::Updating));
    const auto failed = WaitForWorkerResults(worker, 1U);
    CHECK(failed.size() == 1U);
    if (failed.size() == 1U)
    {
        CHECK_FALSE(failed[0].ok);
    }
    CHECK(worker.Pack("phase-pack").TransferPhase() == modding::PackTransferPhase::Idle);

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("mod_store: failed update keeps installed pack")
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "bof3_mod_store_reinstall_test_dir";
    const std::filesystem::path mods_dir = root / "mods";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto good_pk4 = BuildTestPk4("sample-mod");
    const std::string good_sha = HashBytesHex(good_pk4);
    std::vector<std::byte> bad_pk4 = good_pk4;
    CHECK(!bad_pk4.empty());
    if (bad_pk4.empty())
    {
        return;
    }
    bad_pk4.back() = static_cast<std::byte>(std::to_integer<unsigned char>(bad_pk4.back()) ^ 0xAAU);

    const std::string catalog_uri = "https://example.org/bof3/catalog.toml";
    const std::string catalog = std::format("schema = 1\n"
                                            "[[packs]]\n"
                                            "id = \"sample-mod\"\n"
                                            "name = \"Sample Mod\"\n"
                                            "url = \"sample-mod.pk4\"\n"
                                            "sha256 = \"{}\"\n"
                                            "bytes = {}\n"
                                            "version = \"1.0.0\"\n",
                                            good_sha, good_pk4.size());

    auto transport = std::make_shared<MockStoreTransport>();
    transport->files[catalog_uri] = ToByteVector(catalog);
    transport->files["https://example.org/bof3/sample-mod.pk4"] = good_pk4;
    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = catalog_uri, .label = "mock", .official = false}, transport);

    modding::ModStoreWorker worker(mods_dir, modding::CatalogProviders({provider}));
    CHECK(worker.RequestRefresh());
    const auto refreshed = WaitForWorkerResults(worker, 1U);
    CHECK(refreshed.size() == 1U);
    if (refreshed.size() != 1U)
    {
        std::filesystem::remove_all(root, ec);
        return;
    }
    CHECK(refreshed[0].ok);
    const std::uint64_t rev_after_refresh = worker.Revision();

    CHECK(worker.RequestInstall("sample-mod", modding::PackStatus::Installing));
    const auto installed = WaitForWorkerResults(worker, 1U);
    CHECK(installed.size() == 1U);
    if (installed.size() == 1U)
    {
        CHECK(installed[0].ok);
    }
    CHECK(worker.Pack("sample-mod").Status() == modding::PackStatus::Installed);
    CHECK(worker.Revision() > rev_after_refresh);
    const auto original_bytes = core::fs::ReadFileBytes(mods_dir / "sample-mod.zip");
    CHECK(original_bytes.has_value());

    // Reinstall with matching digest succeeds cleanly.
    CHECK(worker.RequestInstall("sample-mod", modding::PackStatus::Reinstalling));
    const auto reinstalled = WaitForWorkerResults(worker, 1U);
    CHECK(reinstalled.size() == 1U);
    if (reinstalled.size() == 1U)
    {
        CHECK(reinstalled[0].ok);
        CHECK(reinstalled[0].previous_status == modding::PackStatus::Installed);
    }
    CHECK(worker.Pack("sample-mod").Status() == modding::PackStatus::Installed);

    // Failed update rolls back FSM to Failed with previous_status=Installed and keeps disk intact.
    transport->files["https://example.org/bof3/sample-mod.pk4"] = bad_pk4;
    CHECK(worker.RequestInstall("sample-mod", modding::PackStatus::Updating));
    const auto failed_update = WaitForWorkerResults(worker, 1U);
    CHECK(failed_update.size() == 1U);
    if (failed_update.size() == 1U)
    {
        CHECK_FALSE(failed_update[0].ok);
        CHECK(failed_update[0].pack_status == modding::PackStatus::Failed);
        CHECK(failed_update[0].previous_status == modding::PackStatus::Installed);
    }
    CHECK(worker.Pack("sample-mod").IsInstalled());
    CHECK(core::fs::ReadFileBytes(mods_dir / "sample-mod.zip") == original_bytes);

    const std::uint64_t rev_before_remove = worker.Revision();
    worker.MarkRemoved("sample-mod");
    CHECK(worker.Pack("sample-mod").Status() == modding::PackStatus::NotInstalled);
    CHECK(worker.Revision() > rev_before_remove);

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("mod_store: worker shutdown while busy")
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "bof3_mod_worker_shutdown_test_dir";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    auto provider = std::make_shared<BlockingCatalogProvider>();
    auto worker =
        std::make_unique<modding::ModStoreWorker>(dir, modding::CatalogProviders({provider}));
    CHECK(worker->RequestRefresh());
    CHECK_FALSE(worker->RequestRefresh());
    CHECK_FALSE(worker->RequestRefresh());

    {
        std::unique_lock lock(provider->mutex);
        const bool entered =
            provider->cv.wait_for(lock, std::chrono::seconds(5), [&]
                                  { return provider->calls.load(std::memory_order_acquire) >= 1; });
        CHECK(entered);
        if (!entered)
        {
            provider->release = true;
            provider->cv.notify_all();
            worker.reset();
            std::filesystem::remove_all(dir, ec);
            return;
        }
    }
    CHECK(worker->Busy());

    std::atomic<bool> destroyed{false};
    std::thread destroyer(
        [&]
        {
            worker.reset();
            destroyed.store(true, std::memory_order_release);
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_FALSE(destroyed.load(std::memory_order_acquire));
    CHECK(provider->calls.load(std::memory_order_acquire) == 1);

    {
        const std::scoped_lock lock(provider->mutex);
        provider->release = true;
    }
    provider->cv.notify_all();
    destroyer.join();

    CHECK(destroyed.load(std::memory_order_acquire));
    CHECK(provider->calls.load(std::memory_order_acquire) == 1);
    std::filesystem::remove_all(dir, ec);
}
