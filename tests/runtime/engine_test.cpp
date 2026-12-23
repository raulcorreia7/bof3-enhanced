#include "app/enhanced/session.h"
#include "console/bus/address_space.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"
#include "console/pad_bits.h"
#include "console/snapshot.h"

#include "base/build_info.h"
#include "base/clock.h"
#include "base/fs.h"
#include "base/hash.h"
#include "base/log.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/worker.h"
#include "features/cheats/cheats.h"
#include "features/registry.h"
#include "features/rewind/rewind.h"
#include "platform/audio/audio_out.h"
#include "platform/video/null_video.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/gameplay.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
#include "runtime/scaling_math.h"
#include "ui/screens/overlay.h"
#ifdef ENHANCED_WITH_SIM
  #include "runtime/sim_setup.h"
#endif

#include "engine/feature_flags.h"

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
#include <memory>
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

#define CHECK(expr) ::runtime::test::Check((expr), #expr, __FILE__, __LINE__)

namespace runtime::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}
} // namespace

void TestProgramImages();
void TestOptions();
int RunInputHotplugTest();

namespace
{
constexpr std::uint32_t kWindow = 0x80100000U;
constexpr std::uint32_t kBossHookAddr = 0x800C18FCU;
constexpr std::uint32_t kFunctionSize = 16;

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
constexpr std::uint32_t kTable = 0x80120000U;
constexpr std::uint32_t kCodeSize = 2 * kFunctionSize;
constexpr std::uint32_t kFirstWordA = 0x0000000AU;
constexpr std::uint32_t kFirstWordB = 0x0000000BU;
constexpr std::uint32_t kAssetWord = 0x0000000CU;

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
    CHECK(registry.Named("b") == &images[1] && registry.Named("c") == nullptr);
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
    CHECK(pointer == second && CallSlot(s_slot_second) == 2);
}

void CheckReplacement(runtime::OverlayRegistry& registry,
                      std::span<const runtime::ProgramImage> images)
{
    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(images[0]));

    registry.ForgetOverlapping(kWindow + kCodeSize - 1, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(images[0]));
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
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
    CHECK(!registry.IsInstalled(images[0]) && !registry.IsInstalled(images[1]));
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
}

void CheckSnapshotGuardsAndRestore(runtime::OverlayRegistry& registry,
                                   std::span<const runtime::ProgramImage> images)
{
    CHECK(registry.CanSnapshot());
    CHECK(registry.ImageIndex(images[0]) == 0U);
    CHECK(registry.ImageIndex(images[1]) == 1U);

    registry.SetActiveExecImage(0U);
    CHECK(!registry.CanSnapshot() && registry.ActiveExecImage() == 0U);
    const std::vector<std::uint8_t> exec_chunk = registry.SerializeImagesChunk();
    std::vector<runtime::OverlayRegistry::InstalledImageRecord> parsed;
    CHECK(!registry.ValidateImagesChunk(exec_chunk, parsed));
    registry.SetActiveExecImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.SetPendingTransferImage(1U);
    CHECK(!registry.CanSnapshot() && registry.PendingTransferImage() == 1U);
    registry.SetPendingTransferImage(std::nullopt);
    CHECK(registry.CanSnapshot());

    registry.Activate(images[0]);
    const std::vector<std::uint8_t> valid_chunk = registry.SerializeImagesChunk();
    CHECK(registry.ValidateImagesChunk(valid_chunk, parsed));
    CHECK(parsed.size() == 1U && parsed[0].index == 0U && parsed[0].first_word == kFirstWordA);

    registry.ForgetAll();
    CHECK(registry.Installed().empty() && s_slot_first == nullptr && s_slot_second == nullptr);
    registry.RestoreInstalledImages(parsed);
    CHECK(registry.IsInstalled(images[0]) && CallSlot(s_slot_first) == 1 &&
          CallSlot(s_slot_second) == 2);
    registry.ForgetAll();
    CHECK(s_slot_first == nullptr && s_slot_second == nullptr);
}

void CheckUnboundAbort()
{
#ifndef _WIN32
    std::array<int, 2> fds{-1, -1};
    CHECK(::pipe(fds.data()) == 0);
    const pid_t child = ::fork();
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
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT); // NOLINT(misc-include-cleaner)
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

runtime::ProgramImage MakeBossImage(const char* name, std::span<const runtime::ImageFunction> fns,
                                    std::uint32_t addr, std::uint32_t word)
{
    return runtime::ProgramImage{name, "", fns, {}, {}, addr, word, addr, addr + kCodeSize};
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

void CheckOptionHelp()
{
    const runtime::Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00001",
        .region = "USA",
        .boot_exe = "SLUS_000.01",
        .config_name = "bof3",
    };
    const std::string plain = HelpText(false, test_game);
    CHECK(plain.starts_with("Usage: bof3 [options] [DISC]") &&
          plain.find("--headless") == std::string::npos);
    CHECK(plain.find("--build-info") != std::string::npos);
    const std::string full = HelpText(true, test_game, "bof3-enhanced");
    CHECK(full.find("--headless") != std::string::npos);
    CHECK(full.find("bof3-enhanced ~/games/bof3-files") != std::string::npos);
    CHECK(Parse({"bof3", "-h"}).help && Parse({"bof3", "--help-all"}).help_all);

    const BuildInfo& build = GetBuildInfo();
    const std::string version = VersionText("bof3-enhanced");
    CHECK(version.starts_with(std::format("bof3-enhanced {} (", build.version)));
    CHECK(version.find(build.git_commit) != std::string::npos);
    CHECK(version.find(build.build_type) != std::string::npos);
    const std::string info = BuildInfoText("bof3-enhanced");
    CHECK(info.find(build.git_commit_full) != std::string::npos);
    CHECK(info.find(build.build_type) != std::string::npos);
    CHECK(info.find(build.compiler) != std::string::npos);
    CHECK(info.find(build.target) != std::string::npos);
}

void CheckBasicOptions()
{
    const Options cue = Parse({"bof3", "/discs/Breath of Fire III (USA).cue"});
    CHECK(cue.disc == "/discs/Breath of Fire III (USA).cue");

    const Options flags = Parse({"bof3", "--disc", "/tree", "--config", "/cfg/bof3.toml",
                                 "--list-missing", "--dump-vram", "90", "out.ppm", "--load-only"});
    CHECK(flags.disc == "/tree" && flags.config == "/cfg/bof3.toml");
    CHECK(flags.list_missing && flags.load_only);
    CHECK(flags.dump_at.size() == 1 && flags.dump_at[0].offset == 90 &&
          flags.dump_path == "out.ppm");
    CHECK(flags.internal_res == 1 && !flags.internal_res_given);

    const Options scaled = Parse({"bof3", "--internal-res", "4", "--dump-vram", "90", "out.ppm"});
    CHECK(scaled.internal_res == 4 && scaled.internal_res_given);
    CHECK(Parse({"bof3", "--seed", "7"}).soak_seed == 7);

    const std::string temp_dir = fs::temp_directory_path().string();
    CHECK(Parse({"bof3", temp_dir}).disc == temp_dir);

    const Options quiet = Parse({"bof3", "-q", "-q", "--log-level", "debug", "--log-channel",
                                 "cd=debug,spu=off", "--log-file", "/l.log"});
    CHECK(quiet.verbosity == -2 && quiet.log_level == "debug" &&
          quiet.log_channels == "cd=debug,spu=off" && quiet.log_file == "/l.log");
    CHECK(Parse({"bof3", "--verbose", "-v"}).verbosity == 2);

    CHECK(Parse({"bof3", "notes.txt"}).disc == "notes.txt");
    CHECK(Parse({"bof3", "missing/BIN/"}).disc == "missing/BIN/");
    CHECK(Parse({"bof3", "--disc=missing/BIN"}).disc == "missing/BIN");
    CHECK(Parse({"bof3", "--set", "disc.path=missing/BIN"}).disc == "missing/BIN");
    CHECK(!Parse({"bof3", ""}).parse_error.empty());
    CHECK(!Parse({"bof3", "--disc="}).parse_error.empty());
    CHECK(Parse({"bof3", "--renderer=auto"}).renderer == "auto");
    CHECK(Parse({"bof3", "--renderer=vulkan"}).renderer == "vulkan");
    CHECK(Parse({"bof3", "--renderer=opengles"}).renderer == "opengles");
    CHECK(Parse({"bof3", "--renderer=gles"}).renderer == "opengles");
    CHECK(Parse({"bof3", "--renderer=opengl"}).renderer == "opengles");
    CHECK(Parse({"bof3", "--renderer=software"}).renderer == "software");
    CHECK(Parse({"bof3", "--renderer", "vulkan"}).renderer == "vulkan");
    CHECK(!Parse({"bof3", "--renderer=bogus"}).parse_error.empty());
    const Options none = Parse({"bof3"});
    CHECK(none.disc.empty() && none.config.empty() && !none.load_only && none.dump_at.empty() &&
          none.internal_res == 0 && none.soak_seed == 0 && none.renderer.empty());
}

void CheckObserveOptions()
{
    const Options observed =
        Parse({"bof3", "--headless", "--seed", "3", "--frames", "600", "--until",
               "image:emi/title/game/01", "--shot", "10,image:emi/title/game/01+20", "--vram-dump",
               "--fast-cd-load", "--vanilla"});
    CHECK(observed.headless && observed.soak_seed == 3 && observed.frames == 600);
    CHECK(observed.until_image == "emi/title/game/01" && observed.vram_dump && observed.vanilla);
    CHECK(observed.fast_cd_load);
    CHECK(!observed.shot_present);
    const Options presented = Parse({"bof3", "--headless", "--shot-present=1920x1080", "--shot",
                                     "60,120", "--internal-res", "4"});
    CHECK(presented.parse_error.empty() && presented.shots.size() == 2 &&
          presented.internal_res == 4 && presented.shot_present &&
          presented.shot_present->width == 1920 && presented.shot_present->height == 1080);
    CHECK(Parse({"bof3", "--shot", "1", "--shot-present", "1x4096"}).parse_error.empty());
    CHECK(observed.shots.size() == 2 && observed.shots[0].event.empty() &&
          observed.shots[0].offset == 10 && observed.shots[1].event == "image:emi/title/game/01" &&
          observed.shots[1].offset == 20 && observed.internal_res == 1);
    CHECK(observed.out_dir == "build/observe/run" &&
          observed.report == "build/observe/run/report.json");
    CHECK(Parse({"bof3", "--mute-audio"}).mute_audio);
    CHECK(Parse({"bof3", "--mute-audio=false"}).mute_audio == false);
    const Options sim = Parse({"bof3", "--load-snapshot", "a.bin", "--save-snapshot", "b.bin",
                               "--sim-setup", "case.toml"});
    CHECK(sim.load_snapshot == "a.bin" && sim.save_snapshot == "b.bin" &&
          sim.sim_setup == "case.toml");
    CHECK(!Parse({"bof3"}).fast_cd_load);
}

void CheckSwitchErrorsAndSaveFlags()
{
    CHECK(Parse({"bof3", "-V"}).version && Parse({"bof3", "--version"}).version);
    CHECK(Parse({"bof3", "--build-info"}).build_info);
    CHECK(Parse({"bof3", "--internal-res=4"}).internal_res == 4);
    CHECK(Parse({"bof3", "--fullscreen"}).fullscreen_override == true);
    CHECK(Parse({"bof3", "--windowed"}).fullscreen_override == false);

    const Options save_opt =
        Parse({"bof3", "--save-export", "c.mcr", "out.toml", "--slot", "2", "--format", "json"});
    CHECK(save_opt.save_cmd == "export" && save_opt.save_mcr == "c.mcr" &&
          save_opt.save_io == "out.toml" && save_opt.save_slot == 2 &&
          save_opt.save_format == "json");

    const Options typo = Parse({"bof3", "--headles"});
    CHECK(typo.parse_error.find("--headless") != std::string::npos);
    CHECK(!Parse({"bof3", "--definitely-not-a-switch"}).parse_error.empty());
}

void CheckCommandLine()
{
    CheckOptionHelp();
    CheckBasicOptions();
    CheckObserveOptions();
    CheckSwitchErrorsAndSaveFlags();
}

void CheckExtendedSettingsAndRebinds(const fs::path& file, const Settings& base, Keybindings& kept)
{
    Settings fast_cd = base;
    fast_cd.fast_cd_load = true;
    CHECK(EffectiveFastCdLoad(Options{}, fast_cd));
    CHECK(!EffectiveFastCdLoad(Options{}, base));
    CHECK(EffectiveFastCdLoad(Parse({"bof3", "--fast-cd-load"}), base));

    kept.keys[static_cast<std::size_t>(InputAction::FastForward)] = {"LShift"};
    kept.pad[static_cast<std::size_t>(InputAction::QuickSave)] = {"guide+north"};
    kept.sticks.left_deadzone = 0.30F;
    CHECK(SaveKeybindingsFile(file, kept));
    Keybindings reloaded_kb;
    std::string error;
    CHECK(LoadKeybindingsFile(file, reloaded_kb, error));
    CHECK(reloaded_kb.keys[static_cast<std::size_t>(InputAction::FastForward)] ==
          std::vector<std::string>{"LShift"});
    CHECK(reloaded_kb.pad[static_cast<std::size_t>(InputAction::QuickSave)] ==
          std::vector<std::string>{"guide+north"});
    CHECK(std::abs(reloaded_kb.sticks.left_deadzone - 0.30F) < 0.01F);
    Keybindings reloaded_again;
    CHECK(LoadKeybindingsFile(file, reloaded_again, error));
    CHECK(reloaded_kb == reloaded_again);
    reloaded_again.keys[static_cast<std::size_t>(InputAction::FastForward)][0] = "RShift";
    CHECK(reloaded_kb != reloaded_again);
    CHECK(ReadSettings(file).disc == "/discs/updated");
}

int NonDefaultChoice(const SettingSpec& spec)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.value != spec.default_int)
        {
            return opt.value;
        }
    }
    return spec.default_int;
}

void MutateSettingToNonDefault(const SettingSpec& spec, Settings& mutated)
{
    if (spec.type == SettingType::Bool)
    {
        spec.set_bool(mutated, !spec.default_bool);
    }
    else if (spec.type == SettingType::Choice)
    {
        spec.set_int(mutated, NonDefaultChoice(spec));
    }
    else if (spec.type == SettingType::IntRange)
    {
        const int alt =
            spec.default_int == spec.int_max ? spec.int_min : spec.default_int + spec.int_step;
        spec.set_int(mutated, alt);
    }
    else if (spec.type == SettingType::FloatRange)
    {
        spec.set_float(mutated, spec.default_float > 0.5F ? 0.35F : 0.75F);
    }
    else if (spec.type == SettingType::String && spec.set_string != nullptr)
    {
        spec.set_string(mutated, "test-device");
    }
    else if (spec.type == SettingType::StringList && spec.set_string_list != nullptr)
    {
        spec.set_string_list(mutated, {"https://example.org/catalog.toml"});
    }
}

void CheckSettingMatches(const SettingSpec& spec, const Settings& actual, const Settings& expected)
{
    if (spec.type == SettingType::Bool)
    {
        CHECK(spec.get_bool(actual) == spec.get_bool(expected));
    }
    else if (spec.type == SettingType::Choice || spec.type == SettingType::IntRange)
    {
        CHECK(spec.get_int(actual) == spec.get_int(expected));
    }
    else if (spec.type == SettingType::FloatRange)
    {
        CHECK(std::abs(spec.get_float(actual) - spec.get_float(expected)) < 0.01F);
    }
    else if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(actual) == spec.get_string(expected));
    }
    else if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        CHECK(spec.get_string_list(actual) == spec.get_string_list(expected));
    }
}

int ExpectedVanillaInt(const SettingSpec& spec) noexcept
{
    if (spec.id == "video.internal_res")
    {
        return 1;
    }
    if (spec.id == "video.aspect")
    {
        return 4;
    }
    if (spec.id == "video.texture_policy")
    {
        return 0;
    }
    if (spec.id == "display.battle_occlusion_reveal")
    {
        return 0;
    }
    if (spec.id == "cheats.field_step_regen" || spec.id == "cheats.field_step_regen_percent")
    {
        return 0;
    }
    return spec.default_int;
}

void CheckSingleVanillaSetting(const SettingSpec& spec, const Settings& vanilla_check)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        CHECK(!spec.get_bool(vanilla_check));
        return;
    }
    if ((spec.type == SettingType::IntRange || spec.type == SettingType::Choice) &&
        spec.get_int != nullptr)
    {
        CHECK(spec.get_int(vanilla_check) == ExpectedVanillaInt(spec));
        return;
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        CHECK(spec.get_float(vanilla_check) == spec.default_float);
        return;
    }
    if (spec.type == SettingType::String && spec.get_string != nullptr)
    {
        CHECK(spec.get_string(vanilla_check) == spec.default_string);
    }
    if (spec.type == SettingType::StringList && spec.get_string_list != nullptr)
    {
        CHECK(spec.get_string_list(vanilla_check).empty());
    }
}

void CheckVanillaSettingsReset(const Settings& mutated)
{
    Settings vanilla_check = mutated;
    ApplyVanillaSettings(vanilla_check);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.vanilla_off)
        {
            CheckSingleVanillaSetting(spec, vanilla_check);
        }
    }
}

std::string ReadTestText(const fs::path& path)
{
    std::ifstream input(path);
    CHECK(input.is_open());
    std::ostringstream text;
    text << input.rdbuf();
    CHECK(!input.bad());
    return text.str();
}

void CheckRuntimeVideoDefaults(const Settings& def)
{
    ApplyRuntimeSettings(def);
    const platform::VideoConfigSnapshot v = platform::GetVideoConfigSnapshot();
    CHECK(v.internal_res == 1U && v.aspect_mode == platform::AspectMode::ConsolePar &&
          v.output_filter == platform::OutputFilter::Nearest &&
          v.post_filter == platform::PostFilter::None &&
          v.tex_3d_filter == platform::TextureFilter::Nearest && platform::GetTextureScale() == 0 &&
          v.dither_mode == platform::DitherMode::Auto && !v.color_24bit && !v.present_linear &&
          !v.flash_reduction && v.vsync_mode == platform::VsyncMode::Off &&
          !psx::IsFastCdLoadEnabled());
}

void CheckFaithfulDefaultsAndPreservation(const fs::path& folder)
{
    const Settings def{};
    CHECK(def.internal_res == 1U && def.aspect_mode == 4 && def.widescreen_mode == 4 &&
          !def.linear_filter && def.present_shader == 1 && def.tex_3d_filter == 0 &&
          def.texture_scale == 0 && def.dither_mode == 0 && !def.color_24bit &&
          def.post_aa_mode == 0 && def.display_effect == 0 && !def.flash_reduction &&
          def.vsync_mode == 1 && def.metrics_hud_mode == 0 && !def.precise_geometry &&
          def.motion_interpolation == 0 && def.texture_policy == 0 && !def.audio_low_pass &&
          !def.mute_on_focus_loss && !def.rewind_enabled && def.crash_backup_minutes == 0 &&
          !def.fast_cd_load && def.message_speed == 1 && !def.intro_fade &&
          !def.battle_fast_forward && !def.skip_logo && !def.auto_save_area && !def.turbo_confirm &&
          def.cheats == CheatSettings{} && def.cheats.leveling_speed == 150 &&
          def.cheats.monster_level_scaling == runtime::kAreaScalingDefault);

    CheckRuntimeVideoDefaults(def);

    const fs::path compat = folder / "compat_preserve.toml";
    std::ofstream(compat) << "schema_version = 1\n"
                          << "[display.resolution]\ninternal_res = 4\n"
                          << "[display.rendering]\ntexture_scale = \"2x\"\n"
                          << "[cheats.rewards]\nleveling_speed = 200\n"
                          << "[cheats.scaling]\nmonster_level_scaling = \"close\"\n"
                          << "[audio.volume]\nvolume = 0.75\n";
    Settings loaded = ReadSettings(compat);
    CHECK(loaded.internal_res == 4U && loaded.texture_scale == 2 &&
          loaded.cheats.leveling_speed == 200 &&
          loaded.cheats.monster_level_scaling == runtime::kAreaScalingClose &&
          std::abs(loaded.volume - 0.75F) < 0.01F);
    loaded.volume = 0.5F;
    CHECK(SaveSettings(compat, loaded));
    const Settings saved = ReadSettings(compat);
    CHECK(saved.internal_res == 4U && saved.cheats.leveling_speed == 200 &&
          saved.cheats.monster_level_scaling == runtime::kAreaScalingClose &&
          std::abs(saved.volume - 0.5F) < 0.01F);

    const fs::path legacy = folder / "legacy_drop.toml";
    std::ofstream(legacy) << "schema_version = 1\n"
                          << "[cheats.rewards]\nexp_multiplier = 4\n"
                          << "[cheats.scaling]\narea_exp_scaling = 75\n";
    CHECK(ReadSettings(legacy).cheats == Settings{}.cheats);
    const std::string legacy_text = ReadTestText(legacy);
    CHECK(legacy_text.find("exp_multiplier") == std::string::npos &&
          legacy_text.find("area_exp_scaling") == std::string::npos);
}

void TestCardWriteReportsTheCommit(const fs::path& dir)
{
    const std::vector<std::uint8_t> card(128U, 0x5AU);
    const fs::path blocker = dir / "not-a-directory";
    CHECK(core::WriteFileAtomic(blocker, card));
    DiskWorker worker;
    worker.Start();
    CAsyncCardStore store;
    store.Configure(blocker / "saves", &worker);
    CHECK(!store.Write(0, card));
    store.Configure(dir / "saves", &worker);
    CHECK(store.Write(0, card));
    std::vector<std::uint8_t> read;
    CHECK(store.Read(0, read) == psx::CardReadStatus::Ok && read == card);
    worker.Shutdown();
}

void CheckEnhancedLookPreset(const fs::path& folder)
{
    const int enhanced = static_cast<int>(LookPreset::Enhanced);
    const int custom = static_cast<int>(LookPreset::Custom);
    Settings settings{};
    ApplyLookPreset(settings, static_cast<int>(LookPreset::ModernHd));
    settings.aspect_mode = static_cast<int>(platform::AspectMode::Integer);
    settings.widescreen_mode = 2;
    CHECK(ApplySettingAssignment(settings, "video.look_preset=enhanced"));
    CHECK(settings.internal_res == 0U);
    CHECK(settings.aspect_mode == static_cast<int>(platform::AspectMode::FourThree));
    CHECK(settings.widescreen_mode == 4);
    CHECK(settings.aa_mode == static_cast<int>(platform::AntiAliasMode::Msaa2x));
    CHECK(settings.tex_3d_filter == static_cast<int>(platform::TextureFilter::Nearest));
    CHECK(settings.present_shader == static_cast<int>(platform::OutputFilter::PixelArtAA));
    CHECK(settings.texture_scale == 2 &&
          settings.post_aa_mode == static_cast<int>(platform::PostAaMode::Cmaa2) &&
          settings.display_effect == 0);
    CHECK(settings.color_24bit && settings.chroma_smooth && settings.precise_geometry);
    CHECK(DetectLookPreset(settings) == enhanced);

    ApplyLookPreset(settings, custom);
    CHECK(DetectLookPreset(settings) == enhanced);

    const fs::path file = folder / "enhanced.toml";
    CHECK(SaveSettings(file, settings));
    CHECK(DetectLookPreset(ReadSettings(file)) == enhanced);

    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nlook_preset = \"enhanced\"\n"
                           "[display.resolution]\ninternal_res = 7\n";
    const Settings manual = ReadSettings(file);
    CHECK(manual.internal_res == 7U);
    CHECK(manual.present_shader == static_cast<int>(platform::OutputFilter::PixelArtAA));
    CHECK(DetectLookPreset(manual) == custom);
}

void CheckSteamDeckLookPreset()
{
    Settings settings{};
    ApplyLookPreset(settings, static_cast<int>(LookPreset::ModernHd));
    settings.window_width = 1100U;
    settings.window_height = 700U;
    settings.hud_opacity = 45;
    settings.memcard_slot1 = "my-save.mcr";
    settings.glyph_style = 2;
    settings.skip_logo = true;
    const Options options = Parse({"bof3", "--set", "video.motion_interpolation=standard", "--set",
                                   "video.look_preset=steam_deck"});
    CHECK(ApplyCliSettingOverrides(options, settings));
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::SteamDeck));
    CHECK(settings.internal_res == 2U && settings.aa_mode == 0 && settings.texture_scale == 2 &&
          settings.post_aa_mode == 1 && settings.display_effect == 0);
    CHECK(settings.tex_3d_filter == static_cast<int>(platform::TextureFilter::Nearest) &&
          settings.present_shader == static_cast<int>(platform::OutputFilter::PixelArtAA));
    CHECK(settings.widescreen_mode == 4 &&
          settings.aspect_mode == static_cast<int>(platform::AspectMode::FourThree));
    settings.widescreen_mode = 0;
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    CHECK(settings.window_width == 1100U && settings.window_height == 700U &&
          settings.hud_opacity == 45 && settings.memcard_slot1 == "my-save.mcr" &&
          settings.glyph_style == 2 && settings.skip_logo && settings.motion_interpolation == 1);
    ApplyVanillaSettings(settings);
    CHECK(settings.motion_interpolation == 0 && !settings.precise_geometry &&
          settings.texture_policy == 0);
}

void CheckHdPresets(const fs::path& folder)
{
    Settings settings{};
    settings.texture_policy = 2;
    settings.widescreen_mode = 1;
    settings.vsync_mode = 2;
    settings.memcard_slot1 = "keep.mcr";
    CHECK(ApplySettingAssignment(settings, "video.look_preset=modern_hd"));
    CHECK(settings.internal_res == 4U && settings.texture_scale == 2 &&
          settings.aa_mode == static_cast<int>(platform::AntiAliasMode::Off));
    CHECK(settings.texture_policy == 3 && settings.widescreen_mode == 4 &&
          settings.motion_interpolation == 1 && settings.precise_geometry &&
          settings.vsync_mode == 2);
    CHECK(settings.present_shader == static_cast<int>(platform::OutputFilter::PixelArtAA) &&
          settings.tex_3d_filter == static_cast<int>(platform::TextureFilter::PixelArtAA) &&
          settings.post_aa_mode == static_cast<int>(platform::PostAaMode::Cmaa2) &&
          settings.dither_mode == static_cast<int>(platform::DitherMode::Deband));
    const auto file = folder / "modern-hd.toml";
    CHECK(SaveSettings(file, settings));
    CHECK(DetectLookPreset(ReadSettings(file)) == static_cast<int>(LookPreset::ModernHd));
    settings.texture_policy = 1;
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nlook_preset = \"modern_hd\"\n"
                           "[display.resolution]\ninternal_res = 4\n";
    CHECK(ReadSettings(file).internal_res == 4U);

    for (const char* legacy : {"glow_hd", "hd_light", "crisp", "performance", "crt", "faithful",
                               "recommended", "vanilla_plus"})
    {
        CHECK(!ApplySettingAssignment(settings, std::format("video.look_preset={}", legacy)));
    }
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Custom));
    Settings untouched = settings;
    CHECK(!ApplySettingAssignment(untouched, "video.look_preset=does_not_exist"));
    CHECK(untouched.present_shader == settings.present_shader &&
          untouched.internal_res == settings.internal_res);
}

void CheckQuickLookPresets()
{
    const SettingSpec* spec = FindSetting("video.look_preset");
    CHECK(spec != nullptr && spec->choices.size() == 6U);
    if (spec == nullptr || spec->choices.size() < 6U)
    {
        return;
    }
    CHECK(spec->choices[0].label == "Vanilla" && spec->choices[0].config_name == "vanilla");
    CHECK(spec->choices[1].label == "Enhanced" && spec->choices[1].config_name == "enhanced");
    CHECK(spec->choices[2].label == "Smooth" && spec->choices[2].config_name == "smooth");
    CHECK(spec->choices[3].label == "Steam Deck" && spec->choices[3].config_name == "steam_deck");
    CHECK(spec->choices[4].label == "Modern HD" && spec->choices[4].config_name == "modern_hd");
    CHECK(spec->choices[5].label == "Custom" && spec->choices[5].config_name == "custom");

    Settings settings{};
    ApplyLookPreset(settings, static_cast<int>(LookPreset::ModernHd));
    settings.aspect_mode = static_cast<int>(platform::AspectMode::Integer);
    settings.widescreen_mode = 2;
    settings.memcard_slot1 = "keep.mcr";
    CHECK(ApplySettingAssignment(settings, "video.look_preset=enhanced"));
    CHECK(DetectLookPreset(settings) == static_cast<int>(LookPreset::Enhanced));
    CHECK(settings.internal_res == 0U && settings.texture_scale == 2 && settings.color_24bit);
    CHECK(settings.present_shader == static_cast<int>(platform::OutputFilter::PixelArtAA) &&
          settings.tex_3d_filter == static_cast<int>(platform::TextureFilter::Nearest));
    CHECK(settings.aspect_mode == static_cast<int>(platform::AspectMode::FourThree) &&
          settings.widescreen_mode == 4 && settings.memcard_slot1 == "keep.mcr");
}

void CheckHardwareProbeBudgets()
{
    constexpr int kRam1Gb = 1024;
    constexpr int kRam4Gb = 4096;
    constexpr int kRam8Gb = 8192;
    constexpr int kRam16Gb = 16384;
    constexpr int kRewind8Mb = 8;
    constexpr int kRewind16Mb = 16;
    constexpr std::uint64_t kBytesPerMiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t kCache8MiB = 8ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache16MiB = 16ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache32MiB = 32ULL * kBytesPerMiB;
    constexpr std::uint64_t kCache64MiB = 64ULL * kBytesPerMiB;

    CHECK(RecommendedRewindMemoryMb(0) == kDefaultRewindMemoryMb);
    CHECK(RecommendedRewindMemoryMb(kRam1Gb) == kRewind8Mb);
    CHECK(RecommendedRewindMemoryMb(kRam4Gb) == kRewind8Mb);
    CHECK(RecommendedRewindMemoryMb(kRam8Gb) == kRewind16Mb);
    CHECK(RecommendedRewindMemoryMb(kRam16Gb) == kDefaultRewindMemoryMb);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(0) == kCache64MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam1Gb) == kCache8MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam4Gb) == kCache16MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam8Gb) == kCache32MiB);
    CHECK(RecommendedTextureScaleCacheBudgetBytes(kRam16Gb) == kCache64MiB);
}

void CheckHardwareDefaultsNeverPickLookPreset(const fs::path& folder)
{
    constexpr int kDualCore = 2;
    constexpr int kQuadCore = 4;
    constexpr int kRam4Gb = 4096;
    constexpr int kRam16Gb = 16384;
    constexpr int kRewind8Mb = 8;

    CheckHardwareProbeBudgets();
    Settings capable{};
    capable.texture_scale = 4;
    ApplyHardwareDefaultSettings(
        capable,
        {.logical_cpus = kQuadCore, .system_ram_mib = kRam16Gb, .software_renderer = false});
    CHECK(capable.internal_res == 1U && capable.aspect_mode == 4 && capable.widescreen_mode == 4 &&
          capable.texture_scale == 4 && capable.rewind_memory_mb == kDefaultRewindMemoryMb);
    CHECK(DetectLookPreset(capable) == static_cast<int>(LookPreset::Custom));

    Settings low_end{};
    low_end.rewind_enabled = true;
    low_end.internal_res = 2U;
    low_end.widescreen_mode = 2;
    ApplyHardwareDefaultSettings(
        low_end,
        {.logical_cpus = kDualCore, .system_ram_mib = kRam4Gb, .software_renderer = false});
    CHECK(low_end.internal_res == 2U && low_end.widescreen_mode == 2 && low_end.rewind_enabled);
    CHECK(low_end.rewind_memory_mb == kRewind8Mb);

    Settings deck{};
    ApplyHardwareDefaultSettings(deck, {.logical_cpus = kQuadCore,
                                        .system_ram_mib = kRam16Gb,
                                        .software_renderer = false,
                                        .steam_deck = true});
    CHECK(DetectLookPreset(deck) == static_cast<int>(LookPreset::Vanilla));
    const fs::path file = folder / "hardware-defaults.toml";
    CHECK(SaveSettings(file, deck));
    CHECK(DetectLookPreset(ReadSettings(file)) == static_cast<int>(LookPreset::Vanilla));
}

void CheckSettingsTableRoundTrip(const fs::path& folder)
{
    Settings mutated;
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk)
        {
            MutateSettingToNonDefault(spec, mutated);
        }
    }
    const fs::path table_file = folder / "table_roundtrip.toml";
    CHECK(SaveSettings(table_file, mutated));
    const Settings reloaded = ReadSettings(table_file);
    for (const SettingSpec& spec : SettingsTable())
    {
        if (spec.save_in_bulk)
        {
            CheckSettingMatches(spec, reloaded, mutated);
        }
    }
    CheckVanillaSettingsReset(mutated);
    CheckFaithfulDefaultsAndPreservation(folder);
    TestCardWriteReportsTheCommit(folder);
    CheckEnhancedLookPreset(folder);
    CheckSteamDeckLookPreset();
    CheckQuickLookPresets();
    CheckHdPresets(folder);
    CheckHardwareDefaultsNeverPickLookPreset(folder);
}

void CheckHUDOptions(std::string_view help_all)
{
    CHECK(help_all.find("Performance HUD layout (off, simple, or detailed)") !=
          std::string_view::npos);
    Settings hud;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--hud-mode", "Detailed"}), hud));
    CHECK(hud.metrics_hud_mode == 2);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--hud-mode=1"}), hud));
    CHECK(hud.metrics_hud_mode == 1);
    CHECK(ApplyCliSettingOverrides(
        Parse({"bof3", "--hud-mode", "2", "--set", "video.metrics_hud_mode=off"}), hud));
    CHECK(hud.metrics_hud_mode == 0);
}

void CheckSettingLookupInvariants(const std::string& help_all)
{
    for (const SettingSpec& spec : SettingsTable())
    {
        CHECK(FindSetting(spec.id) == &spec &&
              FindSettingByKey(SettingConfigSection(spec), SettingConfigKey(spec)) == &spec);
        if (!spec.cli_flag.empty())
        {
            CHECK(FindSettingByCliFlag(spec.cli_flag) == &spec &&
                  help_all.find(spec.cli_flag) != std::string::npos);
        }
    }
}

void CheckSettingsTableDocsAndCli()
{
    const runtime::Game test_game{
        .title = "Test Game",
        .short_name = "TEST",
        .serial = "SLUS-00001",
        .region = "USA",
        .boot_exe = "SLUS_000.01",
        .config_name = "bof3",
    };
    const std::string help_all = HelpText(true, test_game);
    CheckHUDOptions(help_all);
    CheckSettingLookupInvariants(help_all);
    if (const SettingSpec* ff = FindSetting("qol.fast_forward_speed");
        ff != nullptr && ff->normalize_int != nullptr)
    {
        CHECK(ff->normalize_int(0) == 0);
        CHECK(ff->normalize_int(1) == 1);
        CHECK(ff->normalize_int(2) == 2);
        CHECK(ff->normalize_int(3) == 3);
        CHECK(ff->normalize_int(4) == 4);
        CHECK(ff->normalize_int(5) == 5);
        CHECK(ff->normalize_int(8) == 8);
        CHECK(ff->normalize_int(16) == 16);
        CHECK(ff->normalize_int(32) == 32);
        CHECK(ff->normalize_int(64) == 64);
        CHECK(ff->normalize_int(100) == 100);
        CHECK(ff->normalize_int(999) == 100);
    }
}

void CheckSafeAreaEdgeCases()
{
    constexpr platform::PresentRect kEmptyDst{0, 0, 0, 0};
    CHECK(platform::MapSafeAreaToDrawable({0, 0, 100, 100}, 100, 100, 0, 0) == kEmptyDst);
    CHECK(platform::MapSafeAreaToDrawable({0, 0, 100, 100}, 100, 100, -10, -10) == kEmptyDst);
    const platform::PresentRect hidpi125 =
        platform::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 1000, 562);
    CHECK(hidpi125.x >= 0 && hidpi125.y >= 0 && hidpi125.w > 0 && hidpi125.h > 0 &&
          hidpi125.x + hidpi125.w <= 1000 && hidpi125.y + hidpi125.h <= 562);
    const platform::PresentRect hidpi150 =
        platform::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 1200, 675);
    CHECK(hidpi150.x >= 0 && hidpi150.y >= 0 && hidpi150.w > 0 && hidpi150.h > 0 &&
          hidpi150.x + hidpi150.w <= 1200 && hidpi150.y + hidpi150.h <= 675);
    const platform::PresentRect hidpi250 =
        platform::MapSafeAreaToDrawable({10, 20, 780, 410}, 800, 450, 2000, 1125);
    CHECK(hidpi250.x >= 0 && hidpi250.y >= 0 && hidpi250.w > 0 && hidpi250.h > 0 &&
          hidpi250.x + hidpi250.w <= 2000 && hidpi250.y + hidpi250.h <= 1125);
    const platform::PresentRect overflow = platform::MapSafeAreaToDrawable(
        {std::numeric_limits<int>::max() - 4, 0, 100, 100}, 800, 450, 1600, 900);
    CHECK(overflow.x >= 0 && overflow.y >= 0 && overflow.w > 0 && overflow.h > 0 &&
          overflow.x + overflow.w <= 1600 && overflow.y + overflow.h <= 900);
}

void CheckPresentLayoutEdgeCases(const platform::PresentRect& full, float aspect_4x3)
{
    using platform::AspectMode;
    constexpr std::array<AspectMode, 5> kModes = {
        AspectMode::FourThree, AspectMode::Integer,    AspectMode::Stretch,
        AspectMode::Crop16x9,  AspectMode::ConsolePar,
    };
    constexpr platform::PresentRect kEmptyDst{0, 0, 0, 0};
    for (const AspectMode mode : kModes)
    {
        CHECK(platform::ComputePresentLayout(mode, 0, 0, full, 320, 240, aspect_4x3).dst ==
              kEmptyDst);
        CHECK(platform::ComputePresentLayout(mode, -640, 360, full, 320, 240, aspect_4x3).dst ==
              kEmptyDst);
        CHECK(platform::ComputePresentLayout(mode, 640, 0, full, 320, 240, aspect_4x3).dst ==
              kEmptyDst);
    }
    constexpr std::array<float, 4> kBadAspects = {
        0.0F,
        -1.0F,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
    };
    for (const float bad_aspect : kBadAspects)
    {
        for (const AspectMode mode : kModes)
        {
            const platform::PresentLayout got =
                platform::ComputePresentLayout(mode, 1280, 720, full, 320, 240, bad_aspect);
            CHECK(got.dst.x >= 0 && got.dst.y >= 0 && got.dst.w >= 1 && got.dst.h >= 1 &&
                  got.dst.x + got.dst.w <= 1280 && got.dst.y + got.dst.h <= 720);
        }
    }
    // 32:9 ultrawide, 9:32 portrait, and 1x1 micro-window stay strictly bounded.
    constexpr float kWide32x9Aspect = 854.0F / 240.0F;
    for (const AspectMode mode : kModes)
    {
        const platform::PresentLayout wide =
            platform::ComputePresentLayout(mode, 5120, 1440, full, 854, 240, kWide32x9Aspect);
        CHECK(wide.dst.x >= 0 && wide.dst.y >= 0 && wide.dst.w >= 1 && wide.dst.h >= 1 &&
              wide.dst.x + wide.dst.w <= 5120 && wide.dst.y + wide.dst.h <= 1440);
        const platform::PresentLayout tall =
            platform::ComputePresentLayout(mode, 1080, 3840, full, 320, 240, aspect_4x3);
        CHECK(tall.dst.x >= 0 && tall.dst.y >= 0 && tall.dst.w >= 1 && tall.dst.h >= 1 &&
              tall.dst.x + tall.dst.w <= 1080 && tall.dst.y + tall.dst.h <= 3840);
        const platform::PresentLayout tiny =
            platform::ComputePresentLayout(mode, 1, 1, full, 320, 240, kWide32x9Aspect);
        CHECK(tiny.dst.x == 0 && tiny.dst.y == 0 && tiny.dst.w == 1 && tiny.dst.h == 1);
    }
    CheckSafeAreaEdgeCases();
}

void CheckPresentLayout()
{
    using platform::AspectMode;
    using platform::PresentLayout;
    using platform::PresentRect;
    constexpr PresentRect kFull{0, 0, 320, 240};
    constexpr PresentRect kCrop{0, 30, 320, 180};
    constexpr float k4x3 = 4.0F / 3.0F;

    struct Case
    {
        int w;
        int h;
        AspectMode mode;
        PresentRect src;
        PresentRect dst;
    };

    constexpr std::array<Case, 20> kCases = {{
        {640, 360, AspectMode::FourThree, kFull, {80, 0, 480, 360}},
        {640, 360, AspectMode::Integer, kFull, {160, 60, 320, 240}},
        {640, 360, AspectMode::Stretch, kFull, {0, 0, 640, 360}},
        {640, 360, AspectMode::Crop16x9, kCrop, {0, 0, 640, 360}},
        {1280, 720, AspectMode::FourThree, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Integer, kFull, {160, 0, 960, 720}},
        {1280, 720, AspectMode::Stretch, kFull, {0, 0, 1280, 720}},
        {1280, 720, AspectMode::Crop16x9, kCrop, {0, 0, 1280, 720}},
        {1920, 1080, AspectMode::FourThree, kFull, {240, 0, 1440, 1080}},
        {1920, 1080, AspectMode::Integer, kFull, {320, 60, 1280, 960}},
        {1920, 1080, AspectMode::Stretch, kFull, {0, 0, 1920, 1080}},
        {1920, 1080, AspectMode::Crop16x9, kCrop, {0, 0, 1920, 1080}},
        {2560, 1080, AspectMode::FourThree, kFull, {560, 0, 1440, 1080}},
        {2560, 1080, AspectMode::Integer, kFull, {640, 60, 1280, 960}},
        {2560, 1080, AspectMode::Stretch, kFull, {0, 0, 2560, 1080}},
        {2560, 1080, AspectMode::Crop16x9, kCrop, {320, 0, 1920, 1080}},
        {1080, 1920, AspectMode::FourThree, kFull, {0, 555, 1080, 810}},
        {1080, 1920, AspectMode::Integer, kFull, {60, 600, 960, 720}},
        {1080, 1920, AspectMode::Stretch, kFull, {0, 0, 1080, 1920}},
        {1080, 1920, AspectMode::Crop16x9, kCrop, {0, 656, 1080, 608}},
    }};
    for (const Case& c : kCases)
    {
        const PresentLayout got =
            platform::ComputePresentLayout(c.mode, c.w, c.h, kFull, 320, 240, k4x3);
        CHECK(got.src == c.src && got.dst == c.dst);
    }
    CheckPresentLayoutEdgeCases(kFull, k4x3);
}

void CheckMultiLevelAtmosphereAssignments(Settings& s)
{
    constexpr std::array<std::pair<std::string_view, int>, 5> kQualityLevels = {{
        {"off", 0},
        {"low", 1},
        {"medium", 2},
        {"high", 3},
        {"ultra", 4},
    }};
    for (const auto& [name, expected] : kQualityLevels)
    {
        CHECK(ApplySettingAssignment(s, std::format("video.radiance_cascades={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.soft_shadows={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.ambient_occlusion={}", name)));
        CHECK(s.radiance_cascades == expected && s.soft_shadows == expected &&
              s.ambient_occlusion == expected);
    }
    constexpr std::array<std::pair<std::string_view, int>, 4> kIntensityLevels = {{
        {"off", 0},
        {"subtle", 1},
        {"balanced", 2},
        {"strong", 3},
    }};
    for (const auto& [name, expected] : kIntensityLevels)
    {
        CHECK(ApplySettingAssignment(s, std::format("video.rim_lighting={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.light_shafts={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.mist={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.scene_detail={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.water_effects={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.ambient_particles={}", name)));
        CHECK(ApplySettingAssignment(s, std::format("video.footstep_particles={}", name)));
        CHECK(s.rim_lighting == expected && s.light_shafts == expected && s.mist == expected &&
              s.scene_detail == expected && s.water_effects == expected &&
              s.ambient_particles == expected && s.footstep_particles == expected);
    }
}

void CheckNewAtmosphereModesAndVanillaReset()
{
    Settings s{};
    CHECK(ApplySettingAssignment(s, "video.post_aa=cmaa2"));
    CHECK(s.post_aa_mode == static_cast<int>(platform::PostAaMode::Cmaa2));
    CHECK(ApplySettingAssignment(s, "video.tonemap=khronos_pbr_neutral"));
    CHECK(s.tonemap_mode == 4);
    CHECK(ApplySettingAssignment(s, "video.cas_sharpness=65"));
    CHECK(s.cas_sharpness == 65);
    CHECK(ApplySettingAssignment(s, "video.day_night_cycle=blue_hour"));
    CHECK(s.day_night_cycle == 8);
    CHECK(ApplySettingAssignment(s, "video.day_night_cycle=overcast"));
    CHECK(s.day_night_cycle == 9);
    CHECK(ApplySettingAssignment(s, "video.day_night_cycle=blood_moon"));
    CHECK(s.day_night_cycle == 10);
    CHECK(ApplySettingAssignment(s, "video.weather=storm"));
    CHECK(s.weather == 5);
    CHECK(ApplySettingAssignment(s, "video.weather=embers"));
    CHECK(s.weather == 6);
    CHECK(ApplySettingAssignment(s, "video.weather=sandstorm"));
    CHECK(s.weather == 7);
    CHECK(ApplySettingAssignment(s, "video.weather=chrysm_motes"));
    CHECK(s.weather == 8);
    CHECK(ApplySettingAssignment(s, "video.color_grade=filmic_neutral"));
    CHECK(s.color_grade == 5);
    CHECK(ApplySettingAssignment(s, "video.color_grade=vibrant_jrpg"));
    CHECK(s.color_grade == 6);
    CHECK(ApplySettingAssignment(s, "video.color_grade=twilight_noir"));
    CHECK(s.color_grade == 7);
    CHECK(ApplySettingAssignment(s, "video.color_grade=sepia_memory"));
    CHECK(s.color_grade == 8);
    CHECK(ApplySettingAssignment(s, "video.depth_fog=balanced"));
    CHECK(ApplySettingAssignment(s, "video.surface_sheen=strong"));
    CHECK(ApplySettingAssignment(s, "video.depth_of_field=subtle"));
    CHECK(ApplySettingAssignment(s, "video.bloom=balanced"));
    CHECK(s.depth_fog == 2 && s.surface_sheen == 3 && s.depth_of_field == 1 && s.bloom == 2);
    CHECK(!ApplySettingAssignment(s, "video.bloom=true"));
    CHECK(!ApplySettingAssignment(s, "video.depth_fog=false"));
    CheckMultiLevelAtmosphereAssignments(s);

    ApplyVanillaSettings(s);
    CHECK(!s.depth_fog && !s.surface_sheen && !s.depth_of_field && !s.bloom);
    CHECK(s.cas_sharpness == 0 && s.tonemap_mode == 0 && s.post_aa_mode == 0);
    CHECK(s.day_night_cycle == 0 && s.weather == 0 && s.color_grade == 0);
}

void CheckCoreScenePresets(const SettingSpec* spec)
{
    constexpr std::array<std::string_view, 7> kCore = {
        "vanilla",      "crisp_hd",     "hd2d",           "hd2d_plus",
        "hd2d_diorama", "thunderstorm", "chrysm_sanctum",
    };
    for (std::size_t i = 0; i < kCore.size(); ++i)
    {
        Settings preset_s{};
        CHECK(ApplySettingAssignment(preset_s, std::format("video.scene_preset={}", kCore[i])));
        CHECK(spec->get_int(preset_s) == static_cast<int>(i));
        CHECK(preset_s.light_intensity <= 115);
        CHECK(preset_s.shadow_strength <= 100);
    }
    Settings hd{};
    CHECK(ApplySettingAssignment(hd, "video.scene_preset=hd2d"));
    CHECK(hd.radiance_cascades == 1 && hd.soft_shadows == 1);
    CHECK(hd.color_grade == 0 && hd.ambient_occlusion == 1 && hd.environment_light &&
          hd.scene_detail == 2);
    CHECK(hd.water_effects == 0 && hd.ambient_particles == 0 && hd.footstep_particles == 0);
    Settings hd_plus{};
    CHECK(ApplySettingAssignment(hd_plus, "video.scene_preset=hd2d_plus"));
    CHECK(hd_plus.radiance_cascades == 3 && hd_plus.soft_shadows == 3);
    CHECK(hd_plus.color_grade == 0 && hd_plus.ambient_occlusion == 3 && hd_plus.environment_light &&
          hd_plus.scene_detail == 2);
    CHECK(hd_plus.water_effects == 0 && hd_plus.ambient_particles == 0 &&
          hd_plus.footstep_particles == 0);
    Settings diorama{};
    CHECK(ApplySettingAssignment(diorama, "video.scene_preset=hd2d_diorama"));
    CHECK(diorama.depth_fog == 2 && diorama.depth_of_field == 2 && diorama.bloom == 2 &&
          diorama.color_grade == 5);
    Settings storm{};
    CHECK(ApplySettingAssignment(storm, "video.scene_preset=thunderstorm"));
    CHECK(storm.weather == 5 && storm.surface_sheen == 2 && storm.depth_fog == 2 &&
          storm.bloom == 2);
    Settings sanctum{};
    CHECK(ApplySettingAssignment(sanctum, "video.scene_preset=chrysm_sanctum"));
    CHECK(sanctum.weather == 8 && sanctum.day_night_cycle == 8 && sanctum.depth_of_field == 2 &&
          sanctum.surface_sheen == 2 && sanctum.bloom == 2);
    Settings vanilla{};
    CHECK(ApplySettingAssignment(vanilla, "video.scene_preset=chrysm_sanctum"));
    CHECK(ApplySettingAssignment(vanilla, "video.scene_preset=vanilla"));
    CHECK(vanilla.depth_fog == 0 && vanilla.surface_sheen == 0 && vanilla.depth_of_field == 0 &&
          vanilla.bloom == 0 && vanilla.weather == 0 && vanilla.color_grade == 0);
    Settings legacy{};
    CHECK(ApplySettingAssignment(legacy, "video.scene_preset=hd2d_warm"));
    CHECK(spec->get_int(legacy) == 2);
    CheckNewAtmosphereModesAndVanillaReset();
}

void CheckExtraScenePresets(const SettingSpec* spec)
{
#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
    constexpr std::array<std::string_view, 5> kExtra = {
        "cinematic_gi", "christmas", "night", "dusk", "rainy",
    };
    for (std::size_t i = 0; i < kExtra.size(); ++i)
    {
        Settings preset_s{};
        CHECK(ApplySettingAssignment(preset_s, std::format("video.scene_preset={}", kExtra[i])));
        CHECK(spec->get_int(preset_s) == static_cast<int>(7U + i));
        CHECK(preset_s.light_intensity <= 115);
        CHECK(preset_s.shadow_strength <= 100);
    }
    Settings xmas{};
    CHECK(ApplySettingAssignment(xmas, "video.scene_preset=christmas"));
    CHECK(xmas.weather == 3 && xmas.mist == 2 && xmas.radiance_cascades == 3);
#else
    CHECK(spec->choices.size() == 8);
    for (const std::string_view disabled : {"cinematic_gi", "christmas", "night", "dusk", "rainy"})
    {
        Settings preset_s{};
        CHECK(!ApplySettingAssignment(preset_s, std::format("video.scene_preset={}", disabled)));
    }
#endif
}

void CheckCuratedScenePresets()
{
    const auto* spec = FindSetting("video.scene_preset");
    CHECK(spec != nullptr);
    if (spec == nullptr)
    {
        return;
    }
    CheckCoreScenePresets(spec);
    CheckExtraScenePresets(spec);
    Settings golden_clock{};
    CHECK(ApplySettingAssignment(golden_clock, "video.day_night_cycle=golden"));
    CHECK(golden_clock.day_night_cycle == 7);
}

void CheckSceneLightingRoundTrip(const fs::path& file)
{
    std::ofstream(file) << R"(schema_version = 1
[display.atmosphere]
radiance_cascades = "high"
soft_shadows = "low"
light_intensity = 140
light_reach = 115
shadow_strength = 80
rim_lighting = "subtle"
light_shafts = "strong"
ambient_occlusion = "high"
ambient_particles = "balanced"
environment_light = true
water_effects = "subtle"
footstep_particles = "strong"
)";
    const auto loaded = ReadSettings(file);
    CHECK(loaded.radiance_cascades == 3);
    CHECK(loaded.soft_shadows == 1);
    CHECK(loaded.ambient_particles == 2 && loaded.environment_light);
    CHECK(loaded.water_effects == 1 && loaded.footstep_particles == 3);
    CHECK(SaveSettings(file, loaded));
    auto saved = ReadSettings(file);
    CHECK(saved.radiance_cascades == 3 && saved.soft_shadows == 1);
    CHECK(saved.light_intensity == 140 && saved.light_reach == 115);
    CHECK(saved.shadow_strength == 80 && saved.rim_lighting == 1);
    CHECK(saved.light_shafts == 3 && saved.ambient_occlusion == 3);
    ApplyVanillaSettings(saved);
    CHECK(saved.rim_lighting == 0 && saved.light_shafts == 0 && saved.ambient_occlusion == 0);
    CHECK(saved.radiance_cascades == 0 && saved.soft_shadows == 0);
    CHECK(saved.ambient_particles == 0 && !saved.environment_light);
    CHECK(saved.water_effects == 0 && saved.footstep_particles == 0);
}

void CheckSmartPolicyAndMotionModes(const fs::path& folder)
{
    const Settings defaults{};
    CHECK(defaults.texture_policy == static_cast<int>(platform::TexturePolicy::All));
    CHECK(defaults.motion_interpolation == 0);
    CHECK(defaults.light_intensity == 65 && defaults.light_reach == 80 &&
          defaults.shadow_strength == 80);

    const auto file = folder / "motion-compat.toml";
    std::ofstream(file) << "schema_version = 1\n[display.rendering]\n"
                           "motion_interpolation = \"standard\"\ntexture_policy = \"smart\"\n";
    auto loaded = ReadSettings(file);
    CHECK(loaded.motion_interpolation == 1);
    CHECK(loaded.texture_policy == static_cast<int>(platform::TexturePolicy::Smart));

    std::ofstream(file) << "schema_version = 1\n[display.rendering]\n"
                           "motion_interpolation = \"off\"\n";
    CHECK(ReadSettings(file).motion_interpolation == 0);

    constexpr std::array<std::pair<std::string_view, int>, 4> kModes = {
        {{"off", 0}, {"standard", 1}, {"smooth", 2}, {"fluid", 3}}};
    for (const auto& [name, value] : kModes)
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, std::format("video.motion_interpolation={}", name)));
        CHECK(s.motion_interpolation == value);
        CHECK(SaveSettings(file, s));
        CHECK(ReadSettings(file).motion_interpolation == value);
        Settings by_num{};
        CHECK(ApplySettingAssignment(by_num, std::format("video.motion_interpolation={}", value)));
        CHECK(by_num.motion_interpolation == value);
    }
    Settings invalid_motion{};
    CHECK(!ApplySettingAssignment(invalid_motion, "video.motion_interpolation=true"));
    CHECK(!ApplySettingAssignment(invalid_motion, "video.motion_interpolation=false"));
    CHECK(invalid_motion.motion_interpolation == 0);
}

void CheckScenePresetAtmosphereDefaults()
{
    for (const std::string_view preset : {"crisp_hd", "hd2d", "hd2d_plus"})
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, std::format("video.scene_preset={}", preset)));
        CHECK(s.ambient_particles == 0 && s.footstep_particles == 0 && s.rim_lighting == 0 &&
              s.light_shafts == 0 && s.weather == 0);
    }
#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
    {
        Settings s{};
        CHECK(ApplySettingAssignment(s, "video.scene_preset=cinematic_gi"));
        CHECK(s.ambient_particles == 0 && s.footstep_particles == 0 && s.rim_lighting == 0 &&
              s.light_shafts == 0 && s.weather == 0);
    }
#endif
    Settings legacy_scene{};
    CHECK(!ApplySettingAssignment(legacy_scene, "video.scene_preset=remastered"));
    CHECK(!ApplySettingAssignment(legacy_scene, "video.scene_preset=moonlit"));
}

void CheckSceneLighting(const fs::path& folder)
{
    CheckSmartPolicyAndMotionModes(folder);
    CheckScenePresetAtmosphereDefaults();
    const auto file = folder / "lighting.toml";
    CheckSceneLightingRoundTrip(file);
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\n"
                           "radiance_cascades = \"bright\"\nsoft_shadows = \"none\"\n";
    CHECK(ReadSettings(file).radiance_cascades == 0 && ReadSettings(file).soft_shadows == 0);
#if defined(ENHANCED_EXTRA_SCENE_PRESETS) && ENHANCED_EXTRA_SCENE_PRESETS
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\nscene_preset = \"night\"\n";
    const auto moonlit = ReadSettings(file);
    CHECK(moonlit.day_night_cycle == 4 && moonlit.weather == 1 && moonlit.mist == 2);
    CHECK(SaveSettings(file, moonlit));
    const auto restored = ReadSettings(file);
    CHECK(restored.day_night_cycle == 4 && restored.weather == 1 && restored.mist == 2);
#else
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\nscene_preset = \"night\"\n";
    const auto defaults = ReadSettings(file);
    CHECK(defaults.day_night_cycle == 0 && defaults.weather == 0 && defaults.mist == 0);
#endif
    CheckCuratedScenePresets();
}

void CheckGlowPalette(const fs::path& folder)
{
    const auto file = folder / "glow.toml";
    std::ofstream(file) << "schema_version = 1\n[display.filters]\n"
                           "display_effect = \"cool_shadows\"\n";
    CHECK(ReadSettings(file).display_effect ==
          static_cast<int>(platform::DisplayEffect::CoolShadows));
    std::ofstream(file) << "schema_version = 1\n[display.filters]\n"
                           "display_effect = \"selective_glow\"\n"
                           "[display.atmosphere]\nglow_colors = [0xC073FF, 0xFFE593]\n";
    const auto loaded = ReadSettings(file);
    const std::array<int, 4> expected{0xC073FF, 0xFFE593, -1, -1};
    CHECK(loaded.display_effect == static_cast<int>(platform::DisplayEffect::SelectiveGlow));
    CHECK(loaded.glow_colors == expected);
    CHECK(SaveSettings(file, loaded));
    CHECK(ReadSettings(file).glow_colors == expected);
    for (const auto* invalid : {"[1, -1]", "[false]", "[1.0]", "[0x1000000]", "[1,2,3,4,5]"})
    {
        std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\n"
                               "glow_colors = "
                            << invalid << "\n";
        CHECK(ReadSettings(file).glow_colors == Settings{}.glow_colors);
    }
    std::ofstream(file) << "schema_version = 1\n[display.atmosphere]\nglow_colors = []\n";
    CHECK(ReadSettings(file).glow_colors == Settings{}.glow_colors);
}

void CheckLegacySchemaRemoved(const fs::path& folder)
{
    const Settings defaults{};
    CHECK(FindSetting("gameplay.rng_mode") == nullptr);
    CHECK(FindSetting("gameplay.fast_forward_speed") == nullptr);
    CHECK(FindSettingByKey("video", "internal_res") == nullptr);
    CHECK(FindSettingByKey("display.resolution", "internal_res") != nullptr);

    Settings settings{};
    for (const char* legacy : {"glow_hd", "hd_light", "crisp", "performance", "crt", "faithful",
                               "recommended", "vanilla_plus"})
    {
        CHECK(!ApplySettingAssignment(settings, std::format("video.look_preset={}", legacy)));
    }
    for (const char* legacy : {"lively", "chaotic", "pcg", "pcg_mix", "xoshiro_mix", "4"})
    {
        CHECK(!ApplySettingAssignment(settings, std::format("cheats.rng_mode={}", legacy)));
    }
    CHECK(!ApplySettingAssignment(settings, "video.aspect=native"));
    CHECK(!ApplySettingAssignment(settings, "video.scene_preset=moonlit"));
    CHECK(!ApplySettingAssignment(settings, "video.motion_interpolation=true"));
    CHECK(!ApplySettingAssignment(settings, "gameplay.fix_item_rollback=true"));
    CHECK(ApplySettingAssignment(settings, "video.look_preset=modern_hd"));
    CHECK(ApplySettingAssignment(settings, "cheats.rng_mode=modern"));
    CHECK(ApplySettingAssignment(settings, "video.aspect=integer"));
    CHECK(ApplySettingAssignment(settings, "fixes.fix_item_rollback=true"));
    CHECK(settings.rng_mode == runtime::RngMode::Modern && settings.fix_item_rollback);

    const fs::path legacy_file = folder / "legacy-only.toml";
    std::ofstream(legacy_file) << "[gameplay]\n"
                               << "fix_desert_notes = true\n"
                               << "fast_cd_load = true\n"
                               << "rng_mode = \"permuted\"\n"
                               << "[cheats]\n"
                               << "fast_run = true\n"
                               << "fairy_speed = 3\n";
    const Settings legacy = ReadSettings(legacy_file);
    CHECK(!legacy.fix_desert_notes && !legacy.fast_cd_load &&
          legacy.rng_mode == runtime::RngMode::Original && legacy.cheats == defaults.cheats);
    const std::string text = ReadTestText(legacy_file);
    CHECK(text.find("schema_version = 1") != std::string::npos);
    CHECK(text.find("[gameplay]") == std::string::npos &&
          text.find("[cheats]") == std::string::npos);
}

void CheckInvalidSettingsOverwrite(const fs::path& folder)
{
    const Settings defaults{};
    constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kInvalid = {{
        {"not = [valid", "not = [valid"},
        {"schema_version = 2\n[display.resolution]\ninternal_res = 2\n", "schema_version = 2"},
        {"schema_version = 1\n[display.resolution]\ninternal_res = 9\n", "internal_res = 9"},
        {"schema_version = 1\n[display]\nunknown_key = true\n", "unknown_key"},
        {"schema_version = 1\n[video]\ninternal_res = 2\n", "[video]"},
        {"schema_version = 1\n[glow]\ncolors = [0x123456]\n", "[glow]"},
        {"schema_version = 1\n[cheats]\nsecond_wind = true\n", "second_wind"},
    }};
    const fs::path file = folder / "invalid-reset.toml";
    for (const auto& [text, stale_token] : kInvalid)
    {
        std::ofstream(file) << text;
        const Settings loaded = ReadSettings(file);
        CHECK(loaded.internal_res == defaults.internal_res &&
              loaded.fast_cd_load == defaults.fast_cd_load &&
              loaded.rng_mode == defaults.rng_mode && loaded.cheats == defaults.cheats &&
              loaded.glow_colors == defaults.glow_colors);
        const std::string rewritten = ReadTestText(file);
        CHECK(rewritten.find("schema_version = 1") != std::string::npos);
        CHECK(rewritten.find(stale_token) == std::string::npos);
    }

    const fs::path save_bad = folder / "save-invalid.toml";
    std::ofstream(save_bad) << "not = [valid";
    Settings desired{};
    desired.internal_res = 4U;
    desired.metrics_hud_mode = 1;
    desired.fast_cd_load = true;
    CHECK(SaveSettings(save_bad, desired));
    const Settings saved = ReadSettings(save_bad);
    CHECK(saved.internal_res == 4U && saved.metrics_hud_mode == 1 && saved.fast_cd_load);

    const fs::path section_bad = folder / "section-invalid.toml";
    std::ofstream(section_bad) << "schema_version = 2\n";
    CHECK(UpdateConfigSection(section_bad, "display.resolution", "internal_res = 2\n"));
    const Settings section_saved = ReadSettings(section_bad);
    CHECK(section_saved.internal_res == 2U && section_saved.metrics_hud_mode == 0);
    CHECK(ReadTestText(section_bad).find("schema_version = 1") != std::string::npos);
    CHECK(!UpdateConfigSection(section_bad, "display.resolution", "internal_res = 99\n"));
    CHECK(ReadSettings(section_bad).internal_res == 2U);
}

void CheckFastForwardAndMessageSpeed(const fs::path& folder)
{
    (void)folder;
    const fs::path speed_file = folder / "speed.toml";
    for (const int speed : {0, 1, 2, 3, 4, 5, 7, 8, 16, 32, 64, 100})
    {
        CHECK(UpdateConfigSection(speed_file, "gameplay.speed",
                                  std::format("fast_forward_speed = {}\n", speed)));
        CHECK(std::cmp_equal(ReadSettings(speed_file).fast_forward_speed, speed));
        CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
        CHECK(std::cmp_equal(ReadSettings(speed_file).fast_forward_speed, speed));
    }
    CHECK(!UpdateConfigSection(speed_file, "gameplay.speed", "fast_forward_speed = -1\n"));
    CHECK(!UpdateConfigSection(speed_file, "gameplay.speed", "fast_forward_speed = 101\n"));
    CHECK(ReadSettings(speed_file).fast_forward_speed == 100U);
    for (const int msg_speed : {0, 1, 2, 4, 10, 32, 64})
    {
        CHECK(UpdateConfigSection(speed_file, "gameplay.qol",
                                  std::format("message_speed = {}\n", msg_speed)));
        CHECK(ReadSettings(speed_file).message_speed == msg_speed);
        CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
        CHECK(ReadSettings(speed_file).message_speed == msg_speed);
    }
    CHECK(!UpdateConfigSection(speed_file, "gameplay.qol", "message_speed = 65\n"));
    CHECK(FormatSettingValue(ReadSettings(speed_file), "qol.message_speed") == "64");
    CHECK(FormatSettingValue(ReadSettings(speed_file), "qol.fast_forward_speed") == "100");
    CHECK(UpdateConfigSection(speed_file, "gameplay.qol", "fast_story = true\n"));
    CHECK(ReadSettings(speed_file).message_speed == kInstantMessageSpeed);
    CHECK(UpdateConfigSection(speed_file, "gameplay.qol",
                              "fast_story = true\nmessage_speed = \"4\"\n"));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    CHECK(SaveSettings(speed_file, ReadSettings(speed_file)));
    CHECK(ReadSettings(speed_file).message_speed == 4);
    Settings cli_settings;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--fast-story"}), cli_settings));
    CHECK(cli_settings.message_speed == kInstantMessageSpeed);
    constexpr std::array<std::pair<std::string_view, int>, 3> kFastForwardAudioCases{{
        {"time_stretch", 0},
        {"pitch_shift", 1},
        {"mute", 2},
    }};
    for (const auto& [name, value] : kFastForwardAudioCases)
    {
        CHECK(UpdateConfigSection(speed_file, "audio.behavior",
                                  std::format("fast_forward_audio = \"{}\"\n", name)));
        CHECK(ReadSettings(speed_file).fast_forward_audio == value);
    }
    CheckLegacySchemaRemoved(folder);
    CheckInvalidSettingsOverwrite(folder);
}

void CheckGameplayReplayHeaders()
{
    ReplayHeader replay_scaling;
    CHECK(ParseReplayHeader("leveling=125 monster_scaling=over", replay_scaling));
    Settings replay_settings{};
    Options replay_options{};
    ApplyReplayHeader(replay_scaling, replay_options, replay_settings);
    CHECK(replay_settings.cheats.leveling_speed == 125 &&
          replay_settings.cheats.monster_level_scaling == runtime::kAreaScalingOver);

    ReplayHeader replay;
    CHECK(ParseReplayHeader("rng=lively", replay) && !replay.rng_mode);
    CHECK(ParseReplayHeader("rng=2", replay) && !replay.rng_mode);
    CHECK(ParseReplayHeader("rng=modern", replay) && replay.rng_mode &&
          *replay.rng_mode == static_cast<int>(runtime::RngMode::Modern));
    CHECK(ParseReplayHeader("rng=lucky", replay) && replay.rng_mode &&
          *replay.rng_mode == static_cast<int>(runtime::RngMode::Lucky));
    CHECK(ParseReplayHeader("rng=raw_modern", replay) && replay.rng_mode &&
          *replay.rng_mode == static_cast<int>(runtime::RngMode::RawModern));
    CHECK(ParseReplayHeader("rng=original", replay) && replay.rng_mode &&
          *replay.rng_mode == static_cast<int>(runtime::RngMode::Original));
}

void CheckGameplayRules(const fs::path& folder)
{
    Settings settings;
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!settings.fix_item_rollback);
    CHECK(ApplySettingAssignment(settings, "cheats.rng_mode=modern"));
    CHECK(ApplySettingAssignment(settings, "fixes.fix_item_rollback=true"));
    const auto file = folder / "gameplay.toml";
    CHECK(SaveSettings(file, settings));
    settings = ReadSettings(file);
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(settings.fix_item_rollback);
    ApplyVanillaSettings(settings);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!settings.fix_item_rollback);
    CHECK(ApplySettingAssignment(settings, "cheats.rng_mode=modern"));
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(SaveSettings(file, settings));
    CHECK(ReadSettings(file).rng_mode == runtime::RngMode::Modern);
    ApplyVanillaSettings(settings);
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "modern"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Modern);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "lucky"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Lucky);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode=raw_modern"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::RawModern);
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "4"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::RawModern);
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode=original"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Original);
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--rng-mode", "bogus"}), settings));
    CHECK(settings.rng_mode == runtime::RngMode::Original);

    for (const char* alias : {"lively", "chaotic", "pcg", "pcg_mix", "xoshiro_mix", "4"})
    {
        Settings untouched{};
        CHECK(!ApplySettingAssignment(untouched, std::format("cheats.rng_mode={}", alias)));
        CHECK(untouched.rng_mode == runtime::RngMode::Original);
    }
    CheckGameplayReplayHeaders();
}

void CheckVibrationAccessibilityPresets()
{
    bool found_motor_zero = false;
    bool found_vision_shake_zero = false;
    for (const auto& preset : AccessibilityPresets())
    {
        if (preset.id == "motor")
        {
            for (const auto& ov : preset.overrides)
            {
                if (ov.setting_id == "gameplay.vibration_strength" && ov.value == 0)
                {
                    found_motor_zero = true;
                }
            }
        }
        else if (preset.id == "vision")
        {
            for (const auto& ov : preset.overrides)
            {
                if (ov.setting_id == "gameplay.screen_shake" && ov.value == 0)
                {
                    found_vision_shake_zero = true;
                }
            }
        }
    }
    CHECK(found_motor_zero);
    CHECK(found_vision_shake_zero);
}

void CheckVibrationSettings(const fs::path& folder)
{
    Settings settings;
    CHECK(settings.vibration_strength == 0);
    CHECK(settings.vibration_combat);
    CHECK(settings.vibration_field);
    CHECK(settings.vibration_ui);
    CHECK(settings.screen_shake == 0);

    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_strength=75"));
    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_combat=false"));
    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_field=false"));
    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_ui=false"));
    CHECK(ApplySettingAssignment(settings, "gameplay.screen_shake=60"));
    CHECK(settings.vibration_strength == 75);
    CHECK(!settings.vibration_combat);
    CHECK(!settings.vibration_field);
    CHECK(!settings.vibration_ui);
    CHECK(settings.screen_shake == 60);

    const auto file = folder / "vibration.toml";
    CHECK(SaveSettings(file, settings));
    const Settings loaded = ReadSettings(file);
    CHECK(loaded.vibration_strength == 75);
    CHECK(!loaded.vibration_combat);
    CHECK(!loaded.vibration_field);
    CHECK(!loaded.vibration_ui);
    CHECK(loaded.screen_shake == 60);

    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_strength=101"));
    CHECK(settings.vibration_strength == 100);
    CHECK(ApplySettingAssignment(settings, "gameplay.vibration_strength=-1"));
    CHECK(settings.vibration_strength == 0);
    CHECK(ApplySettingAssignment(settings, "gameplay.screen_shake=120"));
    CHECK(settings.screen_shake == 100);
    CHECK(ApplySettingAssignment(settings, "gameplay.screen_shake=-5"));
    CHECK(settings.screen_shake == 0);

    settings.vibration_strength = 75;
    settings.vibration_combat = true;
    settings.vibration_field = true;
    settings.vibration_ui = true;
    settings.screen_shake = 50;
    ApplyVanillaSettings(settings);
    CHECK(settings.vibration_strength == 0);
    CHECK(!settings.vibration_combat);
    CHECK(!settings.vibration_field);
    CHECK(!settings.vibration_ui);
    CHECK(settings.screen_shake == 0);
    CheckVibrationAccessibilityPresets();
}

void CheckFrameLimitChoiceTokens(const SettingSpec& frame_limit, const SettingSpec& vsync)
{
    CHECK(MatchSettingChoiceToken(frame_limit, "adaptive") == kFrameLimitAdaptive);
    CHECK(MatchSettingChoiceToken(frame_limit, "vsync") == kFrameLimitFollowVsync);
    CHECK(MatchSettingChoiceToken(frame_limit, "144") == core::kFrameLimitFps144);
    CHECK(MatchSettingChoiceToken(frame_limit, "unlimited") == kFrameLimitUnlimited);
    CHECK(MatchSettingChoiceToken(frame_limit, "45") < 0);
    CHECK(MatchSettingChoiceIntValue(frame_limit, 240) == core::kFrameLimitFps240);
    CHECK(MatchSettingChoiceIntValue(frame_limit, 45) < 0);
    CHECK(MatchSettingChoiceToken(vsync, "auto") == platform::kVsyncAuto);
    CHECK(MatchSettingChoiceToken(vsync, "off") == platform::kVsyncOff);
    CHECK(MatchSettingChoiceToken(vsync, "on") == platform::kVsyncOn);
}

void CheckFrameLimitSaveAndReset(const fs::path& file)
{
    Settings def{};
    CHECK(ApplySettingAssignment(def, "video.frame_limit=144"));
    CHECK(def.frame_limit == core::kFrameLimitFps144);
    CHECK(ApplySettingAssignment(def, "video.vsync=on"));
    CHECK(def.vsync_mode == platform::kVsyncOn);
    CHECK(SaveSettings(file, def));
    const std::string saved = ReadTestText(file);
    CHECK(saved.find("[display]") != std::string::npos &&
          saved.find("frame_limit = '144'") != std::string::npos &&
          saved.find("vsync = 'on'") != std::string::npos);
    CHECK(saved.find("[video]") == std::string::npos);
    const Settings reread = ReadSettings(file);
    CHECK(reread.frame_limit == core::kFrameLimitFps144 && reread.vsync_mode == platform::kVsyncOn);

    std::ofstream(file) << "[video]\nvsync = \"auto\"\nframe_limit = 60\n";
    const Settings legacy = ReadSettings(file);
    CHECK(legacy.vsync_mode == platform::kVsyncOff && legacy.frame_limit == kFrameLimitFollowVsync);
    CHECK(ReadTestText(file).find("[video]") == std::string::npos);
    std::ofstream(file) << "schema_version = 1\n"
                           "[display]\nvsync = \"on\"\nframe_limit = \"90\"\n";
    const Settings canonical = ReadSettings(file);
    CHECK(canonical.vsync_mode == platform::kVsyncOn &&
          canonical.frame_limit == core::kFrameLimitFps90);
}

void CheckFrameLimitCliAndPresets()
{
    Settings cli{};
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--frame-limit", "120"}), cli));
    CHECK(cli.frame_limit == core::kFrameLimitFps120);
    CHECK(ApplyCliSettingOverrides(
        Parse({"bof3", "--set", "video.frame_limit=unlimited", "--set", "video.vsync=auto"}), cli));
    CHECK(cli.frame_limit == kFrameLimitUnlimited && cli.vsync_mode == platform::kVsyncAuto);
    CHECK(!ApplyCliSettingOverrides(Parse({"bof3", "--frame-limit", "45"}), cli));

    for (int preset = 0; preset <= static_cast<int>(LookPreset::ModernHd); ++preset)
    {
        Settings styled{};
        styled.widescreen_mode = static_cast<int>(WidescreenMode::Off);
        ApplyLookPreset(styled, preset);
        CHECK(styled.widescreen_mode == static_cast<int>(WidescreenMode::Auto));
    }
    Settings modern_hd{};
    ApplyLookPreset(modern_hd, static_cast<int>(LookPreset::ModernHd));
    CHECK(modern_hd.internal_res == kInternalRes4x);
}

void CheckFrameLimitAndVsync(const fs::path& folder)
{
    Settings def{};
    CHECK(def.vsync_mode == platform::kVsyncOff);
    CHECK(def.frame_limit == kFrameLimitFollowVsync);
    CHECK(!def.decoupled_render);
    CHECK(def.widescreen_mode == static_cast<int>(WidescreenMode::Auto));
    const SettingSpec* frame_limit = FindSetting("video.frame_limit");
    const SettingSpec* vsync = FindSetting("video.vsync");
    const SettingSpec* decoupled = FindSetting("video.decoupled_render");
    CHECK(frame_limit != nullptr && vsync != nullptr && decoupled != nullptr);
    if (frame_limit == nullptr || vsync == nullptr || decoupled == nullptr)
    {
        return;
    }
    CheckFrameLimitChoiceTokens(*frame_limit, *vsync);
    CheckFrameLimitSaveAndReset(folder / "pacing.toml");
    CheckFrameLimitCliAndPresets();

    Settings dec{};
    CHECK(ApplySettingAssignment(dec, "video.decoupled_render=true"));
    CHECK(dec.decoupled_render);
    const fs::path dec_file = folder / "decoupled.toml";
    CHECK(SaveSettings(dec_file, dec));
    const std::string dec_saved = ReadTestText(dec_file);
    CHECK(dec_saved.find("[display]") != std::string::npos &&
          dec_saved.find("decoupled_render = true") != std::string::npos);
    CHECK(ReadSettings(dec_file).decoupled_render);

    Settings cli_dec{};
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--decoupled-render"}), cli_dec));
    CHECK(cli_dec.decoupled_render);
    ApplyVanillaSettings(cli_dec);
    CHECK(!cli_dec.decoupled_render);
    const Options vanilla_opts = Parse({"bof3", "--decoupled-render", "--vanilla"});
    CHECK(vanilla_opts.vanilla);
    Settings cli_vanilla{};
    CHECK(ApplyCliSettingOverrides(vanilla_opts, cli_vanilla));
    ApplyVanillaSettings(cli_vanilla);
    CHECK(!cli_vanilla.decoupled_render);
}

void CheckVideoSettings(const fs::path& folder)
{
    CheckSceneLighting(folder);
    CheckGlowPalette(folder);
    CheckFrameLimitAndVsync(folder);
}

void CheckPackedConfigRejectsInvalidWithoutWriting(const fs::path& folder)
{
    const fs::path user = folder / "packed-user.toml";
    std::ofstream(user) << "schema_version = 1\n[display.resolution]\ninternal_res = 4\n";
    const std::string before = ReadTestText(user);
    Options options;
    options.config = user;

    options.packed_config = "schema_version = 2\n[display.resolution]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "not = [valid";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "schema_version = 1\n[video]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == Settings{}.internal_res);
    CHECK(ReadTestText(user) == before);

    options.packed_config = "schema_version = 1\n[display.resolution]\ninternal_res = 2\n";
    CHECK(ReadLaunchSettings(options, user).internal_res == 2U);
    CHECK(ReadTestText(user) == before);
}

void CheckSettingsFile()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path folder = fs::temp_directory_path() / ("bof3-options-" + std::to_string(stamp));
    fs::create_directories(folder);

    std::ofstream(folder / "good.toml") << "schema_version = 1\n"
                                        << "[disc]\npath = \"/games/bof3\"\n"
                                        << "[display.resolution]\ninternal_res = 2\n"
                                        << "[display.window]\nwidth = 960\nheight = 720\n"
                                        << "[system.log]\nlevel = \"warn\"\n"
                                        << "[input.keys]\ncross = \"J\"\n";
    const Settings good = ReadSettings(folder / "good.toml");
    CHECK(good.disc == "/games/bof3");
    CHECK(good.internal_res == 2);
    CHECK(good.window_width == 960 && good.window_height == 720 && good.log_level == "warn");
    CHECK(ReadSettings(folder / "absent.toml").disc.empty());
    CHECK(ReadSettings({}).disc.empty());

    std::ofstream(folder / "bad.toml") << "[disc]\npath = \n";
    CHECK(ReadSettings(folder / "bad.toml").disc.empty());
    CHECK(ReadTestText(folder / "bad.toml").find("schema_version = 1") != std::string::npos);

    const fs::path cached = folder / "cached.toml";
    CHECK(SaveDiscSetting(cached, "/discs/bof3"));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    CHECK(ReadSettings(cached).disc == "/discs/bof3");
    CHECK(SaveWindowSize(cached, 800, 600));
    CHECK(!fs::exists(fs::path(cached.string() + ".tmp")));
    const Settings resized = ReadSettings(cached);
    CHECK(resized.disc == "/discs/bof3" && resized.window_width == 800 &&
          resized.window_height == 600);
    CHECK(SaveDiscSetting(folder / "good.toml", "/discs/updated"));
    const Settings updated = ReadSettings(folder / "good.toml");
    CHECK(updated.disc == "/discs/updated" && updated.window_width == 960 &&
          updated.window_height == 720);
    CHECK(updated.internal_res == 2);
    Keybindings kept;
    std::string error;
    CHECK(LoadKeybindingsFile(folder / "good.toml", kept, error));
    CHECK(kept.keys[static_cast<std::size_t>(PadButton::Cross)] == std::vector<std::string>{"J"});
    CheckExtendedSettingsAndRebinds(folder / "good.toml", updated, kept);
    CheckGameplayRules(folder);
    CheckVibrationSettings(folder);
    CheckSettingsTableRoundTrip(folder);
    CheckSettingsTableDocsAndCli();
    CheckVideoSettings(folder);
    CheckFastForwardAndMessageSpeed(folder);
    CheckPackedConfigRejectsInvalidWithoutWriting(folder);
    fs::remove_all(folder);
}

void CheckCliOverridesAndConfigPath()
{
    const fs::path folder = fs::temp_directory_path() / "bof3-cli-overrides";
    const Options resolved_cfg = Parse({"bof3"});
    CHECK(ResolveConfigPath(resolved_cfg, folder, "bof3") == (folder / "bof3.toml"));
    Settings cli_applied;
    const Options override_opt =
        Parse({"bof3", "--fullscreen", "--set", "video.aspect=crop_16_9", "--set",
               "audio.volume=0.5", "--set", "qol.title_settings_shortcut=false"});
    std::string override_err;
    CHECK(cli_applied.title_settings_shortcut);
    CHECK(ApplyCliSettingOverrides(override_opt, cli_applied, &override_err));
    CHECK(!cli_applied.title_settings_shortcut);
    constexpr float kHalfVolume = 0.5F;
    CHECK(cli_applied.fullscreen && std::abs(cli_applied.volume - kHalfVolume) < 0.01F);
    constexpr int kCropAspectMode = 3;
    CHECK(cli_applied.aspect_mode == kCropAspectMode);
    CHECK(!ApplySettingAssignment(cli_applied, "unknown.key=1", &override_err));

    fs::create_directories(folder);
    const fs::path file = folder / "launch.toml";
    LaunchOverrides launch;
    launch.file.volume = kHalfVolume;
    CHECK(SaveSettings(file, launch.file));
    launch.launch = launch.file;
    CHECK(ApplyCliSettingOverrides(Parse({"bof3", "--mute-audio", "--set", "audio.volume=0.25"}),
                                   launch.launch, &override_err));
    Settings session = launch.launch;
    session.volume = 1.0F;
    CHECK(SaveSettings(file, session, &launch));
    const Settings saved = ReadSettings(file);
    CHECK(!saved.mute_output && std::abs(saved.volume - 1.0F) < 0.01F);
    fs::remove_all(folder);
}

void CheckRewindScrub()
{
    core::RewindBuffer rewind(
        core::RewindConfig{.max_memory_bytes = 65536U, .keyframe_interval = 4U});
    std::vector<std::uint8_t> state(64U, 0U);
    for (std::uint64_t i = 0; i < 6U; ++i)
    {
        state[0] = static_cast<std::uint8_t>(i + 1U);
        CHECK(rewind.Push(i * 15U, state));
    }
    std::uint64_t vs = 0;
    std::vector<std::uint8_t> out_state;
    CHECK(rewind.PeekAt(2U, vs, out_state) && vs == 30U && out_state[0] == 3U);
    CHECK(rewind.PeekAt(5U, vs, out_state) && vs == 75U && out_state[0] == 6U);
    rewind.TruncateTo(3U);
    CHECK(rewind.Size() == 3U && rewind.VSyncAt(2U) == 30U);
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
    CHECK(corrupt.occupied && corrupt.corrupted);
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
    CHECK(summary.occupied && !summary.corrupted && summary.frame == 420U &&
          summary.timestamp_sec == 1700000000LL && summary.thumb_w == 2U && summary.thumb_h == 2U &&
          summary.thumb_rgb == thumb);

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
    CHECK(core::Log::ParseLevel("warn") == core::Log::Level::Warn &&
          !core::Log::ParseLevel("loud"));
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
    const std::string wrong = WrongDiscSentence(other, test_game, "x");
    CHECK(wrong.find("SLES-02834") != std::string::npos &&
          wrong.find("SLUS-00422") != std::string::npos);
    CHECK(WrongDiscSentence(std::nullopt, test_game, "x")
              .starts_with("This is not a PlayStation disc"));
    CHECK(WrongDiscSentence("SLUS-00422", test_game, "BIN/A.EMI is missing")
              .find("BIN/A.EMI is missing") != std::string::npos);
}

void CheckSearchOrder()
{
    Options options;
    const Settings settings{.disc = "/configured", .internal_res = 3};
    const std::vector<fs::path> want = {"/exe", "/cwd", "/configured"};
    CHECK(DiscCandidates(settings, "/exe", "/cwd") == want);

    CHECK(EffectiveInternalRes(options, settings) == 3);

    options.dump_at = {VBlankAnchor{.event = {}, .offset = 60}};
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
    CHECK(std::abs(custom.sticks.left_deadzone - 0.4F) < 0.001F &&
          std::abs(custom.sticks.left_diagonal - 0.5F) < 0.001F);
    CHECK(std::abs(custom.sticks.right_deadzone - 0.45F) < 0.001F &&
          std::abs(custom.sticks.trigger_threshold - 0.6F) < 0.001F);

    CHECK(ParseKeybindings("[disc]\npath = \"/d\"\n", custom, error));
    CHECK(custom.keys == defaults.keys && custom.pad == defaults.pad &&
          custom.sticks == defaults.sticks);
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
    CHECK(held.shell_active == kHold && held.game_pad == 0U);

    CHECK(ParseKeybindings("[input.pad]\ncross = \"left_stick\"\n", bindings, error));
    router.Configure(bindings);
    const auto custom = router.Update(0U, pad);
    CHECK(custom.shell_active == 0U && (custom.game_pad & Ps1Bit(PadButton::Cross)) != 0U);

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
    CHECK(!menu.radial_held && menu.game_pad == 0U);

    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::RightStick)] = true;
    pad.right_x = 0.90F;
    const RouterOutput radial = router.Update(0, pad);
    CHECK(radial.radial_held &&
          (radial.game_pad & (Ps1Bit(PadButton::R1) | Ps1Bit(PadButton::R3))) == 0U);

    router.SetLayer(InputLayer::Overlay);
    pad = PadDeviceState{};
    pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    const RouterOutput overlay = router.Update(0, pad);
    CHECK(overlay.game_pad == 0U &&
          (overlay.overlay_actions & (1U << static_cast<std::size_t>(PadButton::Cross))) != 0U);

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
    CHECK(ParseVBlankAnchor("1920", anchor) && anchor.event.empty() && anchor.offset == 1920);
    CHECK(ParseVBlankAnchor("image:etc/title+30", anchor) && anchor.event == "image:etc/title" &&
          anchor.offset == 30);
    CHECK(ParseVBlankAnchor("display:2", anchor) && anchor.event == "display:2" &&
          anchor.offset == 0);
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
    CHECK(start != std::string::npos && stop != std::string::npos && stop > start);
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
    CHECK(iface.Load(file, error) && error.empty() && iface.Active());
    const runtime::SimSetup& parsed = fake.applied;
    CHECK(parsed.area == 24 && parsed.scenario == 0 && parsed.battle_group == 1 &&
          parsed.magic == 12 && parsed.menu == 1 && parsed.level == 99 && parsed.zenny == 9999999 &&
          parsed.inventory == "full" && parsed.counters == "max" && parsed.video_mode == "pal" &&
          parsed.has_rng_seed && parsed.rng_seed == 42U);
    CHECK((parsed.party == std::vector<std::uint8_t>{1U, 0U, 2U}));
    CHECK(iface.Apply() && fake.calls == 1);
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
    CHECK(host_only_frames > 0U && sim_frames > 0U);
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
    CHECK(NextCheatMultiplier(1) == 2 && NextCheatMultiplier(2) == 5 &&
          NextCheatMultiplier(5) == 10 && NextCheatMultiplier(10) == 25 &&
          NextCheatMultiplier(25) == 50 && NextCheatMultiplier(50) == 100 &&
          NextCheatMultiplier(100) == 1);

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

class FeatureProbe final : public CFlagFeature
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
        CFlagFeature::Disable();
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
        CFeatureRegistry registry;
        CHECK(registry.Register(reverse_registration ? beta : alpha));
        CHECK(registry.Register(reverse_registration ? alpha : beta));
        CHECK(!registry.Register(duplicate));
        CHECK(registry.Size() == 2U && registry.Find("alpha") == &alpha);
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
    CFeatureRegistry registry;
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
    CDigestLogFeature digest_log;
    digest_log.SetPath(fs::temp_directory_path());
    CFeatureRegistry registry;
    CHECK(registry.Register(feature));
    CHECK(registry.Register(digest_log));
    CHECK(registry.Start(feature));
    CHECK(!registry.Start(digest_log));
    CHECK(registry.EnabledCount() == 0U && registry.TotalHeapBytes() == 0U);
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
    CHECK(feature.HeapBytes() == 0U && !feature.IsEnabled());
    const std::size_t before = CurrentHeapUsedBytes();
    feature.Enable();
    exercise();
    const std::size_t on_reported = feature.HeapBytes();
    const std::size_t on_heap = CurrentHeapUsedBytes();
    CHECK(on_reported > 0U && feature.IsEnabled());
    feature.Disable();
    const std::size_t after = CurrentHeapUsedBytes();
    CHECK(feature.HeapBytes() == 0U && !feature.IsEnabled());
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
        CHECK(it != catalog.end() && it->vanilla_off == f->VanillaDisabled());
        if (f->VanillaDisabled())
        {
            CHECK(!f->IsEnabled() && f->HeapBytes() == 0U);
        }
    }
}

void CheckVanillaFeaturesOff(const fs::path& tmp)
{
    CCheats cheats;
    CRewindFeature rewind(core::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
    CFastForwardFeature ff;
    CInputDisplayFeature input_disp;
    CScreenshotFeature shot;
    CCrashRecorderFeature crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    CHudFeature hud;
    CCrashBackupFeature backup;
    backup.Configure(tmp / "backup");
    CAutoSaveAreaFeature area_save;
    area_save.Configure(tmp / "autosave", "emi/world");
    CFastStoryFeature fast_story;
    CBattleFastForwardFeature battle_ff;
    CLogoSkipFeature logo_skip;
    CWidescreenFeature widescreen;
    CTextureScaleFeature tex_scale;
    CVideoFiltersFeature video_filters;
    CAudioFiltersFeature audio_filters;

    const std::vector<IFeature*> all = {
        &cheats,       &rewind,    &ff,         &input_disp, &shot,
        &crash_rec,    &hud,       &backup,     &area_save,  &fast_story,
        &battle_ff,    &logo_skip, &widescreen, &tex_scale,  &video_filters,
        &audio_filters};
    CFeatureRegistry reg;
    for (IFeature* f : all)
    {
        CHECK(reg.Register(*f));
    }
    CHECK(reg.Size() == all.size() && reg.EnabledCount() == 0U && reg.TotalHeapBytes() == 0U);
    CHECK(reg.EnableAll(/*vanilla=*/true));
    reg.OnSettingsAll(AllFeaturesEnabledSettings(), /*vanilla=*/true);
    CheckFeatureCatalogAndVanillaState(all);
    CHECK(shot.IsEnabled() && shot.HeapBytes() == 0U);
    reg.DisableAll();
}

void CheckPayForUseRewind()
{
    CRewindFeature rewind(core::RewindConfig{.max_memory_bytes = 262144U, .keyframe_interval = 4U});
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
    CCrashRecorderFeature crash_rec;
    crash_rec.Configure(CrashReporterConfig{.hang_timeout_seconds = 0, .install_handlers = false});
    CHudFeature hud;
    CCrashBackupFeature backup;
    backup.Configure(tmp / "backup");
    CAutoSaveAreaFeature area_save;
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

struct CheatHookSpy
{
    int resets = 0;
    bool no_enc = false;
    bool fast_run = false;
    int restore = 0;
    int zenny_req = 0;
    int leveling = 0;
    int zenny = 0;
    int drop = 0;
    int item = 0;
    int story_on = 0;
    int story_off = 0;
};

CheatHookSpy& ActiveCheatSpy()
{
    static CheatHookSpy s_spy;
    return s_spy;
}

constexpr runtime::Gameplay kSpyGameplay{
    .apply_cheats =
        [](const runtime::CheatFrame& frame)
    {
        auto& spy = ActiveCheatSpy();
        spy.no_enc = frame.no_random_encounters;
        spy.fast_run = frame.fast_run;
        spy.restore += frame.restore_party ? 1 : 0;
        spy.zenny_req += frame.max_currency ? 1 : 0;
        spy.leveling = frame.leveling_speed;
        spy.zenny = frame.currency_multiplier;
        spy.drop = frame.drop_rate_multiplier;
        spy.item = frame.item_multiplier;
    },
    .apply_message_speed = [](int multiplier)
    { multiplier != 1 ? ++ActiveCheatSpy().story_on : ++ActiveCheatSpy().story_off; },
    .reset = []() { ++ActiveCheatSpy().resets; },
};

void CheckGameplayReset()
{
    class CEmptyDisc final : public psx::IDiscSource
    {
    public:
        std::optional<psx::DiscFile> Find(std::string_view /*path*/) override
        {
            return std::nullopt;
        }

        bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

        [[nodiscard]] std::string Describe() const override { return {}; }
    };

    CEmptyDisc disc;
    runtime::Game game{};
    game.main = []() {};
    const bool headless = platform::IsHeadlessMode();
    platform::SetHeadlessMode(true);
    auto app = std::make_unique<Session>();
    app->game = &game;
    game.gameplay = kSpyGameplay;
    ActiveCheatSpy().resets = 0;
    CHECK(CreateOrResetMachine(*app, disc, platform::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 1);
    CHECK(CreateOrResetMachine(*app, disc, platform::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 2);
    game.gameplay = {};
    CHECK(CreateOrResetMachine(*app, disc, platform::DefaultVideo()));
    CHECK(ActiveCheatSpy().resets == 2);
    app.reset();
    platform::SetHeadlessMode(headless);
}

void CheckFastRunSpeedSettings()
{
    Settings speed_settings{};
    CHECK(speed_settings.cheats.fast_run_speed == 150);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=175"));
    CHECK(speed_settings.cheats.fast_run_speed == 175);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=250"));
    CHECK(speed_settings.cheats.fast_run_speed == 250);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=300"));
    CHECK(speed_settings.cheats.fast_run_speed == 300);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=9999"));
    CHECK(speed_settings.cheats.fast_run_speed == 300);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=0"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=10"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    CHECK(ApplySettingAssignment(speed_settings, "qol.fast_run_speed=50"));
    CHECK(speed_settings.cheats.fast_run_speed == 50);
    Settings modern{};
    ApplyGameplayPreset(modern, static_cast<int>(GameplayPreset::Modern));
    CHECK(modern.cheats.fast_run && modern.cheats.always_run &&
          modern.cheats.fast_run_speed == 150);
}

void CheckAreaScalingPresets()
{
    Settings modern{};
    ApplyGameplayPreset(modern, static_cast<int>(GameplayPreset::Modern));
    CHECK(modern.cheats.leveling_speed == 150 &&
          modern.cheats.monster_level_scaling == runtime::kAreaScalingDefault);

    Settings independent{};
    independent.cheats.leveling_speed = 200;
    independent.cheats.monster_level_scaling = runtime::kAreaScalingUnder;
    ApplyGameplayPreset(independent, static_cast<int>(GameplayPreset::Modern));
    ApplyGameplayPreset(independent, static_cast<int>(GameplayPreset::Vanilla));
    ApplyGameplayPreset(independent, static_cast<int>(GameplayPreset::Hardcore));
    CHECK(independent.cheats.leveling_speed == 200 &&
          independent.cheats.monster_level_scaling == runtime::kAreaScalingUnder);
}

void CheckAreaScalingSettings()
{
    Settings s{};
    CHECK(s.cheats.leveling_speed == 150 &&
          s.cheats.monster_level_scaling == runtime::kAreaScalingDefault);
    CHECK(s.cheats.field_step_regen == runtime::kFieldStepRegenLight &&
          s.cheats.field_step_regen_percent == 50);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=300"));
    CHECK(s.cheats.leveling_speed == 300);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=400"));
    CHECK(s.cheats.leveling_speed == 400);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=500"));
    CHECK(s.cheats.leveling_speed == 500);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=99999"));
    CHECK(s.cheats.leveling_speed == 500);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=-100"));
    CHECK(s.cheats.leveling_speed == 0);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=0"));
    CHECK(s.cheats.leveling_speed == 0);
    CHECK(ApplySettingAssignment(s, "cheats.leveling_speed=1"));
    CHECK(s.cheats.leveling_speed == 1);
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_scaling=hard"));
    CHECK(s.cheats.monster_level_scaling == runtime::kAreaScalingHard &&
          s.cheats.monster_level_offset == 4 && s.cheats.monster_level_target == 0);
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_scaling=under"));
    CHECK(s.cheats.monster_level_scaling == runtime::kAreaScalingUnder &&
          s.cheats.monster_level_offset == -2 && s.cheats.monster_level_target == 0);
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_offset=-50"));
    CHECK(s.cheats.monster_level_scaling == runtime::kAreaScalingCustom &&
          s.cheats.monster_level_offset == -50);
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_target=255"));
    CHECK(s.cheats.monster_level_scaling == runtime::kAreaScalingCustom &&
          s.cheats.monster_level_target == 255);
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=16"));
    CHECK(s.cheats.world_tier == 16);
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=-5"));
    CHECK(s.cheats.world_tier == -5);
    CHECK(ApplySettingAssignment(s, "cheats.magic_int_scaling=-200"));
    CHECK(s.cheats.magic_int_scaling == -200);
    CHECK(ApplySettingAssignment(s, "cheats.battle_regen_percent=300"));
    CHECK(s.cheats.battle_regen_percent == 300);
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen_percent=-200"));
    CHECK(s.cheats.field_step_regen == runtime::kFieldStepRegenCustom &&
          s.cheats.field_step_regen_percent == -200);
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen=strong"));
    CHECK(s.cheats.field_step_regen == runtime::kFieldStepRegenStrong &&
          s.cheats.field_step_regen_percent == 200);
    CHECK(!ApplySettingAssignment(s, "cheats.monster_level_scaling=bogus"));
    CHECK(!ApplySettingAssignment(s, "cheats.exp_multiplier=2"));
    CHECK(!ApplySettingAssignment(s, "cheats.area_exp_scaling=75"));
    CheckAreaScalingPresets();
}

void CheckCheatFeatureHooks()
{
    CheatHookSpy& spy = ActiveCheatSpy();
    spy = CheatHookSpy{};
    CCheats cheats;
    cheats.BindApply(kSpyGameplay.apply_cheats);
    CFastStoryFeature fast_story;
    fast_story.BindApply(kSpyGameplay.apply_message_speed);
    CFeatureRegistry reg;
    CHECK(reg.Register(cheats));
    CHECK(reg.Register(fast_story));

    Settings s{};
    s.message_speed = kInstantMessageSpeed;
    s.cheats = CheatSettings{.no_random_encounters = true,
                             .fast_run = true,
                             .leveling_speed = 99999,
                             .zenny_multiplier = 3,
                             .drop_rate_multiplier = 0,
                             .item_multiplier = 4};
    CHECK(reg.EnableAll(false));
    reg.OnSettingsAll(s, false);
    cheats.RequestRestoreParty();
    cheats.RequestMaxZenny();

    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 1, .vsync = 1U, .presented = true, .before_step = false});
    CHECK(spy.story_on == 0);
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 2, .vsync = 2U, .presented = true, .before_step = true});
    CHECK(spy.no_enc && spy.fast_run && spy.restore == 1 && spy.zenny_req == 1 &&
          spy.story_on == 1);
    CHECK(spy.leveling == 500 && spy.zenny == 3 && spy.drop == 0 && spy.item == 4);
    reg.OnVBlankAll(
        FeatureVBlankContext{.frame = 3, .vsync = 3U, .presented = true, .before_step = true});
    CHECK(spy.restore == 1 && spy.zenny_req == 1);
    reg.OnSettingsAll(s, true);
    CHECK(!spy.no_enc && spy.story_off == 1);
    reg.DisableAll();
}

void CheckScalingRateSettingsAndHardcoreLock()
{
    namespace sc = runtime::detail;
    Settings rate_settings{};
    CHECK(ApplySettingAssignment(rate_settings, "cheats.rng_mode=lucky"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.learn_rate_mode=fast"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.escape_rate_mode=pity"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.learn_rate_percent=250"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.steal_rate_percent=300"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.escape_rate_percent=175"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.scaling_curve=revamped"));
    CHECK(ApplySettingAssignment(rate_settings, "cheats.max_level=200"));
    CHECK(rate_settings.rng_mode == runtime::RngMode::Lucky &&
          rate_settings.cheats.learn_rate_mode == 4 && rate_settings.cheats.escape_rate_mode == 3 &&
          rate_settings.cheats.learn_rate_percent == 250 &&
          rate_settings.cheats.steal_rate_percent == 300 &&
          rate_settings.cheats.escape_rate_percent == 175 &&
          rate_settings.cheats.scaling_curve == 1 && rate_settings.cheats.max_level == 200);
    CCheats rng_cheats;
    rng_cheats.OnSettings(rate_settings);
    CHECK(rng_cheats.RngMode() == static_cast<int>(runtime::RngMode::Lucky));
    rng_cheats.SetHardcoreLocked(true);
    rng_cheats.OnSettings(rate_settings);
    CHECK(rng_cheats.RngMode() == 0);

    std::uint64_t acc = 0U;
    CHECK(sc::StepFixedPointPool(acc, 55000U, sc::kFixedPointScale, 10U, 100U, true, 1U) == 5U);
    CHECK(sc::StepFixedPointPool(acc, 55000U, sc::kFixedPointScale, 15U, 100U, true, 1U) == 6U);
    acc = 0U;
    CHECK(sc::StepFixedPointPool(acc, 999999U, sc::kFixedPointScale, 5U, 100U, false, 1U) == 4U);
    CHECK(sc::StepFixedPointPool(acc, 999999U, sc::kFixedPointScale, 5U, 100U, false, 0U) == 5U);

    CHECK(sc::AreaPresetOffset(sc::kAreaScalingHard) == 4);
    CHECK(sc::FieldRegenModeForPercent(200) == sc::kFieldStepRegenStrong);
    CHECK(sc::FieldRegenModeForPercent(-100) == sc::kFieldStepRegenCustom);
    CHECK(sc::EffectiveFieldRegenPercent(sc::kFieldStepRegenOff, 50) == 0);
    CHECK(sc::EffectiveFieldRegenPercent(sc::kFieldStepRegenCustom, -250) == -250);
    CHECK(NextLevelingSpeed(150) == 175 && NextLevelingSpeed(1000) == 50);
}

void CheckScalingMathPrimitives()
{
    namespace sc = runtime::detail;
    CHECK(sc::SoftCap(500, 200) == 350);
    CHECK(sc::SoftCap(150, 200) == 150);
    CHECK(sc::CombatScalePercent(350, 400, 100, false) == 188);
    CHECK(sc::CombatScalePercent(350, 400, 100, true) == 207);
    CHECK(sc::CombatScalePercent(350, 400, -1000, false) == 1);
    CHECK(sc::ScalePercentRoundPositive(200, 0, 32767) == 1);
    CHECK(sc::ScalePercentRoundPositive(200, 100000, 32767) == 32767);
    CHECK(sc::ScalePercentRound(200, 0, 32767) == 0);
    CHECK(sc::MultiplyCapped(200, 0, 32767) == 0);
    CHECK(sc::MultiplyCapped(INT64_MAX / 2, 10, sc::kSafeRewardCeiling) == sc::kSafeRewardCeiling);
    CHECK(sc::ScalePowerLaw(100, 9999, 1, 5.0, 1, sc::kEnemyExpCap) == sc::kEnemyExpCap);
    CHECK(sc::ScalePowerLaw(100, 1, 9999, 5.0, 1, sc::kEnemyExpCap) == 1);

    // 3-stage non-linear curve monotonicity, continuity, and sub-quadratic endgame landing.
    const sc::StageCurveSpec lvl_rev = sc::LevelCurveSpec(sc::ScaleCurve::Revamped);
    CHECK(sc::EvalStageCurve(1.0, lvl_rev) == 1.0);
    CHECK(sc::EvalStageCurve(20.0, lvl_rev) == 20.0);
    CHECK(sc::EvalStageCurve(50.0, lvl_rev) > 50.0);
    CHECK(sc::EvalStageCurve(150.0, lvl_rev) > sc::EvalStageCurve(99.0, lvl_rev));
    CHECK(sc::EvalStageCurve(255.0, lvl_rev) > sc::EvalStageCurve(150.0, lvl_rev));
    CHECK(sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Surge) >
          sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Revamped));
    CHECK(sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Revamped) >
          sc::EvalEffectiveStat(250, 200, sc::ScaleCurve::Classic));
    CHECK(sc::EvalTrueHit2RN(90) == 98);
    CHECK(sc::EvalTrueHit2RN(50) == 50);
    CHECK(sc::EvalTrueHit2RN(10) == 2);
    CHECK(sc::EvalRationalMitigation(100.0, 100.0) == 0.5);
    CHECK(sc::EvalComebackBonusPct(100, 1000, true, sc::ScaleCurve::Revamped) > 0);
    CHECK(sc::EvalComebackBonusPct(500, 1000, true, sc::ScaleCurve::Revamped) == 0);
    CHECK(sc::EvalLearnDenomFair(48, 0) == 32 && sc::EvalLearnDenomFair(48, 4) == 1);
    CHECK(sc::EvalLearnDenomSmooth(48, 0) == 8 && sc::EvalLearnDenomSmooth(48, 3) == 1);
    CHECK(sc::EvalLearnDenomFast(48, 0) == 4 && sc::EvalLearnDenomFast(48, 2) == 1);
    CHECK(sc::ApplyLearnRatePercent(48, 0) == 0 && sc::ApplyLearnRatePercent(48, 1) == 255);
    CHECK(sc::ApplyEscapeRatePercent(32, 0) == -1 && sc::ApplyEscapeRatePercent(40, 200) == 64);
    CHECK(sc::ApplyStealRatePercent(16, 0) == 0 && sc::ApplyStealRatePercent(200, 200) == 256);
    CheckScalingRateSettingsAndHardcoreLock();
}

void CheckHarmonicSpeedCadence()
{
    namespace sc = runtime::detail;
    constexpr std::array<int, 6> kRates = {0, 1, 2, 4, 8, 16};
    for (const int base_idx : {3, 4})
    {
        const double base_frames =
            16.0 / static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        const double min_pct = 100.0 * static_cast<double>(kRates[1]) /
                               static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        const double max_pct = 100.0 * static_cast<double>(kRates[5]) /
                               static_cast<double>(kRates[static_cast<std::size_t>(base_idx)]);
        for (int speed_pct = sc::kFastRunSpeedMinPercent; speed_pct <= sc::kFastRunSpeedMaxPercent;
             speed_pct += 5)
        {
            int accum = 0;
            double total_frames = 0.0;
            constexpr int kSteps = 20000;
            for (int step = 0; step < kSteps; ++step)
            {
                const int idx = sc::SelectHarmonicSpeedIndex(base_idx, speed_pct, accum);
                CHECK(idx >= 1 && idx <= 5);
                total_frames += 16.0 / static_cast<double>(kRates[static_cast<std::size_t>(idx)]);
            }
            const double actual_pct =
                100.0 * (static_cast<double>(kSteps) * base_frames) / total_frames;
            const double expected_pct =
                std::clamp(static_cast<double>(speed_pct), min_pct, max_pct);
            const double rel_err = std::abs(actual_pct - expected_pct) / expected_pct;
            CHECK(rel_err < 0.0005);
        }
    }
}

void CheckEncounterPackScalingMath()
{
    namespace sc = runtime::detail;
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingOff, 10, 0, 20) ==
          sc::kRetailEncounterSpawnChances);
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingEqual, 0, 0, 20) ==
          sc::kRetailEncounterSpawnChances);
    const auto close_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingClose, 0, 0, 20);
    const auto under_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingUnder, 0, 0, 20);
    const auto tiny_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingCustom, -5, 0, 20);
    const auto over_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingOver, 0, 0, 20);
    const auto hard_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingHard, 0, 0, 20);
    const auto max_chances = sc::ComputeEncounterSpawnChances(sc::kAreaScalingCustom, 0, 35, 20);
    CHECK(close_chances[0] == 0x10U && under_chances[0] == 0x10U && tiny_chances[0] == 0x10U);
    CHECK(close_chances[1] < sc::kRetailEncounterSpawnChances[1]);
    CHECK(under_chances[1] < close_chances[1] && under_chances[3] < close_chances[3]);
    CHECK(tiny_chances[1] <= 0x02U && tiny_chances[2] == 0U && tiny_chances[7] == 0U);
    CHECK(over_chances[0] == 0x10U && over_chances[3] > sc::kRetailEncounterSpawnChances[3]);
    CHECK(hard_chances[3] == 0x10U && hard_chances[7] > over_chances[7]);
    for (const std::uint8_t chance : max_chances)
    {
        CHECK(chance == 0x10U);
    }
    CHECK(sc::ComputeEncounterSpawnChances(sc::kAreaScalingCustom, std::numeric_limits<int>::min(),
                                           0, 20)[0] == 0x10U);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingOff, 20, 0, 20) == 0);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 3, 0, 20) == 0);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingHard, 0, 0, 20) == 1);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 7, 0, 20) == 1);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 8, 0, 20) == 2);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 11, 0, 20) == 2);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 12, 0, 20) == 3);
    CHECK(sc::ComputeScalingReinforcementCount(sc::kAreaScalingCustom, 0, 50, 20) == 3);
    CHECK(sc::ScaleEnemyAbilityPower(100, 10, 10, 0, sc::kDamageCapUncapped) == 100);
    CHECK(sc::ScaleEnemyAbilityPower(0, 10, 40, 0, sc::kDamageCapUncapped) == 0);
    CHECK(sc::ScaleEnemyAbilityPower(100, 0, 40, 0, sc::kDamageCapUncapped) == 100);
    CHECK(sc::ScaleEnemyAbilityPower(100, 10, 40, 0, sc::kDamageCapUncapped) > 300);
    CHECK(sc::ScaleEnemyAbilityPower(100, 40, 10, 0, sc::kDamageCapUncapped) < 40);
    CHECK(sc::ScaleEnemyAbilityPower(20000, 10, 40, 0, sc::kDamageCapUncapped) ==
          sc::kDamageCapUncapped);
}

void CheckCompleteScalingArchitecture()
{
    namespace sc = runtime::detail;
    // 1. Tougher unified enemy stat exponents (HP 1.30, AP 1.05, core 1.08, AGI 0.65).
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 20}) == 246);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 60}) == 1027);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Ap,
                              .base_level = 10,
                              .effective_level = 20}) == 207);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Power,
                              .base_level = 10,
                              .effective_level = 20}) == 211);
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Agility,
                              .base_level = 10,
                              .effective_level = 20}) == 157);
    CHECK(sc::ScaleEnemyStat({.value = 65535,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 40,
                              .at_sentinel = true}) == 65535);

    // 2. Closed-loop opposed factor, triage urgency, and encounter difficulty.
    CHECK(sc::EvalOpposedFactorPct(200, 200, 100, sc::ScaleCurve::Classic) == 100);
    CHECK(sc::EvalOpposedFactorPct(200, 0, 100, sc::ScaleCurve::Classic) == 100);
    CHECK(sc::EvalOpposedFactorPct(500, 100, 200, sc::ScaleCurve::Classic) <= sc::kOpposedMaxPct);
    CHECK(sc::EvalOpposedFactorPct(100, 500, 200, sc::ScaleCurve::Classic) >= sc::kOpposedMinPct);
    CHECK(sc::EvalTriageUrgencyPct(500, 1000) == 100);
    CHECK(sc::EvalTriageUrgencyPct(100, 1000) > 100);
    CHECK(sc::EvalEncounterDifficultyPct(0, 0) == 100);
    CHECK(sc::EvalEncounterDifficultyPct(4, 1) > 100);

    // 3. All 9 typed domain entrypoints + zero double-scaling checks.
    const sc::CombatStatBlock mage{
        .max_hp = 1200, .power = 100, .defense = 100, .intelligence = 300};
    const sc::CombatStatBlock tank{
        .max_hp = 2000, .power = 200, .defense = 350, .agility = 100, .intelligence = 80};
    CHECK(sc::ScaleAbilityDamage({.value = 500,
                                  .category = sc::AbilityScaleCategory::PercentHp,
                                  .attacker = mage,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 40}) == 500);
    CHECK(sc::ScaleAbilityDamage({.value = 500,
                                  .category = sc::AbilityScaleCategory::InstantDeath,
                                  .attacker = mage,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 40}) == 500);
    CHECK(sc::ScaleAbilityDamage({.value = 500,
                                  .category = sc::AbilityScaleCategory::Breath,
                                  .attacker = mage,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 40}) == 500);
    CHECK(sc::ScaleAbilityDamage({.value = 500,
                                  .category = sc::AbilityScaleCategory::PhysicalAttack,
                                  .attacker = mage,
                                  .defender = tank,
                                  .skill_pwr_scaling = 100}) <
          sc::ScaleAbilityDamage({.value = 500,
                                  .category = sc::AbilityScaleCategory::PhysicalAttack,
                                  .attacker = mage,
                                  .skill_pwr_scaling = 100}));
    CHECK(sc::ScaleHealAmount({.value = 200,
                               .caster_int = 200,
                               .target_hp = 100,
                               .target_max_hp = 1000,
                               .healing_int_scaling = 100,
                               .is_party = true}) > sc::ScaleHealAmount({.value = 200,
                                                                         .caster_int = 200,
                                                                         .target_hp = 900,
                                                                         .target_max_hp = 1000,
                                                                         .healing_int_scaling = 100,
                                                                         .is_party = true}));
    CHECK(sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .target_max_pool = 999,
                               .healing_int_scaling = 0}) == 100);
    CHECK(sc::ScaleItemEffect({.value = 100,
                               .kind = sc::ItemEffectKind::HealHp,
                               .target_max_pool = 3996,
                               .healing_int_scaling = 0}) == 200);
    CHECK(sc::ScaleRegenStep(
              {.kind = sc::RegenKind::Equipment, .value = 1, .max_pool = 999, .percent = 0}) == 1);
    CHECK(sc::ScaleRegenStep(
              {.kind = sc::RegenKind::Equipment, .value = 1, .max_pool = 2000, .percent = 0}) == 2);
    CHECK(sc::ScaleHazardDamage({.value = 10, .max_hp = 999, .enemy_scaling_active = true}) == 10);
    CHECK(sc::ScaleHazardDamage({.value = 10, .max_hp = 3996, .enemy_scaling_active = true}) == 20);
    CHECK(sc::ScaleEconomyPrice({.kind = sc::EconomyKind::InnCost, .value = 200, .percent = 100}) ==
          200);
    CHECK(sc::ScaleAdventureRate(
              {.kind = sc::AdventureKind::FishingBiteChance, .value = 7, .factor = 3}) == 16);

    // 4. Signed Dragon Trial (Whelp V..I, Standard, Brood I..XII, Kaiser XIII..XVI) + log post-99.
    CHECK(sc::EvalHyperbolicCap(0.0, 1.0, sc::kMagicWardHalfK) == 0.0);
    CHECK(sc::EvalHyperbolicCap(250.0, 1.0, sc::kMagicWardHalfK) == 0.5);
    CHECK(sc::EvalHyperbolicCap(100000.0, 1.0, sc::kMagicWardHalfK) < 1.0);
    const sc::WorldTierProfile std99 = sc::EvalWorldTierProfile(0, 99, 99);
    const sc::WorldTierProfile std200 = sc::EvalWorldTierProfile(0, 200, 255);
    CHECK(std99.hp_mult == 1.0 && std99.exp_mult == 1.0 && std99.pack_delta == 0);
    CHECK(std200.hp_mult == 1.0 && std200.core_mult == 1.0 && std200.rate_bonus_pct == 0);
    const sc::WorldTierProfile whelp5 = sc::EvalWorldTierProfile(-5, 30, 99);
    CHECK(whelp5.hp_mult < 0.40 && whelp5.core_mult < 0.60 && whelp5.exp_mult >= 0.65);
    const sc::WorldTierProfile brood8_30 = sc::EvalWorldTierProfile(8, 30, 99);
    const sc::WorldTierProfile brood8_99 = sc::EvalWorldTierProfile(8, 99, 99);
    const sc::WorldTierProfile kaiser16_180 = sc::EvalWorldTierProfile(16, 180, 255);
    CHECK(brood8_30.hp_mult > 4.5 && brood8_30.pack_delta == 2 && brood8_30.rate_bonus_pct == 64);
    CHECK(brood8_99.hp_mult > brood8_30.hp_mult && brood8_99.exp_mult > brood8_30.exp_mult);
    CHECK(kaiser16_180.hp_mult > brood8_99.hp_mult && kaiser16_180.exp_mult > brood8_99.exp_mult);

    // 5. Harder Boss Scaling (exponents, Dragon Trial +3%/tier bonus, +25% reward, no
    // double-scale).
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = true}) > sc::ScaleEnemyStat({.value = 100,
                                                                      .kind = sc::EnemyStatKind::Hp,
                                                                      .base_level = 10,
                                                                      .effective_level = 20,
                                                                      .is_boss = false}));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Ap,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = true}) > sc::ScaleEnemyStat({.value = 100,
                                                                      .kind = sc::EnemyStatKind::Ap,
                                                                      .base_level = 10,
                                                                      .effective_level = 20,
                                                                      .is_boss = false}));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Power,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = true}) >
          sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Power,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = false}));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Agility,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = true}) >
          sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Agility,
                              .base_level = 10,
                              .effective_level = 20,
                              .is_boss = false}));
    CHECK(sc::ScaleEnemyStat({.value = 100,
                              .kind = sc::EnemyStatKind::Hp,
                              .base_level = 20,
                              .effective_level = 20,
                              .world_tier = 16,
                              .is_boss = true}) > sc::ScaleEnemyStat({.value = 100,
                                                                      .kind = sc::EnemyStatKind::Hp,
                                                                      .base_level = 20,
                                                                      .effective_level = 20,
                                                                      .world_tier = 16,
                                                                      .is_boss = false}));
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::MagicAttack,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 20,
                                  .is_boss = true}) >
          sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::MagicAttack,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 20,
                                  .is_boss = false}));
    CHECK(sc::ScaleAbilityDamage({.value = 100,
                                  .category = sc::AbilityScaleCategory::Breath,
                                  .enemy_base_level = 10,
                                  .enemy_effective_level = 40,
                                  .is_boss = true}) == 100);
    CHECK(sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 20,
                           .is_boss = true}) > sc::ScaleReward({.kind = sc::RewardKind::EnemyExp,
                                                                .value = 100,
                                                                .base_level = 10,
                                                                .effective_level = 20,
                                                                .is_boss = false}));
    CHECK(sc::ScaleReward({.kind = sc::RewardKind::EnemyZenny,
                           .value = 100,
                           .base_level = 10,
                           .effective_level = 10,
                           .world_tier = 0,
                           .is_boss = true}) == 100);
}

void CheckCheatsAndFastStory()
{
    CheckScalingMathPrimitives();
    CheckEncounterPackScalingMath();
    CheckCompleteScalingArchitecture();
    CheckHarmonicSpeedCadence();
    CheckFastRunSpeedSettings();
    CheckAreaScalingSettings();
    CheckCheatFeatureHooks();
}

void CheckCrashBackupRecovery(const fs::path& tmp)
{
    CCrashBackupFeature backup;
    backup.Configure(tmp / "bak");
    backup.Enable();
    backup.ScratchBuffer().assign(32768U, 0xA5U);
    CHECK(backup.CommitCapture(nullptr, 100U, 1U) && backup.HeapBytes() == 0U &&
          fs::exists(backup.BackupPath()));
    Settings minutely{};
    minutely.crash_backup_minutes = 1;
    backup.OnSettings(minutely);
    // A session that crashed before its first capture leaves a marker newer than the backup,
    // which belongs to an earlier session that ended cleanly: nothing is offered.
    std::ofstream(backup.MarkerPath()) << "x";
    fs::last_write_time(backup.MarkerPath(),
                        fs::last_write_time(backup.BackupPath()) + std::chrono::seconds(2));
    backup.BeginSession(true, false);
    CHECK(!backup.HasPendingPrompt() && fs::exists(backup.MarkerPath()));
    // The played session crashes after capturing; a tool run must not consume the recovery.
    fs::last_write_time(backup.BackupPath(),
                        fs::last_write_time(backup.MarkerPath()) + std::chrono::seconds(2));
    backup.BeginSession(false, false);
    CHECK(!backup.HasPendingPrompt() && !backup.ShouldCapture(1000000U, 1U));
    backup.EndSession();
    CHECK(fs::exists(backup.MarkerPath()));
    const auto crashed_marker = fs::last_write_time(backup.MarkerPath());
    backup.BeginSession(true, false);
    CHECK(backup.HasPendingPrompt());
    // Until the recovery is decided the crashed session's marker stays, even across a settings
    // change, and nothing is captured over the backup.
    backup.OnSettings(minutely);
    CHECK(fs::last_write_time(backup.MarkerPath()) == crashed_marker &&
          !backup.ShouldCapture(1000000U, 1U) && !backup.MarkerUnwritable());
    backup.ResolvePendingRecovery();
    // A rewind restarts the interval instead of waiting for the old clock.
    backup.RecordCapture(1000000U, 1U);
    CHECK(!backup.ShouldCapture(1000U, 1U));
    CHECK(backup.ShouldCapture(1000U + CCrashBackupFeature::kVBlanksPerMinute, 1U));
    const fs::path kept = backup.SetAsideFailedBackup();
    CHECK(!kept.empty() && fs::exists(kept) && !fs::exists(backup.BackupPath()));
    // An earlier failed backup is never replaced; the new one stays and is not captured over.
    std::ofstream(backup.BackupPath()) << "second";
    CHECK(backup.SetAsideFailedBackup().empty() && fs::exists(backup.BackupPath()));
    CHECK(!backup.ShouldCapture(1000U + (2U * CCrashBackupFeature::kVBlanksPerMinute), 1U));
    // Turning backups off releases the marker; turning them on mid-play claims it again.
    backup.OnSettings(Settings{});
    CHECK(!fs::exists(backup.MarkerPath()));
    backup.OnSettings(minutely);
    CHECK(fs::exists(backup.MarkerPath()));
    backup.EndSession();
    CHECK(!fs::exists(backup.MarkerPath()));
}

void CheckAreaAutoSaveAndBackup()
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        return;
    }
    const std::array<runtime::ProgramImage, 2> imgs = {{
        MakeBossImage("emi/world00/area024/14", {}, kFirstWordA, kFirstWordA),
        MakeBossImage("emi/battle/battle/03", {}, kTable, kFirstWordB),
    }};
    runtime::OverlayRegistry ov(imgs);
    CBattleFastForwardFeature battle_ff;
    battle_ff.ConfigurePrefixes("emi/battle/", "emi/boss/");
    Settings s{};
    s.battle_fast_forward = true;
    s.fast_forward_speed = kMaxFastForwardSpeed;
    s.auto_save_area = true;
    battle_ff.OnSettings(s);
    ov.Activate(imgs[0]);
    battle_ff.OnImagesChanged(ov);
    CHECK(!battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == 0U);
    ov.Activate(imgs[1]);
    battle_ff.OnImagesChanged(ov);
    CHECK(battle_ff.IsBattleActive() && battle_ff.ActiveSteps() == kMaxFastForwardSpeed);

    const fs::path tmp = fs::temp_directory_path() / "bof3-feat-behav-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    CAutoSaveAreaFeature area_save;
    area_save.Configure(tmp / "auto", "emi/world");
    area_save.OnSettings(s);
    ov.Activate(imgs[0]);
    area_save.OnImagesChanged(ov);
    CHECK(!area_save.ShouldCapture(5000U));
    CHECK(!area_save.ShouldCapture(3000U));
    CHECK(area_save.ShouldCapture(3000U + CAutoSaveAreaFeature::kAreaSettleVBlanks));
    const std::array<std::uint8_t, 4> snap_bytes = {1U, 2U, 3U, 4U};
    CHECK(area_save.Writer().Commit(area_save.SavePath(), nullptr, snap_bytes));
    area_save.MarkCaptured();
    CHECK(fs::exists(AutoSaveStatePath(tmp / "auto")) && !area_save.ShouldCapture(500U));

    CheckCrashBackupRecovery(tmp);
    fs::remove_all(tmp);
}

void CheckVanillaLookPresetMatchesVanilla()
{
    Settings preset{};
    preset.widescreen_mode = 2;
    preset.aa_mode = 2;
    preset.post_aa_mode = 1;
    preset.display_effect = 2;
    ApplyLookPreset(preset, static_cast<int>(LookPreset::Vanilla));
    Settings vanilla{};
    vanilla.widescreen_mode = 2;
    vanilla.internal_res = 4U;
    vanilla.aa_mode = 2;
    vanilla.post_aa_mode = 1;
    vanilla.display_effect = 2;
    ApplyVanillaSettings(vanilla);
    CHECK(!preset.precise_geometry && !vanilla.precise_geometry);
    CHECK(preset.widescreen_mode == 4 && vanilla.widescreen_mode == 4);
    CHECK(preset.internal_res == vanilla.internal_res &&
          preset.aspect_mode == vanilla.aspect_mode && preset.aa_mode == vanilla.aa_mode &&
          preset.texture_scale == vanilla.texture_scale &&
          preset.tex_3d_filter == vanilla.tex_3d_filter &&
          preset.present_shader == vanilla.present_shader &&
          preset.post_aa_mode == vanilla.post_aa_mode &&
          preset.display_effect == vanilla.display_effect &&
          preset.dither_mode == vanilla.dither_mode && preset.color_24bit == vanilla.color_24bit &&
          preset.chroma_smooth == vanilla.chroma_smooth &&
          preset.linear_filter == vanilla.linear_filter &&
          preset.texture_policy == vanilla.texture_policy &&
          preset.motion_interpolation == vanilla.motion_interpolation);
    CHECK(DetectLookPreset(preset) == static_cast<int>(LookPreset::Vanilla));
    CHECK(DetectLookPreset(Settings{}) == static_cast<int>(LookPreset::Vanilla));
}

void CheckLookPresetDetection()
{
    for (int preset = 0; preset <= static_cast<int>(LookPreset::ModernHd); ++preset)
    {
        Settings ps{};
        ps.widescreen_mode = 2;
        ApplyLookPreset(ps, preset);
        CHECK(ps.widescreen_mode == 4);
        CHECK(DetectLookPreset(ps) == preset);
    }
    Settings custom{};
    ApplyLookPreset(custom, static_cast<int>(LookPreset::ModernHd));
    custom.post_aa_mode = 0;
    custom.display_effect = 3;
    CHECK(DetectLookPreset(custom) == static_cast<int>(LookPreset::Custom));
    CheckVanillaLookPresetMatchesVanilla();
}

void CheckFeatureBehaviors()
{
    CheckGameplayReset();
    CheckCheatsAndFastStory();
    CheckAreaAutoSaveAndBackup();

    static int s_ws_extra = -1;
    static int s_tex_scale = -1;
    static int s_tex_algo = -1;
    s_ws_extra = s_tex_scale = s_tex_algo = -1;
    CWidescreenFeature widescreen;
    widescreen.BindApply([](int /*aspect*/, int extra) { s_ws_extra = extra; });
    CTextureScaleFeature tex_scale;
    tex_scale.BindApply(
        [](int scale, int algo)
        {
            s_tex_scale = scale;
            s_tex_algo = algo;
        });
    CFeatureRegistry host_reg;
    CHECK(host_reg.Register(widescreen));
    CHECK(host_reg.Register(tex_scale));
    Settings s{};
    s.widescreen_mode = 2;
    s.texture_scale = 4;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == 54 && s_tex_scale == 4 && s_tex_algo == 1);
    s.widescreen_mode = 4;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == CWidescreenFeature::kExtraColsAuto);
    s.widescreen_mode = 5;
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == 80);
    s.widescreen_mode = static_cast<int>(WidescreenMode::Aspect32x10);
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == CWidescreenFeature::kExtraCols32x10);
    s.widescreen_mode = static_cast<int>(WidescreenMode::Aspect32x9);
    host_reg.OnSettingsAll(s, false);
    CHECK(s_ws_extra == CWidescreenFeature::kExtraCols32x9);
    host_reg.OnSettingsAll(s, true);
    CHECK(s_ws_extra == 0 && s_tex_scale == 0 && s_tex_algo == 1);
    CheckLookPresetDetection();
}

void AssignUnboundScalingCheats(Settings& s)
{
    CHECK(ApplySettingAssignment(s, "cheats.magic_int_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.battle_regen_percent=300"));
    CHECK(ApplySettingAssignment(s, "cheats.healing_int_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.skill_pwr_scaling=300"));
    CHECK(ApplySettingAssignment(s, "cheats.crit_agi_scaling=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.turn_speed_scaling=300"));
    CHECK(ApplySettingAssignment(s, "cheats.field_step_regen_percent=-200"));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_offset=-50"));
    CHECK(ApplySettingAssignment(s, "cheats.monster_level_target=255"));
    CHECK(ApplySettingAssignment(s, "cheats.dragon_trial=16"));
    CHECK(s.cheats.world_tier == 16);
    CHECK(ApplySettingAssignment(s, "qol.fairy_speed=1"));
    CHECK(s.cheats.fairy_speed == 1);
    CHECK(ApplySettingAssignment(s, "qol.fairy_speed=10"));
    CHECK(s.cheats.fairy_speed == 10);
    CHECK(ApplySettingAssignment(s, "cheats.encounter_rate=0"));
    CHECK(s.cheats.encounter_rate == 0);
    CHECK(ApplySettingAssignment(s, "cheats.encounter_rate=400"));
    CHECK(ApplySettingAssignment(s, "cheats.bench_exp_percent=0"));
    CHECK(s.cheats.bench_exp_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.bench_exp_percent=200"));
    CHECK(ApplySettingAssignment(s, "cheats.ap_cost_percent=0"));
    CHECK(s.cheats.ap_cost_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.ap_cost_percent=300"));
    CHECK(ApplySettingAssignment(s, "cheats.dragon_ap_percent=0"));
    CHECK(s.cheats.dragon_ap_percent == 0);
    CHECK(ApplySettingAssignment(s, "cheats.dragon_ap_percent=300"));
}

void CheckCustomPresetTOMLLoading(const fs::path& tmp, const fs::path& cfg)
{
    const std::string_view preset_toml = R"(
schema = 1
name = "Extreme"
description = "Test unlocked values"

[cheats.rewards]
leveling_speed = 0
zenny_multiplier = 0

[gameplay.speed]
fast_forward_speed = 50
)";
    Settings preset_out{};
    std::string err;
    CHECK(LoadPresetToml(preset_toml, {}, preset_out, &err));
    CHECK(preset_out.cheats.leveling_speed == 0 && preset_out.cheats.zenny_multiplier == 0);
    CHECK(preset_out.fast_forward_speed == 50U);
    const std::string_view inline_presets = R"(
schema = 1

[presets.mega]
"cheats.zenny_multiplier" = 10
"qol.message_speed" = 16
)";
    CHECK(LoadPresetToml(inline_presets, "mega", preset_out, &err));
    CHECK(preset_out.cheats.zenny_multiplier == 10 && preset_out.message_speed == 16);
    Settings unchanged = preset_out;
    CHECK(!LoadPresetToml("schema = 2\n[cheats.rewards]\nzenny_multiplier = 9\n", {}, unchanged,
                          &err));
    CHECK(!LoadPresetToml("schema = 1\n[cheats.rewards]\nbogus_key = 1\n", {}, unchanged, &err));
    CHECK(unchanged.cheats.zenny_multiplier == 10);
    const fs::path pfile = tmp / "presets" / "turbo.toml";
    const std::string pbody = "schema = 1\n[cheats.rewards]\nitem_multiplier = 7\n";
    CHECK(core::WriteFileAtomic(
        pfile, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(pbody.data()),
                                             pbody.size())));
    const auto names = ListCustomPresets(tmp / "presets");
    CHECK(names.size() == 1U && names[0] == "turbo");
    CHECK(LoadPresetFromDirectory(tmp / "presets", "turbo", preset_out, &err));
    CHECK(preset_out.cheats.item_multiplier == 7);
    CHECK(!LoadPresetFromDirectory(tmp / "presets", "../escape", preset_out, &err));
    const std::string cfg_with_preset =
        "schema_version = 1\n\n[presets.custom_run]\n\"cheats.leveling_speed\" = 420\n";
    CHECK(core::WriteFileAtomic(
        cfg,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(cfg_with_preset.data()),
                                      cfg_with_preset.size())));
    CHECK(LoadPresetToml(cfg_with_preset, "custom_run", preset_out, &err));
    CHECK(preset_out.cheats.leveling_speed == 420);
}

void CheckUnboundTomlRoundTripAndLocks(const Settings& s)
{
    const fs::path tmp = fs::temp_directory_path() / "bof3-unbound-presets-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "presets");
    const fs::path cfg = tmp / "bof3.toml";
    CHECK(SaveSettings(cfg, s));
    const Settings loaded = ReadSettings(cfg);
    CHECK(loaded.fast_forward_speed == 77U && loaded.message_speed == 32);
    CHECK(loaded.cheats.zenny_multiplier == 10 && loaded.cheats.drop_rate_multiplier == 10);
    CHECK(loaded.cheats.item_multiplier == 0 && loaded.cheats.fish_multiplier == 10);
    CHECK(loaded.cheats.shop_buy_percent == 10 && loaded.cheats.shop_sell_percent == 300);
    CHECK(loaded.cheats.magic_int_scaling == -200 && loaded.cheats.battle_regen_percent == 300);
    CHECK(loaded.cheats.monster_level_offset == -50 && loaded.cheats.monster_level_target == 255);
    CHECK(loaded.cheats.world_tier == 16);
    CHECK(loaded.cheats.fairy_speed == 10);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(loaded.rewind_memory_mb == 4096 && loaded.crash_backup_minutes == 1440);
    }
    Settings vanilla = loaded;
    ApplyVanillaSettings(vanilla);
    CHECK(vanilla.cheats.zenny_multiplier == 1 && vanilla.cheats.leveling_speed == 150);
    CHECK(vanilla.cheats.shop_buy_percent == 100 && vanilla.cheats.magic_int_scaling == 0);
    CHECK(vanilla.cheats.world_tier == 0);
    CHECK(vanilla.cheats.fairy_speed == 1 && vanilla.message_speed == 1);
    CHECK(vanilla.fast_forward_speed == kDefaultFastForwardSpeed);
    CCheats cheats;
    cheats.SetHardcoreLocked(true);
    cheats.SetSettings(loaded.cheats);
    cheats.Enable();
    CHECK(cheats.IsHardcoreLocked() && !cheats.IsEnabled());
    CheckCustomPresetTOMLLoading(tmp, cfg);
    fs::remove_all(tmp);
}

void CheckUnboundCheatsAndCustomPresets()
{
    Settings s{};
    CHECK(ApplySettingAssignment(s, "qol.fast_forward_speed=77"));
    CHECK(s.fast_forward_speed == 77U);
    CHECK(ApplySettingAssignment(s, "qol.message_speed=32"));
    CHECK(s.message_speed == 32);
    CHECK(ApplySettingAssignment(s, "cheats.zenny_multiplier=0"));
    CHECK(s.cheats.zenny_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.zenny_multiplier=10"));
    CHECK(s.cheats.zenny_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.drop_rate_multiplier=5"));
    CHECK(s.cheats.drop_rate_multiplier == 5);
    CHECK(ApplySettingAssignment(s, "cheats.drop_rate_multiplier=10"));
    CHECK(s.cheats.drop_rate_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.item_multiplier=0"));
    CHECK(s.cheats.item_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.fish_multiplier=0"));
    CHECK(s.cheats.fish_multiplier == 0);
    CHECK(ApplySettingAssignment(s, "cheats.fish_multiplier=10"));
    CHECK(s.cheats.fish_multiplier == 10);
    CHECK(ApplySettingAssignment(s, "cheats.shop_buy_percent=10"));
    CHECK(ApplySettingAssignment(s, "cheats.shop_sell_percent=300"));
    CHECK(s.cheats.shop_buy_percent == 10 && s.cheats.shop_sell_percent == 300);
    AssignUnboundScalingCheats(s);
    if constexpr (runtime::kSaveStatesEnabled)
    {
        CHECK(ApplySettingAssignment(s, "gameplay.rewind_memory_mb=0"));
        CHECK(s.rewind_memory_mb == 0);
        CHECK(ApplySettingAssignment(s, "gameplay.rewind_memory_mb=4096"));
        CHECK(s.rewind_memory_mb == 4096);
        CHECK(ApplySettingAssignment(s, "gameplay.crash_backup_minutes=1440"));
        CHECK(s.crash_backup_minutes == 1440);
    }
    CheckUnboundTomlRoundTripAndLocks(s);
}

void CheckGameplayPresets()
{
    const SettingSpec* spec = FindSetting("gameplay.mode_preset");
    CHECK(spec != nullptr);
    CHECK(DetectGameplayPreset(Settings{}) == static_cast<int>(GameplayPreset::Custom));

    Settings vanilla{};
    ApplyVanillaSettings(vanilla);
    CHECK(vanilla.cheats.field_step_regen == runtime::kFieldStepRegenOff &&
          vanilla.cheats.field_step_regen_percent == 0);
    CHECK(DetectGameplayPreset(vanilla) == static_cast<int>(GameplayPreset::Vanilla));

    for (int preset = static_cast<int>(GameplayPreset::Vanilla);
         preset <= static_cast<int>(GameplayPreset::Sandbox); ++preset)
    {
        Settings ps{};
        ApplyGameplayPreset(ps, preset);
        CHECK(DetectGameplayPreset(ps) == preset);
    }

    Settings custom{};
    ApplyGameplayPreset(custom, static_cast<int>(GameplayPreset::Modern));
    custom.cheats.zenny_multiplier = 2;
    CHECK(DetectGameplayPreset(custom) == static_cast<int>(GameplayPreset::Custom));

    Settings untouched{};
    ApplyGameplayPreset(untouched, static_cast<int>(GameplayPreset::Hardcore));
    ApplyGameplayPreset(untouched, static_cast<int>(GameplayPreset::Custom));
    CHECK(DetectGameplayPreset(untouched) == static_cast<int>(GameplayPreset::Hardcore));

    CheckUnboundCheatsAndCustomPresets();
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
    CHECK(ok && sum == want && clock.TotalVBlanks() == want);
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
    CHECK(half.vblanks == 0U && std::abs(half.alpha - 0.5) <= 1e-9 &&
          half.time_to_next_tick_ns == 10 * kMs);
    clock.RequestSingleStep();
    clock.SetPaused(true);
    const core::StepPlan frozen = clock.Advance(10 * kSec);
    CHECK(frozen.vblanks == 0U && !frozen.clamped && std::abs(frozen.alpha - 0.5) <= 1e-9);
    clock.RequestSingleStep();
    CHECK(clock.Advance(0).vblanks == 1U && clock.TotalVBlanks() == 1U);
    CHECK(clock.Advance(20 * kMs).vblanks == 0U);

    clock.SetPaused(false);
    clock.SetSpeedScale(2.0);
    CHECK(clock.Advance(20 * kMs).vblanks == 2U);
    clock.SetSpeedScale(1.0);
    const core::StepPlan stall = clock.Advance(10 * kSec);
    CHECK(stall.clamped && stall.vblanks == core::FrameClock::kDefaultMaxCatchupTicks &&
          stall.alpha >= 0.0 && stall.alpha < 1.0);
    clock.SetTickRate({100'000'000, 1});
    CHECK(clock.Rate() == core::TickRateFor(core::VideoStandard::Ntsc));
    clock.SetMaxFrameDtNs(0);
    const core::StepPlan overflow = clock.Advance(std::numeric_limits<std::int64_t>::max());
    CHECK(overflow.clamped && overflow.vblanks == core::FrameClock::kDefaultMaxCatchupTicks);

    // A PAL tick is 20 ms, so 200 ms is ten ticks of catch-up debt; the configured
    // cap bounds what one Advance repays instead of letting the debt snowball.
    constexpr std::int64_t kTenTickStallNs = 200 * kMs;
    core::FrameClock capped(core::VideoStandard::Pal);
    capped.SetMaxCatchupTicks(1U);
    const core::StepPlan catchup_one = capped.Advance(kTenTickStallNs);
    CHECK(catchup_one.clamped && catchup_one.vblanks == 1U);
    capped.SetMaxCatchupTicks(2U);
    const core::StepPlan catchup_two = capped.Advance(kTenTickStallNs);
    CHECK(catchup_two.clamped && catchup_two.vblanks == 2U);
    capped.SetMaxCatchupTicks(0U);
    const core::StepPlan catchup_floor = capped.Advance(kTenTickStallNs);
    CHECK(catchup_floor.clamped && catchup_floor.vblanks == 1U);
}

void CheckPacedLoopFrameLimit()
{
    using platform::PacedLoop;
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::kFrameLimitFps30);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK(plan.vblanks == 1U && plan.present && plan.present_interval_ns == 33'333'333);
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK(idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 33'333'333);
    }
    {
        PacedLoop loop;
        loop.SetFrameLimit(core::kFrameLimitUnlimited);
        const platform::PacedPlan plan = loop.BeginTick();
        CHECK(plan.vblanks == 1U && plan.present && plan.present_interval_ns == 0);
        loop.ResetClock();
        const platform::PacedPlan idle = loop.BeginTick();
        CHECK(idle.vblanks == 0U && !idle.present && idle.present_interval_ns == 0);
    }
    {
        PacedLoop defaulted;
        const platform::PacedPlan expected = defaulted.BeginTick();
        for (const int invalid : {10, 29, 241, -1, 1000})
        {
            PacedLoop loop;
            loop.SetFrameLimit(invalid);
            const platform::PacedPlan plan = loop.BeginTick();
            CHECK(plan.vblanks == expected.vblanks && plan.present == expected.present &&
                  plan.present_interval_ns == expected.present_interval_ns);
        }
    }
    {
        PacedLoop adaptive;
        adaptive.SetFrameLimit(core::kFrameLimitAdaptive);
        const platform::PacedPlan plan = adaptive.BeginTick();
        CHECK(plan.vblanks == 1U && plan.present && plan.present_interval_ns > 0 &&
              plan.present_interval_ns <= 33'333'333);
    }
}

void CheckPacedLoopExplicitRateNoSpinAndPresentTiming()
{
    // Regression: an elapsed m_next_present_tp under an explicit 60 fps cap must never zero
    // out SleepExplicitIdle and cause a 0-vblank busy-spin.
    platform::NullHostVideo video;
    constexpr int kExplicitCapFps = 60;
    platform::PacedLoop loop;
    loop.SetFrameLimit(kExplicitCapFps);
    const platform::PacedPlan first = loop.BeginTick();
    CHECK(first.vblanks == 1U && first.present);
    const platform::PacedTickTiming t0 = loop.EndTick(video, first, true, false);
    CHECK(t0.presented && video.PresentCount() == 1U);
    // Simulate a non-present tick accumulating vblanks into the next presented frame.
    platform::PacedPlan skipped = first;
    skipped.present = false;
    const platform::PacedTickTiming t_skip = loop.EndTick(video, skipped, true, false);
    CHECK(!t_skip.presented && video.PresentCount() == 1U);
    const platform::PacedTickTiming t1 = loop.EndTick(video, first, true, false);
    CHECK(t1.presented && t1.vblanks == 2U && video.PresentCount() == 2U);
    // Immediate idle tick after present must sleep rather than busy-spinning with slept=false.
    const platform::PacedPlan idle = loop.BeginTick();
    CHECK(idle.vblanks == 0U && !idle.present && idle.slept);
}

void CheckPacedLoopClearsMotionAlphaWithoutIdlePresent()
{
    platform::NullHostVideo video;
    platform::PacedLoop loop;
    loop.SetFrameLimit(120);
    platform::PacedPlan plan = loop.BeginTick();
    plan.idle_present = false;
    plan.clock_plan.alpha = 0.63;
    platform::SetMotionInterpolationAlpha(0.75F);
    (void)loop.EndTick(video, plan, false, false);
    CHECK(platform::MotionInterpolationAlphaValue() == 0.0F);
}

void CheckPacedLoopHighHzUnlockForSmoothModes()
{
    constexpr int kTargetHz = 120;
    platform::SetMotionInterpolationMode(static_cast<int>(platform::MotionInterpolationMode::Off));
    platform::PacedLoop locked;
    locked.SetFrameLimit(kTargetHz);
    const platform::PacedPlan locked_plan = locked.BeginTick();
    CHECK(!locked_plan.idle_present);

    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Standard));
    const platform::PacedPlan std_plan = locked.BeginTick();
    CHECK(!std_plan.idle_present);

    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));
    platform::PacedLoop hfr;
    hfr.SetFrameLimit(kTargetHz);
    const platform::PacedPlan hfr_plan = hfr.BeginTick(1U, false, true);
    CHECK(hfr_plan.idle_present && hfr_plan.present_interval_ns > 0 &&
          hfr_plan.present_interval_ns <= 9'000'000);

    platform::NullHostVideo video;
    platform::PacedPlan vblank_plan = hfr_plan;
    vblank_plan.vblanks = 1U;
    vblank_plan.present = true;
    vblank_plan.clock_plan.alpha = 0.37;
    (void)hfr.EndTick(video, vblank_plan, false, false);
    CHECK(std::fabs(platform::MotionInterpolationAlphaValue() - 0.37F) < 0.001F);

    platform::SetMotionInterpolationMode(static_cast<int>(platform::MotionInterpolationMode::Off));
    platform::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckPacedLoopFastForwardSmoothAlpha(platform::NullHostVideo& video)
{
    // Multi-VBlank fast-forward (speed 2x/3x/4x) keeps Smooth fractional alpha active and leaves
    // host-present skip cleanly toggleable.
    for (const unsigned speed : {2U, 3U, 4U})
    {
        platform::PacedLoop ff_loop;
        ff_loop.SetFrameLimit(core::kFrameLimitFps60);
        platform::PacedPlan ff_plan = ff_loop.BeginTick(speed, false, true);
        CHECK(ff_plan.vblanks == speed && ff_plan.present);
        ff_plan.clock_plan.alpha = 0.41;
        (void)ff_loop.EndTick(video, ff_plan, false, false);
        CHECK(std::fabs(platform::MotionInterpolationAlphaValue() - 0.41F) < 0.05F);
    }
    CHECK(!platform::HostPresentSkipEnabled());
    platform::SetHostPresentSkip(true);
    CHECK(platform::HostPresentSkipEnabled());
    platform::SetHostPresentSkip(false);
    CHECK(!platform::HostPresentSkipEnabled());
}

void CheckPacedLoopSteamDeck60HzAnd90HzPacing()
{
    platform::NullHostVideo video;
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));

    // 60 Hz LCD: idle_present stays false, yet fractional interpolation stays active across
    // jittered and vblanks == 2 catch-up ticks instead of dropping back to Standard mode.
    platform::PacedLoop deck60;
    deck60.SetFrameLimit(core::kFrameLimitFps60);
    const platform::PacedPlan p60 = deck60.BeginTick(1U, false, true);
    CHECK(!p60.idle_present && p60.present && p60.vblanks == 1U);
    platform::PacedPlan catchup60 = p60;
    catchup60.vblanks = 2U;
    catchup60.clock_plan.alpha = 0.28;
    (void)deck60.EndTick(video, catchup60, false, false);
    CHECK(std::fabs(platform::MotionInterpolationAlphaValue() - 0.28F) < 0.01F);

    // 90 Hz OLED: idle_present is enabled on mid-VBlank ticks and skips gracefully when the next
    // simulation VBlank is imminent or overdue so catch-up is never starved.
    platform::PacedLoop deck90;
    deck90.SetFrameLimit(core::kFrameLimitFps90);
    const platform::PacedPlan first90 = deck90.BeginTick(1U, false, true);
    CHECK(first90.idle_present && first90.present && first90.present_interval_ns == 11'111'111);
    platform::PacedPlan mid90 = first90;
    mid90.vblanks = 0U;
    mid90.clock_plan.alpha = 0.64;
    (void)deck90.EndTick(video, mid90, false, false);
    CHECK(std::fabs(platform::MotionInterpolationAlphaValue() - 0.64F) < 0.05F);

    deck90.ResetClock();
    const platform::PacedPlan fresh_idle90 = deck90.BeginTick(1U, false, true);
    CHECK(fresh_idle90.vblanks == 0U && fresh_idle90.clock_plan.time_to_next_tick_ns > 10'000'000);
    platform::PacedPlan overdue90 = fresh_idle90;
    overdue90.vblanks = 0U;
    overdue90.present = false;
    overdue90.slept = true;
    overdue90.clock_plan.time_to_next_tick_ns = 0;
    const platform::PacedTickTiming t_skip = deck90.EndTick(video, overdue90, false, false);
    CHECK(!t_skip.presented && t_skip.pace_ms < 2.0F);

    CheckPacedLoopFastForwardSmoothAlpha(video);
    platform::SetMotionInterpolationMode(static_cast<int>(platform::MotionInterpolationMode::Off));
    platform::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckDecoupledExplicitRates(platform::NullHostVideo& video)
{
    // Decoupled render presents at explicit 120/240 Hz even with Motion Smoothing Off or Standard,
    // while keeping fractional motion alpha disabled (0.0).
    for (const int mode : {static_cast<int>(platform::MotionInterpolationMode::Off),
                           static_cast<int>(platform::MotionInterpolationMode::Standard)})
    {
        platform::SetMotionInterpolationMode(mode);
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
            CHECK(plan.idle_present && diff_ns <= 1);
            platform::PacedPlan present_plan = plan;
            present_plan.vblanks = 1U;
            present_plan.present = true;
            present_plan.clock_plan.alpha = 0.42;
            platform::SetMotionInterpolationAlpha(0.85F, true);
            (void)loop.EndTick(video, present_plan, false, false);
            CHECK(platform::MotionInterpolationAlphaValue() == 0.0F);
        }
    }
}

void CheckDecoupledUnlimitedAndSmooth(platform::NullHostVideo& video)
{
    // Unlimited + decoupled render presents immediately with interval 0 and no sleep.
    platform::SetMotionInterpolationMode(static_cast<int>(platform::MotionInterpolationMode::Off));
    platform::PacedLoop unlimited;
    unlimited.SetDecoupledRender(true);
    unlimited.SetFrameLimit(core::kFrameLimitUnlimited);
    const platform::PacedPlan first = unlimited.BeginTick(1U, false, true);
    CHECK(first.idle_present && first.present && first.present_interval_ns == 0 && !first.slept);
    (void)unlimited.EndTick(video, first, false, false);
    CHECK(platform::MotionInterpolationAlphaValue() == 0.0F);
    const platform::PacedPlan second = unlimited.BeginTick(1U, false, true);
    CHECK(second.idle_present && second.present && second.present_interval_ns == 0 &&
          !second.slept);
    (void)unlimited.EndTick(video, second, false, false);
    CHECK(platform::MotionInterpolationAlphaValue() == 0.0F);

    // Smooth mode still receives live fractional alpha with decoupled render enabled.
    platform::SetMotionInterpolationMode(
        static_cast<int>(platform::MotionInterpolationMode::Smooth));
    platform::PacedLoop smooth;
    smooth.SetDecoupledRender(true);
    smooth.SetFrameLimit(120);
    const platform::PacedPlan plan = smooth.BeginTick(1U, false, true);
    CHECK(plan.idle_present && plan.present_interval_ns > 0);
    platform::PacedPlan vblank_plan = plan;
    vblank_plan.vblanks = 1U;
    vblank_plan.present = true;
    vblank_plan.clock_plan.alpha = 0.37;
    (void)smooth.EndTick(video, vblank_plan, false, false);
    CHECK(std::fabs(platform::MotionInterpolationAlphaValue() - 0.37F) < 0.05F);
}

void CheckPacedLoopDecoupledRender()
{
    platform::NullHostVideo video;
    CheckDecoupledExplicitRates(video);
    CheckDecoupledUnlimitedAndSmooth(video);
    platform::SetMotionInterpolationMode(static_cast<int>(platform::MotionInterpolationMode::Off));
    platform::PacedLoop gated;
    gated.SetDecoupledRender(false);
    gated.SetFrameLimit(120);
    CHECK(!gated.BeginTick(1U, false, true).idle_present);
    platform::SetMotionInterpolationAlpha(0.0F, false);
}

void CheckMetricsRingAndFormatStack()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    CHECK(tracker.Count() == 0U && tracker.ComputeSummary().display_fps == 0.0F);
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
    CHECK(near(tracker.SampleAt(0U).total_ms, 1.0F) && near(tracker.Latest().total_ms, 240.0F));
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(near(s.min_ms, 1.0F) && near(s.max_ms, 240.0F) && near(s.avg_ms, 120.5F));
    CHECK(near(s.p95_ms, 228.0F) && near(s.p99_ms, 238.0F));
    CHECK(near(s.one_pct_low_fps, 1000.0F / 239.0F) && s.jitter_ms > 60.0F &&
          near(s.spu_max_us, 480.0F));

    const std::string_view long_name =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef_EXTRA";
    tracker.SetActiveOverlay(long_name);
    CHECK(tracker.ActiveOverlay().size() == MetricsTracker::kOverlayNameCapacity - 1U);
    const auto clipped = FormatStack<8>("1234567890");
    CHECK(clipped.Size() == 7U && clipped.View() == "1234567" && clipped.CStr()[7] == '\0');
}

void CheckInputStepSummary()
{
    auto near = [](float a, float b, float eps = 0.05F) { return std::fabs(a - b) <= eps; };
    MetricsTracker tracker;
    const MetricsSummary empty = tracker.ComputeSummary();
    CHECK(empty.input_step_avg_ms == 0.0F && empty.input_step_max_ms == 0.0F);
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 0.5F, .vblanks = 1U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 99.0F, .vblanks = 0U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.5F, .vblanks = 3U});
    tracker.PushSample(FrameSample{.total_ms = 16.0F, .input_step_ms = 1.0F, .vblanks = 1U});
    const MetricsSummary s = tracker.ComputeSummary();
    CHECK(near(s.input_step_avg_ms, 1.0F) && near(s.input_step_max_ms, 1.5F));
    CHECK(near(tracker.Latest().input_step_ms, 1.0F));
}

void CheckDigestLogAndFnv()
{
    constexpr std::uint64_t kEmptyFnv = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t kFoobarFnv = 0x85944171f73967e8ULL;
    constexpr std::array<std::uint8_t, 6> kFoobar = {'f', 'o', 'o', 'b', 'a', 'r'};
    CHECK(core::Fnv1a64({}) == kEmptyFnv && core::Fnv1a64(kFoobar) == kFoobarFnv);

    std::array<std::uint8_t, 16> ram{};
    std::array<std::uint8_t, 8> scratch{};
    std::array<std::uint8_t, 16> vram{};
    std::array<std::uint8_t, 16> spu{};
    std::array<std::int16_t, 4> pcm{100, -200, 300, -400};
    const platform::VBlankDigests base =
        platform::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    const platform::VBlankDigests empty = platform::ComputeVBlankDigests(0U, {}, {}, {}, {}, {});
    CHECK(base.ram != 0ULL && empty.ram == 0ULL && empty.audio_pcm == core::kFnv1a64OffsetBasis);

    ram[7] ^= 0x01U;
    const platform::VBlankDigests mut =
        platform::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm);
    CHECK(mut.ram != base.ram && mut.vram == base.vram && mut.audio_pcm == base.audio_pcm);
    pcm[2] = 301;
    CHECK(platform::ComputeVBlankDigests(42U, ram, scratch, vram, spu, pcm).audio_pcm !=
          base.audio_pcm);

    const std::string line = platform::FormatDigestLine(platform::VBlankDigests{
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

template <typename Sample> void CheckTone(Sample peak)
{
    platform::ToneFilter filter;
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
    CHECK(stereo[0] == level && stereo[kSamples - 2U] > -level);
    apply(2);
    CHECK(stereo[0] < level && stereo[kSamples - 2U] < -level);
    for (std::size_t i = 1; i < kSamples; i += 2U)
    {
        CHECK(stereo[i] == 0);
    }
    stereo.fill(peak);
    filter.Apply(std::span<Sample>(stereo), 2);
    CHECK(stereo.front() == peak && stereo.back() == peak);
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
        platform::ApplyAudioLowPassFloat(stereo, platform::LowPassAlphaForRate(rate), state);
        float out_power = 0.0F;
        for (std::size_t frame = 0; frame < kFrames; ++frame)
        {
            const float sample = stereo[frame * 2U];
            out_power += sample * sample;
            CHECK(stereo[(frame * 2U) + 1U] == 0.0F);
        }
        CHECK(std::abs((out_power / in_power) - 0.5F) < 0.01F);
    }

    const float alpha = platform::LowPassAlphaForRate(44100U);
    CHECK(alpha > 0.1F && alpha < 0.9F);
    std::array<float, 32> nyquist{};
    for (std::size_t i = 0; i < nyquist.size(); i += 2U)
    {
        const float v = ((i / 2U) & 1U) == 0U ? 1.0F : -1.0F;
        nyquist[i] = v;
        nyquist[i + 1U] = v;
    }
    std::array<float, 2> state{0.0F, 0.0F};
    platform::ApplyAudioLowPassFloat(nyquist, alpha, state);
    CHECK(std::abs(nyquist[30]) < 0.7F);

    std::array<std::int16_t, 32> dc{};
    dc.fill(10000);
    state = {0.0F, 0.0F};
    platform::ApplyAudioLowPassS16(dc, alpha, state);
    CHECK(dc[30] > 9900);
}
}

void CheckDynamicChoices()
{
    const SettingSpec* dev_spec = FindSettingByKey("audio.output", "device");
    CHECK(dev_spec != nullptr && dev_spec->has_dynamic_choices);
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
        CHECK(resolved[1].config_name == "HDMI" && resolved[1].label == "HDMI Output");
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
    CHECK(loaded.window_width == defaults.window_width &&
          loaded.window_height == defaults.window_height && loaded.cheats == defaults.cheats &&
          loaded.volume == defaults.volume && loaded.memcard_slot1 == defaults.memcard_slot1);
    const std::string text = ReadTestText(path);
    CHECK(text.find("schema_version = 1") != std::string::npos);
    CHECK(text.find("[window]") == std::string::npos &&
          text.find("[cheats]") == std::string::npos && text.find("[audio]") == std::string::npos &&
          text.find("../escape") == std::string::npos);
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
    CheckMetricsRingAndFormatStack();
    CheckInputStepSummary();
    CheckDigestLogAndFnv();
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

int RunEngineTest()
{
    TestProgramImages();
    TestOptions();
    CheckUIFontSettingsRoundTrip();
    if (RunInputHotplugTest() != 0)
    {
        ++g_failures;
    }

    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("core tests: all passed\n");
    return 0;
}

} // namespace engine::test

int main(int argc, char** argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--print-settings-doc")
    {
        std::fputs(runtime::FormatSettingsTOMLMarkdown().c_str(), stdout);
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--print-controls-doc")
    {
        std::fputs(runtime::FormatControlsMarkdown().c_str(), stdout);
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--print-tiers-doc")
    {
        std::fputs(runtime::FormatFeaturesMarkdown().c_str(), stdout);
        return 0;
    }
    return runtime::test::RunEngineTest();
}
