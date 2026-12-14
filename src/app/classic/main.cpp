#include "app/classic/config.h"
#include "console/cdrom/disc.h"
#include "console/memcard.h"

#include "base/log.h"
#include "base/os.h"
#include "base/raii.h"
#include "features/achievements/probe.h"
#include "platform/audio/audio_out.h"
#include "platform/input/pad_input.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "runtime/machine.h"

#ifdef BOF3_SHARED_GAME_MODULE
#include "platform/window/shared_library.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#else
#include "game/descriptor.h"
#endif

#include <array>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace classic
{
namespace
{

constexpr int kUsageExitCode = 2;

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

void RunPaced(const machine::Game& game, machine::Machine& machine, frontend::IHostVideo& video,
              psx::IDiscSource& disc)
{
    achievements::Probe probe;
    probe.Start(disc, game.read_area);
    frontend::DefaultPadHost input;
    frontend::AudioOut audio;
    auto close_audio = core::MakeScopeExit([&audio] { audio.Close(); });
    (void)audio.Open();

    frontend::PacedLoop loop(game.is_pal);
    while (!frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        frontend::ApplyPendingHostFullscreen();
        const frontend::PacedPlan plan = loop.BeginTick();
        if (plan.slept || plan.vblanks == 0U)
        {
            continue;
        }
        bool running = true;
        for (unsigned i = 0U; i < plan.vblanks && running; ++i)
        {
            const machine::VBlankStep step = machine.RunVBlank({.port1 = input.PollPort1()});
            running = step.running;
            if (running)
            {
                probe.Frame();
                audio.PushVBlank(machine.Audio());
            }
        }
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
    const std::array<std::filesystem::path, 4> candidates = {
        env_disc != nullptr ? env_disc : "", cfg.disc, exe_dir, std::filesystem::current_path(ec)};
    auto disc = psx::LocateDisc(opt.disc, candidates, game.boot_exe, game.catalog);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        core::Log::Error("disc", "no valid {} ({}) disc found: {}", game.title, game.serial,
                         opt.disc.empty() ? "pass <DISC> path" : opt.disc.string());
        return nullptr;
    }
    return disc;
}

int ReportInitFailure(std::string_view title)
{
    const std::string_view err = frontend::LastHostInitError();
    frontend::ShowHostErrorDialog(title,
                                  err.empty() ? "Vulkan graphics driver is unavailable." : err);
    frontend::ShutdownPlatform();
    return 1;
}

#ifdef BOF3_SHARED_GAME_MODULE
std::optional<machine::LoadedGameModule> LoadClassicModule(const char* argv0)
{
    std::filesystem::path exe = core::MainExecutablePath();
    if (exe.empty() && argv0 != nullptr)
    {
        exe = std::filesystem::path(argv0);
    }
    const machine::SharedLibraryOps ops{&frontend::OpenSharedLibrary,
                                        &frontend::FindSharedLibraryFunction,
                                        &frontend::CloseSharedLibrary};
    std::string err;
    auto mod = machine::LoadedGameModule::Load(machine::LoadedGameModule::ResolvePath(exe),
                                               {.edition = machine::GameModuleEdition::kClassic},
                                               ops, err);
    if (!mod)
    {
        std::fprintf(stderr, "bof3-classic: %s\n", err.c_str());
    }
    return mod;
}
#endif

int RunSession(const Options& opt, const Config& cfg, const std::filesystem::path& cfg_dir,
               const machine::Game& game, psx::IDiscSource& disc)
{
    ApplyFaithfulDefaults(opt.fullscreen || cfg.fullscreen,
                          std::format("{} (Classic)", game.title));
    if (!frontend::InitHostPlatform())
    {
        return ReportInitFailure(game.title);
    }
    frontend::IHostVideo& video = frontend::HostVideo();
    auto machine = machine::Machine::Create(disc, game, video);
    if (!machine)
    {
        return ReportInitFailure(game.title);
    }
    ConfigureCards(cfg, cfg_dir);
    RunPaced(game, *machine, video, disc);
    machine.reset();
    frontend::ShutdownPlatform();
    core::Log::Close();
    return 0;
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
#ifdef BOF3_SHARED_GAME_MODULE
    const auto mod = LoadClassicModule(argc > 0 ? argv[0] : nullptr);
    if (!mod)
    {
        return kUsageExitCode;
    }
    machine::Machine::SetResidentImagePath(mod->Path());
    const machine::Game& game = mod->GameDescriptor();
#else
    const machine::Game& game = game::GameDescriptor();
#endif
    const std::filesystem::path exe_dir = frontend::ExecutableDir();
    const std::filesystem::path cfg_dir =
        frontend::ResolveConfigDir(game.config_name, FindConfigName(exe_dir));
    const Config cfg = LoadConfig(exe_dir, cfg_dir);
    auto disc = ResolveDisc(opt, cfg, exe_dir, game);
    if (!disc)
    {
        return kUsageExitCode;
    }
    return RunSession(opt, cfg, cfg_dir, game, *disc);
}

} // namespace
} // namespace classic

#ifdef BOF3_ANDROID_APP
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
    return classic::RunApp(argc, argv);
}
