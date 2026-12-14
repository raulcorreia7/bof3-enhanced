#include "app/enhanced/doctor.h"

#include "console/cdrom/disc.h"
#include "console/memcard.h"

#include "runtime/diagnostics/build_info.h"
#if BOF3_FEATURE_CRASH_RECORDER
#include "runtime/diagnostics/crash.h"
#endif
#include "base/os.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "runtime/settings/options.h"
#include "ui/screens/overlay.h"

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace engine
{
namespace
{

const char* PlatformName()
{
#if CORE_PLATFORM_WINDOWS
    return "Windows";
#elif CORE_PLATFORM_MACOS
    return "macOS";
#elif CORE_PLATFORM_LINUX
    return "Linux";
#else
    return "Unknown OS";
#endif
}

const char* ArchName()
{
#if CORE_ARCH_X64
    return "x86_64";
#elif CORE_ARCH_ARM64
    return "arm64";
#elif CORE_ARCH_X86
    return "x86";
#else
    return "unknown";
#endif
}

bool PrintDiscStatus(const Options& options, const Settings& settings,
                     const std::filesystem::path& exe_dir, const machine::Game& game)
{
    std::error_code cwd_ec;
    const auto candidates =
        DiscCandidates(settings, exe_dir, std::filesystem::current_path(cwd_ec));
    const auto disc = psx::LocateDisc(options.disc, candidates, game.boot_exe, game.catalog);
    if (!disc)
    {
        if (options.disc.empty())
        {
            std::printf("Disc:          not found (pass --disc <path> to verify)\n");
        }
        else
        {
            std::printf("Disc:          not found at \"%s\"\n", options.disc.string().c_str());
        }
        return false;
    }
    const psx::DiscVerifyResult res = psx::VerifyDisc(*disc, game.serial, game.boot_exe);
    std::printf("Disc:          %s [%s, serial %s]\n", disc->Describe().c_str(),
                res.ok ? "OK" : "MISMATCH",
                res.found_serial ? res.found_serial->c_str() : "unknown");
    return res.ok;
}

#if BOF3_FEATURE_CRASH_RECORDER
std::filesystem::path ResolveDoctorCrashDir(const Options& options,
                                            const std::filesystem::path& settings_dir)
{
    if (!options.crash_dir.empty())
    {
        return options.crash_dir;
    }
    if (!settings_dir.empty())
    {
        return settings_dir / "crashes";
    }
    return {"crashes"};
}
#endif

} // namespace

int RunDoctor(const Options& options, const machine::Game& game)
{
    const std::filesystem::path exe_dir = ExecutableDir();
    const bool portable = IsPortableMode();
    const std::filesystem::path settings_dir = SettingsDir(game.config_name);
    const std::filesystem::path config_path =
        ResolveConfigPath(options, settings_dir, game.config_name);
    const Settings settings = ReadLaunchSettings(options, config_path);
    const auto& config_name = options.packed_config ? options.config : config_path;
    const std::filesystem::path save_dir = psx::ResolveSaveDir(settings_dir, false);
    const BuildInfo& build = GetBuildInfo();
    const core::ProcessBinaryInfo bin_info = core::ReadProcessBinaryInfo();

    std::printf("%.*s (%.*s) Diagnostics\n", static_cast<int>(game.title.size()), game.title.data(),
                static_cast<int>(game.serial.size()), game.serial.data());
    std::printf("Build:         commit %s (%s, %s)\n", build.git_commit, build.build_type,
                build.compiler);
    if (!bin_info.build_id.empty())
    {
        std::printf("Build ID:      %s\n", bin_info.build_id.c_str());
    }
    std::printf("Platform:      %s %s (%s build)\n", PlatformName(), ArchName(), build.build_type);
    std::printf("SDL3 GPU:      %s\n", frontend::ProbeGpuDrivers().c_str());
    std::printf("Audio:         %s\n", frontend::ProbeAudioDevice().c_str());
    std::printf("Portable mode: %s\n", portable ? "enabled (portable.txt)" : "disabled");
    std::printf("Config path:   %s\n",
                config_name.empty() ? "(none)" : config_name.string().c_str());
    std::printf("Save dir:      %s\n",
                save_dir.empty() ? "(in-memory)" : save_dir.string().c_str());
    const bool disc_ok = PrintDiscStatus(options, settings, exe_dir, game);
#if BOF3_FEATURE_CRASH_RECORDER
    const std::filesystem::path crash_dir = ResolveDoctorCrashDir(options, settings_dir);
    if (!bin_info.build_id.empty())
    {
        const std::size_t decoded = SymbolizePendingCrashBundles(
            crash_dir, bin_info.build_id, std::filesystem::path(bin_info.executable_path));
        if (decoded > 0U)
        {
            std::printf("Crash bundles: decoded %zu pending bundle(s) in %s\n", decoded,
                        crash_dir.string().c_str());
        }
    }
#endif
    return options.disc.empty() || disc_ok ? 0 : 1;
}

} // namespace engine
