#include "engine/platform/video/shader_compiler.h"

#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/platform/os/os.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace platform::gfx::detail
{
namespace
{

constexpr std::string_view kSpvSuffix = ".spv";

std::string_view ExtractStage(std::string_view stem) noexcept
{
    const std::size_t dot = stem.rfind('.');
    if (dot == std::string_view::npos || dot + 1U >= stem.size())
    {
        return {};
    }
    return stem.substr(dot + 1U);
}

std::filesystem::path FindExecutableOnPath(std::string_view name)
{
    const char* raw_path = core::os::GetEnv("PATH");
    if (raw_path == nullptr || raw_path[0] == '\0')
    {
        return {};
    }
    const std::string filename = std::string(name) + std::string(core::kExecutableSuffix);
    const std::string_view path_env(raw_path);
    std::size_t start = 0U;
    while (start <= path_env.size())
    {
        const std::size_t sep = path_env.find(core::kPathListSeparator, start);
        const std::string_view entry = sep == std::string_view::npos
                                           ? path_env.substr(start)
                                           : path_env.substr(start, sep - start);
        const std::filesystem::path candidate = std::filesystem::path(entry) / filename;
        if (!entry.empty() && core::os::IsExecutableFile(candidate))
        {
            return candidate;
        }
        if (sep == std::string_view::npos)
        {
            break;
        }
        start = sep + 1U;
    }
    return {};
}

std::string_view MapSlangStage(std::string_view stage_ext) noexcept
{
    if (stage_ext == "vert")
    {
        return "vertex";
    }
    if (stage_ext == "frag")
    {
        return "fragment";
    }
    if (stage_ext == "comp")
    {
        return "compute";
    }
    return {};
}

std::filesystem::path FindSlangCompiler()
{
    if (const char* env_slangc = core::os::GetEnv("SLANGC");
        env_slangc != nullptr && env_slangc[0] != '\0')
    {
        const std::filesystem::path env_path(env_slangc);
        if (core::os::IsExecutableFile(env_path))
        {
            return env_path;
        }
    }
    return FindExecutableOnPath("slangc");
}

bool ReadProcessOutput(SDL_Process* proc, std::string& output_out, std::string& error_out)
{
    SDL_IOStream* const stream = SDL_GetProcessOutput(proc);
    if (stream == nullptr)
    {
        return true;
    }
    constexpr std::size_t kChunkBytes = 256U;
    std::array<char, kChunkBytes> buf{};
    for (;;)
    {
        const std::size_t n = SDL_ReadIO(stream, buf.data(), buf.size());
        if (n > 0U)
        {
            output_out.append(buf.data(), n);
            continue;
        }
        const SDL_IOStatus status = SDL_GetIOStatus(stream);
        if (status == SDL_IO_STATUS_EOF)
        {
            return true;
        }
        if (status == SDL_IO_STATUS_NOT_READY)
        {
            SDL_Delay(1);
            continue;
        }
        error_out = "failed to read shader compiler output";
        return false;
    }
}

bool RunProcessCaptureOutput(const std::vector<std::string>& args, int& exit_code_out,
                             std::string& output_out, std::string& error_out)
{
    output_out.clear();
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1U);
    for (const std::string& arg : args)
    {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0U)
    {
        error_out = "failed to configure shader compiler process";
        return false;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           const_cast<void*>(static_cast<const void*>(argv.data())));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* const proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (proc == nullptr)
    {
        error_out = std::format("failed to launch shader compiler: {}", SDL_GetError());
        return false;
    }
    const bool read_ok = ReadProcessOutput(proc, output_out, error_out);
    if (!read_ok)
    {
        (void)SDL_KillProcess(proc, true);
    }
    if (!SDL_WaitProcess(proc, true, &exit_code_out))
    {
        exit_code_out = -1;
    }
    SDL_DestroyProcess(proc);
    return read_ok;
}

std::vector<std::string> BuildCompilerArgs(const std::filesystem::path& slangc_path,
                                           std::string_view slang_stage,
                                           const std::filesystem::path& slang_path,
                                           const std::filesystem::path& spv_out)
{
    return {core::fs::PathUTF8(slangc_path),
            "-std",
            "2026",
            "-target",
            "spirv",
            "-profile",
            "spirv_1_3",
            "-emit-spirv-directly",
            "-fvk-use-entrypoint-name",
            "-entry",
            "main",
            "-stage",
            std::string(slang_stage),
            "-I",
            core::fs::PathUTF8(slang_path.parent_path()),
            core::fs::PathUTF8(slang_path),
            "-o",
            core::fs::PathUTF8(spv_out)};
}

} // namespace

bool SupportsRuntimeShaderCompilation() noexcept
{
    return true;
}

bool ShouldCompileSlangOverride(const std::filesystem::path& slang_path,
                                const std::filesystem::path& spv_path) noexcept
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(slang_path, ec))
    {
        return false;
    }
    if (!std::filesystem::is_regular_file(spv_path, ec))
    {
        return true;
    }
    const auto slang_time = std::filesystem::last_write_time(slang_path, ec);
    if (ec)
    {
        return false;
    }
    const auto spv_time = std::filesystem::last_write_time(spv_path, ec);
    return !ec && slang_time > spv_time;
}

bool CompileSlangToSpvBytes(std::string_view stem, const std::filesystem::path& slang_path,
                            std::vector<std::uint8_t>& out, std::string& error_out)
{
    const std::string_view slang_stage = MapSlangStage(ExtractStage(stem));
    const std::filesystem::path slangc = FindSlangCompiler();
    if (slang_stage.empty() || slangc.empty())
    {
        error_out = slang_stage.empty()
                        ? std::format(R"(cannot infer shader stage from "{}")", stem)
                        : std::format(R"(cannot compile "{}": slangc not found on PATH)",
                                      core::fs::PathUTF8(slang_path));
        return false;
    }
    std::error_code ec;
    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path(ec) / "shader-reload";
    if (ec)
    {
        error_out = "failed to resolve temp directory for shader compilation";
        return false;
    }
    std::filesystem::create_directories(temp_dir, ec);
    const std::filesystem::path temp_spv = temp_dir / (std::string(stem) + std::string(kSpvSuffix));
    const std::vector<std::string> args =
        BuildCompilerArgs(slangc, slang_stage, slang_path, temp_spv);
    int exit_code = -1;
    std::string output;
    if (!RunProcessCaptureOutput(args, exit_code, output, error_out))
    {
        return false;
    }
    if (exit_code != 0)
    {
        error_out =
            std::format(R"(failed to compile "{}": {})", core::fs::PathUTF8(slang_path), output);
        std::filesystem::remove(temp_spv, ec);
        return false;
    }
    const bool loaded = LoadAndValidateSpvFile(temp_spv, out, error_out);
    std::filesystem::remove(temp_spv, ec);
    return loaded;
}

} // namespace platform::gfx::detail
