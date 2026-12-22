#include "app/classic/config.h"

#include "console/cdrom/cd.h"

#include "base/fs.h"
#include "base/strings.h"
#include "platform/classic/window/host.h"

#include <cstddef>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace runtime
{
namespace
{

std::string_view Unquote(std::string_view val) noexcept
{
    const bool quoted = val.size() >= 2U && (val.front() == '"' || val.front() == '\'') &&
                        val.back() == val.front();
    return quoted ? val.substr(1U, val.size() - 2U) : val;
}

void ApplyBool(std::string_view raw, bool& out)
{
    const std::string v = core::LowerAscii(raw);
    if (v == "1" || v == "true" || v == "yes" || v == "on")
    {
        out = true;
    }
    else if (v == "0" || v == "false" || v == "no" || v == "off")
    {
        out = false;
    }
}

void ApplyConfigEntry(std::string_view key, std::string_view val, Config& out)
{
    if (key == "disc")
    {
        out.disc = Unquote(val);
    }
    else if (key == "card1")
    {
        out.card1 = Unquote(val);
    }
    else if (key == "card2")
    {
        out.card2 = Unquote(val);
    }
    else if (key == "fullscreen")
    {
        ApplyBool(val, out.fullscreen);
    }
    else if (key == "renderer")
    {
        const std::string v = core::LowerAscii(Unquote(val));
        if (IsValidRenderer(v))
        {
            out.renderer = v;
        }
    }
    else if (key == "fast_forward_audio")
    {
        const std::string v = core::LowerAscii(Unquote(val));
        if (v == "pitch_shift")
        {
            out.fast_forward_audio = 1;
        }
        else if (v == "mute")
        {
            out.fast_forward_audio = 2;
        }
        else
        {
            out.fast_forward_audio = 0;
        }
    }
}

void SetRendererOption(std::string_view raw, ClassicOptions& opt)
{
    const std::string v = core::LowerAscii(raw);
    if (IsValidRenderer(v))
    {
        opt.renderer = v;
    }
    else
    {
        opt.invalid = true;
    }
}

bool TryApplyFlag(std::string_view arg, ClassicOptions& opt)
{
    if (arg == "-h" || arg == "--help")
    {
        opt.help = true;
    }
    else if (arg == "--version")
    {
        opt.version = true;
    }
    else if (arg == "--build-info")
    {
        opt.build_info = true;
    }
    else if (arg == "--fullscreen")
    {
        opt.fullscreen = true;
    }
    else if (arg == "--software")
    {
        opt.renderer = "software";
    }
    else if (arg == "--vulkan")
    {
        opt.renderer = "vulkan";
    }
    else
    {
        return false;
    }
    return true;
}

bool TryApplyRendererArg(std::string_view arg, std::span<char*> args, std::size_t& index,
                         ClassicOptions& opt)
{
    constexpr std::string_view kRendererPrefix = "--renderer=";
    if (arg.starts_with(kRendererPrefix))
    {
        SetRendererOption(arg.substr(kRendererPrefix.size()), opt);
        return true;
    }
    if (arg != "--renderer")
    {
        return false;
    }
    if (index + 1U >= args.size())
    {
        opt.invalid = true;
    }
    else
    {
        SetRendererOption(args[++index], opt);
    }
    return true;
}

} // namespace

bool IsValidRenderer(std::string_view value) noexcept
{
    return value == "auto" || value == "software" || value == "vulkan";
}

std::string_view ResolveRenderer(std::string_view cli_renderer, std::string_view env_renderer,
                                 std::string_view cfg_renderer) noexcept
{
    if (!cli_renderer.empty())
    {
        return cli_renderer;
    }
    if (!env_renderer.empty())
    {
        return env_renderer;
    }
    if (!cfg_renderer.empty())
    {
        return cfg_renderer;
    }
    return "auto";
}

ClassicOptions ParseOptions(int argc, char** argv)
{
    ClassicOptions opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        const std::string_view arg(args[i]);
        if (TryApplyFlag(arg, opt) || TryApplyRendererArg(arg, args, i, opt))
        {
            continue;
        }
        if (!arg.empty() && !arg.starts_with('-') && opt.disc.empty())
        {
            opt.disc = arg;
        }
        else
        {
            opt.invalid = true;
        }
    }
    return opt;
}

std::string HelpText(std::string_view exe_name)
{
    return std::format(
        "Usage: {} [DISC] [--renderer=auto|software|vulkan] [--software|--vulkan] "
        "[--fullscreen] [--version] [--build-info] [--help]\n\n"
        "Minimal portable PlayStation 1 port of Breath of Fire III.\n"
        "Controllers are detected automatically with hotplug support via SDL3.\n\n"
        "Arguments:\n"
        "  DISC              .cue, raw .bin data track or extracted disc folder\n"
        "  --renderer=MODE   auto (Vulkan with software fallback), software or vulkan\n"
        "  --software        Shortcut for --renderer=software\n"
        "  --vulkan          Shortcut for --renderer=vulkan\n"
        "  --fullscreen      Start in fullscreen (toggle: F11 / Alt+Enter)\n"
        "  --version         Print version, commit and build type\n"
        "  --build-info      Print version, full commit, build type, compiler and target\n"
        "  -h, --help        Show this help\n\n"
        "Config (classic.cfg):\n"
        "  disc, card1, card2, fullscreen, renderer (auto|software|vulkan), fast_forward_audio\n\n"
        "Environment:\n"
        "  BOF3_RENDERER     auto (Vulkan with software fallback), software or vulkan\n",
        exe_name);
}

void ParsePlainConfig(std::string_view text, Config& out)
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? nl : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1U;
        line = line.substr(0, line.find('#'));
        const std::size_t eq = line.find('=');
        if (eq != std::string_view::npos)
        {
            ApplyConfigEntry(core::LowerAscii(core::TrimAscii(line.substr(0, eq))),
                             core::TrimAscii(line.substr(eq + 1U)), out);
        }
    }
}

std::string_view FindConfigName(const std::filesystem::path& dir)
{
    std::error_code ec;
    for (const auto* name : {"classic.cfg", "chocolate.cfg"})
    {
        if (!dir.empty() && std::filesystem::is_regular_file(dir / name, ec))
        {
            return name;
        }
    }
    return {};
}

Config LoadConfig(const std::filesystem::path& exe_dir, const std::filesystem::path& cfg_dir)
{
    Config cfg;
    for (const auto& dir : {exe_dir, cfg_dir})
    {
        if (const auto name = FindConfigName(dir); !name.empty())
        {
            if (const auto bytes = core::ReadFileBytes(dir / name))
            {
                ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()},
                                 cfg);
            }
            break;
        }
    }
    return cfg;
}

void ApplyFaithfulDefaults(bool fullscreen, std::string_view title)
{
    const std::string title_str(title);
    platform::SetHeadlessMode(false);
    platform::SetWindowTitle(title_str.c_str());
    psx::SetFastCdLoad(false);
    if (fullscreen)
    {
        platform::SetFullscreen(true);
    }
}

} // namespace runtime
