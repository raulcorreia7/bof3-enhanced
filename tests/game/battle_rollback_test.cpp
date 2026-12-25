#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "game/descriptor.h"

#include "base/os/os.h"
#include "engine/diagnostics/observe.h"
#include "engine/input/keybindings.h"
#include "platform/video/video.h"
#include "platform/window/host.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

extern "C"
{
    bool BattleRollbackReady();
    bool RunBattleRollbackFixture(bool expect_fix);
}

namespace
{
constexpr int kSkipExitCode = 77;
constexpr int kRouteBudget = 70000;

std::optional<std::int64_t> Event(std::string_view event, const void* user)
{
    return static_cast<const runtime::SessionObserver*>(user)->EventVBlank(event);
}

bool VisitBattleCommandMenu(psx::IDiscSource& disc, const runtime::InputScript& route,
                            bool expect_fix)
{
    runtime::SessionObserver observer;
    auto machine =
        runtime::Machine::Create(disc, bof3::GameDescriptor(), platform::gfx::DefaultVideo());
    if (!machine)
    {
        return false;
    }
    if (expect_fix)
    {
        bof3::GameDescriptor().set_item_rollback_fix(true);
    }
    psx::SetFastCdLoad(true);
    machine->SetOnImagesChanged(
        [](const runtime::OverlayRegistry& images, void* user)
        { static_cast<runtime::SessionObserver*>(user)->OnImagesChanged(images); }, &observer);
    const auto* battle = machine->Images().Named("emi/battle/battle/15");
    if (battle == nullptr)
    {
        return false;
    }
    const auto party_pos = bof3::GameplayServices().read_party_pos;
    for (int tick = 0; tick < kRouteBudget; ++tick)
    {
        const auto now = static_cast<std::int64_t>(machine->VSync());
        const auto pad = runtime::SampleInputScript(route, now, Event, &observer, party_pos);
        if (route.failed || !machine->RunVBlank({pad}).running)
        {
            std::fprintf(stderr, "battle route stopped at tick %d\n", tick);
            return false;
        }
        platform::gfx::DefaultVideo().Present();
        observer.OnVBlank(static_cast<std::int64_t>(machine->VSync()), machine->Frame().display_on);
        if (machine->Images().IsInstalled(*battle) && BattleRollbackReady())
        {
            std::printf("Battle command menu ready at VBlank %llu\n",
                        static_cast<unsigned long long>(machine->VSync()));
            return RunBattleRollbackFixture(expect_fix);
        }
    }
    std::fputs("route never reached a battle command menu with two party members\n", stderr);
    return false;
}
}

int main(int argc, char** argv)
{
    const char* path = core::GetEnv("BOF3_DISC");
    if (path == nullptr || *path == '\0' || !std::filesystem::exists(path))
    {
        std::puts("battle rollback skipped (BOF3_DISC unavailable)");
        return kSkipExitCode;
    }
    runtime::InputScript route;
    std::string error;
    if (argc != 3 || !runtime::ParseInputScript(argv[1], route, error))
    {
        std::fprintf(stderr, "expected flattened route and retail/fixed: %s\n", error.c_str());
        return 1;
    }
    const std::string_view mode = argv[2];
    if (mode != "retail" && mode != "fixed")
    {
        return 1;
    }
    const auto& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{path};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe, game.catalog);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fputs("battle rollback requires the US disc\n", stderr);
        return 1;
    }
    platform::SetHeadlessMode(true);
    const bool success = VisitBattleCommandMenu(*disc, route, mode == "fixed");
    platform::ShutdownPlatform();
    return success ? 0 : 1;
}
