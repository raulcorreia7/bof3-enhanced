#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/video.h"
#include "engine/runtime/machine.h"
#include "games/bof3/descriptor.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/images.h"

#include <cstdio>
#include <filesystem>

namespace
{
constexpr int kTitleBudget = 658;
constexpr char kTitleImage[] = "emi/etc/game/01";

int BootToTitle(const std::filesystem::path& path)
{
    const runtime::Game& game = bof3::GameDescriptor();
    const auto disc = psx::LocateDisc(path, {}, game.boot_exe, game.catalog);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fprintf(stderr, "headless: expected a supported NTSC-U retail disc\n");
        return 1;
    }

    const auto video = psx::MakeHeadlessVideo();
    const auto machine = runtime::Machine::Create(*disc, game, *video);
    if (!machine)
    {
        std::fprintf(stderr, "headless: machine boot failed\n");
        return 1;
    }

    const runtime::ProgramImage* title = machine->Images().Named(kTitleImage);
    if (title == nullptr || machine->Images().IsInstalled(*title))
    {
        std::fprintf(stderr, "headless: title marker missing or installed before the game ran\n");
        return 1;
    }
    for (int i = 0; i < kTitleBudget; ++i)
    {
        const auto step = machine->RunVBlank({});
        if (!step.running)
        {
            std::fprintf(stderr, "headless: game stopped before title\n");
            return 1;
        }
        if (machine->Images().IsInstalled(*title) && machine->Frame().display_on)
        {
            std::printf("headless: title reached at VBlank %llu\n",
                        static_cast<unsigned long long>(step.vsync));
            return 0;
        }
    }

    std::fprintf(stderr, "headless: title did not appear within %d VBlanks\n", kTitleBudget);
    return 1;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2 || argv[1][0] == '\0')
    {
        std::fprintf(stderr, "Usage: bof3-classic-headless <retail-disc.cue>\n");
        return 2;
    }
    return BootToTitle(argv[1]);
}
