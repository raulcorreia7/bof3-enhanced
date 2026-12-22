#include "app/classic/build_info.h"
#include "app/classic/config.h"
#include "base/endian.h"
#include "console/gpu/video.h"
#include "console/memcard.h"
#include "console/pad_bits.h"

#include "platform/classic/audio/audio_out.h"
#include "platform/classic/input/pad_input.h"
#include "platform/classic/video/video.h"
#include "platform/classic/window/host.h"
#include <SDL3/SDL_events.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

#define CHECK(expr) ::classic::test::Check((expr), #expr, __FILE__, __LINE__)

namespace classic::test
{
namespace
{

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

void TestConfigRendererAndCli()
{
    Config cfg{};
    ParsePlainConfig("# comment\n"
                     "disc = \"/games/bof3.cue\" # inline\n"
                     "card1 = '/saves/slot1.mcr'\n"
                     "card2 = /saves/slot2.mcr\n"
                     "fullscreen = true\n"
                     "renderer = vulkan\n"
                     "fast_forward_audio = pitch_shift\n"
                     "unknown_key = ignored\n",
                     cfg);
    CHECK(cfg.disc == std::filesystem::path("/games/bof3.cue"));
    CHECK(cfg.card1 == std::filesystem::path("/saves/slot1.mcr"));
    CHECK(cfg.card2 == std::filesystem::path("/saves/slot2.mcr"));
    CHECK(cfg.fullscreen);
    CHECK(cfg.renderer == "vulkan");
    CHECK(cfg.fast_forward_audio == 1);

    Config bad_cfg{};
    ParsePlainConfig("renderer = bogus\n", bad_cfg);
    CHECK(bad_cfg.renderer.empty());

    CHECK(ResolveRenderer("software", "vulkan", "auto") == "software");
    CHECK(ResolveRenderer("", "vulkan", "software") == "vulkan");
    CHECK(ResolveRenderer("", "", "software") == "software");
    CHECK(ResolveRenderer("", "", "") == "auto");

    char arg0[] = "bof3-classic";
    char arg_disc[] = "/tmp/disc.cue";
    char arg_fs[] = "--fullscreen";
    char arg_ren[] = "--renderer=software";
    char* argv_ok[] = {arg0, arg_disc, arg_fs, arg_ren};
    const Options ok = ParseOptions(4, argv_ok);
    CHECK(!ok.invalid && !ok.help && !ok.version && ok.fullscreen);
    CHECK(ok.disc == std::filesystem::path("/tmp/disc.cue"));
    CHECK(ok.renderer == "software");

    char arg_vk[] = "--vulkan";
    char* argv_vk[] = {arg0, arg_vk};
    CHECK(ParseOptions(2, argv_vk).renderer == "vulkan");

    char arg_sw[] = "--software";
    char* argv_sw[] = {arg0, arg_sw};
    CHECK(ParseOptions(2, argv_sw).renderer == "software");

    char arg_ren_flag[] = "--renderer";
    char arg_auto[] = "auto";
    char* argv_two[] = {arg0, arg_ren_flag, arg_auto};
    const Options two = ParseOptions(3, argv_two);
    CHECK(!two.invalid && two.renderer == "auto");

    char arg_bad_ren[] = "--renderer=opengl";
    char* argv_bad_ren[] = {arg0, arg_bad_ren};
    CHECK(ParseOptions(2, argv_bad_ren).invalid);

    char arg_ver[] = "--version";
    char* argv_ver[] = {arg0, arg_ver};
    CHECK(ParseOptions(2, argv_ver).version);
    char arg_build[] = "--build-info";
    char* argv_build[] = {arg0, arg_build};
    CHECK(ParseOptions(2, argv_build).build_info);
    CHECK(VersionText().starts_with("bof3-classic "));
    CHECK(BuildInfoText().find("Commit:") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("--renderer=MODE") != std::string::npos);
    CHECK(HelpText("bof3-classic").find("hotplug") != std::string::npos);

    for (const char* bad_flag : {"--vanilla", "--config", "--headless", "--frames", "--shot"})
    {
        std::string copy(bad_flag);
        char* argv_bad[] = {arg0, copy.data()};
        CHECK(ParseOptions(2, argv_bad).invalid);
    }
}

void TestControllerHotplugAndDefaults()
{
    ApplyFaithfulDefaults(false, "Breath of Fire III (Classic)");
    CHECK(!classic_host::IsDriverVsyncActive());
    CHECK(psx::kMemCardSize == std::size_t{128U} * 1024U);
    classic_host::AudioOut audio;
    CHECK(!audio.IsOutputMuted());
    CHECK(!audio.IsLowPassEnabled());

    // Verify plug-and-play gamepad pool lifecycle handles add/remove events cleanly with no device.
    classic_host::DefaultPadHost pad_host;
    SDL_Event removed{};
    removed.type = SDL_EVENT_GAMEPAD_REMOVED;
    removed.gdevice.which = 9999U;
    pad_host.OnEvent(removed);
    (void)pad_host.PollPort1();

    psx::PadDeviceState state{};
    state.buttons[static_cast<std::size_t>(psx::PadToken::South)] = true;
    CHECK((classic_host::PadStateToDigital(state) & psx::PadBit::kCross) != 0U);
}

void TestSoftwareVideo()
{
    classic_host::SetPreferredRenderer("software");
    const bool ready = classic_host::InitHostPlatform();
    CHECK(ready);
    if (!ready)
    {
        std::fprintf(stderr, "%s\n", std::string(classic_host::LastHostInitError()).c_str());
        classic_host::ShutdownHostPlatform();
        return;
    }
    auto& video = classic_host::HostVideo();
    CHECK(&video != &classic_host::DefaultVideo());
    CHECK(psx::ActiveVideo() == &video);
    video.HardReset();
    const auto pixel = [&video](std::int16_t x, std::int16_t y)
    {
        std::uint32_t pair{};
        video.StoreImage({x, y, 1, 1}, &pair);
        return core::ReadLe16(reinterpret_cast<const std::uint8_t*>(&pair));
    };

    constexpr std::uint32_t kQuad[] = {0x2A0000F8, 0, 4, 0x40000, 0x40004};
    CHECK(video.PushPrim(kQuad, 5) == 5);
    CHECK(pixel(0, 0) == 15 && pixel(2, 2) == 15 && pixel(3, 3) == 15);
    CHECK(pixel(4, 4) == 0);

    video.SetDisplayMode({.horizontal_resolution = 1});
    video.DisplayEnable(true);
    video.Present(true);
    CHECK(!classic_host::QuitRequested());
    classic_host::ShutdownHostPlatform();
    CHECK(psx::ActiveVideo() == nullptr);
}

} // namespace
} // namespace classic::test

int main(int argc, char** argv)
{
    const bool software_only = argc > 1 && std::string_view(argv[1]) == "--software";
    if (!software_only)
    {
        classic::test::TestConfigRendererAndCli();
        classic::test::TestControllerHotplugAndDefaults();
    }
    classic::test::TestSoftwareVideo();
    return classic::test::g_failures == 0 ? 0 : 1;
}
