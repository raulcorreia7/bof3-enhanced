#include "app/enhanced/doctor.h"

#include "console/cdrom/disc.h"
#include "console/memcard.h"

#include "base/build_info.h"
#include "base/os/os.h"
#include "engine/diagnostics/crash.h"
#include "engine/settings/options.h"
#include "engine/settings/paths.h"
#include "platform/window/host.h"
#include "runtime/game.h"
#include "ui/screens/overlay.h"

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace runtime
{
namespace
{

const char* PlatformName()
{
    return platform::HostPlatformName();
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
                     const std::filesystem::path& exe_dir, const runtime::Game& game)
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

} // namespace

int RunDoctor(const Options& options, const runtime::Game& game)
{
    const std::filesystem::path exe_dir = ExecutableDir();
    const bool portable = IsPortableMode();
    const std::filesystem::path settings_dir = SettingsDir(game.config_name);
    const std::filesystem::path config_path =
        ResolveConfigPath(options, settings_dir, game.config_name);
    const Settings settings = ReadLaunchSettings(options, config_path);
    const auto& config_name = options.packed_config ? options.config : config_path;
    const std::filesystem::path save_dir = psx::ResolveSaveDir(settings_dir, false);
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo mod_info = core::GetActiveGameModuleInfo();
    const core::ProcessBinaryInfo bin_info = core::ReadProcessBinaryInfo();

    std::printf("%.*s (%.*s) Diagnostics\n", static_cast<int>(game.title.size()), game.title.data(),
                static_cast<int>(game.serial.size()), game.serial.data());
    std::printf("Engine:        %s (%s, %s, %s)\n", build.version, build.git_commit,
                build.build_type, build.compiler);
    std::printf("Game module:   %s %s (%s, ABI %u)\n", mod_info.id.c_str(),
                mod_info.version.c_str(),
                mod_info.git_commit.empty() ? build.git_commit : mod_info.git_commit.c_str(),
                mod_info.abi_version);
    std::printf("Decomp:        %s\n", mod_info.decomp_git_commit.empty()
                                           ? build.decomp_git_commit
                                           : mod_info.decomp_git_commit.c_str());
    if (!bin_info.build_id.empty())
    {
        std::printf("Build ID:      %s\n", bin_info.build_id.c_str());
    }
    std::printf("Platform:      %s %s (%s build)\n", PlatformName(), ArchName(), build.build_type);
    std::printf("SDL3 GPU:      %s\n", platform::ProbeGPUDrivers().c_str());
    std::printf("Audio:         %s\n", platform::ProbeAudioDevice().c_str());
    std::printf("Portable mode: %s\n", portable ? "enabled (portable.txt)" : "disabled");
    std::printf("Config path:   %s\n",
                config_name.empty() ? "(none)" : config_name.string().c_str());
    std::printf("Save dir:      %s\n",
                save_dir.empty() ? "(in-memory)" : save_dir.string().c_str());
    const bool disc_ok = PrintDiscStatus(options, settings, exe_dir, game);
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
    return options.disc.empty() || disc_ok ? 0 : 1;
}

} // namespace runtime
