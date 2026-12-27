#include "platform/video/shader_hot_reload.h"

#include "base/fs/fs.h"
#include "base/os/os.h"
#include "platform/video/video.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef __ANDROID__
  #include <SDL3/SDL_error.h>
  #include <SDL3/SDL_iostream.h>
  #include <SDL3/SDL_process.h>
  #include <SDL3/SDL_properties.h>
  #include <SDL3/SDL_timer.h>
#endif

namespace platform::gfx
{
namespace
{
constexpr std::string_view kSpvSuffix = ".spv";

std::mutex s_override_mutex;
std::filesystem::path s_override_dir;
std::atomic<std::size_t> s_reload_generation{0U};

bool IsShaderStageSuffix(std::string_view stem) noexcept
{
    return stem.ends_with(".vert") || stem.ends_with(".frag") || stem.ends_with(".comp");
}

bool LoadAndValidateSpvFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                            std::string& error_out)
{
    auto bytes = core::ReadFileBytes(path, &error_out);
    if (!bytes)
    {
        error_out =
            std::format(R"(failed to read shader file "{}": {})", core::PathUTF8(path), error_out);
        return false;
    }
    std::string spv_error;
    if (!platform::gfx::detail::ValidateSpirvBytes(*bytes, spv_error))
    {
        out.clear();
        error_out = std::format(R"(invalid SPIR-V "{}": {})", core::PathUTF8(path), spv_error);
        return false;
    }
    out = std::move(*bytes);
    return true;
}

#ifndef __ANDROID__
constexpr std::string_view kSlangSuffix = ".slang";
  #ifdef _WIN32
constexpr char kPathListSep = ';';
constexpr std::string_view kExeSuffix = ".exe";
  #else
constexpr char kPathListSep = ':';
constexpr std::string_view kExeSuffix;
  #endif

bool IsExecutableFile(const std::filesystem::path& path) noexcept
{
    return core::IsExecutableFile(path);
}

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
    const char* raw_path = core::GetEnv("PATH");
    if (raw_path == nullptr || raw_path[0] == '\0')
    {
        return {};
    }
    const std::string filename = std::string(name) + std::string(kExeSuffix);
    const std::string_view path_env(raw_path);
    std::size_t start = 0U;
    while (start <= path_env.size())
    {
        const std::size_t sep = path_env.find(kPathListSep, start);
        const std::string_view entry = sep == std::string_view::npos
                                           ? path_env.substr(start)
                                           : path_env.substr(start, sep - start);
        const std::filesystem::path candidate = std::filesystem::path(entry) / filename;
        if (!entry.empty() && IsExecutableFile(candidate))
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
    if (const char* env_slangc = core::GetEnv("SLANGC");
        env_slangc != nullptr && env_slangc[0] != '\0')
    {
        const std::filesystem::path env_path(env_slangc);
        if (IsExecutableFile(env_path))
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
    return {core::PathUTF8(slangc_path),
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
            core::PathUTF8(slang_path.parent_path()),
            core::PathUTF8(slang_path),
            "-o",
            core::PathUTF8(spv_out)};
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
                                      core::PathUTF8(slang_path));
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
            std::format(R"(failed to compile "{}": {})", core::PathUTF8(slang_path), output);
        std::filesystem::remove(temp_spv, ec);
        return false;
    }
    const bool loaded = LoadAndValidateSpvFile(temp_spv, out, error_out);
    std::filesystem::remove(temp_spv, ec);
    return loaded;
}

bool ShouldCompileSlang(const std::filesystem::path& slang_path,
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
#endif

bool LoadOverrideStem(const std::filesystem::path& dir, std::string_view stem,
                      std::vector<std::uint8_t>& out, bool& found_out, std::string& error_out)
{
    found_out = false;
    const std::filesystem::path spv_path = dir / (std::string(stem) + std::string(kSpvSuffix));
#ifndef __ANDROID__
    const std::filesystem::path slang_path = dir / (std::string(stem) + std::string(kSlangSuffix));
    if (ShouldCompileSlang(slang_path, spv_path))
    {
        found_out = true;
        return CompileSlangToSpvBytes(stem, slang_path, out, error_out);
    }
#endif
    std::error_code ec;
    if (std::filesystem::is_regular_file(spv_path, ec))
    {
        found_out = true;
        return LoadAndValidateSpvFile(spv_path, out, error_out);
    }
    return true;
}

bool ExtractShaderStemFromFilename(std::string_view filename, std::string_view& stem_out) noexcept
{
    if (filename.ends_with(kSpvSuffix))
    {
        const std::string_view stem = filename.substr(0U, filename.size() - kSpvSuffix.size());
        if (IsShaderStageSuffix(stem))
        {
            stem_out = stem;
            return true;
        }
    }
#ifndef __ANDROID__
    if (filename.ends_with(kSlangSuffix))
    {
        const std::string_view stem = filename.substr(0U, filename.size() - kSlangSuffix.size());
        if (IsShaderStageSuffix(stem))
        {
            stem_out = stem;
            return true;
        }
    }
#endif
    return false;
}

bool ValidateOverrideEntry(const std::filesystem::path& dir,
                           const std::filesystem::directory_entry& entry,
                           std::unordered_set<std::string>& seen, std::size_t& valid_count_out,
                           platform::gfx::detail::CompiledShaderCache* cache_out,
                           std::string& error_out)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec))
    {
        return true;
    }
    const std::string filename = core::PathUTF8(entry.path().filename());
    std::string_view stem;
    if (!ExtractShaderStemFromFilename(filename, stem))
    {
        return true;
    }
    std::string stem_key(stem);
    if (!seen.insert(stem_key).second)
    {
        return true;
    }
    std::vector<std::uint8_t> bytes;
    bool found = false;
    if (!LoadOverrideStem(dir, stem, bytes, found, error_out))
    {
        return false;
    }
    if (found)
    {
        ++valid_count_out;
        if (cache_out != nullptr)
        {
            cache_out->insert_or_assign(std::move(stem_key), std::move(bytes));
        }
    }
    return true;
}

} // namespace

void SetShaderOverrideDirectory(const std::filesystem::path& dir)
{
    const std::lock_guard<std::mutex> lock(s_override_mutex);
    s_override_dir = dir;
}

std::filesystem::path ShaderOverrideDirectory()
{
    const std::lock_guard<std::mutex> lock(s_override_mutex);
    return s_override_dir;
}

std::size_t ShaderReloadGeneration() noexcept
{
    return s_reload_generation.load(std::memory_order_acquire);
}

namespace detail
{

bool ValidateSpirvBytes(std::span<const std::uint8_t> bytes, std::string& error_out)
{
    if (bytes.size() < kSpirvHeaderBytes)
    {
        error_out = std::format("SPIR-V binary too small ({} bytes, minimum {})", bytes.size(),
                                kSpirvHeaderBytes);
        return false;
    }
    if ((bytes.size() % kSpirvWordBytes) != 0U)
    {
        error_out = std::format("SPIR-V binary size {} is not 4-byte aligned", bytes.size());
        return false;
    }
    std::uint32_t magic = 0U;
    std::memcpy(&magic, bytes.data(), sizeof(magic));
    if (magic != kSpirvMagic)
    {
        error_out =
            std::format("bad SPIR-V magic {:#010x} (expected {:#010x})", magic, kSpirvMagic);
        return false;
    }
    return true;
}

bool ResolveShaderSpv(std::string_view stem, const std::uint8_t* fallback_bytes,
                      std::size_t fallback_len, std::vector<std::uint8_t>& override_bytes_out,
                      ShaderSpvView& view_out, std::string& error_out,
                      const CompiledShaderCache* cache)
{
    override_bytes_out.clear();
    if (cache != nullptr)
    {
        if (const auto it = cache->find(std::string(stem)); it != cache->end())
        {
            view_out = {it->second.data(), it->second.size(), true};
            return true;
        }
        view_out = {fallback_bytes, fallback_len, false};
        return true;
    }
    const std::filesystem::path dir = ShaderOverrideDirectory();
    if (dir.empty())
    {
        view_out = {fallback_bytes, fallback_len, false};
        return true;
    }
    bool found = false;
    if (!LoadOverrideStem(dir, stem, override_bytes_out, found, error_out))
    {
        return false;
    }
    view_out = found ? ShaderSpvView{override_bytes_out.data(), override_bytes_out.size(), true}
                     : ShaderSpvView{fallback_bytes, fallback_len, false};
    return true;
}

bool ValidateShaderOverrideDirectory(const std::filesystem::path& dir, std::size_t& valid_count_out,
                                     CompiledShaderCache* cache_out, std::string& error_out)
{
    valid_count_out = 0U;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec))
    {
        error_out =
            std::format(R"(shader override directory "{}" does not exist)", core::PathUTF8(dir));
        return false;
    }
    std::unordered_set<std::string> seen;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
        {
            error_out = std::format(R"(failed to scan shader override directory "{}": {})",
                                    core::PathUTF8(dir), ec.message());
            return false;
        }
        if (!ValidateOverrideEntry(dir, entry, seen, valid_count_out, cache_out, error_out))
        {
            return false;
        }
    }
    return true;
}

void BumpShaderReloadGeneration() noexcept
{
    s_reload_generation.fetch_add(1U, std::memory_order_acq_rel);
}

} // namespace detail

} // namespace platform::gfx
