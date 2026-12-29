#include "../test_util.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/platform/os/os.h"
#include "engine/updater/update.h"
#include "hosts/enhanced/session_updater.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#if CORE_PLATFORM_WINDOWS
  #include <zip.h>
#else
  #include <zconf.h>
  #include <zlib.h>
#endif

namespace
{
#if !CORE_PLATFORM_WINDOWS
constexpr std::size_t kTarBlock = 512UZ;
constexpr std::size_t kTarNameMax = 100UZ;
constexpr std::size_t kTarModeOffset = 100UZ;
constexpr std::size_t kTarSizeOffset = 124UZ;
constexpr std::size_t kTarChecksumOffset = 148UZ;
constexpr std::size_t kTarTypeOffset = 156UZ;
constexpr std::size_t kTarMagicOffset = 257UZ;
constexpr std::size_t kTarChecksumLength = 8UZ;
constexpr std::size_t kOctalSizeWidth = 11UZ;
constexpr int kModeFile = 0644;
constexpr int kModeExec = 0755;
constexpr int kModeDir = 0755;
constexpr int kOctalFieldWidth = 7;
constexpr int kChecksumFieldWidth = 6;
constexpr int kGzipWindowBits = 15 + 16;
constexpr int kGzipMemLevel = 8;
constexpr std::size_t kGzipChunkSize = 4096UZ;
#endif

[[nodiscard]] std::vector<std::byte> ToBytes(std::string_view text)
{
    std::vector<std::byte> out(text.size());
    std::ranges::transform(text, out.begin(), [](char c)
                           { return static_cast<std::byte>(static_cast<unsigned char>(c)); });
    return out;
}

[[nodiscard]] std::vector<std::uint8_t> ToU8Bytes(std::string_view text)
{
    std::vector<std::uint8_t> out(text.size());
    std::ranges::transform(text, out.begin(), [](char c)
                           { return static_cast<std::uint8_t>(static_cast<unsigned char>(c)); });
    return out;
}

[[nodiscard]] std::string SHA256Hex(std::span<const std::byte> bytes)
{
    return core::hash::Sha256::Hex(bytes);
}

#if !CORE_PLATFORM_WINDOWS
void WriteOctalField(char* field, std::size_t width, std::uint64_t value)
{
    const std::string digits = std::format("{:0{}o}", value, width - 1U);
    std::ranges::copy(digits, field);
    field[width - 1U] = '\0';
}

void AppendTarHeader(std::vector<std::byte>& tar, std::string_view name, std::uint64_t size,
                     char type, int mode)
{
    std::vector<std::byte> header(kTarBlock, std::byte{0});
    auto* bytes = reinterpret_cast<char*>(header.data());
    const std::size_t name_len = std::min(name.size(), kTarNameMax - 1U);
    std::ranges::copy(name.substr(0U, name_len), bytes);
    WriteOctalField(bytes + kTarModeOffset, kOctalFieldWidth, static_cast<std::uint64_t>(mode));
    WriteOctalField(bytes + kTarSizeOffset, kOctalSizeWidth + 1U, size);
    bytes[kTarTypeOffset] = type;
    std::ranges::copy(std::string_view("ustar"), bytes + kTarMagicOffset);
    std::ranges::fill_n(bytes + kTarChecksumOffset, kTarChecksumLength, ' ');
    unsigned sum = 0U;
    for (const std::byte b : header)
    {
        sum += static_cast<unsigned char>(b);
    }
    const std::string csum = std::format("{:0{}o}", sum, kChecksumFieldWidth);
    std::ranges::copy(csum, bytes + kTarChecksumOffset);
    tar.insert(tar.end(), header.begin(), header.end());
}

void AppendTarEntry(std::vector<std::byte>& tar, std::string_view name, char type, int mode,
                    std::string_view data)
{
    AppendTarHeader(tar, name, data.size(), type, mode);
    const auto bytes = ToBytes(data);
    tar.insert(tar.end(), bytes.begin(), bytes.end());
    const std::size_t pad = (kTarBlock - (data.size() % kTarBlock)) % kTarBlock;
    tar.insert(tar.end(), pad, std::byte{0});
}

[[nodiscard]] std::vector<std::byte> CompressGzip(std::span<const std::byte> input)
{
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, kGzipWindowBits, kGzipMemLevel,
                     Z_DEFAULT_STRATEGY) != Z_OK)
    {
        return {};
    }
    std::vector<std::byte> out;
    std::array<std::byte, kGzipChunkSize> chunk{};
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
    return rc == Z_STREAM_END ? out : std::vector<std::byte>{};
}
#endif

struct ArchiveFixture
{
    std::vector<std::byte> bytes;
    std::string sha256;
    std::string asset_name;
    std::string version;
};

[[nodiscard]] ArchiveFixture MakeReleaseArchive(std::string_view version)
{
    ArchiveFixture out;
    out.version = std::string(version);
    out.asset_name = runtime::ReleaseAssetName(version, runtime::UpdateTargetTriple());
    const std::string root = "bof3-enhanced-" + out.version;
#if CORE_PLATFORM_WINDOWS
    const std::filesystem::path work = test_util::MakeTempDir("bof3_sess_upd_zip");
    const std::filesystem::path zip_path = work / "update.zip";
    zip_error_t err;
    zip_error_init(&err);
    const auto utf8 = zip_path.u8string();
    const std::string name(utf8.begin(), utf8.end());
    zip_source_t* src = zip_source_file_create(name.c_str(), 0, -1, &err);
    zip_t* archive =
        src != nullptr ? zip_open_from_source(src, ZIP_CREATE | ZIP_TRUNCATE, &err) : nullptr;
    zip_error_fini(&err);
    CHECK(archive != nullptr);
    if (archive == nullptr)
    {
        return out;
    }
    CHECK(zip_dir_add(archive, (root + "/").c_str(), 0) >= 0);
    const std::string exe_name = root + "/" + std::string(runtime::ReleaseExecutableName());
    const std::string_view payload = "new-binary";
    zip_source_t* exe_src = zip_source_buffer(archive, payload.data(), payload.size(), 0);
    CHECK(exe_src != nullptr);
    if (exe_src != nullptr)
    {
        CHECK(zip_file_add(archive, exe_name.c_str(), exe_src, 0) >= 0);
    }
    CHECK(zip_close(archive) == 0);
    const auto raw = core::fs::ReadFileBytes(zip_path);
    CHECK(raw.has_value());
    if (raw.has_value())
    {
        out.bytes.resize(raw->size());
        std::ranges::transform(*raw, out.bytes.begin(),
                               [](std::uint8_t value) { return static_cast<std::byte>(value); });
    }
    std::filesystem::remove_all(work);
#else
    std::vector<std::byte> tar;
    AppendTarEntry(tar, root + "/", '5', kModeDir, {});
    AppendTarEntry(tar, root + "/" + std::string(runtime::ReleaseExecutableName()), '0', kModeExec,
                   "new-binary");
    AppendTarEntry(tar, root + "/README.md", '0', kModeFile, "release notes");
    out.bytes = CompressGzip(tar);
#endif
    out.sha256 = SHA256Hex(out.bytes);
    return out;
}

struct SessionFixture
{
    std::filesystem::path root;
    std::filesystem::path install_dir;
    std::filesystem::path data_dir;
    std::filesystem::path executable;
    ArchiveFixture archive;

    explicit SessionFixture(std::string_view label, std::string_view release_version = "0.5.0")
        : root(test_util::MakeTempDir("bof3_session_updater_" + std::string(label))),
          install_dir(root / "install"), data_dir(root / "data"),
          executable(install_dir / runtime::ReleaseExecutableName()),
          archive(MakeReleaseArchive(release_version))
    {
        std::filesystem::create_directories(install_dir);
        std::filesystem::create_directories(data_dir);
        CHECK(core::fs::WriteFileAtomic(executable, ToU8Bytes("old-binary")));
    }

    ~SessionFixture()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    SessionFixture(const SessionFixture&) = delete;
    SessionFixture& operator=(const SessionFixture&) = delete;

    [[nodiscard]] runtime::UpdateFetchFn MakeMockFetch() const
    {
        const std::string json = std::format(
            R"({{"tag_name":"v{}","name":"Release {}","body":"Notes for {}","assets":[{{"name":"{}","size":{}}}]}})",
            archive.version, archive.version, archive.version, archive.asset_name,
            archive.bytes.size());
        const std::string sums = std::format("{}  {}\n", archive.sha256, archive.asset_name);
        return [json, sums, bytes = archive.bytes, asset = archive.asset_name](
                   std::string_view url, std::size_t) -> runtime::UpdateFetchResult
        {
            if (url.find("releases/latest") != std::string_view::npos)
            {
                return {.ok = true, .body = ToBytes(json), .error = {}};
            }
            if (url.ends_with("SHA256SUMS.txt"))
            {
                return {.ok = true, .body = ToBytes(sums), .error = {}};
            }
            if (url.ends_with(asset))
            {
                return {.ok = true, .body = bytes, .error = {}};
            }
            return {.ok = false, .body = {}, .error = "unexpected URL"};
        };
    }

    [[nodiscard]] runtime::SessionUpdaterConfig
    MakeConfig(std::string_view current_version = "0.4.1") const
    {
        runtime::SessionUpdaterConfig cfg;
        cfg.data_dir = data_dir;
        cfg.install_dir = install_dir;
        cfg.executable = executable;
        cfg.current_version = std::string(current_version);
        cfg.fetch_fn = MakeMockFetch();
        return cfg;
    }
};

} // namespace

TEST_CASE("session updater startup check prompts without auto-staging")
{
    SessionFixture fx("startup_prompt");
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.auto_apply = false;
    cfg.prompt_enabled = true;
    updater.Configure(std::move(cfg));

    updater.StartStartupCheck();
    updater.WaitIdle();

    const auto prompt = updater.PollPrompt();
    CHECK(prompt.has_value());
    if (!prompt.has_value())
    {
        return;
    }
    CHECK(prompt->latest_version == "0.5.0");
    CHECK_FALSE(prompt->pending_ready);
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::Idle);
    CHECK_FALSE(updater.QuitRequested());
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(fx.data_dir)));
}

TEST_CASE("session updater respects skip_version on startup and ignores it manually")
{
    SessionFixture fx("skip_version");
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.skip_version = "0.5.0";
    updater.Configure(std::move(cfg));

    updater.StartStartupCheck();
    updater.WaitIdle();
    CHECK_FALSE(updater.PollPrompt().has_value());
    CHECK(updater.StatusSummary().find("skipped") != std::string::npos);

    updater.CheckAsync();
    updater.WaitIdle();
    const auto manual_prompt = updater.PollPrompt();
    CHECK(manual_prompt.has_value());
    if (!manual_prompt.has_value())
    {
        return;
    }
    CHECK(manual_prompt->latest_version == "0.5.0");
    CHECK_FALSE(manual_prompt->pending_ready);
    CHECK(manual_prompt->user_initiated);
    CHECK(manual_prompt->prompt_id > 0U);
}

TEST_CASE("session updater ApplyNowAsync uses verified staged update when offline")
{
    SessionFixture fx("apply_offline");
    bool scheduled = false;
    std::string scheduled_version;
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    updater.Configure(cfg);
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);

    cfg.fetch_fn = [](std::string_view, std::size_t) -> runtime::UpdateFetchResult
    { return {.ok = false, .body = {}, .error = "offline"}; };
    cfg.schedule_fn =
        [&scheduled, &scheduled_version](const runtime::PendingUpdateManifest& m, std::string&)
    {
        scheduled = true;
        scheduled_version = m.version;
        return true;
    };
    updater.Configure(std::move(cfg));
    updater.ApplyNowAsync(false);
    updater.WaitIdle();

    CHECK(scheduled);
    CHECK(scheduled_version == "0.5.0");
    CHECK(updater.QuitRequested());
}

TEST_CASE("session updater SkipVersion clears staged manifest and resets ReadyToRestart phase")
{
    SessionFixture fx("skip_clears_staged");
    runtime::SessionUpdater updater;
    updater.Configure(fx.MakeConfig());
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();

    const std::filesystem::path pending_path = runtime::PendingUpdatePath(fx.data_dir);
    CHECK(std::filesystem::exists(pending_path));
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);

    updater.SkipVersion("0.5.0");
    CHECK_FALSE(std::filesystem::exists(pending_path));
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::Idle);
}

TEST_CASE("session updater truncates long UTF-8 release notes on codepoint boundaries")
{
    SessionFixture fx("utf8_summary");
    const std::string cjk_notes = []
    {
        std::string out;
        for (int i = 0; i < 80; ++i)
        {
            out.append("更新");
        }
        return out;
    }();
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.fetch_fn = [cjk_notes, bytes = fx.archive.bytes, asset = fx.archive.asset_name,
                    ver = fx.archive.version, sha = fx.archive.sha256](
                       std::string_view url, std::size_t) -> runtime::UpdateFetchResult
    {
        if (url.find("releases/latest") != std::string_view::npos)
        {
            const std::string json = std::format(
                R"({{"tag_name":"v{}","name":"Release {}","body":"{}","assets":[{{"name":"{}","size":{}}}]}})",
                ver, ver, cjk_notes, asset, bytes.size());
            return {.ok = true, .body = ToBytes(json), .error = {}};
        }
        if (url.ends_with("SHA256SUMS.txt"))
        {
            return {.ok = true, .body = ToBytes(std::format("{}  {}\n", sha, asset)), .error = {}};
        }
        return {.ok = false, .body = {}, .error = "unexpected"};
    };
    runtime::SessionUpdater updater;
    updater.Configure(std::move(cfg));
    updater.CheckAsync();
    updater.WaitIdle();
    const auto prompt = updater.PollPrompt();
    CHECK(prompt.has_value());
    if (!prompt.has_value())
    {
        return;
    }
    CHECK(prompt->summary.ends_with("..."));
    const std::string_view prefix =
        std::string_view(prompt->summary).substr(0U, prompt->summary.size() - 3U);
    CHECK((prefix.size() % 3U) == 0U);
}

TEST_CASE("session updater auto-stages on startup when auto_apply is enabled")
{
    SessionFixture fx("auto_apply");
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.auto_apply = true;
    updater.Configure(std::move(cfg));

    updater.StartStartupCheck();
    updater.WaitIdle();

    const auto prompt = updater.PollPrompt();
    CHECK(prompt.has_value());
    if (!prompt.has_value())
    {
        return;
    }
    CHECK(prompt->pending_ready);
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);
    CHECK(prompt->latest_version == "0.5.0");

    runtime::PendingUpdateManifest pending{};
    std::string err;
    const bool read_ok = runtime::ReadPendingUpdate(fx.data_dir, pending, err);
    CHECK(read_ok);
    if (!read_ok)
    {
        return;
    }
    CHECK(runtime::ValidatePendingUpdate(pending, fx.install_dir, err));
}

TEST_CASE("session updater StageNextLaunchAsync writes a valid pending manifest")
{
    SessionFixture fx("stage_manual");
    runtime::SessionUpdater updater;
    updater.Configure(fx.MakeConfig());

    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();

    runtime::PendingUpdateManifest pending{};
    std::string err;
    const bool read_ok = runtime::ReadPendingUpdate(fx.data_dir, pending, err);
    CHECK(read_ok);
    if (!read_ok)
    {
        return;
    }
    CHECK(pending.version == "0.5.0");
    CHECK(pending.apply_on_next_launch);
    CHECK(runtime::ValidatePendingUpdate(pending, fx.install_dir, err));
}

TEST_CASE("session updater ApplyNowAsync stages, invokes scheduler, and requests quit")
{
    SessionFixture fx("apply_now");
    bool scheduled = false;
    std::string scheduled_version;
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.schedule_fn =
        [&scheduled, &scheduled_version](const runtime::PendingUpdateManifest& m, std::string&)
    {
        scheduled = true;
        scheduled_version = m.version;
        return true;
    };
    updater.Configure(std::move(cfg));

    updater.ApplyNowAsync(false);
    updater.WaitIdle();

    CHECK(scheduled);
    CHECK(scheduled_version == "0.5.0");
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(fx.data_dir)));
    CHECK(std::filesystem::exists(runtime::ResolveUpdateDirectories(fx.install_dir).staging_dir));
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);
    CHECK(updater.QuitRequested());
}

TEST_CASE("session updater VerifyFilesAsync distinguishes valid and corrupted pending manifests")
{
    SessionFixture fx("verify_files");
    runtime::SessionUpdater updater;
    updater.Configure(fx.MakeConfig());

    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();

    updater.VerifyFilesAsync();
    updater.WaitIdle();
    CHECK(updater.StatusSummary().find("Verified install and staged update v0.5.0") !=
          std::string::npos);
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);

    const std::filesystem::path pending_path = runtime::PendingUpdatePath(fx.data_dir);
    CHECK(core::fs::WriteFileAtomic(pending_path, ToU8Bytes("not valid toml {{{")));
    updater.VerifyFilesAsync();
    updater.WaitIdle();
    CHECK(updater.StatusSummary().find("corrupted") != std::string::npos);
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::Failed);
}

TEST_CASE("session updater ForceReinstallAsync stages when latest equals current version")
{
    SessionFixture fx("force_reinstall", "0.4.1");
    runtime::SessionUpdater updater;
    updater.Configure(fx.MakeConfig("0.4.1"));

    updater.ForceReinstallAsync();
    updater.WaitIdle();

    runtime::PendingUpdateManifest pending{};
    std::string err;
    const bool read_ok = runtime::ReadPendingUpdate(fx.data_dir, pending, err);
    CHECK(read_ok);
    if (!read_ok)
    {
        return;
    }
    CHECK(pending.version == "0.4.1");
    CHECK(pending.forced);
    CHECK(runtime::ValidatePendingUpdate(pending, fx.install_dir, err));
}

TEST_CASE("SelectUpdateHelperExecutable prefers sibling launcher and falls back otherwise")
{
    const std::filesystem::path root = test_util::MakeTempDir("bof3_helper_select");
    const std::filesystem::path fallback = root / runtime::ReleaseExecutableName();
    std::filesystem::create_directories(root);
    CHECK(core::fs::WriteFileAtomic(fallback, ToU8Bytes("exe")));
    CHECK(runtime::SelectUpdateHelperExecutable(root, fallback) == fallback);

#if CORE_PLATFORM_WINDOWS
    const std::filesystem::path launcher = root / "bof3-launcher.exe";
#else
    const std::filesystem::path launcher = root / "bof3-launcher";
#endif
    CHECK(core::fs::WriteFileAtomic(launcher, ToU8Bytes("launcher")));
    CHECK(runtime::SelectUpdateHelperExecutable(root, fallback) == launcher);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("CanTransitionUpdateLifecycle enforces monotonic updater transitions")
{
    using P = runtime::UpdateLifecyclePhase;
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Idle, P::Checking));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Checking, P::Downloading));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Downloading, P::Verifying));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Verifying, P::Extracting));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Extracting, P::Staging));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Staging, P::Applying));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Applying, P::ReadyToRestart));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Checking, P::Applying));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Downloading, P::Failed));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::ReadyToRestart, P::Idle));
    CHECK(runtime::CanTransitionUpdateLifecycle(P::Applying, P::Stopping));

    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Idle, P::Downloading));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Idle, P::Applying));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Downloading, P::Checking));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Extracting, P::Downloading));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Staging, P::Verifying));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Applying, P::Downloading));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Stopping, P::Idle));
    CHECK_FALSE(runtime::CanTransitionUpdateLifecycle(P::Stopping, P::Checking));
}

TEST_CASE("session updater ApplyNowAsync progresses live through all monotonic lifecycle phases")
{
    SessionFixture fx("apply_now_phases");
    std::vector<runtime::UpdateLifecyclePhase> observed;
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.on_phase_change = [&observed](runtime::UpdateLifecyclePhase phase)
    {
        if (phase != runtime::UpdateLifecyclePhase::Stopping)
        {
            observed.push_back(phase);
        }
    };
    cfg.schedule_fn = [](const runtime::PendingUpdateManifest&, std::string&) { return true; };
    updater.Configure(std::move(cfg));

    updater.ApplyNowAsync(false);
    updater.WaitIdle();

    using P = runtime::UpdateLifecyclePhase;
    const std::vector<P> expected = {
        P::Checking, P::Downloading, P::Verifying,      P::Extracting,
        P::Staging,  P::Applying,    P::ReadyToRestart,
    };
    CHECK(observed == expected);
    CHECK(updater.LifecyclePhase() == P::ReadyToRestart);
    CHECK(updater.QuitRequested());
}

TEST_CASE("session updater skip and cancel match versions ignoring build metadata")
{
    SessionFixture fx("skip_build_meta");
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    cfg.skip_version = "0.5.0-gdeadbeef";
    updater.Configure(cfg);

    updater.StartStartupCheck();
    updater.WaitIdle();
    CHECK_FALSE(updater.PollPrompt().has_value());
    CHECK(updater.StatusSummary().find("skipped") != std::string::npos);

    cfg.skip_version.clear();
    updater.Configure(std::move(cfg));
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);
    CHECK(std::filesystem::exists(runtime::PendingUpdatePath(fx.data_dir)));

    updater.SkipVersion("0.5.0+abc1234");
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::Idle);
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(fx.data_dir)));
}

TEST_CASE("session updater auto-cleans stale pending manifest already installed")
{
    SessionFixture fx("stale_pending", "0.5.0");
    runtime::SessionUpdater updater;
    updater.Configure(fx.MakeConfig("0.4.1"));
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();
    const std::filesystem::path pending_path = runtime::PendingUpdatePath(fx.data_dir);
    const runtime::UpdateDirectories dirs = runtime::ResolveUpdateDirectories(fx.install_dir);
    CHECK(std::filesystem::exists(pending_path));
    CHECK(std::filesystem::exists(dirs.staging_dir));

    // Now simulate restarting on v0.5.0: the stale pending manifest should be cleaned up.
    runtime::SessionUpdater next_session;
    next_session.Configure(fx.MakeConfig("0.5.0"));
    next_session.StartStartupCheck();
    next_session.WaitIdle();

    CHECK_FALSE(std::filesystem::exists(pending_path));
    CHECK_FALSE(std::filesystem::exists(dirs.staging_dir));
    CHECK_FALSE(next_session.PollPrompt().has_value());
    CHECK(next_session.StatusSummary() == "Up to date (v0.5.0)");
}

TEST_CASE("session updater caches verified check, syncs channel live, and clears skip")
{
    SessionFixture fx("cache_and_channel", "0.5.0");
    int release_feed_hits = 0;
    std::string last_feed_url;
    std::string persisted_skip = "0.5.0";

    const auto base_fetch = fx.MakeMockFetch();
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig("0.4.1");
    cfg.skip_version = persisted_skip;
    cfg.on_skip_version = [&persisted_skip](std::string_view v) { persisted_skip.assign(v); };
    cfg.fetch_fn = [&](std::string_view url, std::size_t limit) -> runtime::UpdateFetchResult
    {
        if (url.find("/releases") != std::string_view::npos &&
            url.find("download/") == std::string_view::npos)
        {
            ++release_feed_hits;
            last_feed_url = std::string(url);
            if (url.find("per_page=10") != std::string_view::npos)
            {
                const std::string arr = std::format(
                    R"([{{"tag_name":"v{}","draft":false,"prerelease":true,"name":"Beta {}","body":"Beta notes","assets":[{{"name":"{}","size":{}}}]}}])",
                    fx.archive.version, fx.archive.version, fx.archive.asset_name,
                    fx.archive.bytes.size());
                return {.ok = true, .body = ToBytes(arr), .error = {}};
            }
        }
        return base_fetch(url, limit);
    };

    runtime::SessionUpdater updater;
    updater.Configure(std::move(cfg));

    updater.ClearSkippedVersion();
    CHECK(persisted_skip.empty());

    updater.CheckAsync();
    updater.WaitIdle();
    CHECK(release_feed_hits == 1);
    const auto prompt = updater.PollPrompt();
    CHECK(prompt.has_value());
    if (prompt.has_value())
    {
        CHECK(prompt->asset_size == fx.archive.bytes.size());
    }

    // Staging immediately after CheckAsync reuses the cached check without hitting the feed again.
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();
    CHECK(release_feed_hits == 1);
    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::ReadyToRestart);

    // Switching channel invalidates the cache and queries the new channel's feed immediately.
    updater.SetChannel("beta");
    updater.CheckAsync();
    updater.WaitIdle();
    CHECK(release_feed_hits == 2);
    CHECK(last_feed_url.find("releases?per_page=10") != std::string::npos);
}

TEST_CASE("ExtractReleaseHighlights produces calm 3-bullet summary and strips markdown noise")
{
    const std::string_view raw =
        "<!-- internal release note -->\n"
        "## What's Changed\n"
        "- Improved **Steam Deck** readability (`1280x800`) (#306).\n"
        "* Faster [asset loader](https://example.com/a) commit deadbeef1234.\n"
        "1. Added quiet staged updates.\n"
        "- Fourth item triggers disclosure.\n"
        "SHA256SUMS.txt attached below\n"
        "Full Changelog: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.14...v0.15\n";

    const runtime::ReleaseHighlightSummary summary =
        runtime::ExtractReleaseHighlights(raw, 3U, 96U);
    CHECK(summary.highlights.size() == 3U);
    if (summary.highlights.size() == 3U)
    {
        CHECK(summary.highlights[0] == "Improved Steam Deck readability (1280x800)");
        CHECK(summary.highlights[1] == "Faster asset loader commit");
        CHECK(summary.highlights[2] == "Added quiet staged updates.");
    }
    CHECK(summary.has_more);
    CHECK(summary.full_notes.find("internal release note") == std::string::npos);
    CHECK(summary.full_notes.find("SHA256SUMS") == std::string::npos);
    CHECK(summary.full_notes.find("Fourth item") != std::string::npos);

    CHECK(runtime::FormatUpdateProgressText(14U * 1024U * 1024U, 28U * 1024U * 1024U, 0.5F) ==
          "14.0 MB / 28.0 MB (50%)");
    CHECK(runtime::FormatUpdateProgressText(0U, 0U, 0.42F) == "42%");
    CHECK(runtime::FormatUpdateProgressText(0U, 0U, 0.0F).empty());
}

TEST_CASE("session updater Cancel safely aborts active stage and resets progress state")
{
    SessionFixture fx("cancel_stage");
    runtime::SessionUpdater updater;
    runtime::SessionUpdaterConfig cfg = fx.MakeConfig();
    const auto base_fetch = fx.MakeMockFetch();
    cfg.fetch_fn = [&](std::string_view url, std::size_t max_bytes) -> runtime::UpdateFetchResult
    {
        if (url.ends_with(fx.archive.asset_name))
        {
            updater.Cancel();
        }
        return base_fetch(url, max_bytes);
    };
    updater.Configure(std::move(cfg));
    updater.StageNextLaunchAsync(false);
    updater.WaitIdle();

    CHECK(updater.LifecyclePhase() == runtime::UpdateLifecyclePhase::Idle);
    CHECK(updater.StatusSummary() == "Update canceled");
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(fx.data_dir)));
    const ui::UpdateProgressInfo prog = updater.Progress();
    CHECK_FALSE(prog.active);
    CHECK_FALSE(prog.failed);
    CHECK(prog.phase == "Idle");
}
