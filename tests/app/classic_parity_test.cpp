#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"
#include "console/pad_bits.h"
#include "game/descriptor.h"

#include "base/fs.h"
#include "base/os.h"
#include "base/raii.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/diagnostics/digest_log.h"
#include "runtime/game.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"
#include <SDL3/SDL_process.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{

namespace pad = psx::PadBit;

constexpr int kSkipExitCode = 77;
constexpr std::int64_t kDefaultFrames = 960;
constexpr std::int64_t kDefaultShotFrame = 920;

std::int64_t EnvInt(const char* name, std::int64_t fallback, const char* legacy = nullptr)
{
    const char* raw = core::GetEnv(name);
    if ((raw == nullptr || raw[0] == '\0') && legacy != nullptr)
    {
        raw = core::GetEnv(legacy);
    }
    if (raw == nullptr || raw[0] == '\0')
    {
        return fallback;
    }
    std::int64_t val = fallback;
    const std::string_view sv(raw);
    (void)std::from_chars(sv.data(), sv.data() + sv.size(), val);
    return val;
}

const char* EnvCompat(const char* name, const char* legacy)
{
    const char* value = core::GetEnv(name);
    if (value != nullptr && value[0] != '\0')
    {
        return value;
    }
    return core::GetEnv(legacy);
}

bool HasEnv(const char* val) noexcept
{
    return val != nullptr && val[0] != '\0';
}

bool BootFrameMatches(std::uint64_t vsync, bool display, std::size_t samples)
{
    constexpr std::size_t kStereoChannels = 2;
    switch (vsync)
    {
    // Stereo frames up to the first NTSC VBlank at line 240, then every 263 lines.
    case 1:
        return samples == 672U * kStereoChannels;
    case 2:
        return samples == 738U * kStereoChannels;
    case 3:
        return samples == 737U * kStereoChannels;
    case 32:
    case 34:
    case 484:
        return display;
    case 33:
    case 483:
        return !display;
    default:
        return true;
    }
}

bool RunParityLoop(machine::Machine& machine, frontend::CSDL3Video& video,
                   frontend::DigestLogger& digest, std::int64_t max_frames, std::int64_t shot_frame,
                   const char* shot_path, bool retail_image)
{
    bool shot_ok = !HasEnv(shot_path);
    bool saw_display = false;
    for (std::int64_t i = 0; i < max_frames; ++i)
    {
        const machine::VBlankStep step = machine.RunVBlank({});
        if (!step.running)
        {
            break;
        }
        digest.RecordVBlank(step.vsync, machine.Audio());
        video.Present(true);
        const bool display = machine.Frame().display_on;
        saw_display = saw_display || display;
        if (retail_image && !BootFrameMatches(step.vsync, display, machine.Audio().size()))
        {
            std::fprintf(stderr,
                         "classic_parity_test: wrong boot display or PCM length at VBlank %llu\n",
                         static_cast<unsigned long long>(step.vsync));
            return false;
        }
        if (!shot_ok && std::cmp_greater_equal(step.vsync, shot_frame))
        {
            shot_ok = frontend::SaveCapturedFramePng(shot_path);
        }
    }
    return saw_display && shot_ok;
}

bool RunChildProcess(const std::vector<std::string>& argv)
{
    std::vector<const char*> ptrs;
    ptrs.reserve(argv.size() + 1U);
    for (const std::string& arg : argv)
    {
        ptrs.push_back(arg.c_str());
    }
    ptrs.push_back(nullptr);
    SDL_Process* proc = SDL_CreateProcess(ptrs.data(), false);
    if (proc == nullptr)
    {
        std::fprintf(stderr, "classic_parity_test: failed to spawn %s\n", argv[0].c_str());
        return false;
    }
    int exit_code = -1;
    const bool waited = SDL_WaitProcess(proc, true, &exit_code);
    SDL_DestroyProcess(proc);
    return waited && exit_code == 0;
}

bool VerifyMemCardCompatibility(const std::filesystem::path& work_dir)
{
    constexpr std::uint8_t kSlotOccupiedFlag = 0x51U;
    constexpr std::uint8_t kPayloadByte = 0x5AU;
    constexpr std::size_t kSlot1Offset = 8192U;
    constexpr std::size_t kSlot1DirOffset = 128U;
    std::vector<std::uint8_t> card(psx::kMemCardSize, 0U);
    card[0] = 'M';
    card[1] = 'C';
    card[kSlot1DirOffset] = kSlotOccupiedFlag;
    card[kSlot1Offset] = 'S';
    card[kSlot1Offset + 1U] = 'C';
    card[kSlot1Offset + 2U] = kPayloadByte;

    psx::CDiskCardStore writer(work_dir);
    if (!writer.Write(0, card))
    {
        return false;
    }
    const auto card_path = work_dir / "card1.mcr";
    psx::CDiskCardStore reader(work_dir);
    reader.SetCardPath(0, card_path);
    std::vector<std::uint8_t> loaded(psx::kMemCardSize, 0U);
    return reader.Read(0, loaded) == psx::CardReadStatus::Ok && loaded == card &&
           psx::IsMemCardImage(loaded) && psx::IsMemCardSlotOccupied(loaded, 1);
}

bool RunEnhancedProfileAndCheck(const std::filesystem::path& enhanced_bin,
                                const std::filesystem::path& disc_path,
                                const std::vector<std::uint8_t>& ref_bytes,
                                const std::filesystem::path& work_dir,
                                const std::string& frames_str, std::string_view name, bool vanilla)
{
    const std::filesystem::path out_digest = work_dir / (std::string(name) + "_digest.tsv");
    std::vector<std::string> argv = {
        enhanced_bin.string(), disc_path.string(),  "--headless",
        "--mute-audio",        "--frames",          frames_str,
        "--digest-log",        out_digest.string(),
    };
    if (vanilla)
    {
        argv.emplace_back("--vanilla");
    }
    else
    {
        argv.emplace_back("--config");
        argv.push_back((work_dir / "no_config.toml").string());
    }
    if (!RunChildProcess(argv))
    {
        std::fprintf(stderr, "classic_parity_test: bof3-enhanced (%.*s) failed\n",
                     static_cast<int>(name.size()), name.data());
        return false;
    }
    const auto got_bytes = core::ReadFileBytes(out_digest);
    if (!got_bytes || *got_bytes != ref_bytes)
    {
        std::fprintf(stderr, "classic_parity_test: digest mismatch for bof3-enhanced (%.*s)\n",
                     static_cast<int>(name.size()), name.data());
        return false;
    }
    return true;
}

bool VerifyEnhancedProfilesMatchReference(const std::filesystem::path& enhanced_bin,
                                          const std::filesystem::path& disc_path,
                                          const std::filesystem::path& ref_digest,
                                          const std::filesystem::path& work_dir,
                                          std::int64_t max_frames)
{
    const auto ref_bytes = core::ReadFileBytes(ref_digest);
    if (!ref_bytes || ref_bytes->empty())
    {
        std::fprintf(stderr, "classic_parity_test: missing reference digest\n");
        return false;
    }
    const std::string frames_str = std::to_string(max_frames);
    return RunEnhancedProfileAndCheck(enhanced_bin, disc_path, *ref_bytes, work_dir, frames_str,
                                      "default", false) &&
           RunEnhancedProfileAndCheck(enhanced_bin, disc_path, *ref_bytes, work_dir, frames_str,
                                      "vanilla", true);
}

std::filesystem::path ParseEnhancedBinArg(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--enhanced" || arg == "--bof3")
        {
            return {argv[i + 1]};
        }
    }
    return {};
}

void ApplyFaithfulDefaults()
{
    frontend::SetWindowTitle("Breath of Fire III (Vanilla Reference)");
    frontend::SetInternalResolution(1U);
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::ConsolePar));
    frontend::SetPresentLinearFilter(false);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetDitherMode(0);
    frontend::SetColor24Bit(false);
    frontend::SetChromaSmoothing(false);
    frontend::SetAntiAliasMode(0);
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetTextureScaleAlgo(0);
    frontend::SetTextureScale(0);
    frontend::SetFlashReduction(false);
    psx::SetFastCdLoad(false);
}

std::unique_ptr<machine::Machine> StartClassicMachine(psx::IDiscSource& disc,
                                                      const machine::Game& game)
{
    ApplyFaithfulDefaults();
    frontend::SetHeadlessMode(true);
    frontend::SetVsyncMode(frontend::kVsyncLimitless);
    if (!frontend::InitHostPlatform())
    {
        return nullptr;
    }
    return machine::Machine::Create(disc, game, frontend::DefaultVideo());
}

bool RunClassicReference(psx::IDiscSource& disc, const machine::Game& game,
                         const std::filesystem::path& ref_digest, std::int64_t max_frames,
                         std::int64_t shot_frame)
{
    const auto shutdown = core::MakeScopeExit(frontend::ShutdownPlatform);
    auto machine = StartClassicMachine(disc, game);
    if (!machine)
    {
        return false;
    }
    psx::ConfigureMemCards({});

    frontend::DigestLogger digest;
    return digest.Open(ref_digest) &&
           RunParityLoop(*machine, frontend::DefaultVideo(), digest, max_frames, shot_frame,
                         EnvCompat("TEST_CLASSIC_SHOT", "BOF3_CLASSIC_SHOT"), !disc.Cue().empty());
}

constexpr const char* kCampImage = "emi/world02/area090/13";
constexpr const char* kWorldMapImage = "emi/world00/area033/13";

struct PadStep
{
    std::uint16_t buttons;
    unsigned vblanks;
    const char* until_image = nullptr;
};

bool RunPadStep(machine::Machine& machine, const PadStep& step)
{
    const machine::ProgramImage* target = nullptr;
    if (step.until_image != nullptr)
    {
        target = machine.Images().Named(step.until_image);
        if (target == nullptr)
        {
            std::fprintf(stderr, "classic_continue_test: unknown image %s\n", step.until_image);
            return false;
        }
    }

    frontend::CSDL3Video& video = frontend::DefaultVideo();
    for (unsigned i = 0; i < step.vblanks; ++i)
    {
        if (target != nullptr && machine.Images().IsInstalled(*target))
        {
            return true;
        }
        if (!machine.RunVBlank({.port1 = step.buttons}).running)
        {
            return false;
        }
        video.Present(true);
    }
    if (target == nullptr || machine.Images().IsInstalled(*target))
    {
        return true;
    }
    std::fprintf(stderr, "classic_continue_test: timed out waiting for %s at VBlank %llu\n",
                 step.until_image, static_cast<unsigned long long>(machine.VSync()));
    return false;
}

bool ContinueToCamp(machine::Machine& machine)
{
    // The title and memory-card inputs from h3-start, with the original CD timing enabled.
    constexpr std::array kSteps = {
        PadStep{0, 960, "emi/etc/game/01"},
        PadStep{0, 253},
        PadStep{pad::kStart, 30},
        PadStep{0, 270},
        PadStep{pad::kStart, 30},
        PadStep{0, 600, "emi/etc/start/08"},
        PadStep{0, 180},
        PadStep{pad::kRight, 12},
        PadStep{0, 40},
        PadStep{pad::kCross, 12},
        PadStep{0, 120},
        PadStep{pad::kCross, 12},
        PadStep{0, 180},
        PadStep{pad::kCross, 12},
        PadStep{0, 90},
        PadStep{pad::kCross, 12},
        PadStep{0, 900, kCampImage},
        PadStep{0, 90},
    };
    return std::ranges::all_of(kSteps, [&machine](const PadStep& step)
                               { return RunPadStep(machine, step); });
}

bool WalkFromCampToWorldMap(machine::Machine& machine)
{
    const machine::ProgramImage* camp = machine.Images().Named(kCampImage);
    const machine::ProgramImage* world_map = machine.Images().Named(kWorldMapImage);
    if (camp == nullptr || world_map == nullptr || !machine.Images().IsInstalled(*camp) ||
        machine.Images().IsInstalled(*world_map) || !machine.Frame().display_on)
    {
        std::fputs("classic_continue_test: expected the visible camp before walking\n", stderr);
        return false;
    }
    const char* shot_path = EnvCompat("TEST_CLASSIC_CAMP_SHOT", "BOF3_CLASSIC_CAMP_SHOT");
    if (HasEnv(shot_path) && !frontend::SaveCapturedFramePng(shot_path))
    {
        return false;
    }

    const auto camp_vblank = static_cast<unsigned long long>(machine.VSync());
    constexpr PadStep kWalkOutOfTent{pad::kDown | pad::kLeft, 90};
    constexpr PadStep kSettleAtCampfire{0, 90};
    constexpr PadStep kWalkToWorldMap{pad::kDown | pad::kRight, 600, kWorldMapImage};
    if (!RunPadStep(machine, kWalkOutOfTent) || !RunPadStep(machine, kSettleAtCampfire) ||
        !RunPadStep(machine, kWalkToWorldMap))
    {
        return false;
    }
    std::printf("classic_continue_test: Camp visible at VBlank %llu, world map reached by "
                "VBlank %llu after controller movement\n",
                camp_vblank, static_cast<unsigned long long>(machine.VSync()));
    return true;
}

bool VerifyCampContinue(psx::IDiscSource& disc, const machine::Game& game,
                        const std::filesystem::path& fixture)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto save_dir =
        std::filesystem::temp_directory_path() / ("bof3-classic-camp-" + std::to_string(stamp));
    std::error_code ec;
    if (!std::filesystem::create_directory(save_dir, ec))
    {
        return false;
    }
    const auto cleanup = core::MakeScopeExit([&] { std::filesystem::remove_all(save_dir, ec); });
    const auto card = save_dir / "card1.mcr";
    if (!std::filesystem::copy_file(fixture, card, ec))
    {
        std::fprintf(stderr, "classic_continue_test: could not copy %s\n",
                     fixture.string().c_str());
        return false;
    }
    const auto shutdown = core::MakeScopeExit(frontend::ShutdownPlatform);
    auto machine = StartClassicMachine(disc, game);
    if (!machine)
    {
        return false;
    }
    psx::ConfigureMemCards(save_dir);
    psx::SetMemCardPath(0, card);
    return ContinueToCamp(*machine) && WalkFromCampToWorldMap(*machine);
}

bool VerifyClassicParity(psx::IDiscSource& disc, const machine::Game& game,
                         const std::filesystem::path& disc_path,
                         const std::filesystem::path& enhanced_bin)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path() / ("bof3-parity-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(work_dir, ec);

    const char* env_digest = EnvCompat("TEST_CLASSIC_DIGEST", "BOF3_CLASSIC_DIGEST");
    const std::filesystem::path ref_digest =
        HasEnv(env_digest) ? std::filesystem::path(env_digest) : (work_dir / "classic.tsv");
    const std::int64_t max_frames =
        EnvInt("TEST_CLASSIC_FRAMES", kDefaultFrames, "BOF3_CLASSIC_FRAMES");
    const std::int64_t shot_frame =
        EnvInt("TEST_CLASSIC_SHOT_FRAME", kDefaultShotFrame, "BOF3_CLASSIC_SHOT_FRAME");
    bool ok = VerifyMemCardCompatibility(work_dir) &&
              RunClassicReference(disc, game, ref_digest, max_frames, shot_frame);
    if (ok && !enhanced_bin.empty())
    {
        ok = VerifyEnhancedProfilesMatchReference(enhanced_bin, disc_path, ref_digest, work_dir,
                                                  max_frames);
    }
    std::filesystem::remove_all(work_dir, ec);
    return ok;
}

}

int main(int argc, char** argv)
{
    const bool continue_camp = argc > 1 && std::string_view(argv[1]) == "--continue-camp";
    const char* camp_card = EnvCompat("TEST_CLASSIC_CAMP_CARD", "BOF3_CLASSIC_CAMP_CARD");
    if (continue_camp && !HasEnv(camp_card))
    {
        std::puts("classic_continue_test: skipped (TEST_CLASSIC_CAMP_CARD unset)");
        return kSkipExitCode;
    }
    const char* disc_env = core::GetEnv("BOF3_DISC");
    if (!HasEnv(disc_env))
    {
        std::printf("classic_parity_test: skipped (BOF3_DISC unset)\n");
        return kSkipExitCode;
    }
    const std::array<std::filesystem::path, 1> candidates = {std::filesystem::path(disc_env)};
    const machine::Game& game = game::GameDescriptor();
    const auto disc = psx::LocateDisc(candidates, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fprintf(stderr, "classic_parity_test: invalid disc %s\n", disc_env);
        return 1;
    }
    if (continue_camp)
    {
        return VerifyCampContinue(*disc, game, camp_card) ? 0 : 1;
    }

    return VerifyClassicParity(*disc, game, disc_env, ParseEnhancedBinArg(argc, argv)) ? 0 : 1;
}
