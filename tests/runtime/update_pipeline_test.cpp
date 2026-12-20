#include "base/fs.h"
#include "base/os.h"
#include "engine/update.h"
#include "engine/update_worker.h"
#include <picosha2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <zconf.h>
#include <zip.h>
#include <zlib.h>

namespace
{
constexpr std::size_t kTarBlock = 512UZ;
constexpr std::size_t kTarNameMax = 100UZ;
constexpr std::size_t kTarModeOffset = 100UZ;
constexpr std::size_t kTarSizeOffset = 124UZ;
constexpr std::size_t kTarTypeOffset = 156UZ;
constexpr std::size_t kTarChecksumOffset = 148UZ;
constexpr std::size_t kTarMagicOffset = 257UZ;
constexpr std::size_t kTarChecksumLength = 8UZ;
constexpr std::size_t kOctalSizeWidth = 11UZ;
constexpr int kModeFile = 0644;
constexpr int kModeExec = 0755;
constexpr int kModeDir = 0755;
constexpr int kOctalFieldWidth = 7;
constexpr int kChecksumFieldWidth = 6;

std::filesystem::path MakeTempDir(std::string_view name)
{
    static std::atomic<unsigned> s_counter{0U};
    const unsigned id = s_counter.fetch_add(1U, std::memory_order_relaxed);
    const auto root =
        std::filesystem::temp_directory_path() / std::format("bof3_update_test_{}_{}", name, id);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    return root;
}

std::vector<std::byte> Bytes(std::string_view text)
{
    std::vector<std::byte> out(text.size());
    std::ranges::transform(text, out.begin(), [](char c)
                           { return static_cast<std::byte>(static_cast<unsigned char>(c)); });
    return out;
}

std::string Text(std::span<const std::byte> bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string TextU8(const std::vector<std::uint8_t>& bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string Sha256Bytes(std::span<const std::byte> bytes)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(bytes.data());
    return picosha2::hash256_hex_string(begin, begin + bytes.size());
}

void WriteOctal(char* field, std::size_t width, std::uint64_t value)
{
    const std::string digits = std::format("{:0{}o}", value, width - 1U);
    std::ranges::copy(digits, field);
    field[width - 1U] = '\0';
}

void WriteTarHeader(std::vector<std::byte>& tar, std::string_view name, std::uint64_t size,
                    char type, int mode)
{
    std::vector<std::byte> header(kTarBlock, std::byte{0});
    auto* bytes = reinterpret_cast<char*>(header.data());
    const std::size_t name_len = std::min(name.size(), kTarNameMax - 1U);
    std::ranges::copy(name.substr(0U, name_len), bytes);
    WriteOctal(bytes + kTarModeOffset, kOctalFieldWidth, static_cast<std::uint64_t>(mode));
    WriteOctal(bytes + kTarSizeOffset, kOctalSizeWidth + 1U, size);
    bytes[kTarTypeOffset] = type;
    std::ranges::copy(std::string_view("ustar"), bytes + kTarMagicOffset);
    std::ranges::fill_n(bytes + kTarChecksumOffset, kTarChecksumLength, ' ');
    unsigned sum = 0U;
    for (const std::byte b : header)
    {
        sum += static_cast<unsigned char>(b);
    }
    std::string csum = std::format("{:0{}o}", sum, kChecksumFieldWidth);
    std::ranges::copy(csum, bytes + kTarChecksumOffset);
    tar.insert(tar.end(), header.begin(), header.end());
}

void AppendTarEntry(std::vector<std::byte>& tar, std::string_view name, char type, int mode,
                    std::string_view data)
{
    WriteTarHeader(tar, name, data.size(), type, mode);
    const auto bytes = Bytes(data);
    tar.insert(tar.end(), bytes.begin(), bytes.end());
    const std::size_t pad = (kTarBlock - (data.size() % kTarBlock)) % kTarBlock;
    tar.insert(tar.end(), pad, std::byte{0});
}

std::vector<std::byte> GzipCompress(std::span<const std::byte> input)
{
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) !=
        Z_OK)
    {
        return {};
    }
    std::vector<std::byte> out;
    std::array<std::byte, 4096U> chunk{};
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    int rc = Z_OK;
    while (rc == Z_OK)
    {
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        rc = deflate(&stream, Z_FINISH);
        const std::size_t produced = chunk.size() - stream.avail_out;
        out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(produced));
    }
    deflateEnd(&stream);
    if (rc != Z_STREAM_END)
    {
        return {};
    }
    return out;
}

struct FixtureArchive
{
    std::string payload;
    std::vector<std::byte> bytes;
    std::string sha;
};

FixtureArchive MakeTarFixture()
{
    std::vector<std::byte> tar;
    const std::string root = "bof3-enhanced-0.5.0";
    AppendTarEntry(tar, root + "/", '5', kModeDir, {});
    AppendTarEntry(tar, root + "/" + std::string(engine::ReleaseExecutableName()), '0', kModeExec,
                   "new-binary");
    AppendTarEntry(tar, root + "/README.md", '0', kModeFile, "release notes");
    FixtureArchive out;
    out.payload = Text(tar);
    out.bytes = GzipCompress(tar);
    out.sha = Sha256Bytes(out.bytes);
    return out;
}

zip_t* OpenZipForWrite(const std::filesystem::path& archive_path)
{
    zip_error_t error;
    zip_error_init(&error);
    const auto utf8 = archive_path.u8string();
    const std::string name(utf8.begin(), utf8.end());
    zip_source_t* source = zip_source_file_create(name.c_str(), 0, -1, &error);
    zip_t* archive = source != nullptr
                         ? zip_open_from_source(source, ZIP_CREATE | ZIP_TRUNCATE, &error)
                         : nullptr;
    zip_error_fini(&error);
    if (archive == nullptr)
    {
        zip_source_free(source);
    }
    return archive;
}

void AddZipEntry(zip_t* archive, const std::string& name, std::string_view content)
{
    zip_source_t* source = zip_source_buffer(archive, content.data(), content.size(), 0);
    CHECK(source != nullptr);
    if (source != nullptr)
    {
        CHECK(zip_file_add(archive, name.c_str(), source, 0) >= 0);
    }
}

FixtureArchive MakeZipFixture()
{
    const std::filesystem::path work = MakeTempDir("zipfixture");
    const std::filesystem::path archive_path = work / "update.zip";
    zip_t* archive = OpenZipForWrite(archive_path);
    CHECK(archive != nullptr);
    const std::string root = "bof3-enhanced-0.5.0";
    if (archive != nullptr)
    {
        CHECK(zip_dir_add(archive, (root + "/").c_str(), 0) >= 0);
        AddZipEntry(archive, root + "/" + std::string(engine::ReleaseExecutableName()),
                    "new-binary");
        AddZipEntry(archive, root + "/README.md", "release notes");
        CHECK(zip_close(archive) == 0);
    }
    const auto bytes = core::ReadFileBytes(archive_path);
    FixtureArchive out;
    if (bytes)
    {
        out.bytes.resize(bytes->size());
        std::ranges::transform(*bytes, out.bytes.begin(),
                               [](std::uint8_t value) { return static_cast<std::byte>(value); });
        out.sha = Sha256Bytes(out.bytes);
    }
    std::filesystem::remove_all(work);
    return out;
}

FixtureArchive MakeReleaseFixture()
{
#if CORE_PLATFORM_WINDOWS
    return MakeZipFixture();
#else
    return MakeTarFixture();
#endif
}

std::string MakeCheckSums(std::string_view name, std::string_view sha)
{
    return std::format("{}  {}\n", sha, name);
}

engine::UpdateCheck MakeFakeCheck(const std::string& asset, std::size_t size)
{
    engine::UpdateCheck check;
    check.ok = true;
    check.update_available = true;
    check.current_version = "0.4.1";
    check.latest_version = "0.5.0";
    check.tag = "v0.5.0";
    check.asset_name = asset;
    check.asset_url = std::format("{}v0.5.0/{}", engine::kUpdateReleaseDownloadBase, asset);
    check.checksum_url = std::format("{}v0.5.0/SHA256SUMS.txt", engine::kUpdateReleaseDownloadBase);
    check.release_title = "Enhanced 0.5.0";
    check.release_notes = "Update notes";
    check.asset_size = size;
    return check;
}

TEST_CASE("update_pipeline: version tag and checksum helpers")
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
    CHECK_FALSE(engine::ParseLatestReleaseTag(R"({"name":"no tag"})", tag));
    CHECK_FALSE(engine::ParseLatestReleaseTag(R"({"tag_name":"../evil"})", tag));

    std::string hash;
    constexpr std::string_view kSums =
        "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4  a.tar.gz\n"
        "AC790F93B1AB0C880A1DCA56AEC38E18C38B7FCC05BA3DBD4F73B9D348218D7E *b.tar.gz\n";
    CHECK(engine::ParseChecksumForAsset(kSums, "b.tar.gz", hash));
    CHECK(hash == "ac790f93b1ab0c880a1dca56aec38e18c38b7fcc05ba3dbd4f73b9d348218d7e");
    CHECK_FALSE(engine::ParseChecksumForAsset(kSums, "c.tar.gz", hash));
    CHECK_FALSE(engine::ParseChecksumForAsset("not-a-hash  a.tar.gz\n", "a.tar.gz", hash));

    CHECK(engine::ReleaseAssetName("0.4.0", "linux-x64") == "bof3-enhanced-0.4.0-linux-x64.tar.gz");
    CHECK(engine::ReleaseAssetName("v0.4.0", "macos-arm64") ==
          "bof3-enhanced-0.4.0-macos-arm64.tar.gz");
    CHECK(engine::ReleaseAssetName("0.4.0", "windows-x64") ==
          "bof3-enhanced-0.4.0-windows-x64.zip");
}

TEST_CASE("update_pipeline: release check parsing")
{
    const std::string json =
        R"({"tag_name":"v0.5.0","name":"Enhanced 0.5.0","body":"Line 1\nLine \"2\"","assets":[{"name":")" +
        engine::ReleaseAssetName("0.5.0", engine::UpdateTargetTriple()) + R"(","size":1234}]})";
    const engine::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        CHECK(url == engine::kUpdateReleaseApiUrl);
        return engine::UpdateFetchResult{.ok = true, .body = Bytes(json), .error = {}};
    };
    const engine::UpdateCheck check = engine::CheckForUpdateWithFetcher(fetch, "0.4.1");
    CHECK(check.ok);
    CHECK(check.update_available);
    CHECK(check.latest_version == "0.5.0");
    CHECK(check.release_title == "Enhanced 0.5.0");
    CHECK(check.release_notes.find("Line \"2\"") != std::string::npos);
    CHECK(check.asset_size == 1234U);

    const engine::UpdateFetchFn fail = [](std::string_view, std::size_t)
    { return engine::UpdateFetchResult{.ok = false, .body = {}, .error = "offline"}; };
    CHECK_FALSE(engine::CheckForUpdateWithFetcher(fail, "0.4.1").ok);
    const engine::UpdateFetchFn bad_tag = [](std::string_view, std::size_t)
    {
        return engine::UpdateFetchResult{
            .ok = true, .body = Bytes(R"({"tag_name":"../bad"})"), .error = {}};
    };
    CHECK_FALSE(engine::CheckForUpdateWithFetcher(bad_tag, "0.4.1").ok);
}

TEST_CASE("update_pipeline: download verification and allowlist")
{
    const FixtureArchive fixture = MakeReleaseFixture();
    const std::string asset = engine::ReleaseAssetName("0.5.0", engine::UpdateTargetTriple());
    const engine::UpdateCheck check = MakeFakeCheck(asset, fixture.bytes.size());
    const auto sums = Bytes(MakeCheckSums(asset, fixture.sha));
    const engine::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return engine::UpdateFetchResult{.ok = true, .body = sums, .error = {}};
        }
        if (url == check.asset_url)
        {
            return engine::UpdateFetchResult{.ok = true, .body = fixture.bytes, .error = {}};
        }
        return engine::UpdateFetchResult{.ok = false, .body = {}, .error = "unexpected URL"};
    };
    const std::filesystem::path work = MakeTempDir("download");
    const engine::UpdateDownload ok = engine::DownloadUpdateWithFetcher(check, work, true, fetch);
    CHECK(ok.ok);
    CHECK(std::filesystem::exists(ok.path));

    engine::UpdateFetchFn bad_hash_fetch = fetch;
    bad_hash_fetch = [&](std::string_view url, std::size_t limit)
    {
        if (url == check.checksum_url)
        {
            return engine::UpdateFetchResult{.ok = true,
                                             .body =
                                                 Bytes(MakeCheckSums(asset, std::string(64U, 'a'))),
                                             .error = {}};
        }
        return fetch(url, limit);
    };
    CHECK_FALSE(engine::DownloadUpdateWithFetcher(check, work, true, bad_hash_fetch).ok);

    engine::UpdateCheck bad_url = check;
    bad_url.asset_url = "https://evil.example/" + asset;
    const engine::UpdateFetchFn should_not_run = [](std::string_view, std::size_t)
    {
        CHECK(false);
        return engine::UpdateFetchResult{};
    };
    CHECK_FALSE(engine::DownloadUpdateWithFetcher(bad_url, work, true, should_not_run).ok);
    engine::UpdateCheck bad_size = check;
    bad_size.asset_size = fixture.bytes.size() + 1U;
    CHECK_FALSE(engine::DownloadUpdateWithFetcher(bad_size, work, true, fetch).ok);
    CHECK(engine::VerifySha256(fixture.bytes, fixture.sha));
    CHECK_FALSE(engine::VerifySha256(fixture.bytes, std::string(64U, 'b')));
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: tar extraction and path safety")
{
    const FixtureArchive fixture = MakeTarFixture();
    const std::filesystem::path work = MakeTempDir("tar");
    const std::string exe(engine::ReleaseExecutableName());
    const auto archive = work / "update.tar.gz";
    CHECK(core::WriteFileAtomic(
        archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(fixture.bytes.data()),
                                      fixture.bytes.size())));
    const engine::UpdateExtractResult extracted =
        engine::ExtractUpdateArchive(archive, work / "out");
    CHECK(extracted.ok);
    CHECK(std::filesystem::exists(extracted.payload_dir / exe));
    const auto readme = core::ReadFileBytes(extracted.payload_dir / "README.md");
    CHECK(readme.has_value());
    if (readme)
    {
        CHECK(TextU8(*readme) == "release notes");
    }

    std::vector<std::byte> evil_tar;
    AppendTarEntry(evil_tar, "../escape.txt", '0', kModeFile, "bad");
    AppendTarEntry(evil_tar, exe, '0', kModeExec, "bin");
    const std::vector<std::byte> evil_bytes = GzipCompress(evil_tar);
    const auto evil_archive = work / "evil.tar.gz";
    CHECK(core::WriteFileAtomic(
        evil_archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(evil_bytes.data()),
                                      evil_bytes.size())));
    CHECK(!engine::ExtractUpdateArchive(evil_archive, work / "evil_out").ok);
    CHECK(!std::filesystem::exists(work / "evil_out"));

    constexpr std::array<std::string_view, 4> kUnsafeNames = {
        ".. /escape.txt",
        ".. ./escape.txt",
        "CON/escape.txt",
        "bad./escape.txt",
    };
    for (std::size_t i = 0U; i < kUnsafeNames.size(); ++i)
    {
        std::vector<std::byte> unsafe_tar;
        AppendTarEntry(unsafe_tar, kUnsafeNames[i], '0', kModeFile, "bad");
        AppendTarEntry(unsafe_tar, exe, '0', kModeExec, "bin");
        const std::vector<std::byte> unsafe_bytes = GzipCompress(unsafe_tar);
        const auto unsafe_archive = work / std::format("unsafe_{}.tar.gz", i);
        CHECK(core::WriteFileAtomic(
            unsafe_archive,
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(unsafe_bytes.data()), unsafe_bytes.size())));
        const auto unsafe_out = work / std::format("unsafe_out_{}", i);
        CHECK(!engine::ExtractUpdateArchive(unsafe_archive, unsafe_out).ok);
        CHECK(!std::filesystem::exists(unsafe_out));
    }

    std::vector<std::byte> symlink_tar;
    AppendTarEntry(symlink_tar, exe, '2', kModeExec, "target");
    const std::vector<std::byte> symlink_bytes = GzipCompress(symlink_tar);
    const auto symlink_archive = work / "symlink.tar.gz";
    CHECK(core::WriteFileAtomic(
        symlink_archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(symlink_bytes.data()),
                                      symlink_bytes.size())));
    CHECK(!engine::ExtractUpdateArchive(symlink_archive, work / "symlink_out").ok);
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: zip extraction")
{
    const std::filesystem::path work = MakeTempDir("zip");
    const auto archive_path = work / "update.zip";
    const std::string name = std::string(engine::ReleaseExecutableName());
    const std::string content = "zip-binary";
    zip_t* archive = OpenZipForWrite(archive_path);
    CHECK(archive != nullptr);
    if (archive != nullptr)
    {
        zip_source_t* source = zip_source_buffer(archive, content.data(), content.size(), 0);
        CHECK(source != nullptr);
        if (source != nullptr)
        {
            CHECK(zip_file_add(archive, name.c_str(), source, 0) >= 0);
        }
        CHECK(zip_close(archive) == 0);
    }
    const engine::UpdateExtractResult extracted =
        engine::ExtractUpdateArchive(archive_path, work / "out");
    CHECK(extracted.ok);
    CHECK(extracted.payload_dir == work / "out");
    const auto binary = core::ReadFileBytes(work / "out" / name);
    CHECK(binary.has_value());
    if (binary)
    {
        CHECK(TextU8(*binary) == content);
    }

    zip_t* evil = OpenZipForWrite(work / "evil.zip");
    CHECK(evil != nullptr);
    if (evil != nullptr)
    {
        zip_source_t* source = zip_source_buffer(evil, "bad", 3U, 0);
        CHECK(source != nullptr);
        if (source != nullptr)
        {
            CHECK(zip_file_add(evil, "../evil.txt", source, 0) >= 0);
        }
        CHECK(zip_close(evil) == 0);
    }
    CHECK_FALSE(engine::ExtractUpdateArchive(work / "evil.zip", work / "evil_out").ok);

    const FixtureArchive fixture = MakeZipFixture();
    const auto nested = work / "nested.zip";
    CHECK(core::WriteFileAtomic(
        nested,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(fixture.bytes.data()),
                                      fixture.bytes.size())));
    const engine::UpdateExtractResult nested_out =
        engine::ExtractUpdateArchive(nested, work / "nested_out");
    CHECK(nested_out.ok);
    CHECK(nested_out.payload_dir == work / "nested_out" / "bof3-enhanced-0.5.0");
    CHECK(std::filesystem::exists(nested_out.payload_dir / engine::ReleaseExecutableName()));
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: stage update")
{
    const FixtureArchive fixture = MakeReleaseFixture();
    const std::string asset = engine::ReleaseAssetName("0.5.0", engine::UpdateTargetTriple());
    const engine::UpdateCheck check = MakeFakeCheck(asset, fixture.bytes.size());
    const auto sums = Bytes(MakeCheckSums(asset, fixture.sha));
    const engine::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return engine::UpdateFetchResult{.ok = true, .body = sums, .error = {}};
        }
        return engine::UpdateFetchResult{.ok = true, .body = fixture.bytes, .error = {}};
    };
    const std::filesystem::path work = MakeTempDir("stage");
    std::vector<engine::UpdatePhase> phases;
    const engine::UpdateStaged staged =
        engine::StageUpdate(check, work / "updates", fetch,
                            [&](engine::UpdatePhase phase) { phases.push_back(phase); });
    CHECK(staged.ok);
    CHECK(std::filesystem::exists(staged.payload_dir / engine::ReleaseExecutableName()));
    CHECK(staged.archive_path == work / "updates" / asset);
    CHECK(std::filesystem::exists(staged.archive_path));
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Downloading) != phases.end());
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Verifying) != phases.end());
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Extracting) != phases.end());
    CHECK(phases.back() == engine::UpdatePhase::Ready);
    const engine::UpdateStaged failed = engine::StageUpdate(
        check, work / "failed", [](std::string_view, std::size_t)
        { return engine::UpdateFetchResult{.ok = false, .body = {}, .error = "offline"}; });
    CHECK_FALSE(failed.ok);
    CHECK_FALSE(failed.message.empty());
    std::filesystem::remove_all(work);
}

void WriteFile(const std::filesystem::path& path, std::string_view text)
{
    const auto bytes = Bytes(text);
    CHECK(core::WriteFileAtomic(
        path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                            bytes.size())));
}

std::string ReadText(const std::filesystem::path& path)
{
    const auto bytes = core::ReadFileBytes(path);
    return bytes ? TextU8(*bytes) : std::string{};
}

void WriteApplyFixture(const std::filesystem::path& install, const std::filesystem::path& payload,
                       const std::string& exe)
{
    WriteFile(install / exe, "old-binary");
    WriteFile(install / "game.so", "old-module");
    WriteFile(install / "saves/slot.sav", "keep-save");
    WriteFile(install / "mods/custom.pk4", "keep-mod");
    WriteFile(install / "guides/local.md", "keep-guide");
    WriteFile(install / "languages/custom.pk4", "keep-language");
    WriteFile(install / "languages/languages.pk4", "old-bundled");
    WriteFile(install / "bof3.toml", "keep=config");
    WriteFile(payload / exe, "new-binary");
    WriteFile(payload / "game.so", "new-module");
    WriteFile(payload / "README.md", "new-readme");
    WriteFile(payload / "saves/slot.sav", "overwrite-attempt");
    WriteFile(payload / "bof3.toml", "overwrite-config");
    WriteFile(payload / "languages/languages.pk4", "new-bundled");
}

void CheckAppliedInstall(const std::filesystem::path& install, const std::filesystem::path& backup,
                         const std::string& exe)
{
    CHECK(ReadText(install / exe) == "new-binary");
    CHECK(ReadText(install / "game.so") == "new-module");
    CHECK(ReadText(install / "README.md") == "new-readme");
    CHECK(ReadText(install / "saves/slot.sav") == "keep-save");
    CHECK(ReadText(install / "mods/custom.pk4") == "keep-mod");
    CHECK(ReadText(install / "guides/local.md") == "keep-guide");
    CHECK(ReadText(install / "languages/custom.pk4") == "keep-language");
    CHECK(ReadText(install / "languages/languages.pk4") == "new-bundled");
    CHECK(ReadText(install / "bof3.toml") == "keep=config");
    CHECK(ReadText(backup / exe) == "old-binary");
    if (!CORE_PLATFORM_WINDOWS)
    {
        const auto perms = std::filesystem::status(install / exe).permissions();
        CHECK((perms & std::filesystem::perms::owner_exec) != std::filesystem::perms::none);
    }
}

void CheckRollbackAndBadPayload(const std::filesystem::path& install,
                                const std::filesystem::path& backup, const std::string& exe)
{
    const auto rolled = engine::RollbackUpdate(install, backup);
    CHECK(rolled.ok);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(ReadText(install / "bof3.toml") == "keep=config");
    const std::filesystem::path bad_payload = MakeTempDir("bad_payload");
    WriteFile(bad_payload / "README.md", "no exe");
    CHECK_FALSE(
        engine::PrepareStagedUpdate(install, bad_payload, install.string() + ".bad-new", backup)
            .ok);
    CHECK(ReadText(install / exe) == "old-binary");
    std::filesystem::remove_all(bad_payload);
}

TEST_CASE("update_pipeline: apply preserves files and rolls back")
{
    const std::filesystem::path install = MakeTempDir("install");
    const std::filesystem::path payload = MakeTempDir("payload");
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteApplyFixture(install, payload, exe);
    CHECK(std::filesystem::is_directory(install));
    const auto applied = engine::ApplyStagedUpdate(install, payload);
    CHECK(applied.ok);
    CHECK(applied.prepared);
    CHECK(applied.needs_restart);
#if CORE_PLATFORM_WINDOWS
    CHECK_FALSE(applied.applied);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(std::filesystem::is_directory(applied.new_dir));
    CHECK(ReadText(applied.new_dir / exe) == "new-binary");
    CHECK(ReadText(applied.new_dir / "saves/slot.sav") == "keep-save");
    const auto committed =
        engine::CommitPreparedUpdate(install, applied.new_dir, applied.backup_dir);
    CHECK(committed.ok);
    CHECK(committed.prepared);
    CHECK(committed.applied);
    CHECK(committed.needs_restart);
    CHECK_FALSE(std::filesystem::exists(applied.new_dir));
#else
    CHECK(applied.applied);
#endif
    const auto backup = std::filesystem::path(install.string() + ".previous");
    CHECK(applied.backup_dir == backup);
    CheckAppliedInstall(install, backup, exe);
    CheckRollbackAndBadPayload(install, backup, exe);
    std::filesystem::remove_all(install);
    std::filesystem::remove_all(payload);
}

struct BlockingCheckGate
{
    std::mutex mutex;
    std::condition_variable cv;
    bool started = false;
    bool release = false;
    bool finished = false;
};

engine::UpdateCheck BlockingCheck(BlockingCheckGate& gate, std::string_view current)
{
    {
        const std::scoped_lock lock(gate.mutex);
        gate.started = true;
    }
    gate.cv.notify_all();
    {
        std::unique_lock lock(gate.mutex);
        gate.cv.wait(lock, [&gate] { return gate.release; });
        gate.finished = true;
    }
    gate.cv.notify_all();
    CHECK(current == "0.4.1");
    return MakeFakeCheck("asset", 0U);
}

struct WorkerPipeline
{
    std::filesystem::path work = MakeTempDir("worker");
    std::atomic<int> stages{0};
    std::atomic<int> applies{0};
};

struct WorkerPipelineFns
{
    engine::UpdateWorker::CheckFn check;
    engine::UpdateWorker::StageFn stage;
    engine::UpdateWorker::ApplyFn apply;
};

WorkerPipelineFns MakeWorkerPipelineFns(WorkerPipeline& pipeline, const std::string& asset,
                                        std::size_t asset_bytes)
{
    WorkerPipelineFns fns;
    fns.check = [asset, asset_bytes](std::string_view current)
    {
        CHECK(current == "0.4.1");
        return MakeFakeCheck(asset, asset_bytes);
    };
    fns.stage = [&pipeline](const engine::UpdateCheck&, const std::filesystem::path&,
                            const engine::UpdateProgressFn&)
    {
        pipeline.stages.fetch_add(1);
        return engine::UpdateStaged{.ok = true,
                                    .version = "0.5.0",
                                    .archive_path = {},
                                    .payload_dir = pipeline.work,
                                    .message = "staged"};
    };
    fns.apply = [&pipeline](const engine::UpdateStaged&)
    {
        pipeline.applies.fetch_add(1);
        return engine::UpdateApplyResult{.ok = true,
                                         .prepared = true,
                                         .applied = true,
                                         .needs_restart = true,
                                         .new_dir = {},
                                         .backup_dir = {},
                                         .message = "applied"};
    };
    return fns;
}

TEST_CASE("update_pipeline: worker check download flow")
{
    const FixtureArchive fixture = MakeReleaseFixture();
    const std::string asset = engine::ReleaseAssetName("0.5.0", engine::UpdateTargetTriple());
    WorkerPipeline pipeline;
    const WorkerPipelineFns fns = MakeWorkerPipelineFns(pipeline, asset, fixture.bytes.size());
    engine::UpdateWorker worker(fns.check, fns.stage, fns.apply, pipeline.work / "updates");
    CHECK_FALSE(worker.RequestDownload());
    CHECK(worker.RequestCheck("0.4.1"));
    std::vector<engine::UpdateWorkerResult> results;
    CHECK(worker.WaitForResult(results));
    CHECK(results.front().kind == engine::UpdateTaskKind::Check);
    CHECK(results.front().ok);
    CHECK(worker.RequestDownload());
    results.clear();
    CHECK(worker.WaitForResult(results));
    CHECK(results.front().kind == engine::UpdateTaskKind::Download);
    CHECK(results.front().ok);
    CHECK(results.front().applied.applied);
    CHECK(worker.Phase() == engine::UpdatePhase::Ready);
    CHECK(pipeline.stages.load() == 1);
    CHECK(pipeline.applies.load() == 1);
    worker.Shutdown();
    CHECK_FALSE(worker.RequestCheck("0.4.1"));
    CHECK_FALSE(worker.RequestDownload());
    worker.WaitForShutdown();
    CHECK_FALSE(worker.Busy());
    std::filesystem::remove_all(pipeline.work);
}

TEST_CASE("update_pipeline: worker shutdown non-blocking")
{
    const std::filesystem::path work = MakeTempDir("worker_stop");
    BlockingCheckGate gate;
    engine::UpdateWorker worker([&gate](std::string_view current)
                                { return BlockingCheck(gate, current); }, {}, {}, work);
    CHECK(worker.RequestCheck("0.4.1"));
    {
        std::unique_lock lock(gate.mutex);
        gate.cv.wait(lock, [&gate] { return gate.started; });
    }
    worker.Shutdown();
    {
        const std::scoped_lock lock(gate.mutex);
        CHECK_FALSE(gate.finished);
    }
    CHECK_FALSE(worker.RequestCheck("0.4.1"));
    {
        const std::scoped_lock lock(gate.mutex);
        gate.release = true;
    }
    gate.cv.notify_all();
    worker.WaitForShutdown();
    {
        const std::scoped_lock lock(gate.mutex);
        CHECK(gate.finished);
    }
    CHECK_FALSE(worker.Busy());
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: worker destroyed while blocked")
{
    const std::filesystem::path work = MakeTempDir("worker_destroy");
    auto gate = std::make_shared<BlockingCheckGate>();
    {
        engine::UpdateWorker worker([gate](std::string_view current)
                                    { return BlockingCheck(*gate, current); }, {}, {}, work);
        CHECK(worker.RequestCheck("0.4.1"));
        std::unique_lock lock(gate->mutex);
        gate->cv.wait(lock, [&gate] { return gate->started; });
    }
    {
        const std::scoped_lock lock(gate->mutex);
        CHECK_FALSE(gate->finished);
        gate->release = true;
    }
    gate->cv.notify_all();
    {
        std::unique_lock lock(gate->mutex);
        gate->cv.wait(lock, [&gate] { return gate->finished; });
        CHECK(gate->finished);
    }
    std::filesystem::remove_all(work);
}
}
