#include "../test_util.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/platform/os/os.h"
#include "engine/platform/window/shared_library.h"
#include "engine/platform/window/update_process.h"
#include "engine/runtime/game_module_loader.h"
#include "engine/updater/content.h"
#include "engine/updater/update.h"
#include "sdk/runtime/game_module.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <zconf.h>
#include <zip.h>
#include <zlib.h>

#if CORE_PLATFORM_WINDOWS
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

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
    return test_util::MakeTempDir("bof3_update_test_" + std::string(name));
}

void BackdatePath(const std::filesystem::path& path, std::chrono::hours age)
{
#if CORE_PLATFORM_WINDOWS
    // MinGW's std::filesystem::last_write_time cannot open directories for writing.
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks{};
    ticks.LowPart = now.dwLowDateTime;
    ticks.HighPart = now.dwHighDateTime;
    ticks.QuadPart -= static_cast<ULONGLONG>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(age).count() / 100);
    FILETIME modified{};
    modified.dwLowDateTime = ticks.LowPart;
    modified.dwHighDateTime = ticks.HighPart;
    HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    CHECK(handle != INVALID_HANDLE_VALUE);
    if (handle != INVALID_HANDLE_VALUE)
    {
        CHECK(SetFileTime(handle, nullptr, nullptr, &modified) != 0);
        CloseHandle(handle);
    }
#else
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - age);
#endif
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

std::string SHA256Bytes(std::span<const std::byte> bytes)
{
    return core::hash::Sha256::Hex(bytes);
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
    AppendTarEntry(tar, root + "/" + std::string(runtime::ReleaseExecutableName()), '0', kModeExec,
                   "new-binary");
    AppendTarEntry(tar, root + "/README.md", '0', kModeFile, "release notes");
    FixtureArchive out;
    out.payload = Text(tar);
    out.bytes = GzipCompress(tar);
    out.sha = SHA256Bytes(out.bytes);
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
        AddZipEntry(archive, root + "/" + std::string(runtime::ReleaseExecutableName()),
                    "new-binary");
        AddZipEntry(archive, root + "/README.md", "release notes");
        CHECK(zip_close(archive) == 0);
    }
    const auto bytes = core::fs::ReadFileBytes(archive_path);
    FixtureArchive out;
    if (bytes)
    {
        out.bytes.resize(bytes->size());
        std::ranges::transform(*bytes, out.bytes.begin(),
                               [](std::uint8_t value) { return static_cast<std::byte>(value); });
        out.sha = SHA256Bytes(out.bytes);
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

runtime::UpdateCheck MakeFakeCheck(const std::string& asset, std::size_t size)
{
    runtime::UpdateCheck check;
    check.ok = true;
    check.update_available = true;
    check.current_version = "0.4.1";
    check.latest_version = "0.5.0";
    check.tag = "v0.5.0";
    check.asset_name = asset;
    check.asset_url = std::format("{}v0.5.0/{}", runtime::kUpdateReleaseDownloadBase, asset);
    check.checksum_url =
        std::format("{}v0.5.0/SHA256SUMS.txt", runtime::kUpdateReleaseDownloadBase);
    check.release_title = "Enhanced 0.5.0";
    check.release_notes = "Update notes";
    check.asset_size = size;
    return check;
}

TEST_CASE("update_pipeline: version tag and checksum helpers")
{
    CHECK(runtime::CompareVersions("0.3.0", "0.3.0") == 0);
    CHECK(runtime::CompareVersions("0.3.0", "v0.3.0") == 0);
    CHECK(runtime::CompareVersions("0.3.0", "0.4.0") < 0);
    CHECK(runtime::CompareVersions("1.2.0", "1.10.0") < 0);
    CHECK(runtime::CompareVersions("0.3.0-rc.1", "0.3.0") < 0);
    CHECK(runtime::CompareVersions("0.3.0", "0.3.0-rc.1") > 0);
    CHECK(runtime::CompareVersions("0.13.0-rc.10", "0.13.0-rc.2") > 0);
    CHECK(runtime::CompareVersions("0.13.0-1", "0.13.0-alpha") < 0);
    CHECK(runtime::CompareVersions("0.13.0-alpha", "0.13.0-alpha.1") < 0);
    CHECK(runtime::CompareVersions("0.13.0-RC.1", "0.13.0-rc.1") == 0);

    std::string tag;
    CHECK(runtime::ParseLatestReleaseTag(
        R"({"name":"Enhanced 0.4.0","tag_name":"v0.4.0","prerelease":false})", tag));
    CHECK(tag == "v0.4.0");
    CHECK_FALSE(runtime::ParseLatestReleaseTag(R"({"name":"no tag"})", tag));
    CHECK_FALSE(runtime::ParseLatestReleaseTag(R"({"tag_name":"../evil"})", tag));

    std::string hash;
    constexpr std::string_view kSums =
        "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4  a.tar.gz\n"
        "AC790F93B1AB0C880A1DCA56AEC38E18C38B7FCC05BA3DBD4F73B9D348218D7E *b.tar.gz\n";
    CHECK(runtime::ParseChecksumForAsset(kSums, "b.tar.gz", hash));
    CHECK(hash == "ac790f93b1ab0c880a1dca56aec38e18c38b7fcc05ba3dbd4f73b9d348218d7e");
    CHECK_FALSE(runtime::ParseChecksumForAsset(kSums, "c.tar.gz", hash));
    CHECK_FALSE(runtime::ParseChecksumForAsset("not-a-hash  a.tar.gz\n", "a.tar.gz", hash));
    CHECK(runtime::ParseChecksumForAsset(
        "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4  a.tar.gz\r\n",
        "a.tar.gz", hash));
    CHECK(hash == "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4");

    CHECK(runtime::ReleaseAssetName("0.4.0", "linux-x64") ==
          "bof3-enhanced-0.4.0-linux-x64.tar.gz");
    CHECK(runtime::ReleaseAssetName("v0.4.0", "macos-arm64") ==
          "bof3-enhanced-0.4.0-macos-arm64.tar.gz");
    CHECK(runtime::ReleaseAssetName("0.4.0", "windows-x64") ==
          "bof3-enhanced-0.4.0-windows-x64.zip");
}

TEST_CASE("update_pipeline: release check parsing")
{
    const std::string json =
        R"({"tag_name":"v0.5.0","name":"Enhanced 0.5.0","body":"Line 1\nLine \"2\"","assets":[{"name":")" +
        runtime::ReleaseAssetName("0.5.0", runtime::UpdateTargetTriple()) + R"(","size":1234}]})";
    const runtime::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        CHECK(url == runtime::kUpdateReleaseAPIUrl);
        return runtime::UpdateFetchResult{.ok = true, .body = Bytes(json), .error = {}};
    };
    const runtime::UpdateCheck check = runtime::CheckForUpdateWithFetcher(fetch, "0.4.1");
    CHECK(check.ok);
    CHECK(check.update_available);
    CHECK(check.latest_version == "0.5.0");
    CHECK(check.release_title == "Enhanced 0.5.0");
    CHECK(check.release_notes.find("Line \"2\"") != std::string::npos);
    CHECK(check.asset_size == 1234U);

    const runtime::UpdateFetchFn fail = [](std::string_view, std::size_t)
    { return runtime::UpdateFetchResult{.ok = false, .body = {}, .error = "offline"}; };
    CHECK_FALSE(runtime::CheckForUpdateWithFetcher(fail, "0.4.1").ok);
    const runtime::UpdateFetchFn bad_tag = [](std::string_view, std::size_t)
    {
        return runtime::UpdateFetchResult{
            .ok = true, .body = Bytes(R"({"tag_name":"../bad"})"), .error = {}};
    };
    CHECK_FALSE(runtime::CheckForUpdateWithFetcher(bad_tag, "0.4.1").ok);

    // GitHub API 403/rate-limit automatically falls back to the rate-limit-free releases.atom feed.
    constexpr std::string_view kAtomFeed = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.11.0-rc.1</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/v0.11.0-rc.1"/>
    <title>Enhanced 0.11.0-rc.1 &amp; Beta</title>
  </entry>
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.10.2</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/v0.10.2"/>
    <title>Enhanced 0.10.2</title>
  </entry>
</feed>)";
    constexpr std::string_view kAtomUrl =
        "https://github.com/raulcorreia7/bof3-enhanced/releases.atom";
    const runtime::UpdateFetchFn atom_fallback_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == kAtomUrl)
        {
            return runtime::UpdateFetchResult{.ok = true, .body = Bytes(kAtomFeed), .error = {}};
        }
        return runtime::UpdateFetchResult{
            .ok = false, .body = {}, .error = "Server returned HTTP 403"};
    };
    const runtime::UpdateCheck stable_fb =
        runtime::CheckForUpdateWithFetcher(atom_fallback_fetch, "0.9.0");
    CHECK(stable_fb.ok);
    CHECK(stable_fb.update_available);
    CHECK(stable_fb.tag == "v0.10.2");
    CHECK(stable_fb.latest_version == "0.10.2");
    CHECK(stable_fb.release_title == "Enhanced 0.10.2");
    CHECK(stable_fb.asset_size == 0U);
    CHECK(stable_fb.asset_url ==
          std::format("{}v0.10.2/{}", runtime::kUpdateReleaseDownloadBase,
                      runtime::ReleaseAssetName("0.10.2", runtime::UpdateTargetTriple())));

    runtime::UpdateSourceConfig beta_src{};
    beta_src.channel = "beta";
    const runtime::UpdateCheck beta_fb =
        runtime::CheckForUpdateWithSourceAndFetcher(beta_src, atom_fallback_fetch, "0.10.2");
    CHECK(beta_fb.ok);
    CHECK(beta_fb.update_available);
    CHECK(beta_fb.tag == "v0.11.0-rc.1");
    CHECK(beta_fb.release_title == "Enhanced 0.11.0-rc.1 & Beta");

    const runtime::UpdateFetchFn evil_atom_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == kAtomUrl)
        {
            return runtime::UpdateFetchResult{
                .ok = true,
                .body = Bytes("<feed><entry><id>tag:gh/1/../bad</id></entry></feed>"),
                .error = {}};
        }
        return runtime::UpdateFetchResult{
            .ok = false, .body = {}, .error = "Server returned HTTP 403"};
    };
    const runtime::UpdateCheck bad_atom =
        runtime::CheckForUpdateWithFetcher(evil_atom_fetch, "0.9.0");
    CHECK_FALSE(bad_atom.ok);
    CHECK(bad_atom.error == "Server returned HTTP 403");
}

TEST_CASE("update_pipeline: download verification and allowlist")
{
    const FixtureArchive fixture = MakeReleaseFixture();
    const std::string asset = runtime::ReleaseAssetName("0.5.0", runtime::UpdateTargetTriple());
    const runtime::UpdateCheck check = MakeFakeCheck(asset, fixture.bytes.size());
    const auto sums = Bytes(MakeCheckSums(asset, fixture.sha));
    const runtime::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{.ok = true, .body = sums, .error = {}};
        }
        if (url == check.asset_url)
        {
            return runtime::UpdateFetchResult{.ok = true, .body = fixture.bytes, .error = {}};
        }
        return runtime::UpdateFetchResult{.ok = false, .body = {}, .error = "unexpected URL"};
    };
    const std::filesystem::path work = MakeTempDir("download");
    const runtime::UpdateDownload ok = runtime::DownloadUpdateWithFetcher(check, work, true, fetch);
    CHECK(ok.ok);
    CHECK(std::filesystem::exists(ok.path));

    runtime::UpdateFetchFn bad_hash_fetch = fetch;
    bad_hash_fetch = [&](std::string_view url, std::size_t limit)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{
                .ok = true,
                .body = Bytes(MakeCheckSums(asset, std::string(64U, 'a'))),
                .error = {}};
        }
        return fetch(url, limit);
    };
    CHECK_FALSE(runtime::DownloadUpdateWithFetcher(check, work, true, bad_hash_fetch).ok);

    runtime::UpdateCheck bad_url = check;
    bad_url.asset_url = "https://evil.example/" + asset;
    const runtime::UpdateFetchFn should_not_run = [](std::string_view, std::size_t)
    {
        CHECK(false);
        return runtime::UpdateFetchResult{};
    };
    CHECK_FALSE(runtime::DownloadUpdateWithFetcher(bad_url, work, true, should_not_run).ok);
    runtime::UpdateCheck bad_size = check;
    bad_size.asset_size = fixture.bytes.size() + 1U;
    CHECK_FALSE(runtime::DownloadUpdateWithFetcher(bad_size, work, true, fetch).ok);
    CHECK(runtime::VerifySHA256(fixture.bytes, fixture.sha));
    CHECK_FALSE(runtime::VerifySHA256(fixture.bytes, std::string(64U, 'b')));
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: tar extraction and path safety")
{
    const FixtureArchive fixture = MakeTarFixture();
    const std::filesystem::path work = MakeTempDir("tar");
    const std::string exe(runtime::ReleaseExecutableName());
    const auto archive = work / "update.tar.gz";
    CHECK(core::fs::WriteFileAtomic(
        archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(fixture.bytes.data()),
                                      fixture.bytes.size())));
    const runtime::UpdateExtractResult extracted =
        runtime::ExtractUpdateArchive(archive, work / "out");
    CHECK(extracted.ok);
    CHECK(std::filesystem::exists(extracted.payload_dir / exe));
    const auto readme = core::fs::ReadFileBytes(extracted.payload_dir / "README.md");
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
    CHECK(core::fs::WriteFileAtomic(
        evil_archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(evil_bytes.data()),
                                      evil_bytes.size())));
    CHECK(!runtime::ExtractUpdateArchive(evil_archive, work / "evil_out").ok);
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
        CHECK(core::fs::WriteFileAtomic(
            unsafe_archive,
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(unsafe_bytes.data()), unsafe_bytes.size())));
        const auto unsafe_out = work / std::format("unsafe_out_{}", i);
        CHECK(!runtime::ExtractUpdateArchive(unsafe_archive, unsafe_out).ok);
        CHECK(!std::filesystem::exists(unsafe_out));
    }

    std::vector<std::byte> symlink_tar;
    AppendTarEntry(symlink_tar, exe, '2', kModeExec, "target");
    const std::vector<std::byte> symlink_bytes = GzipCompress(symlink_tar);
    const auto symlink_archive = work / "symlink.tar.gz";
    CHECK(core::fs::WriteFileAtomic(
        symlink_archive,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(symlink_bytes.data()),
                                      symlink_bytes.size())));
    CHECK(!runtime::ExtractUpdateArchive(symlink_archive, work / "symlink_out").ok);
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: streaming tar.gz multi-chunk, limits, and corruption cleanup")
{
    const std::filesystem::path work = MakeTempDir("tar_stream");
    const std::string exe(runtime::ReleaseExecutableName());
    const auto write_bytes = [&](const std::filesystem::path& path, std::span<const std::byte> data)
    {
        CHECK(core::fs::WriteFileAtomic(
            path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(data.data()),
                                                data.size())));
    };

    // Multi-chunk incompressible payload spanning both input (64 KiB) and output (128 KiB) buffers,
    // plus an empty file, GNU longname entry, and PAX path entry.
    std::string large(300UZ * 1024UZ + 137UZ, '\0');
    std::uint32_t rng = 0x9E3779B9U;
    for (char& ch : large)
    {
        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        ch = static_cast<char>(rng & 0xFFU);
    }
    std::vector<std::byte> multi_tar;
    AppendTarEntry(multi_tar, exe, '0', kModeExec, "bin");
    AppendTarEntry(multi_tar, "empty.txt", '0', kModeFile, {});
    AppendTarEntry(multi_tar, "assets/large.bin", '0', kModeFile, large);
    const std::string long_name = "assets/" + std::string(110U, 'l') + ".txt";
    AppendTarEntry(multi_tar, "././@LongLink", 'L', kModeFile, long_name + '\0');
    AppendTarEntry(multi_tar, "ignored_short", '0', kModeFile, "long-body");
    const std::string pax_name = "assets/" + std::string(110U, 'p') + ".txt";
    const std::string pax_body_tail = " path=" + pax_name + "\n";
    std::size_t pax_len = pax_body_tail.size() + 3U;
    std::string pax_record = std::format("{}{}", pax_len, pax_body_tail);
    if (pax_record.size() != pax_len)
    {
        pax_len = pax_record.size();
        pax_record = std::format("{}{}", pax_len, pax_body_tail);
    }
    AppendTarEntry(multi_tar, "PaxHeaders/p", 'x', kModeFile, pax_record);
    AppendTarEntry(multi_tar, "ignored_pax", '0', kModeFile, "pax-body");
    multi_tar.resize(multi_tar.size() + (2U * kTarBlock), std::byte{0});

    const std::vector<std::byte> multi_gz = GzipCompress(multi_tar);
    CHECK(multi_gz.size() > 64UZ * 1024UZ);
    const auto multi_path = work / "multi.tar.gz";
    write_bytes(multi_path, multi_gz);
    const auto multi_out = work / "multi_out";
    const runtime::UpdateExtractResult multi_res =
        runtime::ExtractUpdateArchive(multi_path, multi_out);
    CHECK(multi_res.ok);
    const auto got_large = core::fs::ReadFileBytes(multi_res.payload_dir / "assets/large.bin");
    CHECK(got_large.has_value());
    if (got_large)
    {
        CHECK(TextU8(*got_large) == large);
    }
    const auto got_empty = core::fs::ReadFileBytes(multi_res.payload_dir / "empty.txt");
    CHECK(got_empty.has_value());
    if (got_empty)
    {
        CHECK(got_empty->empty());
    }
    CHECK(test_util::ReadText(multi_res.payload_dir / long_name) == "long-body");
    CHECK(test_util::ReadText(multi_res.payload_dir / pax_name) == "pax-body");

    // Truncated mid-stream cleans up partial files and destination directory.
    const auto trunc_path = work / "trunc.tar.gz";
    write_bytes(trunc_path, std::span<const std::byte>(multi_gz.data(), multi_gz.size() / 2U));
    const auto trunc_out = work / "trunc_out";
    CHECK_FALSE(runtime::ExtractUpdateArchive(trunc_path, trunc_out).ok);
    CHECK_FALSE(std::filesystem::exists(trunc_out));

    // Trailing garbage after valid gzip stream is rejected.
    std::vector<std::byte> trailing_gz = multi_gz;
    trailing_gz.push_back(std::byte{0x42});
    const auto trailing_path = work / "trailing.tar.gz";
    write_bytes(trailing_path, trailing_gz);
    const auto trailing_out = work / "trailing_out";
    CHECK_FALSE(runtime::ExtractUpdateArchive(trailing_path, trailing_out).ok);
    CHECK_FALSE(std::filesystem::exists(trailing_out));

    // Trailing non-zero byte after tar end-of-archive zero blocks is rejected.
    std::vector<std::byte> tar_trailer_junk = multi_tar;
    CHECK_FALSE(tar_trailer_junk.empty());
    if (!tar_trailer_junk.empty())
    {
        tar_trailer_junk.back() = std::byte{0x01};
    }
    const auto tar_trailer_path = work / "tar_trailer.tar.gz";
    write_bytes(tar_trailer_path, GzipCompress(tar_trailer_junk));
    const auto tar_trailer_out = work / "tar_trailer_out";
    CHECK_FALSE(runtime::ExtractUpdateArchive(tar_trailer_path, tar_trailer_out).ok);
    CHECK_FALSE(std::filesystem::exists(tar_trailer_out));

    // Oversized entry header (513 MiB > kMaxExtractedFileBytes) is rejected immediately.
    std::vector<std::byte> oversized_tar;
    AppendTarEntry(oversized_tar, exe, '0', kModeExec, "bin");
    WriteTarHeader(oversized_tar, "huge.bin", 513ULL * 1024ULL * 1024ULL, '0', kModeFile);
    oversized_tar.resize(oversized_tar.size() + kTarBlock, std::byte{0});
    const auto oversized_path = work / "oversized.tar.gz";
    write_bytes(oversized_path, GzipCompress(oversized_tar));
    const auto oversized_out = work / "oversized_out";
    CHECK_FALSE(runtime::ExtractUpdateArchive(oversized_path, oversized_out).ok);
    CHECK_FALSE(std::filesystem::exists(oversized_out));

    // Oversized metadata extension header (> 64 KiB) is rejected before buffering.
    std::vector<std::byte> oversized_ext_tar;
    AppendTarEntry(oversized_ext_tar, exe, '0', kModeExec, "bin");
    WriteTarHeader(oversized_ext_tar, "././@LongLink", 65ULL * 1024ULL, 'L', kModeFile);
    const auto oversized_ext_path = work / "oversized_ext.tar.gz";
    write_bytes(oversized_ext_path, GzipCompress(oversized_ext_tar));
    const auto oversized_ext_out = work / "oversized_ext_out";
    CHECK_FALSE(runtime::ExtractUpdateArchive(oversized_ext_path, oversized_ext_out).ok);
    CHECK_FALSE(std::filesystem::exists(oversized_ext_out));

    // Hardlink entry and corrupt tar header checksum are rejected cleanly.
    std::vector<std::byte> hardlink_tar;
    AppendTarEntry(hardlink_tar, exe, '1', kModeExec, "");
    const auto hardlink_path = work / "hardlink.tar.gz";
    write_bytes(hardlink_path, GzipCompress(hardlink_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(hardlink_path, work / "hardlink_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "hardlink_out"));

    std::vector<std::byte> corrupt_tar;
    AppendTarEntry(corrupt_tar, exe, '0', kModeExec, "bin");
    corrupt_tar[10] ^= std::byte{0x55};
    const auto corrupt_path = work / "corrupt.tar.gz";
    write_bytes(corrupt_path, GzipCompress(corrupt_tar));
    const auto corrupt_res = runtime::ExtractUpdateArchive(corrupt_path, work / "corrupt_out");
    CHECK_FALSE(corrupt_res.ok);
    CHECK(corrupt_res.message.find("corrupt tar header") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(work / "corrupt_out"));

    // Exact boundary sizes (511/512/513, 64 KiB +/- 1, 256 KiB), nested dir, and exec bit.
    constexpr std::array<std::size_t, 7> kBoundarySizes = {
        511UZ, 512UZ, 513UZ, 65535UZ, 65536UZ, 65537UZ, 262144UZ,
    };
    const auto make_pattern = [](std::size_t n, std::uint8_t seed)
    {
        std::string out(n, '\0');
        for (std::size_t i = 0U; i < n; ++i)
        {
            out[i] = static_cast<char>((i * 31U + seed) & 0xFFU);
        }
        return out;
    };
    const auto finalize_tar_header_csum = [](std::vector<std::byte>& tar, std::size_t hdr_off)
    {
        auto* h = reinterpret_cast<char*>(tar.data() + hdr_off);
        std::ranges::fill_n(h + kTarChecksumOffset, kTarChecksumLength, ' ');
        unsigned sum = 0U;
        for (std::size_t i = 0U; i < kTarBlock; ++i)
        {
            sum += static_cast<unsigned char>(h[i]);
        }
        std::ranges::copy(std::format("{:0{}o}", sum, kChecksumFieldWidth), h + kTarChecksumOffset);
    };
    std::vector<std::byte> edge_tar;
    AppendTarEntry(edge_tar, exe, '0', kModeExec, "bin");
    AppendTarEntry(edge_tar, "nested/sub/", '5', kModeDir, {});
    AppendTarEntry(edge_tar, "nested/sub/run.sh", '0', kModeExec, "#!/bin/sh\n");
    AppendTarEntry(edge_tar, "nested/sub/ignored_g", 'g', kModeFile, "comment=v0.9\n");
    for (std::size_t i = 0U; i < kBoundarySizes.size(); ++i)
    {
        AppendTarEntry(edge_tar, std::format("nested/sub/b_{}.bin", kBoundarySizes[i]), '0',
                       kModeFile, make_pattern(kBoundarySizes[i], static_cast<std::uint8_t>(i)));
    }
    // Positive GNU base-256 size (0x80 prefix) for a 3-byte file.
    const std::size_t b256_off = edge_tar.size();
    AppendTarEntry(edge_tar, "nested/sub/b256.txt", '0', kModeFile, "abc");
    std::ranges::fill_n(edge_tar.data() + b256_off + kTarSizeOffset, kOctalSizeWidth + 1U,
                        std::byte{0});
    edge_tar[b256_off + kTarSizeOffset] = std::byte{0x80};
    edge_tar[b256_off + kTarSizeOffset + kOctalSizeWidth] = std::byte{0x03};
    finalize_tar_header_csum(edge_tar, b256_off);
    edge_tar.resize(edge_tar.size() + (2U * kTarBlock), std::byte{0});

    const auto edge_gz = GzipCompress(edge_tar);
    const auto edge_path = work / "edge.tar.gz";
    write_bytes(edge_path, edge_gz);
    const auto edge_out = work / "edge_out";
    const runtime::UpdateExtractResult edge_res =
        runtime::ExtractUpdateArchive(edge_path, edge_out);
    CHECK(edge_res.ok);
    for (std::size_t i = 0U; i < kBoundarySizes.size(); ++i)
    {
        const auto name = std::format("nested/sub/b_{}.bin", kBoundarySizes[i]);
        const auto got = core::fs::ReadFileBytes(edge_res.payload_dir / name);
        CHECK(got.has_value());
        if (got)
        {
            CHECK(TextU8(*got) == make_pattern(kBoundarySizes[i], static_cast<std::uint8_t>(i)));
        }
    }
    CHECK(test_util::ReadText(edge_res.payload_dir / "nested/sub/b256.txt") == "abc");
#if !CORE_PLATFORM_WINDOWS
    const auto sh_perms =
        std::filesystem::status(edge_res.payload_dir / "nested/sub/run.sh").permissions();
    CHECK((sh_perms & std::filesystem::perms::owner_exec) != std::filesystem::perms::none);
#endif

    // Single zero block (truncated POSIX EOF), multi-member gzip, negative base-256,
    // duplicate/conflicting paths, unsafe paths, special entry types, bad PAX, and oversized 'g'.
    std::vector<std::byte> one_zero_tar;
    AppendTarEntry(one_zero_tar, exe, '0', kModeExec, "bin");
    one_zero_tar.resize(one_zero_tar.size() + kTarBlock, std::byte{0});
    write_bytes(work / "one_zero.tar.gz", GzipCompress(one_zero_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "one_zero.tar.gz", work / "oz_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "oz_out"));

    std::vector<std::byte> multi_member = multi_gz;
    multi_member.insert(multi_member.end(), multi_gz.begin(), multi_gz.end());
    write_bytes(work / "two_members.tar.gz", multi_member);
    const auto mm_res = runtime::ExtractUpdateArchive(work / "two_members.tar.gz", work / "mm_out");
    CHECK_FALSE(mm_res.ok);
    CHECK(mm_res.message.find("multiple gzip members") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(work / "mm_out"));

    std::vector<std::byte> neg_b256;
    AppendTarEntry(neg_b256, exe, '0', kModeExec, "bin");
    std::ranges::fill_n(neg_b256.data() + kTarSizeOffset, kOctalSizeWidth + 1U, std::byte{0xFF});
    finalize_tar_header_csum(neg_b256, 0U);
    write_bytes(work / "neg_b256.tar.gz", GzipCompress(neg_b256));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "neg_b256.tar.gz", work / "nb_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "nb_out"));

    std::vector<std::byte> dup_file_tar;
    AppendTarEntry(dup_file_tar, exe, '0', kModeExec, "bin");
    AppendTarEntry(dup_file_tar, "dup.txt", '0', kModeFile, "one");
    AppendTarEntry(dup_file_tar, "dup.txt", '0', kModeFile, "two");
    write_bytes(work / "dup.tar.gz", GzipCompress(dup_file_tar));
    const auto dup_res = runtime::ExtractUpdateArchive(work / "dup.tar.gz", work / "dup_out");
    CHECK_FALSE(dup_res.ok);
    CHECK(dup_res.message.find("duplicate or conflicting path") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(work / "dup_out"));

    std::vector<std::byte> conflict_tar;
    AppendTarEntry(conflict_tar, "node/", '5', kModeDir, {});
    AppendTarEntry(conflict_tar, "node", '0', kModeFile, "x");
    write_bytes(work / "conflict.tar.gz", GzipCompress(conflict_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "conflict.tar.gz", work / "cf_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "cf_out"));

    for (std::string_view bad_name : {"/abs.txt", "dir\\back.txt", "C:/drive.txt"})
    {
        std::vector<std::byte> bad_tar;
        AppendTarEntry(bad_tar, bad_name, '0', kModeFile, "x");
        const auto p = work / "bad_name.tar.gz";
        write_bytes(p, GzipCompress(bad_tar));
        CHECK_FALSE(runtime::ExtractUpdateArchive(p, work / "bn_out").ok);
        CHECK_FALSE(std::filesystem::exists(work / "bn_out"));
    }

    std::vector<std::byte> nul_long_tar;
    AppendTarEntry(nul_long_tar, "././@LongLink", 'L', kModeFile,
                   std::string_view("safe.txt\0../evil", 16U));
    AppendTarEntry(nul_long_tar, "ignored", '0', kModeFile, "x");
    write_bytes(work / "nul_long.tar.gz", GzipCompress(nul_long_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "nul_long.tar.gz", work / "nl_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "nl_out"));

    for (char special_type : {'3', '4', '6'})
    {
        std::vector<std::byte> special_tar;
        AppendTarEntry(special_tar, exe, special_type, kModeFile, "");
        write_bytes(work / "special.tar.gz", GzipCompress(special_tar));
        CHECK_FALSE(runtime::ExtractUpdateArchive(work / "special.tar.gz", work / "sp_out").ok);
        CHECK_FALSE(std::filesystem::exists(work / "sp_out"));
    }

    std::vector<std::byte> dup_pax_tar;
    AppendTarEntry(dup_pax_tar, "PaxHeaders/x", 'x', kModeFile, "10 path=a\n10 path=b\n");
    AppendTarEntry(dup_pax_tar, "ignored", '0', kModeFile, "x");
    write_bytes(work / "dup_pax.tar.gz", GzipCompress(dup_pax_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "dup_pax.tar.gz", work / "dp_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "dp_out"));

    std::vector<std::byte> tail_pax_tar;
    AppendTarEntry(tail_pax_tar, "PaxHeaders/x", 'x', kModeFile, "10 path=a\nz");
    AppendTarEntry(tail_pax_tar, "ignored", '0', kModeFile, "x");
    write_bytes(work / "tail_pax.tar.gz", GzipCompress(tail_pax_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "tail_pax.tar.gz", work / "tp_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "tp_out"));

    std::vector<std::byte> big_g_tar;
    AppendTarEntry(big_g_tar, exe, '0', kModeExec, "bin");
    WriteTarHeader(big_g_tar, "pax_global_header", 65ULL * 1024ULL, 'g', kModeFile);
    write_bytes(work / "big_g.tar.gz", GzipCompress(big_g_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "big_g.tar.gz", work / "bg_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "bg_out"));

    // Entry count limit (4097 > kMaxArchiveEntries = 4096) rejects and cleans up.
    std::vector<std::byte> too_many_tar;
    too_many_tar.reserve(4097UZ * kTarBlock);
    for (int i = 0; i < 4097; ++i)
    {
        AppendTarEntry(too_many_tar, std::format("f_{}", i), '0', kModeFile, {});
    }
    write_bytes(work / "too_many.tar.gz", GzipCompress(too_many_tar));
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "too_many.tar.gz", work / "tm_out").ok);
    CHECK_FALSE(std::filesystem::exists(work / "tm_out"));

    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: zip extraction")
{
    const std::filesystem::path work = MakeTempDir("zip");
    const auto archive_path = work / "update.zip";
    const std::string name = std::string(runtime::ReleaseExecutableName());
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
    const runtime::UpdateExtractResult extracted =
        runtime::ExtractUpdateArchive(archive_path, work / "out");
    CHECK(extracted.ok);
    CHECK(extracted.payload_dir == work / "out");
    const auto binary = core::fs::ReadFileBytes(work / "out" / name);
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
    CHECK_FALSE(runtime::ExtractUpdateArchive(work / "evil.zip", work / "evil_out").ok);

    const FixtureArchive fixture = MakeZipFixture();
    const auto nested = work / "nested.zip";
    CHECK(core::fs::WriteFileAtomic(
        nested,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(fixture.bytes.data()),
                                      fixture.bytes.size())));
    const runtime::UpdateExtractResult nested_out =
        runtime::ExtractUpdateArchive(nested, work / "nested_out");
    CHECK(nested_out.ok);
    CHECK(nested_out.payload_dir == work / "nested_out" / "bof3-enhanced-0.5.0");
    CHECK(std::filesystem::exists(nested_out.payload_dir / runtime::ReleaseExecutableName()));
    std::filesystem::remove_all(work);
}

TEST_CASE("update_pipeline: build metadata and release array selection")
{
    CHECK(runtime::CompareVersions("1.2.3+build.42", "1.2.3") == 0);
    CHECK(runtime::CompareVersions("1.2.3-rc.1+abc", "1.2.3-rc.1") == 0);
    CHECK(runtime::CompareVersions("1.2.3-rc.1+zzz", "1.2.3") < 0);

    runtime::UpdateSourceConfig custom{};
    custom.allow_custom = true;
    custom.feed_url = "https://updates.example.test/releases.json";
    custom.download_base = "https://updates.example.test/download/";
    custom.channel = "stable";

    const auto fetch_all_draft = [](std::string_view, std::size_t)
    {
        return runtime::UpdateFetchResult{
            .ok = true,
            .body = Bytes(R"([{"tag_name":"v9.9.9","draft":true,"prerelease":false}])"),
            .error = {},
        };
    };
    const runtime::UpdateCheck all_draft =
        runtime::CheckForUpdateWithSourceAndFetcher(custom, fetch_all_draft, "0.1.0");
    CHECK_FALSE(all_draft.ok);

    const auto fetch_mixed = [](std::string_view, std::size_t)
    {
        return runtime::UpdateFetchResult{
            .ok = true,
            .body = Bytes(
                R"([{"tag_name":"v2.0.0-beta.1","draft":false,"prerelease":true},)"
                R"({"tag_name":"v1.5.0","draft":false,"prerelease":false,"assets":[{"name":"other","size":1}]}])"),
            .error = {},
        };
    };
    const runtime::UpdateCheck stable_pick =
        runtime::CheckForUpdateWithSourceAndFetcher(custom, fetch_mixed, "0.1.0");
    CHECK(stable_pick.ok);
    CHECK(stable_pick.tag == "v1.5.0");

    // Non-stable channels skip drafts and select the highest SemVer even when an older
    // prerelease appears earlier in the array.
    const auto fetch_unsorted = [](std::string_view, std::size_t)
    {
        return runtime::UpdateFetchResult{
            .ok = true,
            .body = Bytes(R"([{"tag_name":"v3.0.0-draft","draft":true,"prerelease":true},)"
                          R"({"tag_name":"v1.9.0-rc.2","draft":false,"prerelease":true},)"
                          R"({"tag_name":"v2.1.0","draft":false,"prerelease":false},)"
                          R"({"tag_name":"v1.9.0-rc.10","draft":false,"prerelease":true}])"),
            .error = {},
        };
    };
    for (const std::string_view ch : {"prerelease", "beta", "dev"})
    {
        custom.channel = std::string(ch);
        const runtime::UpdateCheck highest =
            runtime::CheckForUpdateWithSourceAndFetcher(custom, fetch_unsorted, "1.0.0");
        CHECK(highest.ok);
        CHECK(highest.tag == "v2.1.0");
    }

    // Atom fallback also selects the highest SemVer rather than the first prerelease entry.
    constexpr std::string_view kAtomHigherStable = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.12.0-rc.1</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/v0.12.0-rc.1"/>
    <title>Enhanced 0.12.0-rc.1</title>
  </entry>
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.13.0</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/v0.13.0"/>
    <title>Enhanced 0.13.0</title>
  </entry>
</feed>)";
    const runtime::UpdateFetchFn atom_highest_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == "https://github.com/raulcorreia7/bof3-enhanced/releases.atom")
        {
            return runtime::UpdateFetchResult{
                .ok = true, .body = Bytes(kAtomHigherStable), .error = {}};
        }
        return runtime::UpdateFetchResult{
            .ok = false, .body = {}, .error = "Server returned HTTP 403"};
    };
    runtime::UpdateSourceConfig beta_atom{};
    beta_atom.channel = "beta";
    const runtime::UpdateCheck atom_pick =
        runtime::CheckForUpdateWithSourceAndFetcher(beta_atom, atom_highest_fetch, "0.11.0");
    CHECK(atom_pick.ok);
    CHECK(atom_pick.tag == "v0.13.0");
}

TEST_CASE("update_pipeline: stage update")
{
    const FixtureArchive fixture = MakeReleaseFixture();
    const std::string asset = runtime::ReleaseAssetName("0.5.0", runtime::UpdateTargetTriple());
    const runtime::UpdateCheck check = MakeFakeCheck(asset, fixture.bytes.size());
    const auto sums = Bytes(MakeCheckSums(asset, fixture.sha));
    const runtime::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{.ok = true, .body = sums, .error = {}};
        }
        return runtime::UpdateFetchResult{.ok = true, .body = fixture.bytes, .error = {}};
    };
    const std::filesystem::path work = MakeTempDir("stage");
    std::vector<runtime::UpdatePhase> phases;
    const runtime::UpdateStaged staged =
        runtime::StageUpdate(check, work / "updates", fetch,
                             [&](runtime::UpdatePhase phase) { phases.push_back(phase); });
    CHECK(staged.ok);
    CHECK(std::filesystem::exists(staged.payload_dir / runtime::ReleaseExecutableName()));
    CHECK(staged.work_dir.parent_path() == work / "updates");
    CHECK(staged.archive_path.parent_path() == staged.work_dir);
    CHECK(std::filesystem::exists(staged.archive_path));
    CHECK(std::filesystem::is_directory(staged.work_dir / "extracted"));
    const std::vector<runtime::UpdatePhase> expected_phases = {
        runtime::UpdatePhase::Downloading,
        runtime::UpdatePhase::Verifying,
        runtime::UpdatePhase::Extracting,
        runtime::UpdatePhase::Ready,
    };
    CHECK(phases == expected_phases);
    const std::filesystem::path failed_root = work / "failed";
    const runtime::UpdateStaged failed = runtime::StageUpdate(
        check, failed_root, [](std::string_view, std::size_t)
        { return runtime::UpdateFetchResult{.ok = false, .body = {}, .error = "offline"}; });
    CHECK_FALSE(failed.ok);
    CHECK_FALSE(failed.message.empty());
    bool failed_empty = !std::filesystem::exists(failed_root);
    if (!failed_empty)
    {
        failed_empty = std::filesystem::is_empty(failed_root);
    }
    CHECK(failed_empty);
    std::filesystem::remove_all(work);
}

void WriteFile(const std::filesystem::path& path, std::string_view text)
{
    const auto bytes = Bytes(text);
    CHECK(core::fs::WriteFileAtomic(
        path, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                            bytes.size())));
}

std::string ReadText(const std::filesystem::path& path)
{
    const auto bytes = core::fs::ReadFileBytes(path);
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
    WriteFile(payload / "mods/custom.pk4", "overwrite-attempt");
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
    CHECK(ReadText(install / "saves/post_stage.sav") == "written-after-staging");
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
    const auto rolled = runtime::RollbackUpdate(install, backup);
    CHECK(rolled.ok);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(ReadText(install / "bof3.toml") == "keep=config");
    const std::filesystem::path bad_payload = MakeTempDir("bad_payload");
    WriteFile(bad_payload / "README.md", "no exe");
    CHECK_FALSE(
        runtime::PrepareStagedUpdate(install, bad_payload, install.string() + ".bad-new", backup)
            .ok);
    CHECK(ReadText(install / exe) == "old-binary");
    std::filesystem::remove_all(bad_payload);
}

TEST_CASE("update_pipeline: apply preserves files and rolls back")
{
    const std::filesystem::path base = MakeTempDir("install_base");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path payload = MakeTempDir("payload");
    std::filesystem::create_directories(install);
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteApplyFixture(install, payload, exe);
    CHECK(std::filesystem::is_directory(install));
    const runtime::UpdateDirectories dirs = runtime::ResolveUpdateDirectories(install);
    CHECK(dirs.install_dir == install);
    CHECK(dirs.staging_dir == base / "game.update-staging");
    CHECK(dirs.backup_dir == base / "game.previous");
    const auto prepared =
        runtime::PrepareStagedUpdate(install, payload, dirs.staging_dir, dirs.backup_dir);
    CHECK(prepared.ok);
    CHECK(prepared.prepared);
    CHECK_FALSE(prepared.applied);
    CHECK(prepared.needs_restart);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(std::filesystem::is_directory(prepared.new_dir));
    CHECK(ReadText(prepared.new_dir / exe) == "new-binary");
    CHECK_FALSE(std::filesystem::exists(prepared.new_dir / "saves"));
    WriteFile(install / "saves/post_stage.sav", "written-after-staging");
    const auto committed =
        runtime::CommitPreparedUpdate(install, prepared.new_dir, prepared.backup_dir);
    CHECK(committed.ok);
    CHECK(committed.prepared);
    CHECK(committed.applied);
    CHECK(committed.needs_restart);
    CHECK_FALSE(std::filesystem::exists(prepared.new_dir));
    const auto backup = dirs.backup_dir;
    CHECK(prepared.backup_dir == backup);
    CheckAppliedInstall(install, backup, exe);
    CheckRollbackAndBadPayload(install, backup, exe);
    std::filesystem::remove_all(base);
    std::filesystem::remove_all(payload);
}

std::string ReleaseJSON(std::string_view tag, std::string_view asset, std::size_t size = 1234U)
{
    return std::format(
        R"({{"tag_name":"{}","name":"Enhanced 0.5.0","body":"Update notes","assets":[{{"name":"{}","size":{}}}]}})",
        tag, asset, size);
}

TEST_CASE("update_pipeline: configurable update sources")
{
    runtime::ResolvedUpdateSource resolved;
    std::string error;
    CHECK(runtime::ResolveUpdateSource(runtime::UpdateSourceConfig{}, resolved, error));
    CHECK(resolved.repository == runtime::kDefaultUpdateRepository);
    CHECK(resolved.channel == "stable");
    CHECK(resolved.target == runtime::UpdateTargetTriple());
    CHECK(resolved.feed_url == runtime::kUpdateReleaseAPIUrl);
    CHECK(resolved.download_base == runtime::kUpdateReleaseDownloadBase);
    CHECK_FALSE(resolved.custom);
    CHECK(runtime::IsAllowedUpdateURL(resolved.feed_url, false));
    CHECK(runtime::IsAllowedUpdateURL(resolved.download_base, false));

    const std::string asset = runtime::ReleaseAssetName("0.5.0", runtime::UpdateTargetTriple());
    std::string requested_url;
    const runtime::UpdateFetchFn default_fetch = [&](std::string_view url, std::size_t)
    {
        requested_url = std::string(url);
        return runtime::UpdateFetchResult{
            .ok = true, .body = Bytes(ReleaseJSON("v0.5.0", asset)), .error = {}};
    };
    const runtime::UpdateCheck default_check = runtime::CheckForUpdateWithSourceAndFetcher(
        runtime::UpdateSourceConfig{}, default_fetch, "0.4.1");
    CHECK(default_check.ok);
    CHECK_FALSE(default_check.custom_source);
    CHECK(requested_url == runtime::kUpdateReleaseAPIUrl);
    CHECK(default_check.asset_url ==
          std::format("{}v0.5.0/{}", runtime::kUpdateReleaseDownloadBase, asset));
    CHECK(default_check.checksum_url ==
          std::format("{}v0.5.0/SHA256SUMS.txt", runtime::kUpdateReleaseDownloadBase));

    runtime::UpdateSourceConfig custom;
    custom.repository = "example/mirror";
    custom.channel = "prerelease";
    custom.feed_url = "https://updates.example.org/bof3/releases.json";
    custom.download_base = "https://downloads.example.org/bof3";
    CHECK_FALSE(runtime::ResolveUpdateSource(custom, resolved, error));
    CHECK(error.find("allow_custom_source") != std::string::npos);
    custom.allow_custom = true;
    CHECK(runtime::ResolveUpdateSource(custom, resolved, error));
    CHECK(resolved.custom);
    CHECK(resolved.feed_url == custom.feed_url);
    CHECK(resolved.download_base == "https://downloads.example.org/bof3/");
    std::string custom_requested;
    const runtime::UpdateFetchFn custom_fetch = [&](std::string_view url, std::size_t)
    {
        custom_requested = std::string(url);
        return runtime::UpdateFetchResult{
            .ok = true, .body = Bytes(ReleaseJSON("v0.5.0", asset)), .error = {}};
    };
    const runtime::UpdateCheck custom_check =
        runtime::CheckForUpdateWithSourceAndFetcher(custom, custom_fetch, "0.4.1");
    CHECK(custom_check.ok);
    CHECK(custom_check.custom_source);
    CHECK(custom_requested == custom.feed_url);
    CHECK(custom_check.asset_url == "https://downloads.example.org/bof3/v0.5.0/" + asset);
    CHECK(custom_check.checksum_url == "https://downloads.example.org/bof3/v0.5.0/SHA256SUMS.txt");

    runtime::UpdateSourceConfig derived;
    derived.repository = "someone/port";
    derived.channel = "prerelease";
    derived.allow_custom = true;
    CHECK(runtime::ResolveUpdateSource(derived, resolved, error));
    CHECK(resolved.feed_url == "https://api.github.com/repos/someone/port/releases?per_page=10");
    CHECK(resolved.download_base == "https://github.com/someone/port/releases/download/");

    const auto rejected = [](const runtime::UpdateSourceConfig& config)
    {
        runtime::ResolvedUpdateSource out;
        std::string why;
        return !runtime::ResolveUpdateSource(config, out, why) && !why.empty();
    };
    for (const char* bad_feed :
         {"http://updates.example.org/feed", "https://user:pass@updates.example.org/feed",
          "https://updates.example.org/../feed", "https://updates.example.org/feed#fragment"})
    {
        runtime::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.feed_url = bad_feed;
        bad.download_base = "https://downloads.example.org/bof3/";
        CHECK(rejected(bad));
    }
    for (const char* bad_repo :
         {"../evil", "owner/repo/extra", "owner/..", "-bad/repo", "owner/repo name"})
    {
        runtime::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.repository = bad_repo;
        CHECK(rejected(bad));
    }
    {
        runtime::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.channel = "nightly";
        CHECK(rejected(bad));
    }
    {
        runtime::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.download_base = "https://downloads.example.org/bof3?token=1";
        CHECK(rejected(bad));
    }
    {
        runtime::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.target = "not-a-target";
        CHECK(rejected(bad));
    }
    const std::string current_target = runtime::UpdateTargetTriple();
    const std::array<std::string_view, 5> targets = {"linux-x64", "linux-arm64", "macos-x64",
                                                     "macos-arm64", "windows-x64"};
    for (const std::string_view candidate : targets)
    {
        if (candidate != current_target)
        {
            runtime::UpdateSourceConfig bad;
            bad.allow_custom = true;
            bad.target = candidate;
            CHECK(rejected(bad));
            break;
        }
    }
}

TEST_CASE("update_pipeline: trailing separator layout never nests .update-new")
{
    const std::filesystem::path base = MakeTempDir("layout");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path payload = MakeTempDir("layout_payload");
    std::filesystem::create_directories(install);
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(install / "saves/slot.sav", "keep-save");
    WriteFile(payload / exe, "new-binary");
    std::filesystem::path install_with_separator = install;
    install_with_separator +=
        std::filesystem::path(std::string(1, std::filesystem::path::preferred_separator));
    CHECK(install_with_separator.string().size() == install.string().size() + 1U);

    const runtime::UpdateDirectories dirs =
        runtime::ResolveUpdateDirectories(install_with_separator);
    CHECK(dirs.install_dir == install);
    CHECK(dirs.staging_dir == base / "game.update-staging");
    CHECK(dirs.backup_dir == base / "game.previous");
    CHECK(dirs.staging_dir.parent_path() == install.parent_path());
    CHECK_FALSE(core::os::PathIsSameOrInside(dirs.install_dir, dirs.staging_dir));
    CHECK_FALSE(core::os::PathIsSameOrInside(dirs.install_dir, dirs.backup_dir));

    std::filesystem::create_directories(install / ".update-new");
    WriteFile(install / ".update-new" / "old.txt", "stale nested");
    std::filesystem::create_directories(base / "game.update-new");
    WriteFile(base / "game.update-new" / "old.txt", "stale sibling");
    WriteFile(install / ".update-new" / ".update-new" / "deep.txt", "stale recursive");

    const auto first = runtime::PrepareStagedUpdate(install_with_separator, payload,
                                                    dirs.staging_dir, dirs.backup_dir);
    CHECK(first.ok);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(ReadText(dirs.staging_dir / exe) == "new-binary");
    CHECK_FALSE(std::filesystem::exists(dirs.staging_dir / "saves/slot.sav"));
    CHECK(ReadText(install / "saves/slot.sav") == "keep-save");
    CHECK_FALSE(std::filesystem::exists(install / ".update-new"));
    CHECK_FALSE(std::filesystem::exists(base / "game.update-new"));

    bool nested_legacy = false;
    bool nested_staging = false;
    for (std::filesystem::recursive_directory_iterator it(base), end; it != end; ++it)
    {
        if (it->is_directory() && it->path().filename() == ".update-new")
        {
            nested_legacy = true;
        }
        if (it->is_directory() && it->path().filename() == ".update-staging" &&
            core::os::PathIsSameOrInside(dirs.staging_dir, it->path()) &&
            it->path() != dirs.staging_dir)
        {
            nested_staging = true;
        }
    }
    CHECK_FALSE(nested_legacy);
    CHECK_FALSE(nested_staging);
    std::size_t staging_siblings = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(base))
    {
        if (entry.path().filename().string().ends_with(".update-staging"))
        {
            ++staging_siblings;
        }
    }
    CHECK(staging_siblings == 1U);

    WriteFile(dirs.staging_dir / "stale.txt", "stale staging");
    const auto second = runtime::PrepareStagedUpdate(install_with_separator, payload,
                                                     dirs.staging_dir, dirs.backup_dir);
    CHECK(second.ok);
    CHECK_FALSE(std::filesystem::exists(dirs.staging_dir / "stale.txt"));
    std::size_t second_staging_siblings = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(base))
    {
        if (entry.path().filename().string().ends_with(".update-staging"))
        {
            ++second_staging_siblings;
        }
    }
    CHECK(second_staging_siblings == 1U);
    std::filesystem::remove_all(base);
    std::filesystem::remove_all(payload);
}

TEST_CASE("update_pipeline: writable temp folders, read-only parent and cleanup")
{
    const std::filesystem::path root = MakeTempDir("temp_helpers");
    std::string error;
    CHECK(core::os::EnsureDirectoryWritable(root, &error));
    std::filesystem::path first;
    std::filesystem::path second;
    CHECK(core::os::CreateUniqueDirectory(root, "bof3-test-", first, &error));
    CHECK(core::os::CreateUniqueDirectory(root, "bof3-test-", second, &error));
    CHECK(first != second);
    CHECK(std::filesystem::is_directory(first));
    core::os::RemoveDirectoryQuietly(first);
    core::os::RemoveDirectoryQuietly(second);
    CHECK_FALSE(std::filesystem::exists(first));

    const std::filesystem::path data_dir = MakeTempDir("temp_data");
    const std::vector<std::filesystem::path> roots = platform::UpdateTempRootCandidates(data_dir);
    CHECK(!roots.empty());
    CHECK(std::ranges::any_of(roots, [&](const std::filesystem::path& candidate)
                              { return candidate == data_dir / "updates"; }));
    std::string temp_error;
    const std::filesystem::path writable_root =
        platform::ResolveWritableUpdateTempRoot(data_dir, &temp_error);
    CHECK_FALSE(writable_root.empty());
    CHECK(core::os::EnsureDirectoryWritable(writable_root, &temp_error));

    const std::filesystem::path stale = MakeTempDir("stale_temp");
    const std::filesystem::path old_update = stale / "bof3-update-old";
    const std::filesystem::path old_helper = stale / "bof3-update-helper-old";
    const std::filesystem::path fresh_update = stale / "bof3-update-fresh";
    std::filesystem::create_directories(old_update / "nested");
    std::filesystem::create_directories(old_helper);
    std::filesystem::create_directories(fresh_update);
    BackdatePath(old_update, std::chrono::hours(25));
    BackdatePath(old_helper, std::chrono::hours(25));
    platform::CleanupStaleUpdateTempInRoot(stale, std::chrono::hours(24));
    CHECK_FALSE(std::filesystem::exists(old_update));
    CHECK_FALSE(std::filesystem::exists(old_helper));
    CHECK(std::filesystem::exists(fresh_update));
    std::filesystem::remove_all(stale);

#if !CORE_PLATFORM_WINDOWS
    const std::filesystem::path base = MakeTempDir("readonly");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path payload = MakeTempDir("readonly_payload");
    std::filesystem::create_directories(install);
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(payload / exe, "new-binary");
    const runtime::UpdateDirectories dirs = runtime::ResolveUpdateDirectories(install);
    std::error_code perm_ec;
    std::filesystem::permissions(
        base,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec |
            std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
            std::filesystem::perms::others_read | std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace, perm_ec);
    CHECK_FALSE(perm_ec);
    const auto failed =
        runtime::PrepareStagedUpdate(install, payload, dirs.staging_dir, dirs.backup_dir);
    CHECK_FALSE(failed.ok);
    CHECK(failed.message.find("cannot create update staging folder") != std::string::npos);
    CHECK(failed.message.find("writable folder") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(dirs.staging_dir));
    CHECK(ReadText(install / exe) == "old-binary");
    std::filesystem::permissions(base, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, perm_ec);
    std::filesystem::remove_all(base);
    std::filesystem::remove_all(payload);
#endif
    std::filesystem::remove_all(data_dir);
    std::filesystem::remove_all(root);
}

#if !CORE_PLATFORM_WINDOWS
TEST_CASE("update_pipeline: out-of-process helper swap and cleanup")
{
    const std::filesystem::path base = MakeTempDir("helper_swap");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path staging = base / "game.update-staging";
    const std::filesystem::path backup = base / "game.previous";
    const std::filesystem::path cleanup = base / "cleanup";
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(staging / exe, "new-binary");
    WriteFile(staging / "README.md", "new-readme");
    WriteFile(cleanup / "temp.bin", "temp");
    const std::string relaunch =
        std::filesystem::exists("/usr/bin/true") ? "/usr/bin/true" : "/bin/true";
    CHECK(std::filesystem::exists(relaunch));
    std::vector<std::string> args = {"helper",
                                     std::string(core::os::kUpdateHelperFlag),
                                     "0",
                                     install.string(),
                                     staging.string(),
                                     backup.string(),
                                     relaunch,
                                     cleanup.string()};
    std::vector<char*> argv;
    argv.reserve(args.size() + 1U);
    for (std::string& arg : args)
    {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    CHECK(core::os::IsUpdateHelperInvocation(static_cast<int>(args.size()), argv.data()));
    CHECK(core::os::RunUpdateHelper(static_cast<int>(args.size()), argv.data()) == 0);
    CHECK(ReadText(install / exe) == "new-binary");
    CHECK(ReadText(install / "README.md") == "new-readme");
    CHECK(ReadText(backup / exe) == "old-binary");
    CHECK_FALSE(std::filesystem::exists(staging));
    CHECK_FALSE(std::filesystem::exists(cleanup));

    const std::filesystem::path failed_base = MakeTempDir("helper_fail");
    const std::filesystem::path failed_install = failed_base / "game";
    const std::filesystem::path missing_staging = failed_base / "game.update-staging";
    const std::filesystem::path failed_backup = failed_base / "game.previous";
    WriteFile(failed_install / exe, "old-binary");
    std::vector<std::string> bad_args = {"helper",
                                         std::string(core::os::kUpdateHelperFlag),
                                         "0",
                                         failed_install.string(),
                                         missing_staging.string(),
                                         failed_backup.string(),
                                         relaunch,
                                         ""};
    std::vector<char*> bad_argv;
    bad_argv.reserve(bad_args.size() + 1U);
    for (std::string& arg : bad_args)
    {
        bad_argv.push_back(arg.data());
    }
    bad_argv.push_back(nullptr);
    CHECK(core::os::RunUpdateHelper(static_cast<int>(bad_args.size()), bad_argv.data()) == 1);
    CHECK(ReadText(failed_install / exe) == "old-binary");
    CHECK_FALSE(std::filesystem::exists(failed_backup));
    std::filesystem::remove_all(base);
    std::filesystem::remove_all(failed_base);
}
#endif

TEST_CASE("content: registry manifest validation and source policy")
{
    const std::string valid = R"(version = 1
[[entries]]
id = "pack"
type = "pk4"
revision = "1.0"
channel = "stable"
url = "https://content.example.test/pack.pk4"
size = 42
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target_root = "install"
target = "mods/pack.pk4"

[[entries]]
id = "archive"
type = "archive"
version = "2026-12-21"
url = "https://content.example.test/extra.tar.gz"
size = 100
sha256 = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
target = "content"

[[entries]]
id = "guides"
type = "loose"
revision = "2"
target_root = "data"
target = "guides"

[[entries.files]]
path = "guide.md"
url = "https://content.example.test/guide.md"
size = 3
sha256 = "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"
)";
    runtime::ContentRegistry registry;
    std::string error;
    CHECK(runtime::ParseContentRegistry(valid, registry, error));
    CHECK(registry.entries.size() == 3U);
    CHECK(registry.entries[0].type == runtime::ContentType::Pk4);
    CHECK(registry.entries[0].target == "mods/pack.pk4");
    CHECK(registry.entries[1].type == runtime::ContentType::Archive);
    CHECK(registry.entries[1].revision == "2026-12-21");
    CHECK(registry.entries[2].type == runtime::ContentType::Files);
    CHECK(registry.entries[2].root == runtime::ContentRoot::Data);
    CHECK(registry.entries[2].files.size() == 1U);

    const std::array<std::string, 8> bad = {
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "http://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "mods/a.pk4"
)",
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "not-a-sha"
target = "mods/a.pk4"
)",
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "../escape.pk4"
)",
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "saves/a.pk4"
)",
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "bof3.toml"
)",
        R"([[entries]]
id = "dup"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "mods/a.pk4"
[[entries]]
id = "dup"
type = "file"
revision = "1"
url = "https://example.test/b"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target = "mods/b.pk4"
)",
        R"([[entries]]
id = "bad"
type = "files"
revision = "1"
target = "guides"
[[entries.files]]
path = "../guide.md"
url = "https://example.test/guide.md"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
)",
        R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://example.test/a"
size = 1
sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
target_root = "elsewhere"
target = "mods/a.pk4"
)",
    };
    for (const std::string& text : bad)
    {
        runtime::ContentRegistry rejected;
        CHECK_FALSE(runtime::ParseContentRegistry(text, rejected, error));
        CHECK_FALSE(error.empty());
    }

    const std::filesystem::path root = MakeTempDir("content_source");
    const std::filesystem::path install = root / "install";
    const std::filesystem::path data = root / "data";
    runtime::ResolvedContentSource resolved;
    runtime::ContentSourceConfig config;
    CHECK(runtime::ResolveContentSource(config, install, data, resolved, error));
    CHECK_FALSE(resolved.enabled);
    WriteFile(install / std::string(runtime::kContentRegistryFileName), "entries = []\n");
    CHECK(runtime::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK(resolved.local_file);
    CHECK_FALSE(resolved.custom);
    config.allow_custom = true;
    config.manifest_file = "missing.toml";
    CHECK_FALSE(runtime::ResolveContentSource(config, install, data, resolved, error));
    config.manifest_file = std::filesystem::path{};
    config.manifest_url = "http://example.test/content.toml";
    config.allow_custom = false;
    CHECK_FALSE(runtime::ResolveContentSource(config, install, data, resolved, error));
    config.manifest_url = "https://example.test/content.toml";
    CHECK_FALSE(runtime::ResolveContentSource(config, install, data, resolved, error));
    config.allow_custom = true;
    CHECK(runtime::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK_FALSE(resolved.local_file);
    CHECK(resolved.custom);
    config.allow_custom = false;
    config.manifest_url =
        "https://github.com/raulcorreia7/bof3-enhanced/releases/latest/download/content.toml";
    CHECK(runtime::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK_FALSE(resolved.custom);
    config.manifest_file = "content.toml";
    CHECK_FALSE(runtime::ResolveContentSource(config, install, data, resolved, error));
    std::filesystem::remove_all(root);
}

TEST_CASE("content: changed entries only, stale cleanup and rollback")
{
    const std::filesystem::path root = MakeTempDir("content_flow");
    const std::filesystem::path install = root / "install";
    const std::filesystem::path data = root / "data";
    const std::filesystem::path state_file = data / std::string(runtime::kContentStateFileName);
    const std::filesystem::path work = root / "work";
    const std::string exe(runtime::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(install / "saves/keep.sav", "save");
    WriteFile(install / "mods/user.pk4", "user-mod");
    WriteFile(install / "guides/user.md", "user-guide");
    WriteFile(install / "languages/user.pk4", "user-language");

    const std::string pack = "pack-content-v1";
    const std::string guide = "guide-v1\n";
    const std::string extra = "extra-v1\n";
    const FixtureArchive archive_fixture = MakeTarFixture();
    const auto pack_bytes = Bytes(pack);
    const auto guide_bytes = Bytes(guide);
    const auto extra_bytes = Bytes(extra);
    const std::string pack_sha = SHA256Bytes(pack_bytes);
    const std::string guide_sha = SHA256Bytes(guide_bytes);
    const std::string extra_sha = SHA256Bytes(extra_bytes);
    const std::string archive_url = "https://content.example.test/extra.tar.gz";
    const std::string pack_url = "https://content.example.test/pack.pk4";
    const std::string guide_url = "https://content.example.test/guide.md";
    const std::string extra_url = "https://content.example.test/nested/extra.md";
    const auto make_manifest = [&](std::string_view guide_revision, std::string_view guide_text,
                                   bool include_archive, std::string_view guide_digest,
                                   bool include_extra = true)
    {
        std::string out =
            std::format(R"(version = 1
[[entries]]
id = "pack"
type = "pk4"
revision = "1"
url = "{}"
size = {}
sha256 = "{}"
target = "mods/pack.pk4"
[[entries]]
id = "guides"
type = "files"
revision = "{}"
target = "guides"
[[entries.files]]
path = "guide.md"
url = "{}"
size = {}
sha256 = "{}"
[[entries.files]]
path = "nested/extra.md"
url = "{}"
size = {}
sha256 = "{}"
)",
                        pack_url, pack_bytes.size(), pack_sha, guide_revision, guide_url,
                        guide_text.size(), guide_digest, extra_url, extra_bytes.size(), extra_sha);
        if (!include_extra)
        {
            const std::size_t extra_pos = out.find("[[entries.files]]\npath = \"nested/extra.md\"");
            if (extra_pos != std::string::npos)
            {
                out.erase(extra_pos);
            }
        }
        if (include_archive)
        {
            out += std::format(R"([[entries]]
id = "archive"
type = "archive"
revision = "1"
url = "{}"
size = {}
sha256 = "{}"
target = "languages"
)",
                               archive_url, archive_fixture.bytes.size(), archive_fixture.sha);
        }
        return out;
    };

    runtime::ContentRegistry registry;
    std::string error;
    CHECK(
        runtime::ParseContentRegistry(make_manifest("1", guide, true, guide_sha), registry, error));
    runtime::ContentState empty_state;
    runtime::ContentPlan plan =
        runtime::PlanContentUpdates(registry, empty_state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 3U);
    CHECK(plan.removals.empty());

    std::vector<std::string> fetched;
    const runtime::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        fetched.emplace_back(url);
        runtime::UpdateFetchResult out{.ok = false, .body = {}, .error = "not found"};
        if (url == pack_url)
        {
            out.ok = true;
            out.body = pack_bytes;
        }
        else if (url == guide_url)
        {
            out.ok = true;
            out.body = guide_bytes;
        }
        else if (url == extra_url)
        {
            out.ok = true;
            out.body = extra_bytes;
        }
        else if (url == archive_url)
        {
            out.ok = true;
            out.body = archive_fixture.bytes;
        }
        return out;
    };
    runtime::ContentStaged staged =
        runtime::StageContentUpdates(plan, work, fetch, [](runtime::UpdatePhase) {});
    CHECK(staged.ok);
    CHECK(staged.work_dir != std::filesystem::path{});
    CHECK(staged.updated.size() == 3U);
    CHECK(fetched.size() == 4U);
    CHECK(std::ranges::find(fetched, "https://content.example.test/unregistered") == fetched.end());

    runtime::ContentTransaction transaction;
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);
    CHECK(ReadText(install / "mods/pack.pk4") == pack);
    CHECK(ReadText(install / "guides/guide.md") == guide);
    CHECK(ReadText(install / "guides/nested/extra.md") == extra);
    CHECK(ReadText(install / "languages" / exe) == "new-binary");
    CHECK(ReadText(install / "languages/README.md") == "release notes");
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(ReadText(install / "saves/keep.sav") == "save");
    CHECK(ReadText(install / "mods/user.pk4") == "user-mod");
    CHECK(ReadText(install / "guides/user.md") == "user-guide");
    CHECK(ReadText(install / "languages/user.pk4") == "user-language");

    runtime::ContentState state;
    CHECK(runtime::LoadContentState(state_file, state, error));
    CHECK(state.entries.size() == 3U);
    const runtime::ContentPlan unchanged =
        runtime::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(unchanged.ok);
    CHECK(unchanged.Empty());

    // Removing an installed file makes only that entry eligible for download again.
    std::filesystem::remove(install / "mods/pack.pk4");
    plan = runtime::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 1U);
    CHECK(plan.updates[0].entry.id == "pack");
    fetched.clear();
    staged = runtime::StageContentUpdates(plan, work, fetch, {});
    CHECK(staged.ok);
    CHECK(fetched.size() == 1U);
    CHECK(fetched[0] == pack_url);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);

    // Revision change updates only the changed entry and removes its stale owned file.
    const std::string guide_v2 = "guide-v2\n";
    const std::string guide_v2_sha = SHA256Bytes(Bytes(guide_v2));
    CHECK(runtime::ParseContentRegistry(make_manifest("2", guide_v2, true, guide_v2_sha, false),
                                        registry, error));
    state = {};
    CHECK(runtime::LoadContentState(state_file, state, error));
    plan = runtime::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 1U);
    CHECK(plan.updates[0].entry.id == "guides");
    fetched.clear();
    const auto fetch_v2 = [&](std::string_view url, std::size_t)
    {
        fetched.emplace_back(url);
        runtime::UpdateFetchResult out{.ok = true, .body = {}, .error = {}};
        if (url == guide_url)
        {
            out.body = Bytes(guide_v2);
        }
        else if (url == extra_url)
        {
            out.body = extra_bytes;
        }
        else
        {
            out.ok = false;
        }
        return out;
    };
    staged = runtime::StageContentUpdates(plan, work, fetch_v2, {});
    CHECK(staged.ok);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);
    CHECK(ReadText(install / "guides/guide.md") == guide_v2);
    CHECK_FALSE(std::filesystem::exists(install / "guides/nested/extra.md"));
    CHECK(ReadText(install / "guides/user.md") == "user-guide");

    // Removing a registered entry deletes only its owned files.
    CHECK(runtime::ParseContentRegistry(make_manifest("2", guide_v2, false, guide_v2_sha, false),
                                        registry, error));
    state = {};
    CHECK(runtime::LoadContentState(state_file, state, error));
    plan = runtime::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.empty());
    CHECK(plan.removals.size() == 1U);
    staged = runtime::StageContentUpdates(plan, work, fetch, {});
    CHECK(staged.ok);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);
    CHECK_FALSE(std::filesystem::exists(install / "languages/README.md"));
    CHECK_FALSE(std::filesystem::exists(install / "languages" / exe));
    CHECK(ReadText(install / "languages/user.pk4") == "user-language");

    // URL policy rejects unregistered/custom URLs unless explicitly enabled.
    runtime::ContentRegistry custom_registry;
    CHECK(runtime::ParseContentRegistry(make_manifest("2", guide_v2, false, guide_v2_sha, false),
                                        custom_registry, error));
    const runtime::ContentPlan rejected =
        runtime::PlanContentUpdates(custom_registry, state, install, data, "stable", false);
    CHECK_FALSE(rejected.ok);

    // A failure after the first file is rolled back, preserving the previous file and state.
    const std::filesystem::path rollback_root = MakeTempDir("content_rollback");
    const std::filesystem::path rb_install = rollback_root / "install";
    const std::filesystem::path rb_data = rollback_root / "data";
    const std::filesystem::path rb_state = rb_data / std::string(runtime::kContentStateFileName);
    WriteFile(rb_install / "mods/old.pk4", "old");
    WriteFile(rb_install / "mods/blocker", "not-a-directory");
    const std::string new_body = "new";
    const auto new_bytes = Bytes(new_body);
    const std::string new_sha = SHA256Bytes(new_bytes);
    const std::string rb_manifest =
        std::format(R"(version = 1
[[entries]]
id = "first"
type = "file"
revision = "1"
url = "https://content.example.test/new.pk4"
size = {}
sha256 = "{}"
target = "mods/old.pk4"
[[entries]]
id = "second"
type = "file"
revision = "1"
url = "https://content.example.test/second.pk4"
size = {}
sha256 = "{}"
target = "mods/blocker/second.pk4"
)",
                    new_bytes.size(), new_sha, new_bytes.size(), new_sha);
    runtime::ContentRegistry rb_registry;
    CHECK(runtime::ParseContentRegistry(rb_manifest, rb_registry, error));
    runtime::ContentState rb_empty_state;
    runtime::ContentPlan rb_plan = runtime::PlanContentUpdates(rb_registry, rb_empty_state,
                                                               rb_install, rb_data, "stable", true);
    CHECK(rb_plan.ok);
    const runtime::UpdateFetchFn rb_fetch = [&](std::string_view, std::size_t)
    { return runtime::UpdateFetchResult{.ok = true, .body = new_bytes, .error = {}}; };
    runtime::ContentStaged rb_staged =
        runtime::StageContentUpdates(rb_plan, rollback_root / "work", rb_fetch, {});
    CHECK(rb_staged.ok);
    runtime::ContentTransaction rb_tx;
    CHECK_FALSE(rb_tx.Apply(rb_staged, rb_install, rb_data, rb_state, rb_staged.work_dir / "backup",
                            error));
    CHECK(ReadText(rb_install / "mods/old.pk4") == "old");
    CHECK(ReadText(rb_install / "mods/blocker") == "not-a-directory");
    CHECK_FALSE(std::filesystem::exists(rb_state));
    std::filesystem::remove_all(rb_staged.work_dir);
    std::filesystem::remove_all(rollback_root);

    // Verification failure stops before any install change.
    const std::filesystem::path bad_root = MakeTempDir("content_bad_sha");
    const std::string bad_manifest =
        std::format(R"([[entries]]
id = "bad"
type = "file"
revision = "1"
url = "https://content.example.test/bad.pk4"
size = {}
sha256 = "{}"
target = "mods/bad.pk4"
)",
                    std::string("different").size(), std::string(64U, 'f'));
    runtime::ContentRegistry bad_registry;
    CHECK(runtime::ParseContentRegistry(bad_manifest, bad_registry, error));
    runtime::ContentPlan bad_plan =
        runtime::PlanContentUpdates(bad_registry, runtime::ContentState{}, bad_root / "install",
                                    bad_root / "data", "stable", true);
    CHECK(bad_plan.ok);
    const runtime::UpdateFetchFn bad_fetch = [](std::string_view, std::size_t)
    { return runtime::UpdateFetchResult{.ok = true, .body = Bytes("different"), .error = {}}; };
    const runtime::ContentStaged bad_staged =
        runtime::StageContentUpdates(bad_plan, bad_root / "work", bad_fetch, {});
    CHECK_FALSE(bad_staged.ok);
    CHECK(bad_staged.error.find("SHA-256") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(bad_root / "install/mods/bad.pk4"));
    std::filesystem::remove_all(bad_root);
    std::filesystem::remove_all(root);
}

TEST_CASE("updater: StripVersionBuildMetadata and FormatPlayerChangelog hide SHAs and noise")
{
    CHECK(runtime::StripVersionBuildMetadata("0.8.3+ba5cfa5944") == "0.8.3");
    CHECK(runtime::StripVersionBuildMetadata("0.8.3-gba5cfa5944") == "0.8.3");
    CHECK(runtime::StripVersionBuildMetadata("0.8.3") == "0.8.3");

    const std::string raw = "### Highlights\n"
                            "- **Faster loading** with `bof3.toml` (#216) abc1234\n"
                            "- Checksums in SHA256SUMS.txt\n"
                            "- Full Changelog: https://github.com/example/compare/v1...v2\n"
                            "- __Cleaner__ water reflections.\n";
    const std::string formatted = runtime::FormatPlayerChangelog(raw);
    CHECK(formatted.find("Highlights") != std::string::npos);
    CHECK(formatted.find("Faster loading with bof3.toml") != std::string::npos);
    CHECK(formatted.find("Cleaner water reflections.") != std::string::npos);
    CHECK(formatted.find("**") == std::string::npos);
    CHECK(formatted.find("__") == std::string::npos);
    CHECK(formatted.find('`') == std::string::npos);
    CHECK(formatted.find("SHA256") == std::string::npos);
    CHECK(formatted.find("https://") == std::string::npos);
    CHECK(formatted.find("#216") == std::string::npos);
    CHECK(formatted.find("abc1234") == std::string::npos);

    CHECK(runtime::FormatUpdateSize(0U).empty());
    CHECK(runtime::FormatUpdateSize(512U) == "512 B");
    CHECK(runtime::FormatUpdateSize(840UZ * 1024UZ) == "840 KB");
    CHECK(runtime::FormatUpdateSize(28730982UZ) == "27.4 MB");
}

namespace
{
FixtureArchive MakeGameModuleArchiveFixture(const std::filesystem::path& module_source_path,
                                            std::string_view root_dir,
                                            std::string_view module_filename)
{
    const auto raw_mod = core::fs::ReadFileBytes(module_source_path);
    CHECK(raw_mod.has_value());
    const std::string mod_bytes = raw_mod ? TextU8(*raw_mod) : std::string{};
#if CORE_PLATFORM_WINDOWS
    const std::filesystem::path work = MakeTempDir("gamemod_zipfixture");
    const std::filesystem::path archive_path = work / "game_module.zip";
    zip_t* archive = OpenZipForWrite(archive_path);
    CHECK(archive != nullptr);
    if (archive != nullptr)
    {
        const std::string dir_prefix =
            root_dir.empty() ? std::string{} : (std::string(root_dir) + "/");
        if (!dir_prefix.empty())
        {
            CHECK(zip_dir_add(archive, dir_prefix.c_str(), 0) >= 0);
        }
        AddZipEntry(archive, dir_prefix + std::string(module_filename), mod_bytes);
        AddZipEntry(archive, dir_prefix + "NOTICE-game", "Breath of Fire III Decompilation\n");
        CHECK(zip_close(archive) == 0);
    }
    const auto bytes = core::fs::ReadFileBytes(archive_path);
    FixtureArchive out;
    if (bytes)
    {
        out.bytes.resize(bytes->size());
        std::ranges::transform(*bytes, out.bytes.begin(),
                               [](std::uint8_t value) { return static_cast<std::byte>(value); });
        out.sha = SHA256Bytes(out.bytes);
    }
    std::filesystem::remove_all(work);
    return out;
#else
    std::vector<std::byte> tar;
    const std::string dir_prefix = root_dir.empty() ? std::string{} : (std::string(root_dir) + "/");
    if (!dir_prefix.empty())
    {
        AppendTarEntry(tar, dir_prefix, '5', kModeDir, {});
    }
    AppendTarEntry(tar, dir_prefix + std::string(module_filename), '0', kModeExec, mod_bytes);
    AppendTarEntry(tar, dir_prefix + "NOTICE-game", '0', kModeFile,
                   "Breath of Fire III Decompilation\n");
    tar.resize(tar.size() + (2U * kTarBlock), std::byte{0});
    FixtureArchive out;
    out.bytes = GzipCompress(tar);
    out.sha = SHA256Bytes(out.bytes);
    return out;
#endif
}
} // namespace

TEST_CASE("update_pipeline: game module hotfix discovery, ABI filtering, and archive extraction")
{
    CHECK(runtime::IsGameModuleTag("game-v0.15.1"));
    CHECK(runtime::IsGameModuleTag("game-v0.15.1-rc.1"));
    CHECK_FALSE(runtime::IsGameModuleTag("v0.15.1"));
    CHECK_FALSE(runtime::IsGameModuleTag("game-../evil"));
    CHECK(runtime::StripGameModuleTagPrefix("game-v0.15.1") == "0.15.1");
    CHECK(runtime::GameModuleAssetName("0.15.1", 5U, "linux-x64") ==
          "bof3-game-0.15.1-abi5-linux-x64.tar.gz");
    CHECK(runtime::GameModuleAssetName("game-v0.15.1", 5U, "macos-arm64") ==
          "bof3-game-0.15.1-abi5-macos-arm64.tar.gz");
    CHECK(runtime::GameModuleAssetName("0.15.1", 5U, "windows-x64") ==
          "bof3-game-0.15.1-abi5-windows-x64.zip");

    const std::string target = runtime::UpdateTargetTriple();
    const std::string matching_asset =
        runtime::GameModuleAssetName("1.0.0", runtime::kGameModuleABIVersion, target);
    const std::string future_abi_asset =
        runtime::GameModuleAssetName("2.0.0", runtime::kGameModuleABIVersion + 1U, target);
    const std::string releases_json = std::format(
        R"([
            {{"tag_name":"v0.16.0","name":"Full Engine 0.16.0","draft":false,"prerelease":false,"assets":[]}},
            {{"tag_name":"game-v2.0.0","name":"Future ABI 2.0.0","draft":false,"prerelease":false,"assets":[{{"name":"{}","size":999}}]}},
            {{"tag_name":"game-v1.0.0","name":"Game Hotfix 1.0.0","draft":false,"prerelease":false,"assets":[{{"name":"{}","size":4321}}]}}
        ])",
        future_abi_asset, matching_asset);

    const runtime::UpdateFetchFn fetch_list = [&](std::string_view, std::size_t)
    { return runtime::UpdateFetchResult{.ok = true, .body = Bytes(releases_json), .error = {}}; };

    const runtime::UpdateCheck game_check = runtime::CheckForGameModuleUpdateWithFetcher(
        fetch_list, runtime::kGameModuleABIVersion, "0.9.0");
    CHECK(game_check.ok);
    CHECK(game_check.update_available);
    CHECK(game_check.tag == "game-v1.0.0");
    CHECK(game_check.latest_version == "1.0.0");
    CHECK(game_check.asset_name == matching_asset);
    CHECK(game_check.asset_size == 4321U);

    // Atom fallback finds game-v* releases when the GitHub API is rate-limited.
    constexpr std::string_view kGameAtom = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.16.0</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/v0.16.0"/>
    <title>Enhanced 0.16.0</title>
  </entry>
  <entry>
    <id>tag:github.com,2008:Repository/1/game-v1.2.0</id>
    <link rel="alternate" href="https://github.com/raulcorreia7/bof3-enhanced/releases/tag/game-v1.2.0"/>
    <title>Game Module 1.2.0</title>
  </entry>
</feed>)";
    const runtime::UpdateFetchFn atom_fetch = [&](std::string_view url, std::size_t)
    {
        if (url.find("releases.atom") != std::string_view::npos)
        {
            return runtime::UpdateFetchResult{.ok = true, .body = Bytes(kGameAtom), .error = {}};
        }
        return runtime::UpdateFetchResult{
            .ok = false, .body = {}, .error = "Server returned HTTP 403"};
    };
    const runtime::UpdateCheck atom_check = runtime::CheckForGameModuleUpdateWithFetcher(
        atom_fetch, runtime::kGameModuleABIVersion, "1.0.0");
    CHECK(atom_check.ok);
    CHECK(atom_check.update_available);
    CHECK(atom_check.tag == "game-v1.2.0");
    CHECK(atom_check.latest_version == "1.2.0");

    // Full engine release check must ignore game-v* tags in atom feed.
    const runtime::UpdateCheck engine_check =
        runtime::CheckForUpdateWithFetcher(atom_fetch, "0.15.0");
    CHECK(engine_check.ok);
    CHECK(engine_check.tag == "v0.16.0");
}

#if defined(TEST_VALID_GAME_MODULE_PATH) && defined(TEST_BAD_ABI_GAME_MODULE_PATH)
TEST_CASE("update_pipeline: game module hotfix SHA-256, Probe gate, atomic install, and rollback")
{
    const std::filesystem::path valid_mod(TEST_VALID_GAME_MODULE_PATH);
    const std::filesystem::path bad_abi_mod(TEST_BAD_ABI_GAME_MODULE_PATH);
    const std::string mod_name = runtime::DefaultGameModuleFileName();
    const std::string target = runtime::UpdateTargetTriple();
    const std::string asset =
        runtime::GameModuleAssetName("1.0.0", runtime::kGameModuleABIVersion, target);
    const std::string root_dir =
        std::format("bof3-game-1.0.0-abi{}-{}", runtime::kGameModuleABIVersion, target);

    const FixtureArchive valid_archive =
        MakeGameModuleArchiveFixture(valid_mod, root_dir, mod_name);
    const FixtureArchive bad_abi_archive =
        MakeGameModuleArchiveFixture(bad_abi_mod, root_dir, mod_name);
    CHECK_FALSE(valid_archive.bytes.empty());
    CHECK_FALSE(bad_abi_archive.bytes.empty());

    const std::filesystem::path work = MakeTempDir("game_hotfix_e2e");
    const std::filesystem::path install_dir = work / "install";
    const std::filesystem::path stage_root = work / "stage";
    std::filesystem::create_directories(install_dir);
    std::filesystem::create_directories(stage_root);

    // Seed install_dir with an existing working game module (0.9.0 baseline).
    const std::filesystem::path installed_mod = install_dir / mod_name;
    std::filesystem::copy_file(valid_mod, installed_mod,
                               std::filesystem::copy_options::overwrite_existing);

    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    const runtime::GameModuleHost host{
        .edition = runtime::GameModuleEdition::kEnhanced,
    };

    const auto make_validator = [&](std::string current_ver) -> runtime::GameModuleValidateFn
    {
        return [host, ops, current_ver = std::move(current_ver)](
                   const std::filesystem::path& candidate, std::string& error_out)
        {
            const auto probed = runtime::ValidateGameModuleHotfixCandidate(
                candidate, host, ops,
                {.current_module_version = current_ver, .expected_module_id = "bof3-fixture-game"});
            if (!probed)
            {
                error_out = probed.error().message;
                return false;
            }
            return true;
        };
    };

    runtime::UpdateCheck check{};
    check.ok = true;
    check.update_available = true;
    check.current_version = "0.9.0";
    check.latest_version = "1.0.0";
    check.tag = "game-v1.0.0";
    check.asset_name = asset;
    check.asset_url = std::format("{}game-v1.0.0/{}", runtime::kUpdateReleaseDownloadBase, asset);
    check.checksum_url =
        std::format("{}game-v1.0.0/SHA256SUMS.txt", runtime::kUpdateReleaseDownloadBase);

    // 1. Tampered SHA-256 fails before extraction or install.
    const runtime::UpdateFetchFn bad_sha_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{
                .ok = true,
                .body = Bytes(MakeCheckSums(asset, std::string(64U, '0'))),
                .error = {}};
        }
        return runtime::UpdateFetchResult{.ok = true, .body = valid_archive.bytes, .error = {}};
    };
    const runtime::GameModuleHotfixResult bad_sha = runtime::InstallGameModuleHotfix(
        check, install_dir, stage_root, make_validator("0.9.0"), bad_sha_fetch);
    CHECK_FALSE(bad_sha.ok);
    CHECK(bad_sha.message.find("SHA-256") != std::string::npos);

    // 2. Incompatible ABI module inside valid-SHA archive is rejected by LoadedGameModule::Probe().
    const runtime::UpdateFetchFn bad_abi_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{
                .ok = true, .body = Bytes(MakeCheckSums(asset, bad_abi_archive.sha)), .error = {}};
        }
        return runtime::UpdateFetchResult{.ok = true, .body = bad_abi_archive.bytes, .error = {}};
    };
    const runtime::GameModuleHotfixResult bad_abi_res = runtime::InstallGameModuleHotfix(
        check, install_dir, stage_root, make_validator("0.9.0"), bad_abi_fetch);
    CHECK_FALSE(bad_abi_res.ok);
    CHECK(bad_abi_res.message.find("ABI version mismatch") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(runtime::GameModuleBackupPath(installed_mod)));

    // 3. Downgrade version (installed 2.0.0 vs archive 1.0.0) is rejected by validator.
    const runtime::UpdateFetchFn good_fetch = [&](std::string_view url, std::size_t)
    {
        if (url == check.checksum_url)
        {
            return runtime::UpdateFetchResult{
                .ok = true, .body = Bytes(MakeCheckSums(asset, valid_archive.sha)), .error = {}};
        }
        return runtime::UpdateFetchResult{.ok = true, .body = valid_archive.bytes, .error = {}};
    };
    const runtime::GameModuleHotfixResult downgrade_res = runtime::InstallGameModuleHotfix(
        check, install_dir, stage_root, make_validator("2.0.0"), good_fetch);
    CHECK_FALSE(downgrade_res.ok);
    CHECK(downgrade_res.message.find("not newer") != std::string::npos);

    // 4. Valid newer hotfix passes SHA-256 + Probe, installs atomically, and backs up .previous.
    const runtime::GameModuleHotfixResult good_res = runtime::InstallGameModuleHotfix(
        check, install_dir, stage_root, make_validator("0.9.0"), good_fetch);
    CHECK(good_res.ok);
    CHECK(good_res.installed);
    CHECK(good_res.installed_module_path == installed_mod);
    CHECK(good_res.backup_module_path == runtime::GameModuleBackupPath(installed_mod));
    CHECK(std::filesystem::exists(good_res.backup_module_path));
    CHECK(std::filesystem::exists(install_dir / "NOTICE-game"));

    // 5. Simulate post-install corruption on active module; startup automatically rolls back.
    CHECK(core::fs::WriteFileAtomic(
        installed_mod,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>("corrupt"), 7U)));
    const runtime::GameModuleStartupLoadResult startup =
        runtime::CreateGameModuleSlotWithRollback(installed_mod, host, ops, true);
    CHECK(startup.slot != nullptr);
    CHECK(startup.rolled_back);
    if (startup.slot != nullptr)
    {
        CHECK(std::string_view(startup.slot->Active()->ModuleID()) == "bof3-fixture-game");
        CHECK(std::string_view(startup.slot->Active()->ModuleVersion()) == "1.0.0");
    }

    std::filesystem::remove_all(work);
}
#endif

}
