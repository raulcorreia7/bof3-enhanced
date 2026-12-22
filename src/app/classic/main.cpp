#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "base/log.h"
#include "base/os.h"
#include "base/raii.h"
#include "base/trace.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"
#include "console/spu/audio.h"

#include "platform/classic/audio/audio_out.h"
#include "platform/classic/input/pad_input.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host.h"
#include "platform/classic/window/shared_library.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "runtime/machine.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace classic
{
namespace
{

constexpr int kUsageExitCode = 2;
constexpr unsigned kTitleLoadSpeed = 8U;
constexpr std::string_view kClassicModuleStem = "game-classic";

std::filesystem::path ResolveClassicModulePath(const std::filesystem::path& exe_dir)
{
    if (const char* override_path = core::GetEnv("GAME_MODULE_PATH");
        override_path != nullptr && override_path[0] != '\0')
    {
        return {override_path};
    }
    const std::string classic_name = core::SharedLibraryFilename(kClassicModuleStem);
    const std::filesystem::path candidate = exe_dir / classic_name;
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec))
    {
        return candidate;
    }
    return machine::LoadedGameModule::ResolvePath(exe_dir / "bof3-classic");
}

void TraceVBlankAudio(const classic_host::AudioOut& audio, const machine::VBlankStep& step,
                      unsigned speed)
{
    if (!core::Trace::Get().Enabled())
    {
        return;
    }
    const psx::AudioStats as = audio.Stats();
    core::Trace::Get().Event(
        "audio",
        "vblank={} factor={} fill_ms={:.2f} target_ms={:.2f} hw_ms={:.2f} drc={:.5f} "
        "under={} over={} rate={}",
        step.vsync, speed, as.ring_fill_ms, as.target_fill_ms, as.hardware_period_ms, as.drc_ratio,
        as.underruns, as.overflows, as.device_sample_rate);
}

void ConfigureCards(const Config& cfg, const std::filesystem::path& cfg_dir)
{
    psx::ConfigureMemCards(psx::ResolveSaveDir(cfg_dir, false));
    if (!cfg.card1.empty())
    {
        psx::SetMemCardPath(0, cfg.card1);
    }
    if (!cfg.card2.empty())
    {
        psx::SetMemCardPath(1, cfg.card2);
    }
}

bool IsQuickTitleEnabled()
{
    const char* retail_timing = core::GetEnv("BOF3_RETAIL_TITLE_TIMING");
    return retail_timing == nullptr || std::string_view(retail_timing) != "1";
}

bool IsLoadingTitle(const machine::Game& game)
{
    return game.loading_title != nullptr && game.loading_title();
}

bool RunTickVBlanks(const machine::Game& game, machine::Machine& machine,
                    classic_host::AudioOut& audio, const classic_host::DefaultPadHost& input,
                    unsigned vblanks, unsigned speed, bool loading_title)
{
    bool running = true;
    for (unsigned i = 0U; i < vblanks && running; ++i)
    {
        const machine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
        running = step.running;
        if (running)
        {
            audio.PushVBlank(machine.Audio(), speed);
            TraceVBlankAudio(audio, step, speed);
        }
        if (loading_title && !IsLoadingTitle(game))
        {
            break;
        }
    }
    return running;
}

void RunPaced(const machine::LoadedGameModule& module, machine::Machine& machine,
              classic_host::IHostVideo& video, classic_host::AudioOut& audio,
              const classic_host::DefaultPadHost& input)
{
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    const machine::Game& game = module.GameDescriptor();
    const bool quick_title = IsQuickTitleEnabled();

    classic_host::PacedLoop loop(game.is_pal);
    while (!classic_host::QuitRequested())
    {
        classic_host::PollHostEvents();
        classic_host::ApplyPendingHostFullscreen();
        const bool loading_title = quick_title && IsLoadingTitle(game);
        const unsigned speed = loading_title ? kTitleLoadSpeed : 1U;
        const classic_host::PacedPlan plan = loop.BeginTick(speed);
        if (plan.slept || plan.vblanks == 0U)
        {
            continue;
        }
        CORE_TRACE_EVENT("tick_begin", "speed={} vblanks={} loading={}", speed, plan.vblanks,
                         loading_title ? 1 : 0);
        const bool running =
            RunTickVBlanks(game, machine, audio, input, plan.vblanks, speed, loading_title);
        (void)loop.EndTick(video, plan, false, true);
        if (!running)
        {
            break;
        }
    }
}

std::unique_ptr<psx::IDiscSource> ResolveDisc(const Options& opt, const Config& cfg,
                                              const std::filesystem::path& exe_dir,
                                              const machine::Game& game)
{
    std::error_code ec;
    const char* env_disc = core::GetEnv("BOF3_DISC");
    const std::array<std::filesystem::path, 4> defaults = {
        env_disc != nullptr ? env_disc : "", cfg.disc, exe_dir, std::filesystem::current_path(ec)};
    const std::array selected = {opt.disc};
    auto disc = opt.disc.empty() ? psx::LocateDisc(defaults, game.boot_exe)
                                 : psx::LocateDisc(selected, game.boot_exe);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        return nullptr;
    }
    return disc;
}

int ReportInitFailure(std::string_view title)
{
    const std::string_view err = classic_host::LastHostInitError();
    classic_host::ShowHostErrorDialog(title, err.empty() ? "Video initialization failed." : err);
    classic_host::ShutdownPlatform();
    return 1;
}

int RunApp(int argc, char** argv)
{
    const Options opt = ParseOptions(argc, argv);
    const char* exe = argc > 0 ? argv[0] : "bof3-classic";
    if (opt.help || opt.invalid)
    {
        std::fputs(HelpText(exe).c_str(), opt.invalid ? stderr : stdout);
        return opt.invalid ? kUsageExitCode : 0;
    }
    if (opt.version)
    {
        std::fputs(VersionText().c_str(), stdout);
        return 0;
    }
    if (opt.build_info)
    {
        std::fputs(BuildInfoText().c_str(), stdout);
        return 0;
    }
    const std::filesystem::path exe_dir = classic_host::ExecutableDir();
    const std::filesystem::path module_path = ResolveClassicModulePath(exe_dir);
    const machine::GameModuleHost module_host{
        .edition = machine::GameModuleEdition::kClassic,
    };
    const machine::SharedLibraryOps library_ops{
        .open = &classic_host::OpenSharedLibrary,
        .find_function = &classic_host::FindSharedLibraryFunction,
        .close = &classic_host::CloseSharedLibrary,
    };
    std::string module_error;
    auto game_module =
        machine::LoadedGameModule::Load(module_path, module_host, library_ops, module_error);
    if (!game_module)
    {
        std::fprintf(stderr, "bof3-classic: %s\n", module_error.c_str());
        return kUsageExitCode;
    }
    const machine::Game& game = game_module->GameDescriptor();
    const std::filesystem::path cfg_dir =
        classic_host::ResolveConfigDir(game.config_name, FindConfigName(exe_dir));
    const Config cfg = LoadConfig(exe_dir, cfg_dir);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        core::Log::Error("disc", "no valid {} ({}) disc found; pass <DISC> path", game.title,
                         game.serial);
        return kUsageExitCode;
    }
    const char* env_renderer = core::GetEnv("BOF3_RENDERER");
    const std::string_view renderer =
        ResolveRenderer(opt.renderer, env_renderer != nullptr ? env_renderer : "", cfg.renderer);
    classic_host::SetPreferredRenderer(renderer);
    ApplyFaithfulDefaults(opt.fullscreen || cfg.fullscreen,
                          std::format("{} (Classic)", game.title));
    if (!classic_host::InitHostPlatform())
    {
        return ReportInitFailure(game.title);
    }
    classic_host::IHostVideo& video = classic_host::HostVideo();
    auto machine = machine::Machine::Create(*disc, game, video);
    if (!machine)
    {
        return ReportInitFailure(game.title);
    }
    ConfigureCards(cfg, cfg_dir);
    classic_host::DefaultPadHost input;
    classic_host::AudioOut audio;
    audio.SetFastForwardAudio(cfg.fast_forward_audio);
    RunPaced(*game_module, *machine, video, audio, input);
    machine.reset();
    classic_host::ShutdownPlatform();
    core::Log::Close();
    return 0;
}

} // namespace
} // namespace classic

int main(int argc, char** argv)
{
    return classic::RunApp(argc, argv);
}
