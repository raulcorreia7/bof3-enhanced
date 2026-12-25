#include "app/enhanced/session.h"
#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"
#include "console/pad_bits.h"
#include "console/snapshot.h"

#include "../suite.h"
#include "base/clock.h"
#include "base/log/log.h"
#include "base/math/hash.h"
#include "base/os/os.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/format_stack.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine_test_common.h"
#include "features/cheats/cheats.h"
#include "features/feature_registry.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "platform/audio/audio_out.h"
#include "platform/video/null_video.h"
#include "platform/video/video.h"
#include "platform/window/frame_pacer.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
#include "runtime/sim_setup_iface.h"
#include "ui/screens/overlay.h"
#ifdef ENHANCED_WITH_SIM
  #include "runtime/sim_setup.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
  #include <csignal>
  #include <sys/types.h>
  #include <sys/wait.h>
  #include <unistd.h>
#endif
#if defined(__GLIBC__)
  #include <malloc.h>
#endif

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" [[noreturn]] void machine_unbound_call(std::uint32_t address, const char* name);

namespace runtime::test
{

Options Parse(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (std::string& arg : args)
    {
        argv.push_back(arg.data());
    }
    return ParseOptions(static_cast<int>(argv.size()), argv.data());
}

std::string ReadTestText(const std::filesystem::path& path)
{
    std::ifstream input(path);
    CHECK(input.is_open());
    std::ostringstream text;
    text << input.rdbuf();
    CHECK(!input.bad());
    return text.str();
}

runtime::ProgramImage MakeBossImage(const char* name, std::span<const runtime::ImageFunction> fns,
                                    std::uint32_t addr, std::uint32_t word)
{
    return runtime::ProgramImage{name, "", fns, {}, {}, addr, word, addr, addr + kCodeSize};
}

void TestProgramImages();
void TestOptions();
int RunInputHotplugTest();

namespace
{
constexpr std::uint32_t kWindow = 0x80100000U;
constexpr std::uint32_t kBossHookAddr = 0x800C18FCU;
constexpr std::uint32_t kAssetWord = 0x0000000CU;

const void* s_slot_first = nullptr;
const void* s_slot_second = nullptr;
const void* s_slot_boss_hook = nullptr;
} // namespace

const void* NoBody(std::uint32_t address)
{
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
}

int CallSlot(const void* slot)
{
    return slot != nullptr ? reinterpret_cast<int (*)()>(const_cast<void*>(slot))() : -1;
}

namespace
{

extern "C" int FirstA()
{
    return 1;
}

extern "C" int SecondA()
{
    return 2;
}

extern "C" int FirstB()
{
    return 3;
}

void CheckFind(const runtime::OverlayRegistry& registry,
               std::span<const runtime::ProgramImage> images)
{
    CHECK(registry.Find(kWindow, kFirstWordA) == images.data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &images[1]);
    CHECK(registry.Find(kWindow, 0) == nullptr);
    CHECK(registry.Find(kWindow, kAssetWord) == nullptr);
    CHECK(registry.Find(kWindow + kFunctionSize, kFirstWordA) == nullptr);
    CHECK((registry.Named("b") == &images[1] && registry.Named("c") == nullptr));
}

void CheckFirstImage(runtime::OverlayRegistry& registry, const runtime::ProgramImage& image)
{
    registry.Activate(image);
    CHECK(registry.IsInstalled(image));
    CHECK(CallSlot(s_slot_first) == 1);

    const std::uint32_t second = kWindow + kFunctionSize;
    std::memcpy(psx::HostPointer(kTable), &second, sizeof(second));
    std::uint32_t pointer = 0;
    std::memcpy(&pointer, psx::HostPointer(kTable), sizeof(pointer));
    CHECK((pointer == second && CallSlot(s_slot_second) == 2));
}

void CheckReplacement(runtime::OverlayRegistry& registry,
                      std::span<const runtime::ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(images[0]));

    registry.ForgetOverlapping(kWindow + kCodeSize - 1, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(images[0]));
    CHECK((s_slot_first == nullptr && s_slot_second == nullptr));
    registry.Activate(images[1]);
    CHECK(registry.IsInstalled(images[1]));
    CHECK(CallSlot(s_slot_first) == 3);
    CHECK(s_slot_second == nullptr);
    CHECK(registry.MissingBodies().size() == 1);
}

void CheckForgotten(runtime::OverlayRegistry& registry,
                    std::span<const runtime::ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow, kWindow + 1);
    CHECK((!registry.IsInstalled(images[0]) && !registry.IsInstalled(images[1])));
    CHECK((s_slot_first == nullptr && s_slot_second == nullptr));
}

void CheckSnapshotGuardsAndRestore(runtime::OverlayRegistry& registry,
                                   std::span<const runtime::ProgramImage> images)
{
    CHECK(registry.CanSnapshot());
    CHECK(registry.ImageIndex(images[0]) == 0U);
    CHECK(registry.ImageIndex(images[1]) == 1U);

    registry.SetActiveExecImage(0U);
    CHECK((!registry.CanSnapshot() && registry.ActiveExecImage() == 0U));
    const std::vector<std::uint8_t> exec_chunk = registry.SerializeImagesChunk();
    std::vector<runtime::OverlayRegistry::InstalledImageRecord> parsed;
    CHECK(!registry.ValidateImagesChunk(exec_chunk, parsed));
    registry.SetActiveExecImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.SetPendingTransferImage(1U);
    CHECK((!registry.CanSnapshot() && registry.PendingTransferImage() == 1U));
    registry.SetPendingTransferImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.Activate(images[0]);
    const std::vector<std::uint8_t> valid_chunk = registry.SerializeImagesChunk();
    CHECK(registry.ValidateImagesChunk(valid_chunk, parsed));
    CHECK((parsed.size() == 1U && parsed[0].index == 0U && parsed[0].first_word == kFirstWordA));

    registry.ForgetAll();
    CHECK((registry.Installed().empty() && s_slot_first == nullptr && s_slot_second == nullptr));
    registry.RestoreInstalledImages(parsed);
    CHECK((registry.IsInstalled(images[0]) && CallSlot(s_slot_first) == 1 &&
           CallSlot(s_slot_second) == 2));
    registry.ForgetAll();
    CHECK((s_slot_first == nullptr && s_slot_second == nullptr));
}

void CheckUnboundAbort()
{
#ifndef _WIN32
    std::array<int, 2> fds{-1, -1};
    CHECK(::pipe(fds.data()) == 0);
    const auto child = ::fork();
    CHECK(child >= 0);
    if (child == 0)
    {
        ::close(fds[0]);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        machine_unbound_call(kBossHookAddr, "func_800C18FC");
    }
    ::close(fds[1]);
    std::string child_err;
    std::array<char, 256> buf{};
    for (ssize_t n = 0; (n = ::read(fds[0], buf.data(), buf.size())) > 0;)
    {
        child_err.append(buf.data(), static_cast<std::size_t>(n));
    }
    ::close(fds[0]);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK((WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT)); // NOLINT(misc-include-cleaner)
    CHECK(child_err.find("0x800C18FC") != std::string::npos);
    CHECK(child_err.find("func_800C18FC") != std::string::npos);
    CHECK(child_err.find("emi/battle/battle/03") != std::string::npos);
#endif
}

void CheckBossImportSlotSwitch(runtime::OverlayRegistry& registry,
                               std::span<const runtime::ProgramImage> images)
{
    registry.Activate(images[0]);
    registry.Activate(images[1]);
    CHECK(s_slot_boss_hook == reinterpret_cast<const void*>(&SecondA));
    CHECK(CallSlot(s_slot_boss_hook) == 2);

    const std::string loaded_msg =
        runtime::FormatUnboundCall(&registry, kBossHookAddr, "func_800C18FC");
    CHECK(loaded_msg.find("0x800C18FC") != std::string::npos);
    CHECK(loaded_msg.find("emi/battle/battle/03") != std::string::npos);
    CHECK(loaded_msg.find("emi/boss/boss004/13") != std::string::npos);

    registry.ForgetOverlapping(kBossHookAddr, kBossHookAddr + kCodeSize);
    CHECK(s_slot_boss_hook == nullptr);

    CheckUnboundAbort();

    registry.Activate(images[2]);
    CHECK(CallSlot(s_slot_boss_hook) == 3);
    registry.ForgetAll();
    CHECK(s_slot_boss_hook == nullptr);
}

void CheckBossImportSlotAndUnboundCall()
{
    s_slot_boss_hook = nullptr;
    const std::array battle_fns = {
        runtime::ImageFunction{kTable, kFunctionSize, "BattleStep",
                               reinterpret_cast<const void*>(&FirstA)},
    };
    const std::array boss_a_fns = {
        runtime::ImageFunction{kBossHookAddr, kFunctionSize, "BossA",
                               reinterpret_cast<const void*>(&SecondA), nullptr, &s_slot_boss_hook},
    };
    const std::array boss_b_fns = {
        runtime::ImageFunction{kBossHookAddr, kFunctionSize, "BossB",
                               reinterpret_cast<const void*>(&FirstB), nullptr, &s_slot_boss_hook},
    };
    const std::array images = {
        MakeBossImage("emi/battle/battle/03", battle_fns, kTable, kFirstWordA),
        MakeBossImage("emi/boss/boss004/13", boss_a_fns, kBossHookAddr, kFirstWordB),
        MakeBossImage("emi/boss/boss013/16", boss_b_fns, kBossHookAddr, kAssetWord),
    };
    runtime::OverlayRegistry registry(images);
    CHECK(runtime::OverlayRegistry::Active() == &registry);
    CHECK(s_slot_boss_hook == nullptr);

    const std::string empty_msg =
        runtime::FormatUnboundCall(&registry, kBossHookAddr, "func_800C18FC");
    CHECK(empty_msg.find("0x800C18FC") != std::string::npos);
    CHECK(empty_msg.find("func_800C18FC") != std::string::npos);
    CHECK(empty_msg.find("none") != std::string::npos);

    CheckBossImportSlotSwitch(registry, registry.All());
}

void CheckMutableStateResetAndSnapshotPreserve()
{
    std::array<std::uint8_t, 4> mut_state{0xAAU, 0xBBU, 0xCCU, 0xDDU};
    const std::array mut_regions = {
        runtime::StateRegion{mut_state.data(), mut_state.size()},
    };
    const std::array fns = {
        runtime::ImageFunction{kWindow, kFunctionSize, "FirstA",
                               reinterpret_cast<const void*>(&FirstA)},
    };
    const std::array images = {
        runtime::ProgramImage{
            "mut", "", fns, {}, mut_regions, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
    };
    runtime::OverlayRegistry registry(images);
    registry.Activate(registry.All()[0], true);
    mut_state = {0x11U, 0x22U, 0x33U, 0x44U};
    const std::vector<std::uint8_t> chunk = registry.SerializeImagesChunk();
    std::vector<runtime::OverlayRegistry::InstalledImageRecord> parsed;
    CHECK(registry.ValidateImagesChunk(chunk, parsed));

    registry.RestoreInstalledImages(parsed);
    CHECK((mut_state == std::array<std::uint8_t, 4>{0x11U, 0x22U, 0x33U, 0x44U}));

    registry.ForgetAll();
    registry.Activate(registry.All()[0], true);
    CHECK((mut_state == std::array<std::uint8_t, 4>{0xAAU, 0xBBU, 0xCCU, 0xDDU}));
}

void CheckDataOnlyOverlay()
{
    std::array<std::uint8_t, 16> slot{};
    const std::array<std::uint8_t, 16> payload_a = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<std::uint8_t, 16> payload_b = {9, 8, 7, 6, 5, 4, 3, 2};
    const std::array binds_a = {
        runtime::OverlayDataBinding{slot.data(), payload_a.data(), payload_a.size()},
    };
    const std::array binds_b = {
        runtime::OverlayDataBinding{slot.data(), payload_b.data(), payload_b.size()},
    };
    const std::array images = {
        runtime::ProgramImage{"data_a", "", {}, binds_a, {}, kWindow, kFirstWordA, 0, 0},
        runtime::ProgramImage{"data_b", "", {}, binds_b, {}, kWindow, kFirstWordB, 0, 0},
    };
    runtime::OverlayRegistry registry(images);
    CHECK(registry.Find(kWindow, kFirstWordA) == registry.All().data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &registry.All()[1]);

    registry.Activate(registry.All()[0]);
    CHECK(registry.IsInstalled(registry.All()[0]));
    CHECK(slot == payload_a);

    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(registry.All()[0]));

    registry.ForgetOverlapping(kWindow, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(registry.All()[0]));

    registry.Activate(registry.All()[1]);
    CHECK(registry.IsInstalled(registry.All()[1]));
    CHECK(slot == payload_b);
}

} // namespace

void TestProgramImages()
{
    s_slot_first = nullptr;
    s_slot_second = nullptr;
    const std::array functions_a = {
        runtime::ImageFunction{kWindow, kFunctionSize, "FirstA",
                               reinterpret_cast<const void*>(&FirstA), nullptr, &s_slot_first},
        runtime::ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondA",
                               reinterpret_cast<const void*>(&SecondA), nullptr, &s_slot_second},
    };
    const std::array functions_b = {
        runtime::ImageFunction{kWindow, kFunctionSize, "FirstB",
                               reinterpret_cast<const void*>(&FirstB), nullptr, &s_slot_first},
        runtime::ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondB", nullptr, nullptr,
                               &s_slot_second},
    };
    const std::array images = {
        runtime::ProgramImage{
            "a", "", functions_a, {}, {}, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
        runtime::ProgramImage{"b", "", functions_b, {}, {}, 0, 0, kWindow, kWindow + kCodeSize},
    };
    runtime::OverlayRegistry registry(images);
    CHECK(registry.Find(0, 0) == nullptr);
    registry.SetIdentity(1, kWindow, kFirstWordB);

    CheckFind(registry, registry.All());
    CheckFirstImage(registry, registry.All()[0]);
    CheckReplacement(registry, registry.All());
    CheckForgotten(registry, registry.All());
    CheckSnapshotGuardsAndRestore(registry, registry.All());
    CheckDataOnlyOverlay();
    CheckBossImportSlotAndUnboundCall();
    CheckMutableStateResetAndSnapshotPreserve();
}

namespace
{
namespace fs = std::filesystem;

void CheckRewindScrub()
{
    runtime::RewindBuffer rewind(
        runtime::RewindConfig{.max_memory_bytes = 65536U, .keyframe_interval = 4U});
    std::vector<std::uint8_t> state(64U, 0U);
    for (std::uint64_t i = 0; i < 6U; ++i)
    {
        state[0] = static_cast<std::uint8_t>(i + 1U);
        CHECK(rewind.Push(i * 15U, state));
    }
    std::uint64_t vs = 0;
    std::vector<std::uint8_t> out_state;
    CHECK((rewind.PeekAt(2U, vs, out_state) && vs == 30U && out_state[0] == 3U));
    CHECK((rewind.PeekAt(5U, vs, out_state) && vs == 75U && out_state[0] == 6U));
    rewind.TruncateTo(3U);
    CHECK((rewind.Size() == 3U && rewind.VSyncAt(2U) == 30U));
}

void CheckRejectedSlotWrites(const fs::path& slot, const std::vector<std::uint8_t>& bytes)
{
    std::string err;
    // A regular file cannot also be a directory, even when running as root.
    CHECK(!WriteSnapshotBytes(slot / "blocked", bytes, nullptr, &err));
    CHECK(!err.empty());
    err.clear();
    // A temporary file can be written, but cannot replace the nonempty states directory.
    CHECK(!WriteSnapshotBytes(slot.parent_path(), bytes, nullptr, &err));
    CHECK(!err.empty());
    for (const auto& entry : fs::directory_iterator(slot.parent_path().parent_path()))
    {
        CHECK(entry.path() == slot.parent_path());
    }
}

void CheckCorruptSaveSlot(const fs::path& slot1)
{
    std::error_code error;
    const auto size = fs::file_size(slot1, error);
    if (error || size == 0U)
    {
        CHECK(false);
        return;
    }
    fs::resize_file(slot1, size - 1U, error);
    CHECK(!error);
    psx::SnapshotArchive loaded;
    std::string err;
    const SaveSlotSummary corrupt = InspectSaveSlotFile(slot1, 1);
    CHECK((corrupt.occupied && corrupt.corrupted));
    CHECK(ReadSaveSlotArchive(slot1, loaded, err) == psx::SnapshotError::TruncatedChunk);
    CHECK(DeleteSaveSlotFile(slot1));
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);
}

void CheckSuspendState(const fs::path& folder)
{
    const fs::path path = SuspendStatePath(folder);
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Missing);
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "unconsumed";
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Present);
    CHECK(DeleteSaveSlotFile(path));
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Missing);
#ifndef _WIN32
    // A symlink loop fails inspection even when tests run with elevated privileges.
    fs::create_symlink(path.filename(), path);
    CHECK(InspectSuspendState(path) == SuspendStateStatus::Failed);
#endif
}

void CheckSaveStateSlotsAndRewind()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-states-" + std::to_string(stamp));
    fs::create_directories(folder);

    CheckSuspendState(folder);
    const fs::path slot1 = SaveStatePath(folder, 1);
    CHECK(!InspectSaveSlotFile(slot1, 1).occupied);

    const std::array<std::uint8_t, 12> src_rgb = {
        255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0,
    };
    const std::vector<std::uint8_t> thumb = DownscaleRgb24(src_rgb, 2, 2, 2, 2);
    CHECK(thumb.size() == 12U);

    const auto raw_meta = psx::EncodeSnapshotMeta({.image_count = 0U, .frame = 420U});
    psx::SnapshotWriter raw_writer(999U);
    CHECK(raw_writer.AddChunk(psx::kChunkMeta, raw_meta) == psx::SnapshotError::Ok);
    const std::vector<std::uint8_t> raw_bytes = raw_writer.Finish();

    const SnapshotSlotMeta slot_meta{
        .frame = 420U,
        .timestamp_sec = 1700000000LL,
        .thumb_w = 2U,
        .thumb_h = 2U,
        .thumb_rgb = thumb,
    };
    std::vector<std::uint8_t> with_slot;
    CHECK(AttachSlotMeta(raw_bytes, slot_meta, with_slot) == psx::SnapshotError::Ok);

    psx::SnapshotArchive archive;
    CHECK(psx::SnapshotArchive::Parse(with_slot, archive) == psx::SnapshotError::Ok);
    std::string err;
    CHECK(WriteSaveSlotArchive(slot1, archive, err) == psx::SnapshotError::Ok);
    CheckRejectedSlotWrites(slot1, with_slot);

    const SaveSlotSummary summary = InspectSaveSlotFile(slot1, 1);
    CHECK((summary.occupied && !summary.corrupted && summary.frame == 420U &&
           summary.timestamp_sec == 1700000000LL && summary.thumb_w == 2U &&
           summary.thumb_h == 2U && summary.thumb_rgb == thumb));

    psx::SnapshotArchive loaded;
    CHECK(ReadSaveSlotArchive(slot1, loaded, err) == psx::SnapshotError::Ok);
    CHECK(loaded.Header().vsync_count == 999U);
    CheckCorruptSaveSlot(slot1);
    fs::remove_all(folder);
    CheckRewindScrub();
}

std::vector<std::string> ReadLines(const fs::path& file, std::size_t mask)
{
    std::ifstream in(file);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);)
    {
        lines.push_back(line.substr(mask));
    }
    return lines;
}

void CheckLog()
{
    constexpr std::size_t kStamp = std::string_view("12:04:07.312  ").size();
    CHECK((core::Log::ParseLevel("warn") == core::Log::Level::Warn &&
           !core::Log::ParseLevel("loud")));
    CHECK(core::Log::Shift(core::Log::Level::Info, 1) == core::Log::Level::Debug);
    CHECK(core::Log::Shift(core::Log::Level::Info, -1) == core::Log::Level::Warn);
    CHECK(core::Log::Shift(core::Log::Level::Error, -5) == core::Log::Level::Error);

    const fs::path dir = fs::temp_directory_path() / "bof3_log_test";
    fs::remove_all(dir);
    const fs::path file = dir / "bof3.log";
    core::Log::SetStderr(false);
    core::Log::SetLevel(core::Log::Level::Info);
    CHECK(core::Log::Open(file));
    core::Log::Info("disc", "disc image \"{}\" (serial {})", "a.cue", "SLUS-00422");
    core::Log::Debug("game", "hidden");
    core::Log::Warn("audio", "device lost, reopening \"{}\"", "Speakers");
    core::Log::Info("game", "ready in {} ms", 812);
    const std::size_t ready = ReadLines(file, kStamp).size();
    for (int frame = 0; frame < 600; ++frame)
    {
        core::Log::Debug("game", "frame {}", frame);
    }
    CHECK(ReadLines(file, kStamp).size() == ready);
    for (int i = 0; i < 3; ++i)
    {
        core::Log::Warn("input", "pad lost");
    }
    const int err_line = __LINE__ + 1;
    core::Log::Error("game", "stopped");
    core::Log::Close();
    const std::vector<std::string> want = {
        "INFO  disc    disc image \"a.cue\" (serial SLUS-00422)",
        "WARN  audio   device lost, reopening \"Speakers\"",
        "INFO  game    ready in 812 ms",
        "WARN  input   pad lost",
        "WARN  input   last message repeated 2 times",
        "ERROR game    [engine_test.cpp:" + std::to_string(err_line) + "] stopped",
    };
    CHECK(ReadLines(file, kStamp) == want);

    CHECK(core::Log::Open(file));
    core::Log::Info("game", "second run");
    core::Log::Close();
    CHECK(ReadLines(file, kStamp) == std::vector<std::string>{"INFO  game    second run"});
    CHECK(ReadLines(dir / "bof3.previous.log", kStamp) == want);
    fs::remove_all(dir);
    core::Log::SetStderr(true);
}

void CheckDiscSentence()
{
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SLUS_004.22;1\r\nTCB = 4\r\n") == "SLUS-00422");
    CHECK(psx::SerialInSystemCnf("BOOT = cdrom:\\SCES_012.34;1") == "SCES-01234");
    CHECK(!psx::SerialInSystemCnf("BOOT = cdrom:\\GAME.EXE;1"));
    const runtime::Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00422",
        .region = "USA",
        .boot_exe = "SLUS_004.22",
        .config_name = "test",
    };
    const std::optional<std::string> other = "SLES-02834";
    const std::string wrong = ui::WrongDiscSentence(other, test_game, "x");
    CHECK((wrong.find("SLES-02834") != std::string::npos &&
           wrong.find("SLUS-00422") != std::string::npos));
    CHECK(ui::WrongDiscSentence(std::nullopt, test_game, "x")
              .starts_with("This is not a PlayStation disc"));
    CHECK(ui::WrongDiscSentence("SLUS-00422", test_game, "BIN/A.EMI is missing")
              .find("BIN/A.EMI is missing") != std::string::npos);
}

void CheckSearchOrder()
{
    Options options;
    Settings settings;
    settings.disc = "/configured";
    settings.internal_res = 3;
    const std::vector<fs::path> want = {"/exe", "/cwd", "/configured"};
    CHECK(DiscCandidates(settings, "/exe", "/cwd") == want);

    CHECK(EffectiveInternalRes(options, settings) == 3);

    options.dump_at = {VBlankAnchor{.event = {}, .offset = 60}};
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.dump_at.clear();
    options.headless = true;
    CHECK(EffectiveInternalRes(options, settings) == 1);
    options.internal_res = 4;
    options.internal_res_given = true;
    CHECK(EffectiveInternalRes(options, settings) == 4);
}

void CheckKeybindings()
{
    const Keybindings defaults = DefaultKeybindings();
    Keybindings custom;
    std::string error;
    CHECK(ParseKeybindings("[input]\nleft_deadzone = 0.4\nleft_diagonal = 0.5\n"
                           "right_deadzone = 0.45\ntrigger_threshold = 0.6\n"
                           "[input.keys]\ncross = [\"Space\", \"J\"]\nstart = \"Enter\"\nl3 = []\n"
                           "[input.pad]\ncross = \"east\"\nhelp = \"guide+north\"\n",
                           custom, error));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Cross)] ==
          (std::vector<std::string>{"Space", "J"}));
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::Start)] ==
          std::vector<std::string>{"Enter"});
    CHECK(custom.keys[static_cast<std::size_t>(PadButton::L3)].empty());
    CHECK(custom.pad[static_cast<std::size_t>(PadButton::Cross)] ==
          std::vector<std::string>{"east"});
    CHECK((std::abs(custom.sticks.left_deadzone - 0.4F) < 0.001F &&
           std::abs(custom.sticks.left_diagonal - 0.5F) < 0.001F));
    CHECK((std::abs(custom.sticks.right_deadzone - 0.45F) < 0.001F &&
           std::abs(custom.sticks.trigger_threshold - 0.6F) < 0.001F));

    CHECK(ParseKeybindings("[disc]\npath = \"/d\"\n", custom, error));
    CHECK((custom.keys == defaults.keys && custom.pad == defaults.pad &&
           custom.sticks == defaults.sticks));
    CHECK(!ParseKeybindings("[input.keys]\nturbo = \"T\"\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys]\ncross = 4\n", custom, error));
    CHECK(!ParseKeybindings("[input.pad]\ncross = \"bogus\"\n", custom, error));
    CHECK(!ParseKeybindings("[input]\nleft_deadzone = 2.0\n", custom, error));
    CHECK(!ParseKeybindings("[input.keys\n", custom, error));
    CHECK(LoadKeybindingsFile("/nonexistent/bof3.toml", custom, error));
    CHECK(custom.keys == defaults.keys);
}

std::uint16_t Ps1Bit(PadButton button)
{
    const auto raw = static_cast<std::uint16_t>(1U << static_cast<std::size_t>(button));
    return psx::detail::FromPsyqMask(raw);
}

void CheckHeldFastForwardBindings()
{
    Keybindings bindings;
    std::string error;
    InputRouter router;
    PadDeviceState pad;
    pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    constexpr auto kHold = 1U << static_cast<unsigned>(InputAction::FastForwardHold);
    CHECK(
        ParseKeybindings("[input.pad]\nl3 = \"left_stick\"\nfast_forward = []\n", bindings, error));
    router.Configure(bindings);
    const auto held = router.Update(0U, pad);
    CHECK((held.shell_active == kHold && held.game_pad == 0U));

    CHECK(ParseKeybindings("[input.pad]\ncross = \"left_stick\"\n", bindings, error));
    router.Configure(bindings);
    const auto custom = router.Update(0U, pad);
    CHECK((custom.shell_active == 0U && (custom.game_pad & Ps1Bit(PadButton::Cross)) != 0U));

    CHECK(ParseKeybindings("[input.pad]\nfast_forward_hold = \"north\"\n", bindings, error));
    router.Configure(bindings);
    CHECK(router.Update(0U, pad).game_pad == Ps1Bit(PadButton::L3));
    pad = {};
    pad.buttons[static_cast<std::size_t>(PadToken::North)] = true;
    CHECK(router.Update(0U, pad).shell_active == kHold);
    CHECK(ParseKeybindings("[input.pad]\nfast_forward_hold = []\n", bindings, error));
    CHECK(bindings.pad[static_cast<std::size_t>(InputAction::FastForwardHold)].empty());
}

void CheckMenuRecoveryHold()
{
    constexpr auto kMenu = 1U << static_cast<unsigned>(InputAction::Menu);
    constexpr std::uint64_t kStart = 5000U;
    Keybindings bindings;
    std::string error;
    CHECK(ParseKeybindings("[input.pad]\nmenu = \"north\"\nhelp = []\n", bindings, error));
    InputRouter router;
    router.Configure(bindings);
    PadDeviceState pad;
    pad.buttons[static_cast<std::size_t>(PadToken::Start)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::Back)] = true;
    const auto first = router.Update(0U, pad, kStart);
    CHECK(first.shell_triggers == 0U);
    CHECK((first.game_pad & (Ps1Bit(PadButton::Start) | Ps1Bit(PadButton::Select))) ==
          (Ps1Bit(PadButton::Start) | Ps1Bit(PadButton::Select)));
    CHECK(router.Update(0U, pad, kStart + kMenuRecoveryHoldMs - 1U).shell_triggers == 0U);
    CHECK(router.Update(0U, pad, kStart + kMenuRecoveryHoldMs).shell_triggers == kMenu);
    CHECK(router.Update(0U, pad, kStart + (kMenuRecoveryHoldMs * 3U)).shell_triggers == 0U);

    router.SetLayer(InputLayer::Overlay);
    (void)router.Update(0U, pad, kStart + (kMenuRecoveryHoldMs * 4U));
    router.SetLayer(InputLayer::Game);
    CHECK(router.Update(0U, pad, kStart + (kMenuRecoveryHoldMs * 6U)).shell_triggers == 0U);

    (void)router.Update(0U, PadDeviceState{}, kStart + (kMenuRecoveryHoldMs * 7U));
    (void)router.Update(0U, pad, kStart + (kMenuRecoveryHoldMs * 8U));
    CHECK(router.Update(0U, pad, kStart + (kMenuRecoveryHoldMs * 9U)).shell_triggers == kMenu);

    const PadDeviceState no_physical{};
    InputRouter touch;
    touch.Configure(bindings);
    (void)touch.Update(0U, pad, kStart, &no_physical);
    CHECK(touch.Update(0U, pad, kStart + kMenuRecoveryHoldMs, &no_physical).shell_triggers == 0U);

    InputRouter bound;
    (void)bound.Update(0U, pad, kStart);
    CHECK((bound.Update(0U, pad, kStart + kMenuRecoveryHoldMs).shell_triggers & kMenu) == 0U);
}

void CheckStickAndTriggerRouting()
{
    InputRouter router;
    PadDeviceState pad;
    pad.left_x = 0.20F;
    CHECK(router.Update(0, pad).game_pad == 0);

    pad.left_x = 0.90F;
    pad.left_y = 0.10F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::Right));

    pad.left_x = 0.70F;
    pad.left_y = -0.70F;
    CHECK(router.Update(0, pad).game_pad == (Ps1Bit(PadButton::Right) | Ps1Bit(PadButton::Up)));

    pad = PadDeviceState{};
    pad.right_x = -0.80F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::L1));
    pad.right_x = 0.80F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::R1));

    pad = PadDeviceState{};
    pad.left_trigger = 0.50F;
    pad.right_trigger = 0.10F;
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::L2));
}

void CheckChordsAndLayers()
{
    InputRouter router;
    PadDeviceState pad;
    pad.buttons[static_cast<std::size_t>(PadToken::Back)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::Start)] = true;
    const RouterOutput help = router.Update(0, pad);
    CHECK((help.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Help))) != 0U);
    CHECK((help.game_pad & (Ps1Bit(PadButton::Start) | Ps1Bit(PadButton::Select))) == 0U);

    CHECK(router.Update(0, PadDeviceState{}).game_pad == 0U);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    const RouterOutput menu = router.Update(0, pad);
    CHECK((menu.shell_triggers & (1U << static_cast<std::size_t>(InputAction::Menu))) != 0U);
    CHECK((!menu.radial_held && menu.game_pad == 0U));

    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    pad.right_x = 0.90F;
    const RouterOutput radial = router.Update(0, pad);
    CHECK((radial.radial_held &&
           (radial.game_pad & (Ps1Bit(PadButton::R1) | Ps1Bit(PadButton::R3))) == 0U));

    router.SetLayer(InputLayer::Overlay);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    const RouterOutput overlay = router.Update(0, pad);
    CHECK((overlay.game_pad == 0U &&
           (overlay.overlay_actions & (1U << static_cast<std::size_t>(PadButton::Cross))) != 0U));

    router.SetLayer(InputLayer::Game);
    CHECK(router.Update(0, pad).game_pad == 0U);
    CHECK(router.Update(0, PadDeviceState{}).game_pad == 0U);
    CHECK(router.Update(0, pad).game_pad == Ps1Bit(PadButton::Cross));

    PadDeviceState wake_pad{};
    wake_pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    wake_pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    wake_pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    router.SuppressCurrentHeld(0U, wake_pad);
    const RouterOutput suppressed = router.Update(0U, wake_pad);
    CHECK(suppressed.game_pad == 0U);
    CHECK(suppressed.shell_triggers == 0U);
    CHECK(router.Update(0U, PadDeviceState{}).game_pad == 0U);
    const RouterOutput after_release = router.Update(0U, pad);
    CHECK(after_release.game_pad == Ps1Bit(PadButton::Cross));
}

void CheckActionLayerScoping()
{
    InputRouter router;
    PadDeviceState pad;
    pad.buttons[static_cast<std::size_t>(PadToken::LeftShoulder)] = true;
    pad.buttons[static_cast<std::size_t>(PadToken::RightShoulder)] = true;
    CHECK(router.Update(0, pad).game_pad == (Ps1Bit(PadButton::L1) | Ps1Bit(PadButton::R1)));

    CHECK((ShellActionsForLayer(InputLayer::Game) & ActionBit(InputAction::FastForwardHold)) != 0U);
    CHECK((ShellActionsForLayer(InputLayer::Overlay) & ActionBit(InputAction::FastForwardHold)) ==
          0U);
    CHECK((ShellActionsForLayer(InputLayer::Overlay) & ActionBit(InputAction::Menu)) != 0U);
    router.SetLayer(InputLayer::Overlay);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::LeftStick)] = true;
    const RouterOutput overlay_hold = router.Update(0, pad);
    CHECK(overlay_hold.shell_active == 0U);
    CHECK((overlay_hold.overlay_actions &
           (ActionMask{1U} << static_cast<std::size_t>(PadButton::L3))) != 0U);
    router.SetLayer(InputLayer::Game);
    const RouterOutput game_hold = router.Update(0, pad);
    CHECK((game_hold.shell_active & ActionBit(InputAction::FastForwardHold)) != 0U);
    CHECK((game_hold.game_pad & Ps1Bit(PadButton::L3)) == 0U);
}

std::optional<std::int64_t> TitleAt500(std::string_view event, [[maybe_unused]] const void* user)
{
    return event == "image:etc/title" ? std::optional<std::int64_t>(500) : std::nullopt;
}

struct RouteRow
{
    const char* text;
    std::int64_t vblank;
    std::uint16_t mask;
};

constexpr std::uint16_t kRouteStart = 0x0008U;
constexpr std::uint16_t kRouteCross = 0x4000U;
constexpr std::array<RouteRow, 17> kRouteRows = {{
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 100, kRouteStart},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 104, 0U},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 207, kRouteCross},
    {"# note\nat 100 hold start for 4\nat 200 tap cross\n", 208, 0U},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 509, 0U},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 510, kRouteStart},
    {"wait image etc/title\nwait vblanks 10\nhold start for 2\n", 512, 0U},
    {"step \"Hold\"\npress start\nwait vblanks 5\nrelease all\n", 4, kRouteStart},
    {"press start\nwait vblanks 5\nrelease all\n", 5, 0U},
    {"press cross every 20 for 50\n", 0, kRouteCross},
    {"press cross every 20 for 50\n", 8, 0U},
    {"press cross every 20 for 50\n", 40, kRouteCross},
    {"press cross every 20 for 50\n", 60, 0U},
    {"press cross every 20 until image etc/title\n", 20, kRouteCross},
    {"press cross every 20 until image etc/title\n", 500, 0U},
    {"press cross every 20 until image etc/title\nhold start for 3\n", 500, kRouteStart},
    {"wait until display 2 timeout 9\npress start\n", 700, 0U},
}};

void CheckRouteAnchorsAndNeutrality()
{
    for (const RouteRow& row : kRouteRows)
    {
        InputScript script;
        std::string error;
        CHECK(ParseInputScript(row.text, script, error));
        CHECK(SampleInputScript(script, row.vblank, TitleAt500) == row.mask);
    }
    for (const char* bad : {"jump\n", "hold start for\n", "hold bogus for 3\n", "wait image\n",
                            "press start every 4 for 9\n", "at x press start\n",
                            "wait vblanks -1\n", "press start every 20\n"})
    {
        InputScript script;
        std::string error;
        CHECK(!ParseInputScript(bad, script, error));
        CHECK(error.starts_with("line 1: "));
    }

    VBlankAnchor anchor;
    CHECK((ParseVBlankAnchor("1920", anchor) && anchor.event.empty() && anchor.offset == 1920));
    CHECK((ParseVBlankAnchor("image:etc/title+30", anchor) && anchor.event == "image:etc/title" &&
           anchor.offset == 30));
    CHECK((ParseVBlankAnchor("display:2", anchor) && anchor.event == "display:2" &&
           anchor.offset == 0));
    CHECK(!ParseVBlankAnchor("title+3", anchor));

    for (const InputSettingSpec& spec : InputSettingsRegistry())
    {
        CHECK(spec.kind == SettingClass::Comfort);
    }
}

void CheckWalkRouteHelper()
{
    static std::int32_t s_walk_x = 0;
    static std::int32_t s_walk_y = 0;
    s_walk_x = 0;
    s_walk_y = 0;
    const auto fake_pos = [](std::int32_t& x, std::int32_t& y)
    {
        x = s_walk_x;
        y = s_walk_y;
        return true;
    };
    InputScript walk_script;
    std::string walk_err;
    CHECK(ParseInputScript("walk up left until image etc/title timeout 600\n", walk_script,
                           walk_err));
    const auto up_left = static_cast<std::uint16_t>(psx::detail::kUp | psx::detail::kLeft);
    CHECK(SampleInputScript(walk_script, 0, TitleAt500, nullptr, fake_pos) == up_left);
    CHECK(SampleInputScript(walk_script, 24, TitleAt500, nullptr, fake_pos) == psx::detail::kUp);
    s_walk_x = 0x10000;
    CHECK(SampleInputScript(walk_script, 60, TitleAt500, nullptr, fake_pos) == up_left);
    CHECK(SampleInputScript(walk_script, 500, TitleAt500, nullptr, fake_pos) == 0U);
}

void CheckControlsDocMatchesRegistry()
{
    fs::path doc =
        fs::path(__FILE__).parent_path().parent_path().parent_path() / "docs" / "settings.md";
    std::error_code ec;
    if (!fs::exists(doc, ec))
    {
        for (fs::path dir = fs::current_path(ec); !ec && !dir.empty(); dir = dir.parent_path())
        {
            if (fs::exists(dir / "docs" / "settings.md", ec))
            {
                doc = dir / "docs" / "settings.md";
                break;
            }
            if (dir == dir.root_path())
            {
                break;
            }
        }
    }
    const auto content = ReadTestText(doc);
    constexpr std::string_view kBegin = "<!-- BEGIN GENERATED:controls -->\n\n";
    constexpr std::string_view kEnd = "\n<!-- END GENERATED:controls -->";
    const auto start = content.find(kBegin);
    const auto stop = content.find(kEnd);
    CHECK((start != std::string::npos && stop != std::string::npos && stop > start));
    if (start != std::string::npos && stop != std::string::npos && stop > start)
    {
        const std::string_view actual =
            std::string_view(content).substr(start + kBegin.size(), stop - (start + kBegin.size()));
        const std::string expected = FormatControlsMarkdown();
        CHECK(actual == expected);
    }
}

#ifdef ENHANCED_WITH_SIM
class CFakeSimSetup final : public runtime::ISimSetup
{
public:
    bool Load(const fs::path& path, std::string& error) override
    {
        return runtime::LoadSimSetupTOML(path, applied, error);
    }

    [[nodiscard]] bool Active() const noexcept override { return applied.Active(); }

    bool Apply() override
    {
        ++calls;
        return true;
    }

    runtime::SimSetup applied;
    int calls = 0;
};

void CheckSimSetupTOML()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-sim-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "case.toml";
    std::ofstream(file) << "area = 24\n"
                        << "scenario = 0\n"
                        << "battle_group = 1\n"
                        << "magic = 12\n"
                        << "menu = 1\n"
                        << "level = 99\n"
                        << "zenny = 9999999\n"
                        << "party = [1, 0, 2]\n"
                        << "inventory = \"full\"\n"
                        << "counters = \"max\"\n"
                        << "video_mode = \"PAL\"\n"
                        << "rng_seed = 42\n";
    CFakeSimSetup fake;
    runtime::ISimSetup& iface = fake;
    std::string error;
    CHECK((iface.Load(file, error) && error.empty() && iface.Active()));
    const runtime::SimSetup& parsed = fake.applied;
    CHECK((parsed.area == 24 && parsed.scenario == 0 && parsed.battle_group == 1 &&
           parsed.magic == 12 && parsed.menu == 1 && parsed.level == 99 &&
           parsed.zenny == 9999999 && parsed.inventory == "full" && parsed.counters == "max" &&
           parsed.video_mode == "pal" && parsed.has_rng_seed && parsed.rng_seed == 42U));
    CHECK((parsed.party == std::vector<std::uint8_t>{1U, 0U, 2U}));
    CHECK((iface.Apply() && fake.calls == 1));
    std::error_code ec;
    fs::remove_all(folder, ec);
}
#endif

void CheckDecoupledHostLoopMetrics()
{
    core::FrameClock clock(core::VideoStandard::Ntsc);
    MetricsTracker tracker;
    constexpr std::int64_t kHostStepNs = 6'944'444;
    constexpr float kHostStepMs = 6.944444F;
    constexpr float kSimCostMs = 1.5F;
    std::size_t host_only_frames = 0U;
    std::size_t sim_frames = 0U;

    for (std::size_t i = 0U; i < MetricsTracker::kHistorySize; ++i)
    {
        const core::StepPlan plan = clock.Advance(kHostStepNs);
        if (plan.vblanks == 0U)
        {
            ++host_only_frames;
        }
        else
        {
            ++sim_frames;
        }
        tracker.PushSample(FrameSample{
            .total_ms = kHostStepMs,
            .sim_ms = plan.vblanks > 0U ? kSimCostMs : 0.0F,
            .gpu_ms = 0.5F,
            .present_ms = 0.2F,
            .vblanks = plan.vblanks,
        });
    }
    CHECK((host_only_frames > 0U && sim_frames > 0U));
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(std::fabs(s.display_fps - 144.0F) < 0.5F);
    CHECK(std::fabs(s.sim_hz - 59.94F) < 0.6F);
    CHECK(std::fabs(s.one_pct_low_fps - 144.0F) < 0.5F);
    CHECK(s.jitter_ms < 0.05F);
    CHECK(std::fabs(s.sim_avg_ms - kSimCostMs) < 0.05F);
}

void CheckTurboConfirmAndClamp()
{
    CHECK(ClampCheatMultiplier(kMinCheatMultiplier - 5) == kMinCheatMultiplier);
    CHECK(ClampCheatMultiplier(0) == 0);
    CHECK(ClampCheatMultiplier(5) == 5);
    CHECK(ClampCheatMultiplier(10) == 10);
    CHECK(ClampCheatMultiplier(kMaxCheatMultiplier + 1) == kMaxCheatMultiplier);
    CHECK(ClampCheatMultiplier(9) == 9);
    CHECK((NextCheatMultiplier(1) == 2 && NextCheatMultiplier(2) == 5 &&
           NextCheatMultiplier(5) == 10 && NextCheatMultiplier(10) == 25 &&
           NextCheatMultiplier(25) == 50 && NextCheatMultiplier(50) == 100 &&
           NextCheatMultiplier(100) == 1));

    constexpr std::uint16_t kCross = 0x4000U;
    constexpr std::uint16_t kUp = 0x0010U;
    TurboConfirm turbo{};
    CHECK(turbo.Apply(kCross | kUp, false, 1, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 0U);

    // Short taps (including on odd frames) pass through unmodified without dropping or repeating.
    CHECK(turbo.Apply(kCross | kUp, true, 1, kCross) == (kCross | kUp));
    CHECK(turbo.Apply(kCross | kUp, true, 1, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 1U);
    CHECK(turbo.Apply(kUp, true, 2, kCross) == kUp);
    CHECK(turbo.held_frames == 0U);

    // Holding past kTurboConfirmDelayFrames keeps Cross solid during the delay, then pulses.
    for (std::uint32_t f = 0; f < kTurboConfirmDelayFrames; ++f)
    {
        CHECK(turbo.Apply(kCross | kUp, true, static_cast<std::int64_t>(10 + f), kCross) ==
              (kCross | kUp));
    }
    const std::int64_t after_delay =
        std::int64_t{10} + static_cast<std::int64_t>(kTurboConfirmDelayFrames);
    CHECK(turbo.Apply(kCross | kUp, true, after_delay, kCross) == kUp);
    CHECK(turbo.Apply(kCross | kUp, true, after_delay + 1, kCross) == (kCross | kUp));
    CHECK(turbo.Apply(kCross | kUp, true, after_delay + 2, kCross) == kUp);
    CHECK(turbo.Apply(kCross | kUp, false, after_delay + 3, kCross) == (kCross | kUp));
    CHECK(turbo.held_frames == 0U);
}

class FeatureProbe final : public FlagFeature
{
public:
    FeatureProbe(std::string_view name, std::vector<std::string>& trace)
        : m_name(name), m_trace(trace)
    {
    }

    [[nodiscard]] std::string_view Name() const noexcept override { return m_name; }

    bool Start() override
    {
        m_trace.emplace_back("start " + std::string(m_name));
        Enable();
        return !fail_start;
    }

    void Disable() override
    {
        m_trace.emplace_back("stop " + std::string(m_name));
        FlagFeature::Disable();
    }

    void OnVBlank(const FeatureVBlankContext& /*ctx*/) override
    {
        m_trace.emplace_back("vblank " + std::string(m_name));
    }

    void OnSettings(const Settings& /*settings*/) override
    {
        m_trace.emplace_back("settings " + std::string(m_name));
        Enable();
    }

    bool fail_start = false;

private:
    std::string_view m_name;
    std::vector<std::string>& m_trace;
};

void CheckFeatureRegistryLifecycle()
{
    const std::vector<std::string> expected = {
        "start alpha", "start beta", "vblank alpha", "vblank beta", "stop beta", "stop alpha",
    };
    for (bool reverse_registration : {false, true})
    {
        std::vector<std::string> trace;
        FeatureProbe alpha("alpha", trace);
        FeatureProbe beta("beta", trace);
        FeatureProbe duplicate("alpha", trace);
        FeatureRegistry registry;
        CHECK(registry.Register(reverse_registration ? beta : alpha));
        CHECK(registry.Register(reverse_registration ? alpha : beta));
        CHECK(!registry.Register(duplicate));
        CHECK((registry.Size() == 2U && registry.Find("alpha") == &alpha));
        CHECK(!registry.Start(duplicate));
        CHECK(registry.EnableAll(true));
        registry.OnSettingsAll({}, true);
        registry.OnVBlankAll({});
        registry.DisableAll();
        CHECK(trace.empty());

        CHECK(registry.EnableAll(false));
        registry.OnVBlankAll({});
        registry.DisableAll();
        registry.DisableAll();
        CHECK(trace == expected);
        CHECK(registry.EnabledCount() == 0U);

        trace.clear();
        registry.OnSettingsAll({}, false);
        registry.DisableAll();
        const std::vector<std::string> expected_settings = {
            "settings alpha",
            "settings beta",
            "stop beta",
            "stop alpha",
        };
        CHECK(trace == expected_settings);
    }
}

void CheckFeatureRegistryRollback()
{
    const std::vector<std::string> expected = {
        "start alpha",
        "start beta",
        "stop beta",
        "stop alpha",
    };
    std::vector<std::string> trace;
    FeatureProbe alpha("alpha", trace);
    FeatureProbe beta("beta", trace);
    FeatureProbe gamma("gamma", trace);
    beta.fail_start = true;
    FeatureRegistry registry;
    CHECK(registry.Register(gamma));
    CHECK(registry.Register(beta));
    CHECK(registry.Register(alpha));
    CHECK(!registry.EnableAll(false));
    CHECK(registry.EnabledCount() == 0U);
    registry.OnSettingsAll({}, false);
    registry.OnVBlankAll({});
    registry.DisableAll();
    registry.DisableAll();
    CHECK(trace == expected);

    const std::vector<std::string> expected_restart = {
        "start alpha",  "start beta", "start gamma", "vblank alpha", "vblank beta",
        "vblank gamma", "stop gamma", "stop beta",   "stop alpha",
    };
    beta.fail_start = false;
    trace.clear();
    CHECK(registry.EnableAll(false));
    registry.OnVBlankAll({});
    registry.DisableAll();
    CHECK(trace == expected_restart);
}

void CheckDigestLogStartFailure()
{
    std::vector<std::string> trace;
    FeatureProbe feature("probe", trace);
    DigestLogSystem digest_log;
    digest_log.SetPath(fs::temp_directory_path());
    FeatureRegistry registry;
    CHECK(registry.Register(feature));
    CHECK(registry.Register(digest_log));
    CHECK(registry.Start(feature));
    CHECK(!registry.Start(digest_log));
    CHECK((registry.EnabledCount() == 0U && registry.TotalHeapBytes() == 0U));
    registry.OnVBlankAll({});
    registry.DisableAll();
    const std::vector<std::string> expected = {"start probe", "stop probe"};
    CHECK(trace == expected);
}

std::size_t CurrentHeapUsedBytes()
{
#if defined(__GLIBC__)
    return static_cast<std::size_t>(::mallinfo2().uordblks);
#else
    return 0U;
#endif
}

void CheckPayForUseFeature(IFeature& feature, const std::function<void()>& exercise)
{
    CHECK((feature.HeapBytes() == 0U && !feature.IsEnabled()));
    const std::size_t before = CurrentHeapUsedBytes();
    feature.Enable();
    exercise();
    const std::size_t on_reported = feature.HeapBytes();
    const std::size_t on_heap = CurrentHeapUsedBytes();
    CHECK((on_reported > 0U && feature.IsEnabled()));
    feature.Disable();
    const std::size_t after = CurrentHeapUsedBytes();
    CHECK((feature.HeapBytes() == 0U && !feature.IsEnabled()));
    CHECK(after <= before + 4096U);
    std::printf("pay-for-use %.*s: off=%zu on_reported=%zu on_heap_delta=%td after_delta=%td\n",
                static_cast<int>(feature.Name().size()), feature.Name().data(), feature.HeapBytes(),
                on_reported,
                static_cast<std::ptrdiff_t>(on_heap) - static_cast<std::ptrdiff_t>(before),
                static_cast<std::ptrdiff_t>(after) - static_cast<std::ptrdiff_t>(before));
}

Settings AllFeaturesEnabledSettings()
{
    Settings s{};
    s.rewind_enabled = true;
    s.fast_forward_speed = 4;
    s.input_display = true;
    s.crash_backup_minutes = 5;
    s.metrics_hud_mode = 2;
    s.auto_save_area = true;
    s.message_speed = kInstantMessageSpeed;
    s.battle_fast_forward = true;
    s.skip_logo = true;
    s.widescreen_mode = 2;
    s.texture_scale = 2;
    s.aa_mode = 2;
    s.tex_3d_filter = 3;
    s.present_shader = 6;
    s.post_aa_mode = 2;
    s.dither_mode = 3;
    s.color_24bit = true;
    s.chroma_smooth = true;
    s.audio_low_pass = true;
    s.cheats.no_random_encounters = true;
    return s;
}

void CheckFeatureCatalogAndVanillaState(std::span<IFeature* const> all)
{
    const auto catalog = CompiledFeatureCatalog();
    for (IFeature* f : all)
    {
        const auto it = std::ranges::find_if(catalog, [f](const FeatureModuleEntry& entry)
                                             { return entry.name == f->Name(); });
        CHECK((it != catalog.end() && it->vanilla_off == f->VanillaDisabled()));
        if (f->VanillaDisabled())
        {
            CHECK((!f->IsEnabled() && f->HeapBytes() == 0U));
        }
    }
}

void CheckVanillaFeaturesOff(const fs::path& tmp)
{
    CheatSystem cheats;
    RewindSystem rewind(
        runtime::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
    FastForwardController ff;
    InputDisplayController input_disp;
    ScreenshotController shot;
    CrashRecorderSystem crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    HudController hud;
    CrashBackupSystem backup;
    backup.Configure(tmp / "backup");
    AutoSaveAreaSystem area_save;
    area_save.Configure(tmp / "autosave", "emi/world");
    FastStoryController fast_story;
    BattleFastForwardController battle_ff;
    LogoSkipController logo_skip;
    WidescreenController widescreen;
    TextureScaleSystem tex_scale;
    VideoFiltersSystem video_filters;
    AudioFiltersSystem audio_filters;

    const std::vector<IFeature*> all = {
        &cheats,       &rewind,    &ff,         &input_disp, &shot,
        &crash_rec,    &hud,       &backup,     &area_save,  &fast_story,
        &battle_ff,    &logo_skip, &widescreen, &tex_scale,  &video_filters,
        &audio_filters};
    FeatureRegistry reg;
    for (IFeature* f : all)
    {
        CHECK(reg.Register(*f));
    }
    CHECK((reg.Size() == all.size() && reg.EnabledCount() == 0U && reg.TotalHeapBytes() == 0U));
    CHECK(reg.EnableAll(/*vanilla=*/true));
    reg.OnSettingsAll(AllFeaturesEnabledSettings(), /*vanilla=*/true);
    CheckFeatureCatalogAndVanillaState(all);
    CHECK((shot.IsEnabled() && shot.HeapBytes() == 0U));
    reg.DisableAll();
}

void CheckPayForUseRewind()
{
    RewindSystem rewind(
        runtime::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
    std::vector<std::uint8_t> payload(65536U, 0x5AU);
    CheckPayForUseFeature(rewind,
                          [&]
                          {
                              for (std::uint64_t i = 0; i < 8U; ++i)
                              {
                                  payload[0] = static_cast<std::uint8_t>(i);
                                  CHECK(rewind.Buffer()->Push(i * 15U, payload));
                              }
                          });
}

void CheckPayForUseFeatures()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tmp = fs::temp_directory_path() / ("bof3-pfu-" + std::to_string(stamp));
    fs::create_directories(tmp);
    CheckVanillaFeaturesOff(tmp);
    CheckPayForUseRewind();
    CrashRecorderSystem crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    HudController hud;
    CrashBackupSystem backup;
    backup.Configure(tmp / "backup");
    AutoSaveAreaSystem area_save;
    area_save.Configure(tmp / "autosave", "emi/world");

    struct HeapRow
    {
        IFeature* feature;
        std::function<void()> exercise;
    };

    const std::array<HeapRow, 4> heap_rows = {{
        {&crash_rec, [&] { crash_rec.Reporter()->RecordVBlank(1U, 0U); }},
        {&hud,
         [&]
         {
             hud.Metrics()->PushSample(
                 FrameSample{.total_ms = 16.6F, .sim_ms = 2.0F, .vblanks = 1U});
         }},
        {&backup, [&] { backup.ScratchBuffer().assign(32768U, 0xA5U); }},
        {&area_save, [&] { area_save.Writer().ScratchBuffer().assign(32768U, 0x5AU); }},
    }};
    for (const HeapRow& row : heap_rows)
    {
        CheckPayForUseFeature(*row.feature, row.exercise);
    }
    fs::remove_all(tmp);
}

void CheckClockDrift(core::VideoStandard std, std::int64_t hz, std::int64_t frames,
                     std::uint64_t want)
{
    constexpr std::int64_t kSec = 1'000'000'000;
    core::FrameClock clock(std);
    std::int64_t prev_ns = 0;
    std::uint64_t sum = 0;
    bool ok = true;
    for (std::int64_t i = 0; i < frames; ++i)
    {
        const std::int64_t next_ns = ((i + 1) * kSec) / hz;
        const core::StepPlan p = clock.Advance(next_ns - prev_ns);
        prev_ns = next_ns;
        sum += p.vblanks;
        ok = ok && p.vblanks <= 1U && !p.clamped && p.alpha >= 0.0 && p.alpha < 1.0 &&
             p.time_to_next_tick_ns > 0;
    }
    CHECK((ok && sum == want && clock.TotalVBlanks() == want));
}

void CheckFrameClockCadenceAndPause()
{
    constexpr std::int64_t kMs = 1'000'000;
    constexpr std::int64_t kSec = 1'000'000'000;
    CheckClockDrift(core::VideoStandard::Ntsc, 60, 30000, 29913U);
    CheckClockDrift(core::VideoStandard::Ntsc, 120, 60000, 29913U);
    CheckClockDrift(core::VideoStandard::Pal, 60, 6000, 5000U);

    core::FrameClock clock(core::VideoStandard::Pal);
    const core::StepPlan half = clock.Advance(10 * kMs);
    CHECK((half.vblanks == 0U && std::abs(half.alpha - 0.5) <= 1e-9 &&
           half.time_to_next_tick_ns == 10 * kMs));
    clock.RequestSingleStep();
    clock.SetPaused(true);
    const core::StepPlan frozen = clock.Advance(10 * kSec);
    CHECK((frozen.vblanks == 0U && !frozen.clamped && std::abs(frozen.alpha - 0.5) <= 1e-9));
    clock.RequestSingleStep();
    CHECK((clock.Advance(0).vblanks == 1U && clock.TotalVBlanks() == 1U));
    CHECK(clock.Advance(20 * kMs).vblanks == 0U);

    clock.SetPaused(false);
    clock.SetSpeedScale(2.0);
    CHECK(clock.Advance(20 * kMs).vblanks == 2U);
    clock.SetSpeedScale(1.0);
    const core::StepPlan stall = clock.Advance(10 * kSec);
    CHECK((stall.clamped && stall.vblanks == core::FrameClock::kDefaultMaxCatchupTicks &&
           stall.alpha >= 0.0 && stall.alpha < 1.0));
    clock.SetTickRate({100'000'000, 1});
    CHECK(clock.Rate() == core::TickRateFor(core::VideoStandard::Ntsc));
    clock.SetMaxFrameDtNs(0);
    const core::StepPlan overflow = clock.Advance(std::numeric_limits<std::int64_t>::max());
    CHECK((overflow.clamped && overflow.vblanks == core::FrameClock::kDefaultMaxCatchupTicks));

    // A PAL tick is 20 ms, so 200 ms is ten ticks of catch-up debt; the configured
    // cap bounds what one Advance repays instead of letting the debt snowball.
    constexpr std::int64_t kTenTickStallNs = 200 * kMs;
    core::FrameClock capped(core::VideoStandard::Pal);
    capped.SetMaxCatchupTicks(1U);
    const core::StepPlan catchup_one = capped.Advance(kTenTickStallNs);
    CHECK((catchup_one.clamped && catchup_one.vblanks == 1U));
    capped.SetMaxCatchupTicks(2U);
    const core::StepPlan catchup_two = capped.Advance(kTenTickStallNs);
    CHECK((catchup_two.clamped && catchup_two.vblanks == 2U));
    capped.SetMaxCatchupTicks(0U);
    const core::StepPlan catchup_floor = capped.Advance(kTenTickStallNs);
    CHECK((catchup_floor.clamped && catchup_floor.vblanks == 1U));
}

void CheckPacedLoopFrameLimit()
{
    using platform::PacedLoop;
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::kFrameLimitFps30);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns == 33'333'333));
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK((idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 33'333'333));
    }
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::kFrameLimitUnlimited);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns == 0));
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK((idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 0));
    }
    {
        PacedLoop defaulted;
        const platform::PacedPlan expected = defaulted.BeginTick();
        for (const int invalid : {10, 29, 241, -1, 1000})
        {
            PacedLoop loop;
            loop.SetFrameLimit(invalid);
            const platform::PacedPlan plan = loop.BeginTick();
            CHECK((plan.vblanks == expected.vblanks && plan.present == expected.present &&
                   plan.present_interval_ns == expected.present_interval_ns));
        }
    }
    {
        PacedLoop adaptive;
        adaptive.SetFrameLimit(core::kFrameLimitAdaptive);
        const platform::PacedPlan plan = adaptive.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns > 0 &&
               plan.present_interval_ns <= 33'333'333));
    }
}

void CheckPacedLoopExplicitRateNoSpinAndPresentTiming()
{
    // Regression: an elapsed m_next_present_tp under an explicit 60 fps cap must never zero
    // out SleepExplicitIdle and cause a 0-vblank busy-spin.
    platform::gfx::NullHostVideo video;
    constexpr int kExplicitCapFps = 60;
    platform::PacedLoop loop;
    loop.SetFrameLimit(kExplicitCapFps);
    const platform::PacedPlan first = loop.BeginTick();
    CHECK((first.vblanks == 1U && first.present));
    const platform::PacedTickTiming t0 = loop.EndTick(video, first, true, false);
    CHECK((t0.presented && video.PresentCount() == 1U));
    // Simulate a non-present tick accumulating vblanks into the next presented frame.
    platform::PacedPlan skipped = first;
    skipped.present = false;
    const platform::PacedTickTiming t_skip = loop.EndTick(video, skipped, true, false);
    CHECK((!t_skip.presented && video.PresentCount() == 1U));
    const platform::PacedTickTiming t1 = loop.EndTick(video, first, true, false);
    CHECK((t1.presented && t1.vblanks == 2U && video.PresentCount() == 2U));
    // Immediate idle tick after present must sleep rather than busy-spinning with slept=false.
    const platform::PacedPlan idle = loop.BeginTick();
    CHECK((idle.vblanks == 0U && !idle.present && idle.slept));
}

void CheckPacedLoopClearsMotionAlphaWithoutIdlePresent()
{
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Standard));
    platform::gfx::NullHostVideo video;
    platform::PacedLoop loop;
    loop.SetFrameLimit(120);
    platform::PacedPlan plan = loop.BeginTick();
    plan.idle_present = false;
    plan.clock_plan.alpha = 0.63;
    platform::gfx::SetMotionInterpolationAlpha(0.75F);
    (void)loop.EndTick(video, plan, false, false);
    CHECK(platform::gfx::MotionInterpolationAlphaValue() == 0.0F);
}

void CheckPacedLoopHighHzUnlockForSmoothModes()
{
    constexpr int kTargetHz = 120;
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Off));
    platform::PacedLoop locked;
    locked.SetFrameLimit(kTargetHz);
    const platform::PacedPlan locked_plan = locked.BeginTick();
    CHECK(!locked_plan.idle_present);

    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Standard));
    const platform::PacedPlan std_plan = locked.BeginTick();
    CHECK(!std_plan.idle_present);

    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::PacedLoop hfr;
    hfr.SetFrameLimit(kTargetHz);
    const platform::PacedPlan hfr_plan = hfr.BeginTick(1U, false, true);
    CHECK((hfr_plan.idle_present && hfr_plan.present_interval_ns > 0 &&
           hfr_plan.present_interval_ns <= 9'000'000));

    platform::gfx::NullHostVideo video;
    platform::PacedPlan vblank_plan = hfr_plan;
    vblank_plan.vblanks = 1U;
    vblank_plan.present = true;
    vblank_plan.clock_plan.alpha = 0.37;
    vblank_plan.sim_start = std::chrono::steady_clock::now();
    (void)hfr.EndTick(video, vblank_plan, false, false);
    CHECK(std::fabs(platform::gfx::MotionInterpolationAlphaValue() - 0.37F) < 0.05F);

    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Off));
    platform::gfx::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckPacedLoopFastForwardSmoothAlpha(platform::gfx::NullHostVideo& video)
{
    // Multi-VBlank fast-forward (speed 2x/3x/4x) keeps Smooth fractional alpha active and leaves
    // host-present skip cleanly toggleable.
    for (const unsigned speed : {2U, 3U, 4U})
    {
        platform::PacedLoop ff_loop;
        ff_loop.SetFrameLimit(core::kFrameLimitFps60);
        platform::PacedPlan ff_plan = ff_loop.BeginTick(speed, false, true);
        CHECK((ff_plan.vblanks == speed && ff_plan.present));
        ff_plan.clock_plan.alpha = 0.41;
        (void)ff_loop.EndTick(video, ff_plan, false, false);
        CHECK(std::fabs(platform::gfx::MotionInterpolationAlphaValue() - 0.41F) < 0.05F);
    }
}

void CheckPacedLoopSteamDeck60HzAnd90HzPacing()
{
    platform::gfx::NullHostVideo video;
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));

    // 60 Hz LCD: idle_present stays false, yet fractional interpolation stays active across
    // jittered and vblanks == 2 catch-up ticks instead of dropping back to Standard mode.
    platform::PacedLoop deck60;
    deck60.SetFrameLimit(core::kFrameLimitFps60);
    const platform::PacedPlan p60 = deck60.BeginTick(1U, false, true);
    CHECK((!p60.idle_present && p60.present && p60.vblanks == 1U));
    platform::PacedPlan catchup60 = p60;
    catchup60.vblanks = 2U;
    catchup60.clock_plan.alpha = 0.28;
    catchup60.sim_start = std::chrono::steady_clock::now();
    (void)deck60.EndTick(video, catchup60, false, false);
    CHECK(std::fabs(platform::gfx::MotionInterpolationAlphaValue() - 0.28F) < 0.05F);

    // 90 Hz OLED: idle_present is enabled on mid-VBlank ticks and skips gracefully when the next
    // simulation VBlank is imminent or overdue so catch-up is never starved.
    platform::PacedLoop deck90;
    deck90.SetFrameLimit(core::kFrameLimitFps90);
    const platform::PacedPlan first90 = deck90.BeginTick(1U, false, true);
    CHECK((first90.idle_present && first90.present && first90.present_interval_ns == 11'111'111));
    platform::PacedPlan mid90 = first90;
    mid90.vblanks = 0U;
    mid90.clock_plan.alpha = 0.64;
    (void)deck90.EndTick(video, mid90, false, false);
    CHECK(std::fabs(platform::gfx::MotionInterpolationAlphaValue() - 0.64F) < 0.05F);

    deck90.ResetClock();
    const platform::PacedPlan fresh_idle90 = deck90.BeginTick(1U, false, true);
    CHECK(
        (fresh_idle90.vblanks == 0U && fresh_idle90.clock_plan.time_to_next_tick_ns > 10'000'000));
    platform::PacedPlan overdue90 = fresh_idle90;
    overdue90.vblanks = 0U;
    overdue90.present = false;
    overdue90.slept = true;
    overdue90.clock_plan.time_to_next_tick_ns = 0;
    const platform::PacedTickTiming t_skip = deck90.EndTick(video, overdue90, false, false);
    CHECK((!t_skip.presented && t_skip.pace_ms < 2.0F));

    CheckPacedLoopFastForwardSmoothAlpha(video);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Off));
    platform::gfx::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckDecoupledExplicitRates(platform::gfx::NullHostVideo& video)
{
    // Decoupled render presents at explicit 120/240 Hz: Off keeps alpha 0.0, while Standard
    // receives smooth live fractional alpha.
    for (const int mode : {static_cast<int>(platform::gfx::MotionInterpolationMode::Off),
                           static_cast<int>(platform::gfx::MotionInterpolationMode::Standard)})
    {
        platform::gfx::SetMotionInterpolationMode(mode);
        for (const int target_hz : {120, 240})
        {
            platform::PacedLoop loop;
            loop.SetDecoupledRender(true);
            loop.SetFrameLimit(target_hz);
            const platform::PacedPlan plan = loop.BeginTick(1U, false, true);
            const std::int64_t expected_ns =
                std::llround(static_cast<double>(core::FrameClock::kNsPerSecond) / target_hz);
            const std::int64_t diff_ns = plan.present_interval_ns >= expected_ns
                                             ? plan.present_interval_ns - expected_ns
                                             : expected_ns - plan.present_interval_ns;
            CHECK((plan.idle_present && diff_ns <= 1));
            platform::PacedPlan present_plan = plan;
            present_plan.vblanks = 1U;
            present_plan.present = true;
            present_plan.clock_plan.alpha = 0.42;
            platform::gfx::SetMotionInterpolationAlpha(0.85F, true);
            (void)loop.EndTick(video, present_plan, false, false);
            if (mode == static_cast<int>(platform::gfx::MotionInterpolationMode::Off))
            {
                CHECK(platform::gfx::MotionInterpolationAlphaValue() == 0.0F);
            }
            else
            {
                CHECK(platform::gfx::MotionInterpolationAlphaValue() >= 0.42F);
                CHECK(platform::gfx::MotionInterpolationAlphaValue() <= 1.0F);
            }
        }
    }
}

void CheckDecoupledUnlimitedAndSmooth(platform::gfx::NullHostVideo& video)
{
    // Unlimited + decoupled render presents immediately with interval 0 and no sleep.
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Off));
    platform::PacedLoop unlimited;
    unlimited.SetDecoupledRender(true);
    unlimited.SetFrameLimit(core::kFrameLimitUnlimited);
    const platform::PacedPlan first = unlimited.BeginTick(1U, false, true);
    CHECK((first.idle_present && first.present && first.present_interval_ns == 0 && !first.slept));
    (void)unlimited.EndTick(video, first, false, false);
    CHECK(platform::gfx::MotionInterpolationAlphaValue() == 0.0F);
    const platform::PacedPlan second = unlimited.BeginTick(1U, false, true);
    CHECK((second.idle_present && second.present && second.present_interval_ns == 0 &&
           !second.slept));
    (void)unlimited.EndTick(video, second, false, false);
    CHECK(platform::gfx::MotionInterpolationAlphaValue() == 0.0F);

    // Smooth mode still receives live fractional alpha with decoupled render enabled.
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::PacedLoop smooth;
    smooth.SetDecoupledRender(true);
    smooth.SetFrameLimit(120);
    const platform::PacedPlan plan = smooth.BeginTick(1U, false, true);
    CHECK((plan.idle_present && plan.present_interval_ns > 0));
    platform::PacedPlan vblank_plan = plan;
    vblank_plan.vblanks = 1U;
    vblank_plan.present = true;
    vblank_plan.clock_plan.alpha = 0.37;
    vblank_plan.sim_start = std::chrono::steady_clock::now();
    (void)smooth.EndTick(video, vblank_plan, false, false);
    const float smooth_alpha = platform::gfx::MotionInterpolationAlphaValue();
    CHECK((smooth_alpha >= 0.37F && smooth_alpha <= 1.0F));
}

void CheckDecoupledSingleSleepPerPresent(platform::gfx::NullHostVideo& video)
{
    // Regression: at 90 Hz with decoupled render, sleeping straight to m_next_present_tp must
    // skip the intermediate 59.826 Hz VBlank wake so EndTick never sleeps a second time.
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::PacedLoop loop;
    loop.SetDecoupledRender(true);
    loop.SetFrameLimit(core::kFrameLimitFps90);
    const platform::PacedPlan first = loop.BeginTick(1U, false, true);
    CHECK((first.vblanks == 1U && first.present && first.idle_present));
    (void)loop.EndTick(video, first, false, false);

    // Idle slot at ~11.1 ms.
    const platform::PacedPlan sleep_idle = loop.BeginTick(1U, false, true);
    CHECK((sleep_idle.vblanks == 0U && !sleep_idle.present && sleep_idle.slept));
    const platform::PacedPlan idle_present = loop.BeginTick(1U, false, true);
    CHECK((idle_present.vblanks == 0U && idle_present.present));
    const platform::PacedTickTiming t_idle = loop.EndTick(video, idle_present, false, false);
    CHECK((t_idle.presented && t_idle.pace_ms < 2.0F));

    // Next VBlank (~16.7 ms) falls before the ~22.2 ms present deadline; must wake at ~22.2 ms.
    const platform::PacedPlan sleep_vblank = loop.BeginTick(1U, false, true);
    CHECK((sleep_vblank.vblanks == 0U && !sleep_vblank.present && sleep_vblank.slept));
    const platform::PacedPlan vblank_present = loop.BeginTick(1U, false, true);
    CHECK((vblank_present.vblanks == 1U && vblank_present.present));
    const platform::PacedTickTiming t_vblank = loop.EndTick(video, vblank_present, false, false);
    CHECK((t_vblank.presented && t_vblank.pace_ms < 2.0F));
}

void CheckPacedLoopDecoupledRender()
{
    platform::gfx::NullHostVideo video;
    CheckDecoupledExplicitRates(video);
    CheckDecoupledUnlimitedAndSmooth(video);
    CheckDecoupledSingleSleepPerPresent(video);
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Off));
    platform::PacedLoop gated;
    gated.SetDecoupledRender(false);
    gated.SetFrameLimit(120);
    CHECK(!gated.BeginTick(1U, false, true).idle_present);
    platform::gfx::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckVsyncLock()
{
    core::FrameClock ntsc(core::VideoStandard::Ntsc);
    const std::int64_t vblank_ns = ntsc.VBlankDurationNs();
    const double ntsc_hz =
        static_cast<double>(core::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    constexpr std::int64_t kTick60HzNs = 16'666'667;
    // 600 consecutive 60.00 Hz driver VSync ticks lock 1:1 with NTSC 59.826 Hz (zero sawtooth
    // drops), while mismatched refresh rates, idle interpolation, speed > 1, or stalled dt_ns
    // fall back to normal accumulator catch-up.
    for (int i = 0; i < 600; ++i)
    {
        CHECK(platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFollowVsync, 60.0,
                                            ntsc_hz, kTick60HzNs, vblank_ns));
        ntsc.Reset();
        const core::StepPlan plan = ntsc.Advance(vblank_ns);
        CHECK(plan.vblanks == 1U);
    }
    CHECK(platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitAdaptive, 59.94, ntsc_hz,
                                        kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(false, false, 1U, core::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, true, 1U, core::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 2U, core::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFps60, 60.0, ntsc_hz,
                                         kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFollowVsync, 50.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFollowVsync, 120.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, vblank_ns * 2, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, vblank_ns / 3, vblank_ns));

    // Harmonic VSync half-ratio detection for NTSC (60/90/120/150/180/240 Hz) & PAL (50/75/100 Hz).
    constexpr double pal_hz = 50.0;
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(60.0, ntsc_hz) == 2);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(90.0, ntsc_hz) == 3);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(120.0, ntsc_hz) == 4);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(144.0, ntsc_hz) == 0);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(150.0, ntsc_hz) == 5);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(180.0, ntsc_hz) == 6);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(240.0, ntsc_hz) == 8);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(50.0, pal_hz) == 2);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(75.0, pal_hz) == 3);
    CHECK(platform::ResolveHarmonicVsyncHalfRatio(100.0, pal_hz) == 4);

    // Exact zero-drift rational stepping on 90 Hz (k=3: 2 VBlanks / 3 refreshes) & 120 Hz (k=4).
    for (const int k : {3, 4})
    {
        core::FrameClock clk(core::VideoStandard::Ntsc);
        std::int64_t rem = 0;
        std::uint64_t total_vblanks = 0U;
        const int frames = k * 300;
        for (int i = 0; i < frames; ++i)
        {
            const std::int64_t num = (2 * vblank_ns) + rem;
            const std::int64_t step = num / k;
            rem = num % k;
            total_vblanks += clk.Advance(step).vblanks;
        }
        CHECK(rem == 0);
        CHECK(total_vblanks == static_cast<std::uint64_t>(2 * 300));
    }

    // Hardware VSync must never skip idle presents even when next VBlank is within 1.5 ms.
    CHECK(!platform::ShouldSkipIdleForVBlank(true, 0U, true, 500'000));
    CHECK(platform::ShouldSkipIdleForVBlank(false, 0U, true, 500'000));
}

void CheckNonBlockingRewind()
{
    runtime::RewindBuffer buf(runtime::RewindConfig{
        .max_memory_bytes = 256UZ * 1024UZ,
        .keyframe_interval = 4U,
        .async_compress = true,
    });
    const std::vector<std::uint8_t> payload(4096U, 0x5AU);
    CHECK(buf.TryPush(100U, payload));
    CHECK(buf.TryPush(280U, payload));
    // Non-blocking snapshot reads must never deadlock or fail while async worker runs.
    const runtime::RewindStats live = buf.SnapshotStatsNonBlocking();
    CHECK(live.frame_count <= 2U);
    buf.FlushAsync();
    const runtime::RewindStats settled = buf.SnapshotStatsNonBlocking();
    CHECK(settled.frame_count == 2U);
    CHECK(settled.oldest_vsync == 100U);
    CHECK(settled.newest_vsync == 280U);
    CHECK(settled.memory_bytes > 0U);
    buf.Clear();
    const runtime::RewindStats cleared = buf.SnapshotStatsNonBlocking();
    CHECK((cleared.frame_count == 0U && cleared.memory_bytes == 0U));
}

void CheckMetricsRingAndFormatStack()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    CHECK((tracker.Count() == 0U && tracker.ComputeSummary().display_fps == 0.0F));
    for (std::size_t i = 0U; i < 60U; ++i)
    {
        tracker.PushSample(FrameSample{.total_ms = 100.0F, .vblanks = 1U});
    }
    for (std::size_t i = 1U; i <= MetricsTracker::kHistorySize; ++i)
    {
        tracker.PushSample(FrameSample{.total_ms = static_cast<float>(i),
                                       .spu_pull_us = static_cast<float>(i * 2U),
                                       .vblanks = 1U});
    }
    CHECK(tracker.Count() == MetricsTracker::kHistorySize);
    CHECK((near(tracker.SampleAt(0U).total_ms, 1.0F) && near(tracker.Latest().total_ms, 240.0F)));
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK((near(s.min_ms, 1.0F) && near(s.max_ms, 240.0F) && near(s.avg_ms, 120.5F)));
    CHECK((near(s.p95_ms, 228.0F) && near(s.p99_ms, 238.0F)));
    CHECK((near(s.one_pct_low_fps, 1000.0F / 239.0F) && s.jitter_ms > 60.0F &&
           near(s.spu_max_us, 480.0F)));

    const std::string_view long_name =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef_EXTRA";
    tracker.SetActiveOverlay(long_name);
    CHECK(tracker.ActiveOverlay().size() == MetricsTracker::kOverlayNameCapacity - 1U);
    const auto clipped = FormatStack<8>("1234567890");
    CHECK((clipped.Size() == 7U && clipped.View() == "1234567" && clipped.CStr()[7] == '\0'));
}

void CheckInputStepSummary()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    const MetricsSummary empty = tracker.ComputeSummary();
    CHECK((empty.input_step_avg_ms == 0.0F && empty.input_step_max_ms == 0.0F));
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 0.5F, .vblanks = 1U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 99.0F, .vblanks = 0U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.5F, .vblanks = 3U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.0F, .vblanks = 1U});
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK((near(s.input_step_avg_ms, 1.0F) && near(s.input_step_max_ms, 1.5F)));
    CHECK(near(tracker.Latest().input_step_ms, 1.0F));
}

void CheckDigestLogAndFnv()
{
    constexpr std::uint64_t kEmptyFnv = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t kFoobarFnv = 0x85944171f73967e8ULL;
    constexpr std::array<std::uint8_t, 6> kFoobar = {'f', 'o', 'o', 'b', 'a', 'r'};
    CHECK((core::Fnv1a64({}) == kEmptyFnv && core::Fnv1a64(kFoobar) == kFoobarFnv));

    std::array<std::uint8_t, 16> ram{};
    std::array<std::uint8_t, 8> scratch{};
    std::array<std::uint8_t, 16> vram{};
    std::array<std::uint8_t, 16> spu{};
    std::array<std::int16_t, 4> pcm{100, -200, 300, -400};
    const runtime::VBlankDigests base =
        runtime::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    const runtime::VBlankDigests empty = runtime::ComputeVBlankDigests(0U, {}, {}, {}, {}, {});
    CHECK((base.ram != 0ULL && empty.ram == 0ULL && empty.audio_pcm == core::kFnv1a64OffsetBasis));

    ram[7] ^= 0x01U;
    const runtime::VBlankDigests mut =
        runtime::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    CHECK((mut.ram != base.ram && mut.vram == base.vram && mut.audio_pcm == base.audio_pcm));
    pcm[2] = 301;
    CHECK(runtime::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm).audio_pcm !=
          base.audio_pcm);

    const std::string line = runtime::FormatDigestLine(runtime::VBlankDigests{
        .vblank = 7U,
        .ram = 0x0123456789abcdefULL,
        .scratchpad = 0x0000000000000001ULL,
        .vram = 0xfedcba9876543210ULL,
        .spu_ram = 0x0ULL,
        .audio_pcm = kEmptyFnv,
    });
    CHECK(line == "7\t0123456789abcdef\t0000000000000001\tfedcba9876543210\t0000000000000000\t"
                  "cbf29ce484222325\n");
}

void CheckLargeManifestCompare()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("bof3-manifest-cmp-" + std::to_string(stamp));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path save_path = dir / "slot_1.b3s";
    const std::vector<std::uint8_t> snapshot(128U, 0x42U);
    // Span multiple 8 KiB read chunks with a ragged tail.
    constexpr std::size_t kChunk = 8192U;
    std::string manifest((kChunk * 2U) + 37U, 'm');
    manifest[kChunk - 1U] = 'A';
    manifest[kChunk] = 'B';
    manifest.back() = '\n';

    std::string err;
    CHECK(runtime::WriteSaveSlotWithModManifest(save_path, snapshot, manifest, err) ==
          runtime::SaveSlotWriteStatus::Saved);
    using Status = runtime::SaveSlotModManifestStatus;
    CHECK(runtime::CheckSaveSlotModManifest(save_path, snapshot, manifest) == Status::Match);

    for (const std::size_t pos : {std::size_t{0U}, kChunk - 1U, kChunk, manifest.size() - 1U})
    {
        std::string flipped = manifest;
        flipped[pos] = 'Z';
        CHECK(runtime::CheckSaveSlotModManifest(save_path, snapshot, flipped) == Status::Mismatch);
    }
    CHECK(runtime::CheckSaveSlotModManifest(
              save_path, snapshot, std::string_view(manifest.data(), manifest.size() - 1U)) ==
          Status::Mismatch);
    std::string longer = manifest;
    longer.push_back('x');
    CHECK(runtime::CheckSaveSlotModManifest(save_path, snapshot, longer) == Status::Mismatch);
    CHECK(runtime::CheckSaveSlotModManifest(save_path, snapshot, {}) == Status::Mismatch);
    fs::remove_all(dir, ec);
}

template <typename Sample> void CheckTone(Sample peak)
{
    platform::audio::ToneFilter filter;
    constexpr std::uint32_t kRate = 48000U;
    filter.Configure(kRate);
    constexpr std::size_t kSamples = 1024;
    std::array<Sample, kSamples> stereo{};
    const auto level = static_cast<Sample>(peak / 2);
    constexpr std::size_t kPeriod = 4;
    for (std::size_t i = 0; i < kSamples; i += kPeriod)
    {
        stereo[i] = level;
        stereo[i + 2U] = static_cast<Sample>(-level);
    }
    const auto dry = stereo;
    const auto apply = [&](int mode)
    {
        stereo = dry;
        filter.Apply(std::span<Sample>(stereo), mode);
    };
    apply(0);
    CHECK(stereo == dry);
    apply(1);
    CHECK((stereo[0] != 0 && stereo[kSamples - 2U] != 0));
    apply(2);
    CHECK((stereo[0] != 0 && stereo[kSamples - 2U] != 0));
    for (std::size_t i = 1; i < kSamples; i += 2U)
    {
        CHECK(stereo[i] == 0);
    }
    stereo.fill(peak);
    filter.Apply(std::span<Sample>(stereo), 2);
    CHECK((stereo.front() <= peak && stereo.back() <= peak && stereo.front() > 0));
    apply(0);
    CHECK(stereo[kSamples - 2U] == -level);
    apply(0);
    CHECK(stereo == dry);
}

void CheckAudioLowPass()
{
    for (const std::uint32_t rate : {44100U, 48000U, 96000U})
    {
        constexpr std::size_t kFrames = 960U;
        constexpr float kCutoffHz = 8000.0F;
        constexpr float kTwoPi = 6.28318530718F;
        std::array<float, kFrames * 2U> stereo{};
        float in_power = 0.0F;
        for (std::size_t frame = 0; frame < kFrames; ++frame)
        {
            const float phase =
                kTwoPi * kCutoffHz * static_cast<float>(frame) / static_cast<float>(rate);
            const float sample = std::sin(phase);
            stereo[frame * 2U] = sample;
            in_power += sample * sample;
        }
        std::array<float, 2> state{};
        platform::audio::ApplyAudioLowPassFloat(stereo, platform::audio::LowPassAlphaForRate(rate),
                                                state);
        float out_power = 0.0F;
        for (std::size_t frame = 0; frame < kFrames; ++frame)
        {
            const float sample = stereo[frame * 2U];
            out_power += sample * sample;
            CHECK(stereo[(frame * 2U) + 1U] == 0.0F);
        }
        CHECK(std::abs((out_power / in_power) - 0.5F) < 0.01F);
    }

    const float alpha = platform::audio::LowPassAlphaForRate(44100U);
    CHECK((alpha > 0.1F && alpha < 0.9F));
    std::array<float, 32> nyquist{};
    for (std::size_t i = 0; i < nyquist.size(); i += 2U)
    {
        const float v = ((i / 2U) & 1U) == 0U ? 1.0F : -1.0F;
        nyquist[i] = v;
        nyquist[i + 1U] = v;
    }
    std::array<float, 2> state{0.0F, 0.0F};
    platform::audio::ApplyAudioLowPassFloat(nyquist, alpha, state);
    CHECK(std::abs(nyquist[30]) < 0.7F);

    std::array<std::int16_t, 32> dc{};
    dc.fill(10000);
    state = {0.0F, 0.0F};
    platform::audio::ApplyAudioLowPassS16(dc, alpha, state);
    CHECK(dc[30] > 9900);
}
}

void CheckDynamicChoices()
{
    const SettingSpec* dev_spec = FindSettingByKey("audio.output", "device");
    CHECK((dev_spec != nullptr && dev_spec->has_dynamic_choices));
    if (dev_spec != nullptr)
    {
        DynamicChoicesRegistry registry;
        constexpr int kManyProviders = 20;
        for (int i = 0; i < kManyProviders; ++i)
        {
            registry.Register("dummy.provider." + std::to_string(i),
                              []() -> std::vector<DynamicChoice> { return {{"a", "A"}}; });
        }
        registry.Register("audio.device", []() -> std::vector<DynamicChoice>
                          { return {{"", "Default"}, {"HDMI", "HDMI Output"}}; });
        const auto resolved = registry.Resolve(*dev_spec);
        CHECK(resolved.size() == 2U);
        CHECK((resolved[1].config_name == "HDMI" && resolved[1].label == "HDMI Output"));
        registry.Register("audio.device", nullptr);
        CHECK(registry.Resolve(*dev_spec).empty());
    }
}

void CheckHardenedCliValidation()
{
    CHECK(!Parse({"bof3", "--slot", "abc"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--slot", "16"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--turbo", "-1"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--frames", "-5"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--seed", "-1"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--hang-timeout", "abc"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--internal-res", "999"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--until", "bad_anchor"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--shot", "image:"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--shot-present", "640x480"}).parse_error.empty());
    for (const char* size : {"0x480", "640x0", "-1x3", "4097x1", "1x4097", "x", "32", "1x2x3",
                             "640x480px", "999999999999x1"})
    {
        CHECK(!Parse({"bof3", "--shot", "1", "--shot-present", size}).parse_error.empty());
    }
}

void CheckHardenedSettingsBounds()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-harden-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path path = folder / "bounds.toml";
    std::ofstream(path) << "[window]\nwidth = 999999\nheight = 999999\n"
                        << "[cheats]\nleveling_speed = 9223372036854775000\n"
                        << "[audio]\nvolume = nan\n"
                        << "[saves]\ncard1 = \"../escape\"\n";
    const Settings loaded = ReadSettings(path);
    const Settings defaults{};
    CHECK((loaded.window_width == defaults.window_width &&
           loaded.window_height == defaults.window_height && loaded.cheats == defaults.cheats &&
           loaded.volume == defaults.volume && loaded.memcard_slot1 == defaults.memcard_slot1));
    const std::string text = ReadTestText(path);
    CHECK(text.find("schema_version = 1") != std::string::npos);
    CHECK(
        (text.find("[window]") == std::string::npos && text.find("[cheats]") == std::string::npos &&
         text.find("[audio]") == std::string::npos && text.find("../escape") == std::string::npos));
    fs::remove_all(folder);
}

void TestOptions()
{
    CheckCommandLine();
    CheckSettingsFile();
    CheckCliOverridesAndConfigPath();
    CheckSearchOrder();
    CheckKeybindings();
    CheckHeldFastForwardBindings();
    CheckStickAndTriggerRouting();
    CheckMenuRecoveryHold();
    CheckChordsAndLayers();
    CheckActionLayerScoping();
    CheckRouteAnchorsAndNeutrality();
    CheckWalkRouteHelper();
    CheckControlsDocMatchesRegistry();
    CheckLog();
    CheckDiscSentence();
    CheckSaveStateSlotsAndRewind();
#ifdef ENHANCED_WITH_SIM
    CheckSimSetupTOML();
#endif
    CheckDecoupledHostLoopMetrics();
    CheckFrameClockCadenceAndPause();
    CheckPacedLoopFrameLimit();
    CheckPacedLoopExplicitRateNoSpinAndPresentTiming();
    CheckPacedLoopClearsMotionAlphaWithoutIdlePresent();
    CheckPacedLoopHighHzUnlockForSmoothModes();
    CheckPacedLoopSteamDeck60HzAnd90HzPacing();
    CheckPacedLoopDecoupledRender();
    CheckVsyncLock();
    CheckNonBlockingRewind();
    CheckMetricsRingAndFormatStack();
    CheckInputStepSummary();
    CheckDigestLogAndFnv();
    CheckLargeManifestCompare();
    CheckTurboConfirmAndClamp();
    CheckPresentLayout();
    CheckFeatureRegistryLifecycle();
    CheckFeatureRegistryRollback();
    CheckDigestLogStartFailure();
    CheckPayForUseFeatures();
    CheckFeatureBehaviors();
    CheckGameplayPresets();
    CheckAudioLowPass();
    CheckTone<float>(1.0F);
    CheckTone<std::int16_t>(std::numeric_limits<std::int16_t>::max());
    CheckDynamicChoices();
    CheckHardenedCliValidation();
    CheckHardenedSettingsBounds();
}

void CheckUIFontSettingsRoundTrip()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-uifont-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "ui-font.toml";

    Settings defaults{};
    CHECK(defaults.ui_font == 0);

    constexpr std::array<std::pair<std::string_view, int>, 4> kModes = {
        {{"game", 0}, {"pixel", 1}, {"modern", 2}, {"game_hq", 3}}};
    for (const auto& [name, value] : kModes)
    {
        std::ofstream(file) << "schema_version = 1\n[display.hud]\n"
                            << "ui_font = \"" << name << "\"\n";
        CHECK(ReadSettings(file).ui_font == value);

        Settings s{};
        CHECK(ApplySettingAssignment(s, std::format("video.ui_font={}", name)));
        CHECK(s.ui_font == value);
        CHECK(SaveSettings(file, s));
        CHECK(ReadSettings(file).ui_font == value);
    }

    Settings vanilla{};
    vanilla.ui_font = 3;
    ApplyVanillaSettings(vanilla);
    CHECK(vanilla.ui_font == 0);

    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_font = \"bogus\"\n";
    CHECK(ReadSettings(file).ui_font == 0);

    Settings invalid{};
    CHECK(!ApplySettingAssignment(invalid, "video.ui_font=bogus"));
    CHECK(invalid.ui_font == 0);
    fs::remove_all(folder);
}

void CheckUIScaleSettingsRoundTrip()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-uiscale-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "ui-scale.toml";

    Settings defaults{};
    CHECK(defaults.ui_scale_percent == kDefaultUIScalePercent);
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 125\n";
    CHECK(ReadSettings(file).ui_scale_percent == 125);
    Settings scaled{};
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale=135"));
    CHECK(scaled.ui_scale_percent == 135);
    CHECK(SaveSettings(file, scaled));
    CHECK(ReadSettings(file).ui_scale_percent == 135);
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 50\n";
    CHECK(ReadSettings(file).ui_scale_percent == kDefaultUIScalePercent);
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 300\n";
    CHECK(ReadSettings(file).ui_scale_percent == kDefaultUIScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale=50"));
    CHECK(scaled.ui_scale_percent == kMinUIScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale=300"));
    CHECK(scaled.ui_scale_percent == kMaxUIScalePercent);
    fs::remove_all(folder);
}

void CheckEmiRegistryOverrides()
{
    static const void* s_slot = nullptr;
    static int s_base_fn = 1;
    static int s_override_fn = 2;
    static std::uint32_t s_override_state = 0x1234U;
    static const ImageFunction kBaseFns[] = {
        {.address = 0x80100000U,
         .size = 16U,
         .name = "BaseFn",
         .native = &s_base_fn,
         .import_slot = &s_slot},
    };
    static const ImageFunction kOverrideFns[] = {
        {.address = 0x80100000U,
         .size = 16U,
         .name = "OverrideFn",
         .native = &s_override_fn,
         .import_slot = &s_slot},
    };
    static const StateRegion kOverrideRegions[] = {
        {.ptr = &s_override_state, .size = sizeof(s_override_state)},
    };
    const ProgramImage base_images[] = {
        {
            .name = "emi/area/test/00",
            .functions = kBaseFns,
            .code_begin = 0x80100000U,
            .code_end = 0x80100100U,
            .emi_key = {.emi_slot = 3, .emi_entry = 0},
        },
    };
    OverlayRegistry reg(base_images);
    CHECK(reg.FindByEmi(3, 0) != nullptr);
    CHECK(reg.FindByEmi1Based(3, 1) == reg.FindByEmi(3, 0));
    CHECK(reg.FindByEmi1Based(3, 0) == nullptr);

    reg.RegisterEmiOverride(3, 0,
                            ProgramImage{
                                .name = "mod/override/test",
                                .functions = kOverrideFns,
                                .mutable_regions = kOverrideRegions,
                                .code_begin = 0x80100000U,
                                .code_end = 0x80100100U,
                            });
    const ProgramImage* resolved = reg.FindByEmi1Based(3, 1);
    CHECK(resolved != nullptr);
    CHECK(std::string_view(resolved->name) == "mod/override/test");
    s_override_state = 0x9999U;
    reg.Activate(*resolved, true);
    CHECK(s_slot == &s_override_fn);
    CHECK(s_override_state == 0x1234U);

    CHECK(reg.UnregisterEmiOverride(3, 0));
    CHECK(s_slot == nullptr);
    const ProgramImage* restored = reg.FindByEmi(3, 0);
    CHECK(restored != nullptr);
    CHECK(std::string_view(restored->name) == "emi/area/test/00");
}

void CheckEngineServicesFaultIsolation()
{
    struct TestSubsystem final : ISubsystem
    {
        std::string_view label;
        bool optional = true;
        bool init_ok = true;
        int ticks = 0;
        int shutdowns = 0;

        TestSubsystem(std::string_view name, bool is_optional, bool ok)
            : label(name), optional(is_optional), init_ok(ok)
        {
        }

        [[nodiscard]] std::string_view Name() const noexcept override { return label; }

        [[nodiscard]] bool IsOptional() const noexcept override { return optional; }

        [[nodiscard]] bool Init() override { return init_ok; }

        void Tick(std::uint64_t /*now_ms*/) override { ++ticks; }

        void OnSettingsChanged(const Settings& /*settings*/) override {}

        void Shutdown() override { ++shutdowns; }
    };

    core::EventBus bus;
    int toast_count = 0;
    const auto sub =
        bus.Subscribe<ToastRequestedEvent>([&](const ToastRequestedEvent&) { ++toast_count; });
    EngineServices services;
    services.events = &bus;
    auto ok_sub = std::make_unique<TestSubsystem>("ok", true, true);
    auto* ok_ptr = ok_sub.get();
    services.Register(std::move(ok_sub));
    services.Register(std::make_unique<TestSubsystem>("broken_opt", true, false));
    CHECK(services.InitAll());
    CHECK(services.HealthOf("ok") == SubsystemHealth::Active);
    CHECK(services.HealthOf("broken_opt") == SubsystemHealth::Degraded);
    CHECK(services.DegradedCount() == 1U);
    CHECK(toast_count == 1);
    services.TickAll(100U);
    CHECK(ok_ptr->ticks == 1);
    services.ShutdownAll();
    CHECK(services.HealthOf("ok") == SubsystemHealth::Disabled);

    EngineServices required_fail;
    required_fail.events = &bus;
    required_fail.Register(std::make_unique<TestSubsystem>("critical", false, false));
    CHECK(!required_fail.InitAll());
}

void CheckResidentImageID()
{
    runtime::Machine::SetResidentImagePath({});
    const std::uint64_t base_id = runtime::Machine::ResidentImageID();
    CHECK(base_id != 0U);
    CHECK(runtime::Machine::ResidentImageID() == base_id);
#if CORE_PLATFORM_LINUX
    const core::ProcessBinaryInfo bin_info = core::ReadProcessBinaryInfo();
    CHECK(bin_info.supported);
    CHECK(!bin_info.build_id.empty());
    CHECK(core::ReadBinaryBuildID(core::MainExecutablePath()) == bin_info.build_id);
#endif
    runtime::Machine::SetResidentImagePath("/nonexistent/bof3_missing_module.so");
    CHECK(runtime::Machine::ResidentImageID() == 0U);
    runtime::Machine::SetResidentImagePath({});
    CHECK(runtime::Machine::ResidentImageID() == base_id);
}

int RunEngineTest()
{
    TestProgramImages();
    TestOptions();
    CheckUIFontSettingsRoundTrip();
    CheckUIScaleSettingsRoundTrip();
    CheckEmiRegistryOverrides();
    CheckEngineServicesFaultIsolation();
    CheckResidentImageID();
    CHECK(RunInputHotplugTest() == 0);
    return 0;
}

} // namespace runtime::test

TEST_CASE("engine_test: settings, cli, scaling, features, and input hotplug")
{
    CHECK(runtime::test::RunEngineTest() == 0);
}
