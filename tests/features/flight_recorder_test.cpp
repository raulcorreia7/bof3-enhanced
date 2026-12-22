#include "../test_util.h"
#include "base/build_info.h"
#include "base/fs.h"
#include "base/log.h"
#include "base/os.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/flight_replay.h"
#include "engine/input/keybindings.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#ifdef ENHANCED_PK4
  #include "engine/pack_archive.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
  #include <csignal>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

namespace runtime::test
{
namespace
{

std::filesystem::path MakeTempDir(std::string_view tag)
{
    return test_util::MakeTempDir("bof3_flight_test_" + std::string(tag));
}

std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

TEST_CASE("flight_recorder: input round trip")
{
    const std::filesystem::path dir = MakeTempDir("roundtrip");
    auto recorder_owner = test_util::MakeOnHeap<CCrashReporter>();
    CCrashReporter& recorder = *recorder_owner;
    recorder.Start(CrashReporterConfig{
        .crash_root = dir,
        .executable = "bof3",
        .disc = "game.cue",
        .hang_timeout_seconds = 0,
        .install_handlers = false,
    });

    constexpr std::array<std::uint16_t, 12> kExpected = {
        0x0000U, 0x0000U, 0x0008U, 0x0008U, 0x4000U, 0x4000U,
        0x4000U, 0x0000U, 0x0010U, 0x0010U, 0x4010U, 0x4010U,
    };
    for (std::size_t v = 0; v < kExpected.size(); ++v)
    {
        recorder.RecordVBlank(static_cast<std::uint64_t>(v), kExpected[v]);
    }
    CHECK(recorder.RecordedSpanCount() == 4U);

    const std::string text = recorder.FormatInputScript();
    InputScript parsed{};
    std::string bad;
    CHECK(ParseInputScript(text, parsed, bad));
    for (std::size_t v = 0; v < kExpected.size(); ++v)
    {
        const std::uint16_t got = SampleInputScript(parsed, static_cast<std::int64_t>(v), nullptr);
        CHECK(got == kExpected[v]);
    }
    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("flight_recorder: recording timeline")
{
    const auto dir = MakeTempDir("timeline");
    const auto path = dir / "input.txt";
    auto recorder = test_util::MakeOnHeap<CCrashReporter>();
    recorder->Start({.record_input_out = path,
                     .replay_rules = "text=1",
                     .hang_timeout_seconds = 0,
                     .install_handlers = false});
    constexpr auto kCount = CCrashReporter::kSpanRingCapacity + 4U;
    for (std::size_t tick = 0; tick < kCount; ++tick)
    {
        recorder->RecordVBlank(tick, tick % 2U == 0 ? 8U : 16U);
    }
    recorder->RecordVBlank(kCount - 2U, 0U);
    recorder->RecordCardSave(kCount - 1U);
    recorder->RecordVBlank(kCount - 1U, 8U);
    recorder->Stop();
    InputScript parsed;
    std::string error;
    CHECK(ParseInputScript(ReadText(path), parsed, error));
    CHECK(parsed.replay_rules == "text=1");
    CHECK(parsed.card_saves.size() == 1U);
    if (!parsed.card_saves.empty())
    {
        CHECK(parsed.card_saves.front() == kCount - 1U);
    }
    CHECK(parsed.recording.size() == kCount - 1U);
    CHECK(SampleInputScript(parsed, kCount - 1U, nullptr) == 8U);
    CHECK(SampleInputScript(parsed, kCount - 2U, nullptr) == 0U);
    CHECK(SampleInputScript(parsed, 0, nullptr) == 8U);
    CHECK(ParseInputScript("at 2 hold cross for 4\nat 4 tap left", parsed, error));
    CHECK(parsed.recording.empty());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void VerifyDumpBundle(const std::filesystem::path& bundle,
                      const std::vector<std::uint8_t>& expected_snap)
{
    const std::string input_text = ReadText(bundle / "input.txt");
    InputScript parsed{};
    std::string bad;
    CHECK(ParseInputScript(input_text, parsed, bad));
    CHECK(SampleInputScript(parsed, 1, nullptr) == 0x0008U);
    CHECK(SampleInputScript(parsed, 3, nullptr) == 0x4000U);

    const auto snap_bytes = core::ReadFileBytes(bundle / "snapshot.bin");
    CHECK(snap_bytes.has_value());
    if (snap_bytes)
    {
        CHECK(*snap_bytes == expected_snap);
    }

    const std::string log_text = ReadText(bundle / "log.txt");
    CHECK(log_text.find("flight recorder breadcrumb") != std::string::npos);

    const std::string bt_text = ReadText(bundle / "backtrace.txt");
    const BuildInfo& build = GetBuildInfo();
    CHECK(bt_text.find("reason: SIGSEGV") != std::string::npos);
    CHECK(bt_text.find("frame: 42") != std::string::npos);
    CHECK(bt_text.find(std::string("commit: ") + build.git_commit) != std::string::npos);
    CHECK(bt_text.find(std::string("build_type: ") + build.build_type) != std::string::npos);
    CHECK(bt_text.find(std::string("compiler: ") + build.compiler) != std::string::npos);
    CHECK(bt_text.find("internal_res: 3x") != std::string::npos);
    CHECK(bt_text.find("fast_cd_load: true") != std::string::npos);
    CHECK(bt_text.find("speed: ff 4x") != std::string::npos);
    CHECK(
        bt_text.find("cheats: no_encounters=true, fast_run=true, leveling=200%, zenny=3x, drop=5x, "
                     "item=4x") != std::string::npos);
    CHECK(bt_text.find("vanilla: false") != std::string::npos);
    CHECK(bt_text.find("rng_mode: modern") != std::string::npos);
    CHECK(bt_text.find("emi/world00/area024/14") != std::string::npos);
    CHECK(bt_text.find("12345678") != std::string::npos);
#if CORE_PLATFORM_LINUX
    CHECK(bt_text.find("build_id: ") != std::string::npos);
    CHECK(bt_text.find("module_base: 0x") != std::string::npos);
#endif

    const std::string replay_text = ReadText(bundle / "replay.txt");
    CHECK(replay_text.find("--disc \"/discs/Breath of Fire III (USA).cue\"") != std::string::npos);
    CHECK(replay_text.find("--input \"") != std::string::npos);
    CHECK(replay_text.find("--frames 64") != std::string::npos);
    CHECK(replay_text.find("--fast-cd-load") != std::string::npos);
    CHECK(replay_text.find("--rng-mode modern") != std::string::npos);
    CHECK(replay_text.find("--vanilla") == std::string::npos);
}

CrashReporterConfig BundleConfig(const std::filesystem::path& dir,
                                 const std::filesystem::path& record_out)
{
    return CrashReporterConfig{
        .crash_root = dir,
        .executable = "/opt/bof3/bof3",
        .disc = "/discs/Breath of Fire III (USA).cue",
        .record_input_out = record_out,
        .hang_timeout_seconds = 0,
        .install_handlers = false,
        .settings =
            CrashRuntimeSettings{
                .internal_res = 3U,
                .fast_cd_load = true,
                .vanilla = false,
                .unthrottled = false,
                .fast_forward_active = true,
                .fast_forward_uncapped = false,
                .fast_forward_speed = 4U,
                .cheat_no_encounters = true,
                .cheat_fast_run = true,
                .cheat_leveling_speed = 200,
                .cheat_zenny_mult = 3,
                .cheat_drop_mult = 5,
                .cheat_item_mult = 4,
                .rng_mode = 2,
            },
    };
}

TEST_CASE("flight_recorder: dump bundle and idempotency")
{
    const std::filesystem::path dir = MakeTempDir("bundle");
    const std::filesystem::path record_out = dir / "clean_input.txt";
    auto recorder_owner = test_util::MakeOnHeap<CCrashReporter>();
    CCrashReporter& recorder = *recorder_owner;
    recorder.Start(BundleConfig(dir, record_out));
    core::Log::Info("test", "flight recorder breadcrumb");
    recorder.SetLoadedImages("exe/slus_004_22, emi/world00/area024/14");
    recorder.RecordVBlank(0U, 0x0000U);
    recorder.RecordVBlank(1U, 0x0008U);
    recorder.RecordVBlank(2U, 0x0008U);
    recorder.RecordVBlank(3U, 0x4000U);
    recorder.NoteFrame(42);

    const std::vector<std::uint8_t> fake_snap = {'B', 'O', 'F', '3', 'S', 'N', 'A', 'P', 1U, 2U};
    recorder.NextSnapshotBuffer() = fake_snap;
    recorder.PublishSnapshot(2U, 20);

    const std::array<std::uintptr_t, 2> fake_stack = {0x12345678U, 0x9ABCDEF0U};
    const std::filesystem::path bundle(recorder.DumpFault("SIGSEGV", fake_stack));
    CHECK(std::filesystem::is_directory(bundle));
    CHECK(recorder.DumpFault("SIGABRT", fake_stack) == bundle.string());
    VerifyDumpBundle(bundle, fake_snap);

    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

std::atomic<bool> s_hang_called{false};
std::mutex s_hang_mutex;
std::condition_variable s_hang_cv;

void OnTestHangExit([[maybe_unused]] int status, [[maybe_unused]] const char* reason,
                    [[maybe_unused]] void* user)
{
    {
        const std::scoped_lock lock(s_hang_mutex);
        s_hang_called.store(true, std::memory_order_release);
    }
    s_hang_cv.notify_all();
}

TEST_CASE("flight_recorder: hang watchdog")
{
    const std::filesystem::path dir = MakeTempDir("hang");
    s_hang_called.store(false, std::memory_order_relaxed);
    auto recorder_owner = test_util::MakeOnHeap<CCrashReporter>();
    CCrashReporter& recorder = *recorder_owner;
    constexpr int kFastPollMs = 10;
    constexpr int kPausedWaitMs = 60;
    constexpr int kHangWaitMs = 2000;
    recorder.Start(CrashReporterConfig{
        .crash_root = dir,
        .executable = "bof3",
        .disc = "game.cue",
        .hang_timeout_seconds = 1,
        .hang_poll_ms = kFastPollMs,
        .install_handlers = false,
        .on_hang_exit = &OnTestHangExit,
    });
    recorder.RecordVBlank(0U, 0x0008U);
    recorder.NoteFrame(5);
    recorder.SetPaused(true);
    {
        std::unique_lock lock(s_hang_mutex);
        CHECK(!s_hang_cv.wait_for(lock, std::chrono::milliseconds(kPausedWaitMs),
                                  [] { return s_hang_called.load(std::memory_order_acquire); }));
    }

    recorder.SetPaused(false);
    {
        std::unique_lock lock(s_hang_mutex);
        CHECK(s_hang_cv.wait_for(lock, std::chrono::milliseconds(kHangWaitMs),
                                 [] { return s_hang_called.load(std::memory_order_acquire); }));
    }
    const std::filesystem::path bundle(recorder.LastBundleDir());
    CHECK(std::filesystem::exists(bundle / "input.txt"));
    CHECK(std::filesystem::exists(bundle / "backtrace.txt"));
    CHECK(ReadText(bundle / "backtrace.txt").find("reason: hang") != std::string::npos);

    recorder.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

#if CORE_PLATFORM_LINUX || CORE_PLATFORM_MACOS
CORE_NOINLINE int ForcedFlightTestFaultTarget()
{
    volatile int anchor = 1;
    (void)std::raise(SIGSEGV);
    return anchor;
}

void VerifySymbolizedFaultBundle(const std::filesystem::path& dir,
                                 const std::filesystem::path& bundle, std::string_view raw_bt)
{
    const BuildInfo& build = GetBuildInfo();
    CHECK(raw_bt.find(std::string("commit: ") + build.git_commit) != std::string::npos);
    CHECK(raw_bt.find("internal_res: 2x") != std::string::npos);
    CHECK(raw_bt.find("fast_cd_load: true") != std::string::npos);
    CHECK(raw_bt.find("Symbols:") == std::string::npos);

  #if CORE_PLATFORM_LINUX
    auto next_launch_owner = test_util::MakeOnHeap<CCrashReporter>();
    CCrashReporter& next_launch = *next_launch_owner;
    next_launch.Start(CrashReporterConfig{
        .crash_root = dir,
        .hang_timeout_seconds = 0,
        .install_handlers = false,
    });
    next_launch.Stop();

    const std::string decoded_bt = ReadText(bundle / "backtrace.txt");
    CHECK(decoded_bt.find("Symbols:\n") != std::string::npos);
    CHECK(decoded_bt.find("ForcedFlightTestFaultTarget") != std::string::npos);
    CHECK(decoded_bt.find(" + 0x") != std::string::npos);
    CHECK(decoded_bt.find(std::string("commit: ") + build.git_commit) != std::string::npos);

    std::string mismatch_bt(raw_bt);
    const std::size_t id_pos = mismatch_bt.find("build_id: ");
    CHECK(id_pos != std::string::npos);
    const std::size_t line_end = mismatch_bt.find('\n', id_pos);
    mismatch_bt.replace(id_pos, line_end - id_pos, "build_id: 0000000000000000");
    const std::filesystem::path mismatch_file = dir / "mismatch_backtrace.txt";
    const std::span<const std::uint8_t> mismatch_bytes(
        reinterpret_cast<const std::uint8_t*>(mismatch_bt.data()), mismatch_bt.size());
    CHECK(core::WriteFileAtomic(mismatch_file, mismatch_bytes, nullptr));
    std::string mismatch_status;
    CHECK(!SymbolizeCrashBundle(mismatch_file, {}, &mismatch_status));
    CHECK(mismatch_status.find("build-id mismatch") != std::string::npos);
  #else
    (void)dir;
    (void)bundle;
  #endif
}

TEST_CASE("flight_recorder: signal crash dump")
{
    const std::filesystem::path dir = MakeTempDir("signal");
    const auto pid = fork();
    if (pid == 0)
    {
        auto recorder_owner = test_util::MakeOnHeap<CCrashReporter>();
        CCrashReporter& recorder = *recorder_owner;
        recorder.Start(CrashReporterConfig{
            .crash_root = dir,
            .executable = "bof3",
            .disc = "game.cue",
            .hang_timeout_seconds = 0,
            .install_handlers = true,
            .settings =
                CrashRuntimeSettings{
                    .internal_res = 2U,
                    .fast_cd_load = true,
                },
        });
        core::Log::Info("test", "before fault");
        recorder.SetLoadedImages("exe/slus_004_22");
        recorder.RecordVBlank(10U, 0x4000U);
        recorder.NoteFrame(11);
        auto& snap = recorder.NextSnapshotBuffer();
        snap = {'S', 'N', 'A', 'P'};
        recorder.PublishSnapshot(10U, 11);
        (void)ForcedFlightTestFaultTarget();
        _exit(0);
    }
    CHECK(pid > 0);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status)); // NOLINT(misc-include-cleaner)
    if (WIFSIGNALED(status)) // NOLINT(misc-include-cleaner)
    {
        CHECK(WTERMSIG(status) == SIGSEGV); // NOLINT(misc-include-cleaner)
    }

    const std::filesystem::path bundle = dir / "crash-SIGSEGV-f11-v11";
    CHECK(std::filesystem::exists(bundle / "input.txt"));
    CHECK(std::filesystem::exists(bundle / "snapshot.bin"));
    CHECK(std::filesystem::exists(bundle / "log.txt"));
    CHECK(std::filesystem::exists(bundle / "replay.txt"));
    CHECK(ReadText(bundle / "input.txt").find("at 10 hold cross for 1") != std::string::npos);
    VerifySymbolizedFaultBundle(dir, bundle, ReadText(bundle / "backtrace.txt"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
#endif

#ifdef ENHANCED_PK4
std::string ReadZipEntry(const PackArchive& archive, std::string_view name)
{
    const auto size = archive.FileSize(name);
    if (!size)
    {
        return {};
    }
    std::string out(static_cast<std::size_t>(*size), '\0');
    const auto got =
        archive.Read(name, 0U, std::span(reinterpret_cast<std::byte*>(out.data()), out.size()));
    if (!got || *got != out.size())
    {
        return {};
    }
    return out;
}
#endif

void WriteTextFile(const std::filesystem::path& path, std::string_view text)
{
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    CHECK(core::WriteFileAtomic(path, bytes, nullptr));
}

#ifdef ENHANCED_PK4
void VerifyShareZipContents(const std::filesystem::path& zip_path)
{
    const auto archive = PackArchive::Open(zip_path);
    CHECK(archive != nullptr);
    if (archive == nullptr)
    {
        return;
    }
    CHECK(archive->Find("backtrace.txt") == PackEntry::File);
    CHECK(archive->Find("input.txt") == PackEntry::File);
    CHECK(archive->Find("log.txt") == PackEntry::File);
    CHECK(archive->Find("README.txt") == PackEntry::File);
    CHECK(archive->Find("report.toml") == PackEntry::File);
    CHECK(archive->Find("snapshot.bin") == PackEntry::Missing);
    CHECK(archive->Find("card1.mcr") == PackEntry::Missing);
    CHECK(archive->Find("replay.txt") == PackEntry::Missing);

    const std::string z_bt = ReadZipEntry(*archive, "backtrace.txt");
    const std::string z_log = ReadZipEntry(*archive, "log.txt");
    const std::string z_readme = ReadZipEntry(*archive, "README.txt");
    const std::string z_toml = ReadZipEntry(*archive, "report.toml");
    for (const std::string_view entry : {std::string_view(z_bt), std::string_view(z_log),
                                         std::string_view(z_readme), std::string_view(z_toml)})
    {
        CHECK(entry.find("PRIVACY-CANARY") == std::string_view::npos);
        CHECK(entry.find("canary-user-xyz") == std::string_view::npos);
        CHECK(entry.find("/opt/secret/file.dat") == std::string_view::npos);
    }
    CHECK(z_log.find("secret mod line") == std::string::npos);
    CHECK(z_readme.find("NOT possible") != std::string::npos);
    CHECK(z_toml.find("replayable = false") != std::string::npos);
    CHECK(z_toml.find("kind = \"mixed\"") != std::string::npos);
    CHECK(z_toml.find("image_id = \"0x1234abcd\"") != std::string::npos);
}
#endif

TEST_CASE("flight_recorder: share zip sanitizes and whitelists")
{
    const std::filesystem::path root = MakeTempDir("share-canary-user-xyz");
    const std::filesystem::path older = root / "crash-SIGSEGV-f1-v1";
    const std::filesystem::path latest = root / "crash-SIGSEGV-f2-v2";
    std::filesystem::create_directories(older);
    std::filesystem::create_directories(latest);

    WriteTextFile(older / "backtrace.txt", "reason: SIGSEGV\nvsync: 1\n");
    std::filesystem::last_write_time(older / "backtrace.txt",
                                     std::filesystem::file_time_type::clock::now() -
                                         std::chrono::seconds(10));

    const std::string fake_home = (root / "home" / "canary-user-xyz").string();
    const std::string bt =
        "reason: SIGSEGV\nvsync: 42\ncommit: abc123\nbuild_id: deadbeef\nbuild_type: Debug\n"
        "compiler: gcc\nimage_id: 0x1234abcd\nsource_kind: mixed\nasset_fingerprint: unknown\n"
        "history: truncated\nstart: restored\nvanilla: false\nfast_cd_load: true\n"
        "rng_mode: original\nexecutable: " +
        fake_home + "/bin/bof3-enhanced\n";
    WriteTextFile(latest / "backtrace.txt", bt);
    WriteTextFile(latest / "input.txt", "# bof3-replay-v1\nat 1 hold cross for 1\n");
    WriteTextFile(latest / "log.txt", "12:00:00  INFO  game    opened " + fake_home +
                                          "/disc.cue\n"
                                          "12:00:01  INFO  mod     secret mod line\n"
                                          "12:00:02  WARN  disc    other /opt/secret/file.dat\n");
    WriteTextFile(latest / "snapshot.bin", "PRIVACY-CANARY-SNAP");
    WriteTextFile(latest / "card1.mcr", "PRIVACY-CANARY-CARD");
    WriteTextFile(latest / "replay.txt", fake_home + "/bof3-enhanced --disc /secret/disc.cue\n");

    const CrashSharePaths paths{
        .home_dir = fake_home,
        .user_name = "canary-user-xyz",
        .data_dir = fake_home + "/data",
        .exe_dir = fake_home + "/bin",
        .disc_path = fake_home + "/disc.cue",
        .crash_root = root.string(),
    };
    const std::filesystem::path zip_path = ShareLatestPendingCrashBundle(root, paths);
#ifdef ENHANCED_PK4
    CHECK(!zip_path.empty());
    CHECK(std::filesystem::exists(zip_path));
    VerifyShareZipContents(zip_path);
#else
    CHECK(zip_path.empty());
    CHECK(!std::filesystem::exists(latest.string() + ".share.zip"));
#endif
    CHECK(!std::filesystem::exists(older.string() + ".share.zip"));

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

#ifdef ENHANCED_PK4
void CheckCrashResumeZipContents(const std::filesystem::path& zip_out)
{
    const auto archive = PackArchive::Open(zip_out);
    CHECK(archive != nullptr);
    if (archive == nullptr)
    {
        return;
    }
    CHECK(archive->Find("bof3.toml") == PackEntry::File);
    CHECK(archive->Find("mods.enabled") == PackEntry::File);
    CHECK(archive->Find("bof3.log") == PackEntry::File);
    CHECK(archive->Find("crash-info.txt") == PackEntry::File);
    CHECK(archive->Find("pre-crash.b3s") == PackEntry::File);
    const std::string log_entry = ReadZipEntry(*archive, "bof3.log");
    CHECK(log_entry.size() == 64UZ * 1024UZ);
    CHECK(log_entry.find("TAIL-MARKER") != std::string::npos);
    CHECK(ReadZipEntry(*archive, "pre-crash.b3s") == "PRE-CRASH-SNAP");
}
#endif

TEST_CASE("flight_recorder: crash resume zip and dismiss")
{
    const std::filesystem::path root = MakeTempDir("resume-bundle");
    const std::filesystem::path bundle = root / "crash-20261215-210000";
    std::filesystem::create_directories(bundle);
    WriteTextFile(bundle / "backtrace.txt", "reason: SIGABRT\nvsync: 123\n");
    WriteTextFile(bundle / "replay.txt", "bof3-enhanced --disc x.cue\n");
    WriteTextFile(bundle / "snapshot.bin", "PRE-CRASH-SNAP");
    WriteTextFile(root / "bof3.toml",
                  "schema_version = 1\n[display.resolution]\ninternal_res = 2\n");
    WriteTextFile(root / "mods.enabled", "battle-chain script deadbeef\n");
    WriteTextFile(root / "bof3.log", std::string(80UZ * 1024UZ, 'A') + "TAIL-MARKER\n");

    const auto found = FindLatestPendingCrash(root);
    CHECK(found.has_value());
    if (found)
    {
        CHECK(found->has_resume_state);
        if (found->has_resume_state)
        {
            CHECK(found->resume_state == bundle / "snapshot.bin");
        }
        CHECK(found->summary.find("SIGABRT") != std::string::npos);
    }

    std::filesystem::path zip_out;
    const CrashBundleInputs inputs{
        .config_path = root / "bof3.toml",
        .mods_enabled_path = root / "mods.enabled",
        .log_path = root / "bof3.log",
        .backup_state_path = bundle / "snapshot.bin",
    };
#ifdef ENHANCED_PK4
    CHECK(BuildCrashResumeZip(root, bundle, inputs, &zip_out));
    CHECK(zip_out == root / "crash-20261215-210000.zip");
    CheckCrashResumeZipContents(zip_out);
#else
    CHECK(!BuildCrashResumeZip(root, bundle, inputs, &zip_out));
#endif
    CHECK(DismissPendingCrash(bundle));
    CHECK(!FindLatestPendingCrash(root).has_value());
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

FlightSessionEnvelope MakeSampleFlightEnvelope()
{
    FlightSessionEnvelope env{};
    env.build = FlightBuildIdentity{
        .engine_version = "0.9.0",
        .engine_commit = "abc1234",
        .game_id = "bof3-us",
        .game_version = "1.2.0",
        .game_commit = "def5678",
        .game_abi_version = 3U,
        .decomp_commit = "b0a8485",
    };
    env.disc_sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    env.disc_id = "SLUS-00422";
    env.active_profile = "enhanced-default";
    env.replay_rules = "rng=modern";
    env.initial_settings = {
        {"cheats.no_random_encounters", "true"},
        {"video.internal_res", "2"},
        {"cheats.rng_mode", "modern"},
    };
    env.mod_stack = {
        FlightModEntry{
            .id = "battle-chain",
            .version = "1.0.0",
            .sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            .enabled = true,
            .profile = "enhanced-default",
        },
        FlightModEntry{
            .id = "ui-pixel-font",
            .version = "2.1.0",
            .sha256 = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
            .enabled = true,
            .profile = "enhanced-default",
        },
    };
    return env;
}

TEST_CASE("flight_replay: explicit FSM transitions and reporter state")
{
    FlightSession session;
    CHECK(session.State() == ReplayState::Idle);
    CHECK(!session.TransitionTo(ReplayState::Diverged));
    CHECK(session.TransitionTo(ReplayState::Recording));
    CHECK(!session.TransitionTo(ReplayState::Replaying));
    CHECK(!session.TransitionTo(ReplayState::Diverged));
    CHECK(session.TransitionTo(ReplayState::Idle));

    const FlightSessionEnvelope env = MakeSampleFlightEnvelope();
    FlightBundle replay_bundle{};
    replay_bundle.envelope = env;
    CHECK(session.BeginReplay(std::move(replay_bundle), env));
    CHECK(session.State() == ReplayState::Replaying);
    CHECK(!session.TransitionTo(ReplayState::Recording));
    CHECK(session.TransitionTo(ReplayState::Diverged));
    CHECK(!session.TransitionTo(ReplayState::Recording));
    CHECK(!session.TransitionTo(ReplayState::Replaying));
    CHECK(session.TransitionTo(ReplayState::Idle));

    auto reporter = test_util::MakeOnHeap<CCrashReporter>();
    CHECK(reporter->State() == ReplayState::Idle);
    reporter->Start(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    CHECK(reporter->State() == ReplayState::Recording);
    CHECK(!reporter->TransitionTo(ReplayState::Replaying));
    reporter->Stop();
    CHECK(reporter->State() == ReplayState::Idle);
}

TEST_CASE("flight_replay: envelope round trip and integrity check")
{
    const std::filesystem::path dir = MakeTempDir("envelope-rt");
    const std::filesystem::path path = dir / "flight.toml";
    const FlightBuildIdentity live_build = CaptureCurrentFlightBuildIdentity();
    CHECK(!live_build.engine_commit.empty());

    FlightSession recorder;
    CHECK(recorder.StartRecording(MakeSampleFlightEnvelope()));
    recorder.RecordPadInput(1U, 0x4000U);
    recorder.RecordSettingChange(2U, "cheats.fast_run", "true");
    recorder.RecordCommand(2U, "godmode on");
    recorder.RecordModReload(3U, "battle-chain");
    recorder.RecordLocaleReload(4U, "es");
    recorder.RecordSnapshotRestore(5U, "slot-1");
    recorder.RecordCheckpoint(10U, 0xFEDCBA9876543210ULL, 0x8000000000000001ULL,
                              0x1122334455667788ULL);
    CHECK(recorder.FinishRecording());

    std::string err;
    CHECK(SaveFlightBundle(path, recorder.Bundle(), &err));
    FlightBundle loaded{};
    CHECK(LoadFlightBundle(path, loaded, &err));
    CHECK(loaded == recorder.Bundle());

    std::string tampered = SerializeFlightBundleTOML(recorder.Bundle());
    const std::size_t pos = tampered.find("SLUS-00422");
    CHECK(pos != std::string::npos);
    tampered.replace(pos, 10U, "SLUS-99999");
    FlightBundle bad{};
    CHECK(!ParseFlightBundleTOML(tampered, bad, err));
    CHECK(err.find("integrity") != std::string::npos);

    CHECK(!ParseFlightBundleTOML("schema = 99\n", bad, err));
    CHECK(err.find("schema") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("flight_replay: settings snapshot captures and reapplies")
{
    Settings src{};
    src.cheats.no_random_encounters = true;
    src.cheats.fast_run = true;
    src.rng_mode = runtime::RngMode::Modern;
    src.internal_res = 3U;

    const auto snap = CaptureSettingsSnapshot(src);
    CHECK(snap.at("cheats.no_random_encounters") == "true");
    CHECK(snap.at("qol.fast_run") == "true");
    CHECK(snap.at("cheats.rng_mode") == "modern");
    CHECK(snap.at("video.internal_res") == "3");

    Settings dst{};
    std::vector<std::string> errors;
    ApplySettingsSnapshot(snap, dst, &errors);
    CHECK(dst.cheats.no_random_encounters);
    CHECK(dst.cheats.fast_run);
    CHECK(dst.rng_mode == runtime::RngMode::Modern);
    CHECK(dst.internal_res == 3U);
}

TEST_CASE("flight_replay: mid-run event stream replication order")
{
    const FlightSessionEnvelope env = MakeSampleFlightEnvelope();
    FlightSession recorder;
    CHECK(recorder.StartRecording(env));
    recorder.RecordPadInput(1U, 0x0008U);
    recorder.RecordSettingChange(5U, "cheats.no_encounters", "false");
    recorder.RecordCommand(5U, "warp world00 area024");
    recorder.RecordModReload(5U, "ui-pixel-font");
    recorder.RecordLocaleReload(8U, "ja");
    recorder.RecordSnapshotRestore(12U, "rewind-12");
    CHECK(recorder.FinishRecording());

    FlightSession replayer;
    CHECK(replayer.BeginReplay(recorder.Bundle(), env));
    CHECK(replayer.EventsForFrame(5U).size() == 3U);

    std::vector<std::string> trace;
    const FlightReplayCallbacks cbs{
        .on_pad = [&](std::uint16_t mask) { trace.push_back("pad:" + std::to_string(mask)); },
        .on_setting = [&](std::string_view k, std::string_view v)
        { trace.push_back("set:" + std::string(k) + "=" + std::string(v)); },
        .on_command = [&](std::string_view c) { trace.push_back("cmd:" + std::string(c)); },
        .on_mod_reload = [&](std::string_view d) { trace.push_back("mod:" + std::string(d)); },
        .on_locale_reload = [&](std::string_view l) { trace.push_back("l10n:" + std::string(l)); },
        .on_snapshot_restore = [&](std::string_view m)
        { trace.push_back("snap:" + std::string(m)); },
    };
    for (std::uint64_t f = 0U; f <= 12U; ++f)
    {
        replayer.ReplayFrame(f, cbs);
    }
    const std::vector<std::string> expected = {
        "pad:8",
        "set:cheats.no_encounters=false",
        "cmd:warp world00 area024",
        "mod:ui-pixel-font",
        "l10n:ja",
        "snap:rewind-12",
    };
    CHECK(trace == expected);
}

TEST_CASE("flight_replay: compatibility mismatch diagnostics")
{
    const FlightSessionEnvelope expected = MakeSampleFlightEnvelope();
    FlightSessionEnvelope actual = expected;
    actual.build.game_abi_version = 9U;
    actual.disc_sha256 = "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
    actual.active_profile = "other-profile";
    std::swap(actual.mod_stack[0], actual.mod_stack[1]);
    actual.initial_settings["video.internal_res"] = "4";

    FlightCompatibilityReport report{};
    FlightSession replayer;
    FlightBundle expected_bundle{};
    expected_bundle.envelope = expected;
    CHECK(!replayer.BeginReplay(std::move(expected_bundle), actual, &report));
    CHECK(replayer.State() == ReplayState::Idle);
    CHECK(!report.compatible);

    const auto has_kind = [&](FlightMismatchKind kind)
    {
        return std::ranges::any_of(report.mismatches,
                                   [kind](const FlightMismatch& m) { return m.kind == kind; });
    };
    CHECK(has_kind(FlightMismatchKind::GameABIVersion));
    CHECK(has_kind(FlightMismatchKind::DiscSHA256));
    CHECK(has_kind(FlightMismatchKind::ActiveProfile));
    CHECK(has_kind(FlightMismatchKind::ModOrder));
    CHECK(has_kind(FlightMismatchKind::SettingValue));

    FlightSessionEnvelope digest_diff = expected;
    digest_diff.mod_stack[0].sha256 =
        "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
    digest_diff.mod_stack[1].enabled = false;
    const FlightCompatibilityReport mod_report = ValidateFlightCompatibility(expected, digest_diff);
    CHECK(!mod_report.compatible);
    CHECK(mod_report.mismatches.size() == 2U);
    CHECK(mod_report.mismatches[0].kind == FlightMismatchKind::ModDigest);
    CHECK(mod_report.mismatches[1].kind == FlightMismatchKind::ModEnabled);
}

TEST_CASE("flight_replay: first-frame desync detection by domain")
{
    const FlightSessionEnvelope env = MakeSampleFlightEnvelope();
    FlightSession recorder;
    CHECK(recorder.StartRecording(env));
    recorder.RecordCheckpoint(10U, 100U, 200U, 300U);
    recorder.RecordCheckpoint(20U, 400U, 500U, 600U);
    recorder.RecordCheckpoint(30U, 700U, 800U, 900U);
    CHECK(recorder.FinishRecording());

    FlightSession replayer;
    CHECK(replayer.BeginReplay(recorder.Bundle(), env));
    CHECK(replayer.VerifyCheckpoint(10U, 100U, 200U, 300U));
    CHECK(replayer.State() == ReplayState::Replaying);
    CHECK(!replayer.VerifyCheckpoint(20U, 400U, 999U, 600U));
    CHECK(replayer.State() == ReplayState::Diverged);
    CHECK(replayer.DesyncReport().diverged);
    CHECK(replayer.DesyncReport().frame == 20U);
    CHECK(replayer.DesyncReport().domain == FlightHashDomain::VRAM);
    CHECK(replayer.DesyncReport().expected_hash == 500U);
    CHECK(replayer.DesyncReport().actual_hash == 999U);
    // Later checkpoint mismatches preserve the first desync frame and domain.
    CHECK(!replayer.VerifyCheckpoint(30U, 1U, 2U, 3U));
    CHECK(replayer.DesyncReport().frame == 20U);
    CHECK(replayer.DesyncReport().domain == FlightHashDomain::VRAM);

    FlightSession rng_replayer;
    CHECK(rng_replayer.BeginReplay(recorder.Bundle(), env));
    CHECK(!rng_replayer.VerifyCheckpoint(10U, 100U, 200U, 301U));
    CHECK(rng_replayer.DesyncReport().domain == FlightHashDomain::Rng);
    CHECK(rng_replayer.DesyncReport().frame == 10U);
}

TEST_CASE("flight_replay: redacts secrets tokens usernames and paths")
{
    FlightSessionEnvelope env = MakeSampleFlightEnvelope();
    env.active_profile = "alice-profile";
    env.initial_settings["auth.token"] = "ghp_superSecretToken123";
    env.initial_settings["network.api_key"] = "sk-live-secret";
    env.initial_settings["account.username"] = "alice";
    env.initial_settings["local.save_dir"] = "/home/alice/.local/share/bof3";
    env.initial_settings["display.note"] = "opened /opt/private/disc.cue";

    const FlightRedactionContext ctx{
        .home_dir = "/home/alice",
        .user_name = "alice",
        .data_dir = "/home/alice/.local/share/bof3",
        .exe_dir = "/home/alice/bin",
        .disc_path = "/opt/private/disc.cue",
        .crash_root = "/home/alice/crashes",
    };

    FlightSession recorder;
    CHECK(recorder.StartRecording(env, ctx));
    recorder.RecordCommand(3U, "auth --token=mysecretvalue /home/alice/key.pem");
    recorder.RecordSettingChange(4U, "password", "hunter2");
    CHECK(recorder.FinishRecording());

    const std::string toml = SerializeFlightBundleTOML(recorder.Bundle());
    for (const std::string_view secret :
         {"ghp_superSecretToken123", "sk-live-secret", "alice", "/home/alice",
          "/opt/private/disc.cue", "mysecretvalue", "hunter2"})
    {
        CHECK(toml.find(secret) == std::string::npos);
    }
    CHECK(toml.find("cheats.no_random_encounters") != std::string::npos);

    FlightBundle parsed{};
    std::string parse_err;
    CHECK(ParseFlightBundleTOML(toml, parsed, parse_err));
    CHECK(parsed.envelope.initial_settings.at("cheats.no_random_encounters") == "true");
    CHECK(parsed.envelope.initial_settings.at("auth.token") == "<REDACTED>");
    CHECK(parsed.envelope.initial_settings.at("local.save_dir") == "<PATH>");

    FlightCompatibilityReport report{};
    FlightSession replayer;
    CHECK(replayer.BeginReplay(recorder.Bundle(), env, &report));
    CHECK(report.compatible);
}

TEST_CASE("flight_replay: zero per-frame allocation on hot paths")
{
    const FlightSessionEnvelope env = MakeSampleFlightEnvelope();
    FlightSession recorder;
    CHECK(recorder.StartRecording(env));
    constexpr std::size_t kFrames = 1024U;
    constexpr std::uint64_t kCheckpointStride = 16U;
    recorder.Reserve(kFrames, kFrames / kCheckpointStride);
    const FlightEvent* const initial_events = recorder.Bundle().events.data();
    const FlightCheckpoint* const initial_checkpoints = recorder.Bundle().checkpoints.data();
    const std::size_t event_cap = recorder.Bundle().events.capacity();
    const std::size_t cp_cap = recorder.Bundle().checkpoints.capacity();

    for (std::uint64_t frame = 0U; frame < kFrames; ++frame)
    {
        recorder.RecordPadInput(frame, static_cast<std::uint16_t>(frame & 0xFFFFU));
        if (frame % kCheckpointStride == 0U)
        {
            recorder.RecordCheckpoint(frame, frame + 1U, frame + 2U, frame + 3U);
        }
    }
    CHECK(recorder.Bundle().events.data() == initial_events);
    CHECK(recorder.Bundle().events.capacity() == event_cap);
    CHECK(recorder.Bundle().checkpoints.data() == initial_checkpoints);
    CHECK(recorder.Bundle().checkpoints.capacity() == cp_cap);
    CHECK(recorder.FinishRecording());

    FlightSession replayer;
    CHECK(replayer.BeginReplay(recorder.Bundle(), env));
    const FlightEvent* const replay_events = replayer.Bundle().events.data();
    std::uint64_t pad_sum = 0U;
    const FlightReplayCallbacks cbs{
        .on_pad = [&](std::uint16_t mask) { pad_sum += mask; },
        .on_setting = nullptr,
        .on_command = nullptr,
        .on_mod_reload = nullptr,
        .on_locale_reload = nullptr,
        .on_snapshot_restore = nullptr,
    };
    for (std::uint64_t frame = 0U; frame < kFrames; ++frame)
    {
        const std::span<const FlightEvent> frame_events = replayer.EventsForFrame(frame);
        CHECK(frame_events.size() == 1U);
        CHECK(frame_events.data() == replay_events + frame);
        replayer.ReplayFrame(frame, cbs);
        if (frame % kCheckpointStride == 0U)
        {
            CHECK(replayer.VerifyCheckpoint(frame, frame + 1U, frame + 2U, frame + 3U));
        }
    }
    CHECK(replayer.State() == ReplayState::Replaying);
    CHECK(pad_sum == (kFrames * (kFrames - 1U)) / 2U);
}

} // namespace
} // namespace engine::test
