#include "base/fs.h"
#include "base/os.h"
#include "platform/window/update_process.h"
#include "updater/content.h"
#include "updater/update.h"
#include <picosha2.h>

#include <algorithm>
#include <array>
#include <atomic>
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
    static std::atomic<unsigned> s_counter{0U};
    const unsigned id = s_counter.fetch_add(1U, std::memory_order_relaxed);
    const auto root =
        std::filesystem::temp_directory_path() / std::format("bof3_update_test_{}_{}", name, id);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    return root;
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
    CHECK(engine::ParseChecksumForAsset(
        "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4  a.tar.gz\r\n",
        "a.tar.gz", hash));
    CHECK(hash == "2c8452c4e59878b7b35ea526cfcf04e158d2509127f01e74add15fa15845eeb4");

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
    CHECK(staged.work_dir.parent_path() == work / "updates");
    CHECK(staged.archive_path.parent_path() == staged.work_dir);
    CHECK(std::filesystem::exists(staged.archive_path));
    CHECK(std::filesystem::is_directory(staged.work_dir / "extracted"));
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Downloading) != phases.end());
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Verifying) != phases.end());
    CHECK(std::ranges::find(phases, engine::UpdatePhase::Extracting) != phases.end());
    CHECK(phases.back() == engine::UpdatePhase::Ready);
    const std::filesystem::path failed_root = work / "failed";
    const engine::UpdateStaged failed = engine::StageUpdate(
        check, failed_root, [](std::string_view, std::size_t)
        { return engine::UpdateFetchResult{.ok = false, .body = {}, .error = "offline"}; });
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
    const std::filesystem::path base = MakeTempDir("install_base");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path payload = MakeTempDir("payload");
    std::filesystem::create_directories(install);
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteApplyFixture(install, payload, exe);
    CHECK(std::filesystem::is_directory(install));
    const engine::UpdateDirectories dirs = engine::ResolveUpdateDirectories(install);
    CHECK(dirs.install_dir == install);
    CHECK(dirs.staging_dir == base / "game.update-staging");
    CHECK(dirs.backup_dir == base / "game.previous");
    const auto prepared =
        engine::PrepareStagedUpdate(install, payload, dirs.staging_dir, dirs.backup_dir);
    CHECK(prepared.ok);
    CHECK(prepared.prepared);
    CHECK_FALSE(prepared.applied);
    CHECK(prepared.needs_restart);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(std::filesystem::is_directory(prepared.new_dir));
    CHECK(ReadText(prepared.new_dir / exe) == "new-binary");
    CHECK(ReadText(prepared.new_dir / "saves/slot.sav") == "keep-save");
    const auto committed =
        engine::CommitPreparedUpdate(install, prepared.new_dir, prepared.backup_dir);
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

std::string ReleaseJson(std::string_view tag, std::string_view asset, std::size_t size = 1234U)
{
    return std::format(
        R"({{"tag_name":"{}","name":"Enhanced 0.5.0","body":"Update notes","assets":[{{"name":"{}","size":{}}}]}})",
        tag, asset, size);
}

TEST_CASE("update_pipeline: configurable update sources")
{
    engine::ResolvedUpdateSource resolved;
    std::string error;
    CHECK(engine::ResolveUpdateSource(engine::UpdateSourceConfig{}, resolved, error));
    CHECK(resolved.repository == engine::kDefaultUpdateRepository);
    CHECK(resolved.channel == "stable");
    CHECK(resolved.target == engine::UpdateTargetTriple());
    CHECK(resolved.feed_url == engine::kUpdateReleaseApiUrl);
    CHECK(resolved.download_base == engine::kUpdateReleaseDownloadBase);
    CHECK_FALSE(resolved.custom);
    CHECK(engine::IsAllowedUpdateUrl(resolved.feed_url, false));
    CHECK(engine::IsAllowedUpdateUrl(resolved.download_base, false));

    const std::string asset = engine::ReleaseAssetName("0.5.0", engine::UpdateTargetTriple());
    std::string requested_url;
    const engine::UpdateFetchFn default_fetch = [&](std::string_view url, std::size_t)
    {
        requested_url = std::string(url);
        return engine::UpdateFetchResult{
            .ok = true, .body = Bytes(ReleaseJson("v0.5.0", asset)), .error = {}};
    };
    const engine::UpdateCheck default_check = engine::CheckForUpdateWithSourceAndFetcher(
        engine::UpdateSourceConfig{}, default_fetch, "0.4.1");
    CHECK(default_check.ok);
    CHECK_FALSE(default_check.custom_source);
    CHECK(requested_url == engine::kUpdateReleaseApiUrl);
    CHECK(default_check.asset_url ==
          std::format("{}v0.5.0/{}", engine::kUpdateReleaseDownloadBase, asset));
    CHECK(default_check.checksum_url ==
          std::format("{}v0.5.0/SHA256SUMS.txt", engine::kUpdateReleaseDownloadBase));

    engine::UpdateSourceConfig custom;
    custom.repository = "example/mirror";
    custom.channel = "prerelease";
    custom.feed_url = "https://updates.example.org/bof3/releases.json";
    custom.download_base = "https://downloads.example.org/bof3";
    CHECK_FALSE(engine::ResolveUpdateSource(custom, resolved, error));
    CHECK(error.find("allow_custom_source") != std::string::npos);
    custom.allow_custom = true;
    CHECK(engine::ResolveUpdateSource(custom, resolved, error));
    CHECK(resolved.custom);
    CHECK(resolved.feed_url == custom.feed_url);
    CHECK(resolved.download_base == "https://downloads.example.org/bof3/");
    std::string custom_requested;
    const engine::UpdateFetchFn custom_fetch = [&](std::string_view url, std::size_t)
    {
        custom_requested = std::string(url);
        return engine::UpdateFetchResult{
            .ok = true, .body = Bytes(ReleaseJson("v0.5.0", asset)), .error = {}};
    };
    const engine::UpdateCheck custom_check =
        engine::CheckForUpdateWithSourceAndFetcher(custom, custom_fetch, "0.4.1");
    CHECK(custom_check.ok);
    CHECK(custom_check.custom_source);
    CHECK(custom_requested == custom.feed_url);
    CHECK(custom_check.asset_url == "https://downloads.example.org/bof3/v0.5.0/" + asset);
    CHECK(custom_check.checksum_url == "https://downloads.example.org/bof3/v0.5.0/SHA256SUMS.txt");

    engine::UpdateSourceConfig derived;
    derived.repository = "someone/port";
    derived.channel = "prerelease";
    derived.allow_custom = true;
    CHECK(engine::ResolveUpdateSource(derived, resolved, error));
    CHECK(resolved.feed_url == "https://api.github.com/repos/someone/port/releases?per_page=1");
    CHECK(resolved.download_base == "https://github.com/someone/port/releases/download/");

    const auto rejected = [](const engine::UpdateSourceConfig& config)
    {
        engine::ResolvedUpdateSource out;
        std::string why;
        return !engine::ResolveUpdateSource(config, out, why) && !why.empty();
    };
    for (const char* bad_feed :
         {"http://updates.example.org/feed", "https://user:pass@updates.example.org/feed",
          "https://updates.example.org/../feed", "https://updates.example.org/feed#fragment"})
    {
        engine::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.feed_url = bad_feed;
        bad.download_base = "https://downloads.example.org/bof3/";
        CHECK(rejected(bad));
    }
    for (const char* bad_repo :
         {"../evil", "owner/repo/extra", "owner/..", "-bad/repo", "owner/repo name"})
    {
        engine::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.repository = bad_repo;
        CHECK(rejected(bad));
    }
    {
        engine::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.channel = "nightly";
        CHECK(rejected(bad));
    }
    {
        engine::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.download_base = "https://downloads.example.org/bof3?token=1";
        CHECK(rejected(bad));
    }
    {
        engine::UpdateSourceConfig bad;
        bad.allow_custom = true;
        bad.target = "not-a-target";
        CHECK(rejected(bad));
    }
    const std::string current_target = engine::UpdateTargetTriple();
    const std::array<std::string_view, 5> targets = {"linux-x64", "linux-arm64", "macos-x64",
                                                     "macos-arm64", "windows-x64"};
    for (const std::string_view candidate : targets)
    {
        if (candidate != current_target)
        {
            engine::UpdateSourceConfig bad;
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
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(install / "saves/slot.sav", "keep-save");
    WriteFile(payload / exe, "new-binary");
    std::filesystem::path install_with_separator = install;
    install_with_separator +=
        std::filesystem::path(std::string(1, std::filesystem::path::preferred_separator));
    CHECK(install_with_separator.string().size() == install.string().size() + 1U);

    const engine::UpdateDirectories dirs = engine::ResolveUpdateDirectories(install_with_separator);
    CHECK(dirs.install_dir == install);
    CHECK(dirs.staging_dir == base / "game.update-staging");
    CHECK(dirs.backup_dir == base / "game.previous");
    CHECK(dirs.staging_dir.parent_path() == install.parent_path());
    CHECK_FALSE(core::PathIsSameOrInside(dirs.install_dir, dirs.staging_dir));
    CHECK_FALSE(core::PathIsSameOrInside(dirs.install_dir, dirs.backup_dir));

    std::filesystem::create_directories(install / ".update-new");
    WriteFile(install / ".update-new" / "old.txt", "stale nested");
    std::filesystem::create_directories(base / "game.update-new");
    WriteFile(base / "game.update-new" / "old.txt", "stale sibling");
    WriteFile(install / ".update-new" / ".update-new" / "deep.txt", "stale recursive");

    const auto first = engine::PrepareStagedUpdate(install_with_separator, payload,
                                                   dirs.staging_dir, dirs.backup_dir);
    CHECK(first.ok);
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(ReadText(dirs.staging_dir / exe) == "new-binary");
    CHECK(ReadText(dirs.staging_dir / "saves/slot.sav") == "keep-save");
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
            core::PathIsSameOrInside(dirs.staging_dir, it->path()) &&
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
    const auto second = engine::PrepareStagedUpdate(install_with_separator, payload,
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
    CHECK(core::EnsureDirectoryWritable(root, &error));
    std::filesystem::path first;
    std::filesystem::path second;
    CHECK(core::CreateUniqueDirectory(root, "bof3-test-", first, &error));
    CHECK(core::CreateUniqueDirectory(root, "bof3-test-", second, &error));
    CHECK(first != second);
    CHECK(std::filesystem::is_directory(first));
    core::RemoveDirectoryQuietly(first);
    core::RemoveDirectoryQuietly(second);
    CHECK_FALSE(std::filesystem::exists(first));

    const std::filesystem::path data_dir = MakeTempDir("temp_data");
    const std::vector<std::filesystem::path> roots = frontend::UpdateTempRootCandidates(data_dir);
    CHECK(!roots.empty());
    CHECK(std::ranges::any_of(roots, [&](const std::filesystem::path& candidate)
                              { return candidate == data_dir / "updates"; }));
    std::string temp_error;
    const std::filesystem::path writable_root =
        frontend::ResolveWritableUpdateTempRoot(data_dir, &temp_error);
    CHECK_FALSE(writable_root.empty());
    CHECK(core::EnsureDirectoryWritable(writable_root, &temp_error));

    const std::filesystem::path stale = MakeTempDir("stale_temp");
    const std::filesystem::path old_update = stale / "bof3-update-old";
    const std::filesystem::path old_helper = stale / "bof3-update-helper-old";
    const std::filesystem::path fresh_update = stale / "bof3-update-fresh";
    std::filesystem::create_directories(old_update / "nested");
    std::filesystem::create_directories(old_helper);
    std::filesystem::create_directories(fresh_update);
    BackdatePath(old_update, std::chrono::hours(25));
    BackdatePath(old_helper, std::chrono::hours(25));
    frontend::CleanupStaleUpdateTempInRoot(stale, std::chrono::hours(24));
    CHECK_FALSE(std::filesystem::exists(old_update));
    CHECK_FALSE(std::filesystem::exists(old_helper));
    CHECK(std::filesystem::exists(fresh_update));
    std::filesystem::remove_all(stale);

#if !CORE_PLATFORM_WINDOWS
    const std::filesystem::path base = MakeTempDir("readonly");
    const std::filesystem::path install = base / "game";
    const std::filesystem::path payload = MakeTempDir("readonly_payload");
    std::filesystem::create_directories(install);
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(payload / exe, "new-binary");
    const engine::UpdateDirectories dirs = engine::ResolveUpdateDirectories(install);
    std::error_code perm_ec;
    std::filesystem::permissions(
        base,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec |
            std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
            std::filesystem::perms::others_read | std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace, perm_ec);
    CHECK_FALSE(perm_ec);
    const auto failed =
        engine::PrepareStagedUpdate(install, payload, dirs.staging_dir, dirs.backup_dir);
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
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteFile(install / exe, "old-binary");
    WriteFile(staging / exe, "new-binary");
    WriteFile(staging / "README.md", "new-readme");
    WriteFile(cleanup / "temp.bin", "temp");
    const std::string relaunch =
        std::filesystem::exists("/usr/bin/true") ? "/usr/bin/true" : "/bin/true";
    CHECK(std::filesystem::exists(relaunch));
    std::vector<std::string> args = {"helper",
                                     std::string(core::kUpdateHelperFlag),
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
    CHECK(core::IsUpdateHelperInvocation(static_cast<int>(args.size()), argv.data()));
    CHECK(core::RunUpdateHelper(static_cast<int>(args.size()), argv.data()) == 0);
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
                                         std::string(core::kUpdateHelperFlag),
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
    CHECK(core::RunUpdateHelper(static_cast<int>(bad_args.size()), bad_argv.data()) == 1);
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
    engine::ContentRegistry registry;
    std::string error;
    CHECK(engine::ParseContentRegistry(valid, registry, error));
    CHECK(registry.entries.size() == 3U);
    CHECK(registry.entries[0].type == engine::ContentType::Pk4);
    CHECK(registry.entries[0].target == "mods/pack.pk4");
    CHECK(registry.entries[1].type == engine::ContentType::Archive);
    CHECK(registry.entries[1].revision == "2026-12-21");
    CHECK(registry.entries[2].type == engine::ContentType::Files);
    CHECK(registry.entries[2].root == engine::ContentRoot::Data);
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
        engine::ContentRegistry rejected;
        CHECK_FALSE(engine::ParseContentRegistry(text, rejected, error));
        CHECK_FALSE(error.empty());
    }

    const std::filesystem::path root = MakeTempDir("content_source");
    const std::filesystem::path install = root / "install";
    const std::filesystem::path data = root / "data";
    engine::ResolvedContentSource resolved;
    engine::ContentSourceConfig config;
    CHECK(engine::ResolveContentSource(config, install, data, resolved, error));
    CHECK_FALSE(resolved.enabled);
    WriteFile(install / std::string(engine::kContentRegistryFileName), "entries = []\n");
    CHECK(engine::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK(resolved.local_file);
    CHECK_FALSE(resolved.custom);
    config.allow_custom = true;
    config.manifest_file = "missing.toml";
    CHECK_FALSE(engine::ResolveContentSource(config, install, data, resolved, error));
    config.manifest_file = std::filesystem::path{};
    config.manifest_url = "http://example.test/content.toml";
    config.allow_custom = false;
    CHECK_FALSE(engine::ResolveContentSource(config, install, data, resolved, error));
    config.manifest_url = "https://example.test/content.toml";
    CHECK_FALSE(engine::ResolveContentSource(config, install, data, resolved, error));
    config.allow_custom = true;
    CHECK(engine::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK_FALSE(resolved.local_file);
    CHECK(resolved.custom);
    config.allow_custom = false;
    config.manifest_url =
        "https://github.com/raulcorreia7/bof3-enhanced/releases/latest/download/content.toml";
    CHECK(engine::ResolveContentSource(config, install, data, resolved, error));
    CHECK(resolved.enabled);
    CHECK_FALSE(resolved.custom);
    config.manifest_file = "content.toml";
    CHECK_FALSE(engine::ResolveContentSource(config, install, data, resolved, error));
    std::filesystem::remove_all(root);
}

TEST_CASE("content: changed entries only, stale cleanup and rollback")
{
    const std::filesystem::path root = MakeTempDir("content_flow");
    const std::filesystem::path install = root / "install";
    const std::filesystem::path data = root / "data";
    const std::filesystem::path state_file = data / std::string(engine::kContentStateFileName);
    const std::filesystem::path work = root / "work";
    const std::string exe(engine::ReleaseExecutableName());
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
    const std::string pack_sha = Sha256Bytes(pack_bytes);
    const std::string guide_sha = Sha256Bytes(guide_bytes);
    const std::string extra_sha = Sha256Bytes(extra_bytes);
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

    engine::ContentRegistry registry;
    std::string error;
    CHECK(
        engine::ParseContentRegistry(make_manifest("1", guide, true, guide_sha), registry, error));
    engine::ContentState empty_state;
    engine::ContentPlan plan =
        engine::PlanContentUpdates(registry, empty_state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 3U);
    CHECK(plan.removals.empty());

    std::vector<std::string> fetched;
    const engine::UpdateFetchFn fetch = [&](std::string_view url, std::size_t)
    {
        fetched.emplace_back(url);
        engine::UpdateFetchResult out{.ok = false, .body = {}, .error = "not found"};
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
    engine::ContentStaged staged =
        engine::StageContentUpdates(plan, work, fetch, [](engine::UpdatePhase) {});
    CHECK(staged.ok);
    CHECK(staged.work_dir != std::filesystem::path{});
    CHECK(staged.updated.size() == 3U);
    CHECK(fetched.size() == 4U);
    CHECK(std::ranges::find(fetched, "https://content.example.test/unregistered") == fetched.end());

    engine::ContentTransaction transaction;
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

    engine::ContentState state;
    CHECK(engine::LoadContentState(state_file, state, error));
    CHECK(state.entries.size() == 3U);
    const engine::ContentPlan unchanged =
        engine::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(unchanged.ok);
    CHECK(unchanged.Empty());

    // Removing an installed file makes only that entry eligible for download again.
    std::filesystem::remove(install / "mods/pack.pk4");
    plan = engine::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 1U);
    CHECK(plan.updates[0].entry.id == "pack");
    fetched.clear();
    staged = engine::StageContentUpdates(plan, work, fetch, {});
    CHECK(staged.ok);
    CHECK(fetched.size() == 1U);
    CHECK(fetched[0] == pack_url);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);

    // Revision change updates only the changed entry and removes its stale owned file.
    const std::string guide_v2 = "guide-v2\n";
    const std::string guide_v2_sha = Sha256Bytes(Bytes(guide_v2));
    CHECK(engine::ParseContentRegistry(make_manifest("2", guide_v2, true, guide_v2_sha, false),
                                       registry, error));
    state = {};
    CHECK(engine::LoadContentState(state_file, state, error));
    plan = engine::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.size() == 1U);
    CHECK(plan.updates[0].entry.id == "guides");
    fetched.clear();
    const auto fetch_v2 = [&](std::string_view url, std::size_t)
    {
        fetched.emplace_back(url);
        engine::UpdateFetchResult out{.ok = true, .body = {}, .error = {}};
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
    staged = engine::StageContentUpdates(plan, work, fetch_v2, {});
    CHECK(staged.ok);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);
    CHECK(ReadText(install / "guides/guide.md") == guide_v2);
    CHECK_FALSE(std::filesystem::exists(install / "guides/nested/extra.md"));
    CHECK(ReadText(install / "guides/user.md") == "user-guide");

    // Removing a registered entry deletes only its owned files.
    CHECK(engine::ParseContentRegistry(make_manifest("2", guide_v2, false, guide_v2_sha, false),
                                       registry, error));
    state = {};
    CHECK(engine::LoadContentState(state_file, state, error));
    plan = engine::PlanContentUpdates(registry, state, install, data, "stable", true);
    CHECK(plan.ok);
    CHECK(plan.updates.empty());
    CHECK(plan.removals.size() == 1U);
    staged = engine::StageContentUpdates(plan, work, fetch, {});
    CHECK(staged.ok);
    CHECK(transaction.Apply(staged, install, data, state_file, staged.work_dir / "backup", error));
    transaction.Finalize();
    std::filesystem::remove_all(staged.work_dir);
    CHECK_FALSE(std::filesystem::exists(install / "languages/README.md"));
    CHECK_FALSE(std::filesystem::exists(install / "languages" / exe));
    CHECK(ReadText(install / "languages/user.pk4") == "user-language");

    // URL policy rejects unregistered/custom URLs unless explicitly enabled.
    engine::ContentRegistry custom_registry;
    CHECK(engine::ParseContentRegistry(make_manifest("2", guide_v2, false, guide_v2_sha, false),
                                       custom_registry, error));
    const engine::ContentPlan rejected =
        engine::PlanContentUpdates(custom_registry, state, install, data, "stable", false);
    CHECK_FALSE(rejected.ok);

    // A failure after the first file is rolled back, preserving the previous file and state.
    const std::filesystem::path rollback_root = MakeTempDir("content_rollback");
    const std::filesystem::path rb_install = rollback_root / "install";
    const std::filesystem::path rb_data = rollback_root / "data";
    const std::filesystem::path rb_state = rb_data / std::string(engine::kContentStateFileName);
    WriteFile(rb_install / "mods/old.pk4", "old");
    WriteFile(rb_install / "mods/blocker", "not-a-directory");
    const std::string new_body = "new";
    const auto new_bytes = Bytes(new_body);
    const std::string new_sha = Sha256Bytes(new_bytes);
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
    engine::ContentRegistry rb_registry;
    CHECK(engine::ParseContentRegistry(rb_manifest, rb_registry, error));
    engine::ContentState rb_empty_state;
    engine::ContentPlan rb_plan = engine::PlanContentUpdates(rb_registry, rb_empty_state,
                                                             rb_install, rb_data, "stable", true);
    CHECK(rb_plan.ok);
    const engine::UpdateFetchFn rb_fetch = [&](std::string_view, std::size_t)
    { return engine::UpdateFetchResult{.ok = true, .body = new_bytes, .error = {}}; };
    engine::ContentStaged rb_staged =
        engine::StageContentUpdates(rb_plan, rollback_root / "work", rb_fetch, {});
    CHECK(rb_staged.ok);
    engine::ContentTransaction rb_tx;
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
    engine::ContentRegistry bad_registry;
    CHECK(engine::ParseContentRegistry(bad_manifest, bad_registry, error));
    engine::ContentPlan bad_plan =
        engine::PlanContentUpdates(bad_registry, engine::ContentState{}, bad_root / "install",
                                   bad_root / "data", "stable", true);
    CHECK(bad_plan.ok);
    const engine::UpdateFetchFn bad_fetch = [](std::string_view, std::size_t)
    { return engine::UpdateFetchResult{.ok = true, .body = Bytes("different"), .error = {}}; };
    const engine::ContentStaged bad_staged =
        engine::StageContentUpdates(bad_plan, bad_root / "work", bad_fetch, {});
    CHECK_FALSE(bad_staged.ok);
    CHECK(bad_staged.error.find("SHA-256") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(bad_root / "install/mods/bad.pk4"));
    std::filesystem::remove_all(bad_root);
    std::filesystem::remove_all(root);
}

}
