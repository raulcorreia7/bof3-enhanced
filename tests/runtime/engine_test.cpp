#include "../suite.h"
#include "compat/psx/bus/address_space.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/pad/pad_bits.h"
#include "compat/psx/psyq/libgte.h"
#include "compat/psx/state/snapshot.h"
#include "engine/cheats/cheats.h"
#include "engine/core/clock.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/digest_log.h"
#include "engine/diagnostics/metrics.h"
#include "engine/features/feature_registry.h"
#include "engine/features/registry.h"
#include "engine/input/host_input.h"
#include "engine/input/keybindings.h"
#include "engine/platform/api/events.h"
#include "engine/platform/audio/audio_out.h"
#include "engine/platform/input/pad_input.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/null_video.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/frame_pacer.h"
#include "engine/platform/window/host.h"
#include "engine/platform/window/sdl_convert.h"
#include "engine/platform/window/update_process.h"
#include "engine/rewind/rewind.h"
#include "engine/runtime/machine.h"
#include "engine/saves/saves.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/ui/screens/overlay.h"
#include "engine_test_common.h"
#include "hosts/enhanced/session.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"
#include "sdk/runtime/sim_setup_iface.h"
#ifdef ENHANCED_WITH_SIM
  #include "engine/runtime/sim_setup.h"
#endif

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>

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
    CHECK((registry.Named("b") == &images[1] && registry.Named("c") == nullptr &&
           registry.Named(nullptr) == nullptr));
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
    options.shot_present = ShotPresentSize{1600, 400};
    CHECK(EffectiveInternalRes(options, settings) == 3);
    settings.internal_res = 0;
    CHECK(EffectiveInternalRes(options, settings) == 0);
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

    CHECK(defaults.keys[static_cast<std::size_t>(InputAction::Up)] ==
          (std::vector<std::string>{"Up", "W"}));
    CHECK(defaults.keys[static_cast<std::size_t>(InputAction::Cross)] ==
          (std::vector<std::string>{"Return", "Space", "Z"}));
    CHECK(defaults.keys[static_cast<std::size_t>(InputAction::QuickLoad)] ==
          std::vector<std::string>{"F9"});
    CHECK(ParseKeybindings("[input]\nkeymap = \"classic\"\nconfirm_layout = \"japanese\"\n", custom,
                           error));
    CHECK(custom.classic_keys);
    CHECK(custom.confirm_layout == ConfirmLayout::Japanese);
    CHECK(custom.keys[static_cast<std::size_t>(InputAction::R1)] == std::vector<std::string>{"W"});
    ApplyKeyboardPreset(custom, false);
    CHECK(custom.keys == defaults.keys);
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
    CHECK(router.Update(0, pad).game_pad == (Ps1Bit(PadButton::R1) | Ps1Bit(PadButton::Left)));
    pad.right_x = 0.80F;
    CHECK(router.Update(0, pad).game_pad == (Ps1Bit(PadButton::R1) | Ps1Bit(PadButton::Right)));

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
    CHECK(suppressed.shell_active == 0U);
    router.SetLayer(InputLayer::Overlay);
    CHECK(router.Update(0U, wake_pad).overlay_actions == 0U);
    router.SetLayer(InputLayer::Game);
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

void CheckDecoupledHostLoopMetrics()
{
    core::clock::FrameClock clock(core::clock::VideoStandard::Ntsc);
    MetricsTracker tracker;
    constexpr std::int64_t kHostStepNs = 6'944'444;
    constexpr float kHostStepMs = 6.944444F;
    constexpr float kSimCostMs = 1.5F;
    std::size_t host_only_frames = 0U;
    std::size_t sim_frames = 0U;

    for (std::size_t i = 0U; i < MetricsTracker::kHistorySize; ++i)
    {
        const core::clock::StepPlan plan = clock.Advance(kHostStepNs);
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

void CheckClockDrift(core::clock::VideoStandard std, std::int64_t hz, std::int64_t frames,
                     std::uint64_t want)
{
    constexpr std::int64_t kSec = 1'000'000'000;
    core::clock::FrameClock clock(std);
    std::int64_t prev_ns = 0;
    std::uint64_t sum = 0;
    bool ok = true;
    for (std::int64_t i = 0; i < frames; ++i)
    {
        const std::int64_t next_ns = ((i + 1) * kSec) / hz;
        const core::clock::StepPlan p = clock.Advance(next_ns - prev_ns);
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
    CheckClockDrift(core::clock::VideoStandard::Ntsc, 60, 30000, 29913U);
    CheckClockDrift(core::clock::VideoStandard::Ntsc, 120, 60000, 29913U);
    CheckClockDrift(core::clock::VideoStandard::Pal, 60, 6000, 5000U);

    core::clock::FrameClock clock(core::clock::VideoStandard::Pal);
    const core::clock::StepPlan half = clock.Advance(10 * kMs);
    CHECK((half.vblanks == 0U && std::abs(half.alpha - 0.5) <= 1e-9 &&
           half.time_to_next_tick_ns == 10 * kMs));
    clock.RequestSingleStep();
    clock.SetPaused(true);
    const core::clock::StepPlan frozen = clock.Advance(10 * kSec);
    CHECK((frozen.vblanks == 0U && !frozen.clamped && std::abs(frozen.alpha - 0.5) <= 1e-9));
    clock.RequestSingleStep();
    CHECK((clock.Advance(0).vblanks == 1U && clock.TotalVBlanks() == 1U));
    CHECK(clock.Advance(20 * kMs).vblanks == 0U);

    clock.SetPaused(false);
    clock.SetSpeedScale(2.0);
    CHECK(clock.Advance(20 * kMs).vblanks == 2U);
    clock.SetSpeedScale(1.0);
    const core::clock::StepPlan stall = clock.Advance(10 * kSec);
    CHECK((stall.clamped && stall.vblanks == core::clock::FrameClock::kDefaultMaxCatchupTicks &&
           stall.alpha >= 0.0 && stall.alpha < 1.0));
    clock.SetTickRate({100'000'000, 1});
    CHECK(clock.Rate() == core::clock::TickRateFor(core::clock::VideoStandard::Ntsc));
    clock.SetMaxFrameDtNs(0);
    const core::clock::StepPlan overflow = clock.Advance(std::numeric_limits<std::int64_t>::max());
    CHECK(
        (overflow.clamped && overflow.vblanks == core::clock::FrameClock::kDefaultMaxCatchupTicks));

    // A PAL tick is 20 ms, so 200 ms is ten ticks of catch-up debt; the configured
    // cap bounds what one Advance repays instead of letting the debt snowball.
    constexpr std::int64_t kTenTickStallNs = 200 * kMs;
    core::clock::FrameClock capped(core::clock::VideoStandard::Pal);
    capped.SetMaxCatchupTicks(1U);
    const core::clock::StepPlan catchup_one = capped.Advance(kTenTickStallNs);
    CHECK((catchup_one.clamped && catchup_one.vblanks == 1U));
    capped.SetMaxCatchupTicks(2U);
    const core::clock::StepPlan catchup_two = capped.Advance(kTenTickStallNs);
    CHECK((catchup_two.clamped && catchup_two.vblanks == 2U));
    capped.SetMaxCatchupTicks(0U);
    const core::clock::StepPlan catchup_floor = capped.Advance(kTenTickStallNs);
    CHECK((catchup_floor.clamped && catchup_floor.vblanks == 1U));
}

void CheckPacedLoopFrameLimit()
{
    using platform::PacedLoop;
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::clock::kFrameLimitFps30);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns == 33'333'333));
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK((idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 33'333'333));
    }
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::clock::kFrameLimitUnlimited);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns == 0));
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK((idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 0));
    }
    {
        PacedLoop defaulted;
        const platform::PacedPlan expected = defaulted.BeginTick();
        for (const int invalid : {10, 29, 1001, -1, 5000})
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
        adaptive.SetFrameLimit(core::clock::kFrameLimitAdaptive);
        const platform::PacedPlan plan = adaptive.BeginTick();
        CHECK((plan.vblanks == 1U && plan.present && plan.present_interval_ns > 0 &&
               plan.present_interval_ns <= 33'333'333));
    }
}

void CheckPacedLoopExplicitRateNoSpinAndPresentTiming()
{
    // Regression: an elapsed m_next_present_tp under an explicit 60 fps cap must never zero
    // out the sleep and cause a 0-vblank busy-spin.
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

    loop.SetPaused(true);
    CHECK(loop.BeginTick(4U, true).vblanks == 0U);
    loop.SetPaused(false);
    CHECK(loop.BeginTick(4U, true).vblanks == 4U);
    CHECK(loop.BeginTick(platform::PacedLoop::kMaxBatchVBlanks + 1U, true).vblanks ==
          platform::PacedLoop::kMaxBatchVBlanks);

    // The game can run at 59.826 Hz while a software-paced display requests 60 Hz.
    for (const int hz : {60, 90, 120, 144, 240})
    {
        platform::PacedLoop grid;
        grid.SetDecoupledRender(true);
        grid.SetFrameLimit(hz);
        const auto first_slot = grid.BeginTick(1U, false, true);
        CHECK(first_slot.idle_present);
        (void)grid.EndTick(video, first_slot, false, false);
        const auto next = grid.BeginTick(1U, false, true);
        CHECK(next.present);
        CHECK(!next.slept);
        CHECK(next.present_interval_ns == first_slot.present_interval_ns);
    }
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
    const float hfr_alpha = platform::gfx::MotionInterpolationAlphaValue();
    CHECK((hfr_alpha >= 0.37F && hfr_alpha <= 1.0F));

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
        ff_loop.SetFrameLimit(core::clock::kFrameLimitFps60);
        platform::PacedPlan ff_plan = ff_loop.BeginTick(speed, false, true);
        CHECK((ff_plan.vblanks == speed && ff_plan.present));
        ff_plan.clock_plan.alpha = 0.41;
        (void)ff_loop.EndTick(video, ff_plan, false, false);
        const float ff_alpha = platform::gfx::MotionInterpolationAlphaValue();
        CHECK((ff_alpha >= 0.41F && ff_alpha <= 1.0F));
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
    deck60.SetFrameLimit(core::clock::kFrameLimitFps60);
    const platform::PacedPlan p60 = deck60.BeginTick(1U, false, true);
    CHECK((!p60.idle_present && p60.present && p60.vblanks == 1U));
    platform::PacedPlan catchup60 = p60;
    catchup60.vblanks = 2U;
    catchup60.clock_plan.alpha = 0.28;
    catchup60.sim_start = std::chrono::steady_clock::now();
    (void)deck60.EndTick(video, catchup60, false, false);
    const float deck60_alpha = platform::gfx::MotionInterpolationAlphaValue();
    CHECK((deck60_alpha >= 0.28F && deck60_alpha <= 1.0F));

    // 90 Hz OLED: idle_present is enabled on mid-VBlank ticks and skips gracefully when the next
    // simulation VBlank is imminent or overdue so catch-up is never starved.
    platform::PacedLoop deck90;
    deck90.SetFrameLimit(core::clock::kFrameLimitFps90);
    const platform::PacedPlan first90 = deck90.BeginTick(1U, false, true);
    CHECK((first90.idle_present && first90.present && first90.present_interval_ns == 11'111'111));
    platform::PacedPlan mid90 = first90;
    mid90.vblanks = 0U;
    mid90.clock_plan.alpha = 0.64;
    (void)deck90.EndTick(video, mid90, false, false);
    const float deck90_alpha = platform::gfx::MotionInterpolationAlphaValue();
    CHECK((deck90_alpha >= 0.64F && deck90_alpha <= 1.0F));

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
            const std::int64_t expected_ns = std::llround(
                static_cast<double>(core::clock::FrameClock::kNsPerSecond) / target_hz);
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
    unlimited.SetFrameLimit(core::clock::kFrameLimitUnlimited);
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
    CHECK(smooth_alpha == 0.37F);

    // Driver VSync fixes the sample phase even when a simulation tick costs more than an
    // idle present. Both must use the planned phase without adding host work time.
    vblank_plan.driver_vsync = true;
    for (const unsigned ticks : {1U, 0U})
    {
        vblank_plan.vblanks = ticks;
        (void)smooth.EndTick(video, vblank_plan, false, false);
        CHECK(platform::gfx::MotionInterpolationAlphaValue() == 0.37F);
    }
}

void CheckDecoupledSingleSleepPerPresent(platform::gfx::NullHostVideo& video)
{
    // A 90 Hz display slot must have a single wait, including slots between game ticks.
    platform::gfx::SetMotionInterpolationMode(
        static_cast<int>(platform::gfx::MotionInterpolationMode::Smooth));
    platform::PacedLoop loop;
    loop.SetDecoupledRender(true);
    loop.SetFrameLimit(core::clock::kFrameLimitFps90);
    const platform::PacedPlan first = loop.BeginTick(1U, false, true);
    CHECK((first.vblanks == 1U && first.present && first.idle_present));
    (void)loop.EndTick(video, first, false, false);

    // Simulation starts immediately. The one deadline wait belongs to EndTick.
    // Waiting a second 11.1 ms period must still trip the 8 ms excess-time limit.
    unsigned total_vblanks = 0U;
    for (int i = 0; i < 2; ++i)
    {
        const auto plan = loop.BeginTick(1U, false, true);
        CHECK((plan.present && !plan.slept));
        total_vblanks += plan.vblanks;
        const auto timing = loop.EndTick(video, plan, false, false);
        const float slot_ms = static_cast<float>(plan.present_interval_ns) / 1'000'000.0F;
        CHECK((timing.presented && timing.pace_ms - slot_ms < 8.0F));
        CHECK(timing.vblanks == plan.vblanks);
    }
    CHECK(total_vblanks >= 1U);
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

void CheckQueuedRefreshIntervals(std::int64_t vblank_ns, double ntsc_hz)
{
    // Driver queueing alternates a slow simulation frame with a short replay.
    // Once the measured pair matches two refreshes, sample both at equal intervals.
    for (const int hz : {120, 144, 240})
    {
        const auto period = core::clock::FrameClock::kNsPerSecond / hz;
        const auto delay = period * 3 / 5;
        const int ratio = platform::ResolveHarmonicVsyncHalfRatio(hz, ntsc_hz);
        platform::DisplayCadence queued;
        for (int pair = 0; pair < 12; ++pair)
        {
            const auto late = queued.Step(period + delay, period, vblank_ns, ratio);
            const auto early = queued.Step(period - delay, period, vblank_ns, ratio);
            if (pair >= 4)
            {
                CAPTURE(hz);
                CHECK(std::abs(late - early) <= 1);
                CHECK(std::abs(late + early - (ratio == 0 ? 2 * period : 4 * vblank_ns / ratio)) <=
                      1);
            }
        }
    }
}

void CheckVsyncLock()
{
    core::clock::FrameClock ntsc(core::clock::VideoStandard::Ntsc);
    const std::int64_t vblank_ns = ntsc.VBlankDurationNs();
    const double ntsc_hz =
        static_cast<double>(core::clock::FrameClock::kNsPerSecond) / static_cast<double>(vblank_ns);
    constexpr std::int64_t kTick60HzNs = 16'666'667;
    // 600 consecutive 60.00 Hz driver VSync ticks lock 1:1 with NTSC 59.826 Hz (zero sawtooth
    // drops), while mismatched refresh rates, idle interpolation, speed > 1, or stalled dt_ns
    // fall back to normal accumulator catch-up.
    for (int i = 0; i < 600; ++i)
    {
        CHECK(platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFollowVsync,
                                            60.0, ntsc_hz, kTick60HzNs, vblank_ns));
        ntsc.Reset();
        const core::clock::StepPlan plan = ntsc.Advance(vblank_ns);
        CHECK(plan.vblanks == 1U);
    }
    CHECK(platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitAdaptive, 59.94,
                                        ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(false, false, 1U, core::clock::kFrameLimitFollowVsync,
                                         60.0, ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, true, 1U, core::clock::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 2U, core::clock::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFps60, 60.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFollowVsync, 50.0,
                                         ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFollowVsync,
                                         120.0, ntsc_hz, kTick60HzNs, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFollowVsync, 60.0,
                                         ntsc_hz, vblank_ns * 2, vblank_ns));
    CHECK(!platform::ShouldLockVsyncTick(true, false, 1U, core::clock::kFrameLimitFollowVsync, 60.0,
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
        core::clock::FrameClock clk(core::clock::VideoStandard::Ntsc);
        platform::DisplayCadence cadence;
        const auto period_ns = (kTick60HzNs * 2) / k;
        std::int64_t sampled_ns = 0;
        std::uint64_t total_vblanks = 0U;
        const int frames = k * 300;
        for (int i = 0; i < frames; ++i)
        {
            const auto dt = cadence.Step(period_ns, period_ns, vblank_ns, k);
            sampled_ns += dt;
            total_vblanks += clk.Advance(dt).vblanks;
        }
        CHECK(total_vblanks == static_cast<std::uint64_t>(2 * 300));
        CHECK(sampled_ns == 2 * 300 * vblank_ns);
    }

    // Alternating wake-up error cancels without changing the displayed motion phase.
    constexpr std::int64_t kWakeErrorNs = 600'000;
    for (const double hz : {59.94, 60.0, 120.0, 144.0})
    {
        const auto period = std::llround(core::clock::FrameClock::kNsPerSecond / hz);
        const int ratio = platform::ResolveHarmonicVsyncHalfRatio(hz, ntsc_hz);
        platform::DisplayCadence cadence;
        const auto late = cadence.Step(period + kWakeErrorNs, period, vblank_ns, ratio);
        const auto early = cadence.Step(period - kWakeErrorNs, period, vblank_ns, ratio);
        CHECK(std::abs(late - early) <= 1);
        CHECK(late + early == (ratio == 0 ? 2 * period : 4 * vblank_ns / ratio));
    }

    // A sustained variable refresh must repay any phase error and follow elapsed time.
    platform::DisplayCadence variable;
    constexpr std::int64_t kPeriodNs = 6'944'444;
    std::int64_t elapsed = 0;
    std::int64_t sampled = 0;
    for (const auto extra : {kWakeErrorNs, 2 * kWakeErrorNs, 3 * kWakeErrorNs, kWakeErrorNs})
    {
        elapsed += kPeriodNs + extra;
        sampled += variable.Step(kPeriodNs + extra, kPeriodNs, vblank_ns, 0);
    }
    CHECK(sampled == elapsed);
    // A lower sustained VRR rate must not keep re-locking to the advertised maximum.
    constexpr int kSustainedIntervals = 60;
    const auto slower = kPeriodNs + kWakeErrorNs;
    for (int i = 0; i < kSustainedIntervals; ++i)
    {
        CHECK(variable.Step(slower, kPeriodNs, vblank_ns, 0) == slower);
    }

    CheckQueuedRefreshIntervals(vblank_ns, ntsc_hz);

    // Hardware VSync must never skip idle presents even when next VBlank is within 1.5 ms.
    CHECK(!platform::ShouldSkipIdleForVBlank(true, 0U, true, 500'000));
    CHECK(platform::ShouldSkipIdleForVBlank(false, 0U, true, 500'000));

    // A single bounded transient wake miss (+2.0 ms late, -2.0 ms early on 144 Hz) recovers
    // smoothly without triggering 8-frame settling.
    {
        platform::DisplayCadence transient;
        constexpr std::int64_t kTransientMissNs = 2'000'000;
        const auto s0 = transient.Step(kPeriodNs + kTransientMissNs, kPeriodNs, vblank_ns, 0);
        const auto s1 = transient.Step(kPeriodNs - kTransientMissNs, kPeriodNs, vblank_ns, 0);
        const auto s2 = transient.Step(kPeriodNs + kWakeErrorNs, kPeriodNs, vblank_ns, 0);
        CHECK(s0 == kPeriodNs);
        CHECK(s1 == kPeriodNs);
        CHECK(s2 == kPeriodNs);
    }

    // Two consecutive misses or an unbounded spike (>3.0 ms) must repay phase error and settle.
    {
        platform::DisplayCadence spike;
        constexpr std::int64_t kLargeSpikeNs = 4'000'000;
        const auto s0 = spike.Step(kPeriodNs + kLargeSpikeNs, kPeriodNs, vblank_ns, 0);
        const auto s1 = spike.Step(kPeriodNs + kWakeErrorNs, kPeriodNs, vblank_ns, 0);
        CHECK(s0 == kPeriodNs + kLargeSpikeNs);
        CHECK(s1 == kPeriodNs + kWakeErrorNs);
    }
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
}

void CheckTouchPolling()
{
    using platform::input::TouchControl;
    platform::input::TouchInput touch(true);
    auto& pad = touch.Pad();
    pad.Configure({.size = {1280.0F, 720.0F}, .shortcuts = true});
    pad.SetStickMode(platform::input::TouchStickMode::Analog);
    const auto stick = pad.Layout().Rect(TouchControl::DPad);
    const auto cross = pad.Layout().Rect(TouchControl::Cross).Centre();
    const auto pressed = [&](psx::PadToken token)
    { return pad.State().buttons[static_cast<std::size_t>(token)]; };
    SDL_Event event{};
    const auto dispatch = [&](Uint32 type)
    {
        event.type = type;
        event.tfinger.fingerID = 2U;
        touch.Events().OnEvent(platform::detail::TranslateEvent(&event));
    };

    pad.SetGamepadActive(true);
    pad.TickFade(1.0F);
    CHECK(pad.ExternalInputHidden());
    CHECK(pad.FingerDown(1U, {stick.x1 - 4.0F, stick.Centre().y}));
    CHECK(pad.Shown());
    pad.Latch();
    CHECK(pad.TakeTactilePulse());
    CHECK(pad.FingerDown(2U, cross));
    dispatch(SDL_EVENT_FINGER_CANCELED);
    CHECK_FALSE(pad.TakeTactilePulse());
    CHECK(pressed(psx::PadToken::DpadRight));
    CHECK_FALSE(pressed(psx::PadToken::South));

    CHECK(pad.FingerDown(3U, {stick.x0 + 4.0F, stick.Centre().y}));
    pad.FingerUp(3U);
    CHECK_FALSE(pressed(psx::PadToken::DpadLeft));
    pad.FingerMove(1U, {stick.x0 + 4.0F, stick.Centre().y});
    CHECK(pressed(psx::PadToken::DpadLeft));
    CHECK_FALSE(pressed(psx::PadToken::DpadRight));
    pad.FingerMove(1U, stick.Centre());
    CHECK(pad.State().left_x == 0.0F);
    CHECK_FALSE(pressed(psx::PadToken::DpadLeft));

    CHECK(pad.FingerDown(2U, cross));
    pad.FingerUp(2U);
    CHECK(pressed(psx::PadToken::South));
    pad.Latch();
    CHECK_FALSE(pressed(psx::PadToken::South));
    CHECK(pad.FingerDown(2U, cross));
    pad.Latch();
    pad.FingerUp(2U);
    CHECK_FALSE(pressed(psx::PadToken::South));

    for (const auto type : {SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WILL_ENTER_BACKGROUND,
                            SDL_EVENT_DID_ENTER_BACKGROUND})
    {
        CHECK(pad.FingerDown(2U, cross));
        touch.Back();
        dispatch(type);
        if (type != SDL_EVENT_WINDOW_FOCUS_LOST)
        {
            CHECK(platform::detail::TranslateEvent(&event).type ==
                  platform::HostEventType::WillEnterBackground);
        }
        CHECK_FALSE(pressed(psx::PadToken::South));
        CHECK_FALSE(touch.TakeBack());
        CHECK_FALSE(pad.TakeTactilePulse());
    }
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
    CHECK((core::hash::Fnv1a64(std::span<const std::uint8_t>{}) == kEmptyFnv &&
           core::hash::Fnv1a64(kFoobar) == kFoobarFnv));

    std::array<std::uint8_t, 16> ram{};
    std::array<std::uint8_t, 8> scratch{};
    std::array<std::uint8_t, 16> vram{};
    std::array<std::uint8_t, 16> spu{};
    std::array<std::int16_t, 4> pcm{100, -200, 300, -400};
    const runtime::VBlankDigests base =
        runtime::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    const runtime::VBlankDigests empty = runtime::ComputeVBlankDigests(0U, {}, {}, {}, {}, {});
    CHECK((base.ram != 0ULL && empty.ram == 0ULL &&
           empty.audio_pcm == core::hash::kFnv1a64OffsetBasis));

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
    stereo = dry;
    stereo.back() = peak;
    filter.Apply(std::span<Sample>(stereo), 0);
    CHECK(stereo[kSamples - 2U] == -level);
    CHECK(stereo.back() == peak);
    apply(0);
    CHECK(stereo == dry);
}

void CheckDeviceLifecycle()
{
    const auto initial_gamepad = SDL_WasInit(SDL_INIT_GAMEPAD);
    auto pads = platform::input::CreateGamepadPool();
    CHECK(pads->OpenConnected());
    CHECK(pads->OpenConnected());
    auto second = platform::input::CreateGamepadPool();
    CHECK(second->OpenConnected());
    pads->Close();
    CHECK(SDL_WasInit(SDL_INIT_GAMEPAD) != 0U);

    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const auto id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id != 0U);
    pads->SetEventDriven(true);
    CHECK(pads->Add(id).value != nullptr);
    psx::PadDeviceState state{};
    CHECK(pads->Sample(state) == 1);
    {
        auto input = runtime::CreateHostInput();
        input->Install({});
        const auto dispatch = [&](SDL_EventType type)
        {
            SDL_Event event{};
            event.type = type;
            event.gdevice.which = id;
            input->EventListener()->OnEvent({.native = &event});
        };
        SDL_Joystick* stick = SDL_GetJoystickFromID(id);
        const auto hold = [&](bool down)
        {
            CHECK(SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, down));
            SDL_UpdateJoysticks();
            platform::PollHostEvents();
            return input->PollRouter().game_pad;
        };
        CHECK(hold(true) != 0U);
        dispatch(SDL_EVENT_WINDOW_FOCUS_LOST);
        CHECK(input->PollRouter().game_pad == 0U);
        dispatch(SDL_EVENT_WINDOW_FOCUS_GAINED);
        CHECK(input->PollRouter().game_pad == 0U);
        CHECK(hold(false) == 0U);
        CHECK(hold(true) != 0U);

        // A reconnect in the same event batch must open the replacement after removal.
        dispatch(SDL_EVENT_GAMEPAD_REMOVED);
        dispatch(SDL_EVENT_GAMEPAD_ADDED);
        CHECK(input->PollRouter().game_pad == 0U);
        CHECK(input->ConnectedGamepadCount() == 1);
        CHECK(hold(false) == 0U);
        CHECK(hold(true) != 0U);
    }
    CHECK(SDL_DetachVirtualJoystick(id));
    // The device can disappear before the queued removal is dispatched.
    CHECK(pads->Sample(state) == 0);
    CHECK(pads->Remove(id));
    CHECK(!pads->HasID(id));

    SDL_Event restored{};
    restored.type = SDL_EVENT_WINDOW_RESTORED;
    CHECK(SDL_PushEvent(&restored));
    platform::PollHostEvents();
    for (const auto consumer :
         {platform::TimingResetConsumer::Pacer, platform::TimingResetConsumer::GPU})
    {
        CHECK(platform::ConsumeHostTimingReset(consumer));
        CHECK(!platform::ConsumeHostTimingReset(consumer));
    }
    second.reset();
    CHECK(SDL_WasInit(SDL_INIT_GAMEPAD) == initial_gamepad);
}

void CheckAudioLifecycle()
{
    const auto event = [](std::uint32_t type)
    {
        SDL_Event app_event{};
        app_event.type = type;
        CHECK(SDL_PushEvent(&app_event));
    };
    const auto initial_audio = SDL_WasInit(SDL_INIT_AUDIO);
    platform::audio::AudioOut output;
    output.SetOutputMuted(true);
    CHECK(output.Open());
    output.SetOutputMuted(false);
    CHECK(output.Stats().hardware_period_ms > 0.0F);

    event(SDL_EVENT_WILL_ENTER_BACKGROUND);
    output.SetPaused(true);
    event(SDL_EVENT_DID_ENTER_FOREGROUND);
    CHECK(output.IsPaused());

    event(SDL_EVENT_DID_ENTER_BACKGROUND);
    output.SetPaused(false);
    CHECK(output.IsPaused());
    event(SDL_EVENT_DID_ENTER_FOREGROUND);
    CHECK(!output.IsPaused());
    output.Close();
    CHECK(SDL_WasInit(SDL_INIT_AUDIO) == initial_audio);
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
    CHECK(Parse({"bof3", "--hot-reload"}).hot_reload);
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
    CHECK(Parse({"bof3", "--offscreen", "--shot-present", "1280x720"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--headless", "--offscreen", "--shot-present", "1280x720"})
               .parse_error.empty());
    for (const char* size : {"0x480", "640x0", "-1x3", "4097x1", "1x4097", "x", "32", "1x2x3",
                             "640x480px", "999999999999x1"})
    {
        CHECK(!Parse({"bof3", "--shot", "1", "--shot-present", size}).parse_error.empty());
    }
}

void CheckFriendlyCliFlagsAndHelp()
{
    const Options player = Parse({"bof3",         "--disc",       "/games/bof3.cue",
                                  "--save-dir",   "/tmp/saves",   "--preset",
                                  "steam-deck",   "--widescreen", "21:9",
                                  "--difficulty", "challenge",    "--dragon-tier",
                                  "12",           "--fps",        "144",
                                  "--vsync",      "adaptive",     "--scale",
                                  "3x",           "--mute"});
    CHECK(player.parse_error.empty());
    CHECK(player.disc == "/games/bof3.cue");
    CHECK(player.save_dir == "/tmp/saves");
    CHECK(player.internal_res == 3U);
    CHECK(player.internal_res_given);
    CHECK(player.mute_audio);
    CHECK(player.frame_limit_override == 144);

    Settings s{};
    std::string err;
    CHECK(ApplyCliSettingOverrides(player, s, &err));
    CHECK(s.widescreen_mode == static_cast<int>(WidescreenMode::Aspect21x9));
    CHECK(s.internal_res == 3U);
    CHECK(s.frame_limit == core::clock::kFrameLimitFps144);
    CHECK(s.vsync_mode == platform::gfx::kVsyncAuto);
    CHECK(s.cheats.world_tier == 12);
    CHECK(s.mute_output);

    const Options fps165 = Parse({"bof3", "--fps", "165", "--vsync", "mailbox", "--scale", "auto"});
    CHECK(fps165.parse_error.empty());
    CHECK(fps165.frame_limit_override == 165);
    CHECK(fps165.internal_res == 0U);
    CHECK(fps165.internal_res_given);
    Settings s2{};
    CHECK(ApplyCliSettingOverrides(fps165, s2, &err));
    CHECK(s2.vsync_mode == platform::gfx::kVsyncOff);
    CHECK(s2.internal_res == 0U);

    // VictoryInputGuard & TurboConfirm follow multi-bit and remapped Confirm masks, ignoring stray
    // buttons.
    {
        constexpr std::uint16_t kCross = 0x4000U;
        constexpr std::uint16_t kCircle = 0x2000U;
        constexpr std::uint16_t kL2 = 0x0100U;
        constexpr std::uint16_t kR2 = 0x0200U;
        constexpr std::uint16_t kUp = 0x0010U;
        constexpr std::uint16_t kRetailConfirm = kCross | kL2 | kR2;
        VictoryInputGuard guard{};
        // Entering EXP wait (0, 2) while Confirm is still held from battle must mask until release.
        CHECK(guard.Apply(kCross, true, 0, 2, kRetailConfirm) == 0U);
        CHECK(guard.Apply(kL2, true, 0, 2, kRetailConfirm) == 0U);
        // Releasing Confirm rearms; stray D-pad hold on static wait panel is still masked.
        CHECK(guard.Apply(kUp, true, 0, 2, kRetailConfirm) == 0U);
        CHECK(guard.Apply(kUp, true, 0, 2, kRetailConfirm) == 0U);
        // Any button in the multi-bit Confirm action mask advances EXP panel.
        CHECK(guard.Apply(kR2, true, 0, 2, kRetailConfirm) == kR2);
        // Transitioning into Zenny/Loot wait (2, 1) with Confirm remapped to Circle:
        // unmapped Cross is ignored, while a fresh Circle press advances.
        CHECK(guard.Apply(kCircle, true, 2, 1, kCircle) == 0U);
        CHECK(guard.Apply(kCross, true, 2, 1, kCircle) == 0U);
        CHECK(guard.Apply(kCircle, true, 2, 1, kCircle) == kCircle);
        // Outside victory, inputs pass straight through unmodified.
        CHECK(guard.Apply(kUp | kCross, false, 0, 0, kCircle) == (kUp | kCross));

        TurboConfirm turbo{};
        for (std::int64_t f = 1; f <= 20; ++f)
        {
            const std::uint16_t out = turbo.Apply(kCircle | kUp, true, f, kCircle);
            CHECK((out & kUp) == kUp);
        }
        // Unmapped Cross must not be pulsed when Confirm is remapped to Circle.
        turbo.Reset();
        for (std::int64_t f = 1; f <= 20; ++f)
        {
            CHECK(turbo.Apply(kCross, true, f, kCircle) == kCross);
        }
    }

    const Options uncapped =
        Parse({"bof3", "--fps", "uncapped", "--preset", "modern-hd", "--widescreen", "32:9",
               "--difficulty", "overdrive", "--vanilla", "--save-dir", "/tmp/vanilla-saves"});
    CHECK(uncapped.parse_error.empty());
    CHECK(uncapped.vanilla);
    CHECK(uncapped.save_dir == "/tmp/vanilla-saves");
    CHECK(uncapped.frame_limit_override == core::clock::kFrameLimitUnlimited);
    Settings s3{};
    CHECK(ApplyCliSettingOverrides(uncapped, s3, &err));
    CHECK(s3.frame_limit == core::clock::kFrameLimitUnlimited);
    CHECK(s3.widescreen_mode == static_cast<int>(WidescreenMode::Aspect32x9));

    CHECK(psx::ResolveSaveDir("/tmp/cfg", true, "/tmp/cli-saves") == "/tmp/cli-saves");

    const Options dev = Parse({"bof3", "--shader-dir", "/tmp/sh", "--update-dir", "/tmp/upd",
                               "--replay-config-dir", "/tmp/rcfg", "--trace-file", "/tmp/tr.tsv",
                               "--frametime-log", "/tmp/ft.csv", "--gpu-debug"});
    CHECK(dev.parse_error.empty());
    CHECK(dev.shader_dir == "/tmp/sh");
    CHECK(dev.update_dir == "/tmp/upd");
    CHECK(dev.replay_config_dir == "/tmp/rcfg");
    CHECK(dev.trace_file == "/tmp/tr.tsv");
    CHECK(dev.frametime_log == "/tmp/ft.csv");
    CHECK(dev.gpu_debug);

    platform::SetUpdateDirOverride("/tmp/bof3-cli-upd-test");
    const auto update_roots = platform::UpdateTempRootCandidates("/tmp/data");
    CHECK(!update_roots.empty());
    CHECK(update_roots.front().filename() == "bof3-cli-upd-test");
    platform::SetUpdateDirOverride({});

    CHECK(!Parse({"bof3", "--widescreen", "4:3"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--preset", "ultra"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--difficulty", "impossible"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--dragon-tier", "-1"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--dragon-tier", "21"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--fps", "75"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--vsync", "triple"}).parse_error.empty());
    CHECK(!Parse({"bof3", "--scale", "5x"}).parse_error.empty());

    const runtime::Game test_game{
        .title = "Breath of Fire III",
        .region = "USA",
        .config_name = "bof3",
    };
    const std::string help_default = HelpText(false, test_game, "bof3-enhanced");
    const std::string help_all = HelpText(true, test_game, "bof3-enhanced");
    for (const char* flag : {"--disc", "--save-dir", "--widescreen", "--preset", "--difficulty",
                             "--dragon-tier", "--fps", "--vsync", "--scale", "--mute"})
    {
        CHECK(help_default.find(flag) != std::string::npos);
        CHECK(help_all.find(flag) != std::string::npos);
    }
    for (const char* flag : {"--shader-dir", "--update-dir", "--replay-config-dir", "--trace-file",
                             "--frametime-log", "--gpu-debug"})
    {
        CHECK(help_default.find(flag) == std::string::npos);
        CHECK(help_all.find(flag) != std::string::npos);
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

#ifdef ENHANCED_WITH_SIM
void CheckAreaPreviewSetup()
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto file =
        fs::temp_directory_path() / ("bof3-preview-" + std::to_string(stamp) + ".toml");
    runtime::SimSetup setup;
    std::string error;
    const auto load = [&](std::string_view text)
    {
        std::ofstream(file) << text;
        return runtime::LoadSimSetupTOML(file, setup, error);
    };
    CHECK(load("preview_bmagic = 111"));
    CHECK((setup.Active() && setup.preview_bmagic == 111 && setup.preview_ability == -1));
    CHECK_FALSE(load("preview_bmagic = 0"));
    CHECK(load("preview_aura = 0"));
    CHECK((setup.Active() && setup.preview_aura == 0 && setup.preview_ability == -1));
    CHECK_FALSE(load("preview_aura = -1"));
    CHECK_FALSE(load("preview_aura = 5\npreview_ability = 120"));
    CHECK(load("preview_ability = 227"));
    CHECK((setup.Active() && setup.preview_ability == 227 && setup.magic == -1));
    CHECK_FALSE(load("preview_ability = 0"));
    CHECK_FALSE(load("preview_ability = 1.0"));
    CHECK_FALSE(load("preview_ability = 1\nmagic = 2"));
    CHECK(load("preview_area = 0"));
    CHECK((setup.Active() && setup.preview_area == 0 && setup.area == -1));
    CHECK_FALSE(load("preview_area = -1"));
    CHECK_FALSE(load("preview_area = 1.0"));
    CHECK(load("preview_room = 1"));
    CHECK((setup.Active() && setup.preview_room == 1 && setup.preview_area == -1));
    CHECK(load("preview_room = 12"));
    CHECK((setup.Active() && setup.preview_room == 12 && !setup.verify_preview));
    CHECK_FALSE(load("preview_room = 0"));
    CHECK_FALSE(load("preview_room = 13"));
    CHECK_FALSE(load("preview_room = 1.0"));
    CHECK_FALSE(load("preview_room = 1\npreview_area = 190"));
    CHECK_FALSE(load("preview_encounter = 0"));
    CHECK(load("preview_encounter = 1"));
    CHECK((setup.Active() && setup.preview_encounter == 1 && setup.preview_area == -1));
    CHECK_FALSE(load("preview_area = 30\narea = 8"));
    CHECK(load("check_area = 0"));
    CHECK((setup.verify_preview && setup.preview_area == 0));
    CHECK(load("check_encounter = 55"));
    CHECK((setup.verify_preview && setup.preview_encounter == 55));
    CHECK_FALSE(load("preview_area = 5\ncheck_area = 5"));
    CHECK_FALSE(setup.Active());
    CHECK(load("area = 8\narea_x = 14"));
    CHECK((setup.area == 8 && setup.area_x == 14 && setup.preview_area == -1));
    fs::remove(file);
}
#endif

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
    CheckLog();
    CheckSaveStateSlotsAndRewind();
#ifdef ENHANCED_WITH_SIM
    CheckAreaPreviewSetup();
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
    CheckTouchPolling();
    CheckInputStepSummary();
    CheckDigestLogAndFnv();
    CheckLargeManifestCompare();
    CheckTurboConfirmAndClamp();
    CheckPresentLayout();
    CheckFeatureRegistryLifecycle();
    CheckFeatureRegistryRollback();
    CheckDigestLogStartFailure();
    CheckFeatureBehaviors();
    CheckGameplayPresets();
    CheckDeviceLifecycle();
    CheckAudioLifecycle();
    CheckAudioLowPass();
    CheckTone<float>(1.0F);
    CheckTone<std::int16_t>(std::numeric_limits<std::int16_t>::max());
    CheckDynamicChoices();
    CheckHardenedCliValidation();
    CheckFriendlyCliFlagsAndHelp();
    CheckHardenedSettingsBounds();
}

void CheckUIFontSettingsRoundTrip()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-uifont-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "ui-font.toml";

    Settings defaults{};
    CHECK(defaults.ui_font == kModernUIFont);
    for (const auto preset :
         {LookPreset::Enhanced, LookPreset::Smooth, LookPreset::SteamDeck, LookPreset::ModernHd})
    {
        Settings look{};
        ApplyLookPreset(look, static_cast<int>(LookPreset::Vanilla));
        CHECK(look.ui_font == kClassicUIFont);
        ApplyLookPreset(look, static_cast<int>(preset));
        CHECK(look.ui_font == kModernUIFont);
    }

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
    CHECK(ReadSettings(file).ui_font == kModernUIFont);

    Settings invalid{};
    CHECK(!ApplySettingAssignment(invalid, "video.ui_font=bogus"));
    CHECK(invalid.ui_font == kModernUIFont);
    fs::remove_all(folder);
}

void CheckModernUIOptionsRoundTrip()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-uiopts-" + std::to_string(stamp));
    fs::create_directories(folder);
    const fs::path file = folder / "ui-opts.toml";

    Settings defaults{};
    CHECK(defaults.motion_feel == kUIMotionCrisp);

    constexpr std::array<std::pair<std::string_view, int>, 3> kMotions = {{
        {"instant", kUIMotionInstant},
        {"crisp", kUIMotionCrisp},
        {"fluid", kUIMotionFluid},
    }};
    for (const auto& [name, value] : kMotions)
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, std::format("ui.motion_feel={}", name)));
        CHECK(s.motion_feel == value);
        CHECK(SaveSettings(file, s));
        CHECK(ReadSettings(file).motion_feel == value);
    }

    // Legacy layout_style / theme_style keys in older settings.toml files are silently ignored.
    std::ofstream(file) << "schema_version = 1\n[display.hud]\n"
                        << "layout_style = \"classic\"\n"
                        << "theme_style = \"midnight_slate\"\n"
                        << "motion_feel = \"invalid\"\n";
    const Settings fallback = ReadSettings(file);
    CHECK(fallback.motion_feel == kUIMotionCrisp);

    Settings invalid{};
    CHECK(!ApplySettingAssignment(invalid, "ui.layout_style=bogus"));
    CHECK(!ApplySettingAssignment(invalid, "ui.theme_style=bogus"));
    CHECK(!ApplySettingAssignment(invalid, "ui.motion_feel=bogus"));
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
    CHECK(defaults.ui_scale_x_percent == kDefaultUIScalePercent);
    CHECK(defaults.ui_scale_y_percent == kDefaultUIScalePercent);
    CHECK(defaults.ui_font_scale_percent == kDefaultUIScalePercent);
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 125\n";
    const Settings migrated = ReadSettings(file);
    CHECK(migrated.ui_scale_percent == 125);
    CHECK(migrated.ui_scale_x_percent == 125);
    CHECK(migrated.ui_scale_y_percent == 125);
    CHECK(migrated.ui_font_scale_percent == 125);
    Settings scaled{};
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale_x=120"));
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale_y=90"));
    CHECK(ApplySettingAssignment(scaled, "video.ui_font_scale=135"));
    CHECK(SaveSettings(file, scaled));
    const Settings reloaded = ReadSettings(file);
    CHECK(reloaded.ui_scale_x_percent == 120);
    CHECK(reloaded.ui_scale_y_percent == 90);
    CHECK(reloaded.ui_font_scale_percent == 135);
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 50\n";
    CHECK(ReadSettings(file).ui_scale_percent == kDefaultUIScalePercent);
    CHECK(fs::exists(fs::path(file.string() + ".bak")));
    std::ofstream(file) << "schema_version = 1\n[display.hud]\nui_scale = 300\n";
    CHECK(ReadSettings(file).ui_scale_percent == kDefaultUIScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale=50"));
    CHECK(scaled.ui_scale_percent == kMinUIScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale=300"));
    CHECK(scaled.ui_scale_percent == kMaxUIScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale_x=25"));
    CHECK(scaled.ui_scale_x_percent == kHardMinUIAxisScalePercent);
    CHECK(ApplySettingAssignment(scaled, "video.ui_scale_y=250"));
    CHECK(scaled.ui_scale_y_percent == kHardMaxUIAxisScalePercent);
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

void CheckResidentImageID()
{
    runtime::Machine::SetResidentImagePath({});
    const std::uint64_t base_id = runtime::Machine::ResidentImageID();
    CHECK(base_id != 0U);
    CHECK(runtime::Machine::ResidentImageID() == base_id);
#if CORE_PLATFORM_LINUX
    const core::os::ProcessBinaryInfo bin_info = core::os::ReadProcessBinaryInfo();
    CHECK(bin_info.supported);
    CHECK(!bin_info.build_id.empty());
    CHECK(core::os::ReadBinaryBuildID(core::os::MainExecutablePath()) == bin_info.build_id);
#endif
    runtime::Machine::SetResidentImagePath("/nonexistent/bof3_missing_module.so");
    CHECK(runtime::Machine::ResidentImageID() == 0U);
    runtime::Machine::SetResidentImagePath({});
    CHECK(runtime::Machine::ResidentImageID() == base_id);
}

extern "C" void PsxBackend_WaitEventVoid(std::int32_t event);

void CheckPsyqVectorNormalAndWaitEvent()
{
    VECTOR in{300, 400, 0, 0};
    VECTOR out{};
    const std::int32_t sq = VectorNormal(&in, &out);
    CHECK(sq == 250000);
    CHECK(out.vx > 2400);
    CHECK(out.vx < 2520);
    CHECK(out.vy > 3200);
    CHECK(out.vy < 3340);
    CHECK(out.vz == 0);

    // Aliased in-place call matching Area_InitShardSprite and area103_13.
    VECTOR aliased{300, 400, 0, 0};
    const std::int32_t aliased_sq = VectorNormal(&aliased, &aliased);
    CHECK(aliased_sq == sq);
    CHECK(aliased.vx == out.vx);
    CHECK(aliased.vy == out.vy);
    CHECK(aliased.vz == out.vz);

    // Verify void-returning WaitEvent trampoline links cleanly for libspu s_crwa.c.
    CHECK(reinterpret_cast<const void*>(&PsxBackend_WaitEventVoid) != nullptr);
}

int RunEngineTest()
{
    TestProgramImages();
    TestOptions();
    CheckUIFontSettingsRoundTrip();
    CheckModernUIOptionsRoundTrip();
    CheckUIScaleSettingsRoundTrip();
    CheckEmiRegistryOverrides();
    CheckResidentImageID();
    CheckPsyqVectorNormalAndWaitEvent();
    return 0;
}

} // namespace runtime::test

TEST_CASE("engine_test: settings, cli, scaling, features, and input hotplug")
{
    CHECK(runtime::test::RunEngineTest() == 0);
}
