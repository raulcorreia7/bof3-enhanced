#include "platform/video/shader_hot_reload.h"

#include "base/os.h"
#include "platform/video/video.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iosfwd>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#if !defined(__ANDROID__) && !defined(_WIN32)
  #include <cerrno>
  #include <cstdlib>
  #include <sys/types.h>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

namespace frontend
{
namespace
{
constexpr std::string_view kSpvSuffix = ".spv";
constexpr std::string_view kGlslSuffix = ".glsl";

std::mutex s_override_mutex;
std::filesystem::path s_override_dir;
std::atomic<std::size_t> s_reload_generation{0U};

std::string PathUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

bool EndsWith(std::string_view text, std::string_view suffix) noexcept
{
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

bool IsShaderStageSuffix(std::string_view stem) noexcept
{
    return EndsWith(stem, ".vert") || EndsWith(stem, ".frag") || EndsWith(stem, ".comp");
}

bool ReadBinaryFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                    std::string& error_out)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
    {
        error_out = std::format(R"(failed to open shader file "{}")", PathUtf8(path));
        return false;
    }
    const std::streampos end_pos = file.tellg();
    if (end_pos < 0)
    {
        error_out = std::format(R"(failed to determine size of shader file "{}")", PathUtf8(path));
        return false;
    }
    out.resize(static_cast<std::size_t>(end_pos));
    file.seekg(0, std::ios::beg);
    if (!out.empty() && !file.read(reinterpret_cast<char*>(out.data()), end_pos))
    {
        out.clear();
        error_out = std::format(R"(failed to read shader file "{}")", PathUtf8(path));
        return false;
    }
    return true;
}

bool LoadAndValidateSpvFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                            std::string& error_out)
{
    if (!ReadBinaryFile(path, out, error_out))
    {
        return false;
    }
    std::string spv_error;
    if (!gpu_detail::ValidateSpirvBytes(out, spv_error))
    {
        out.clear();
        error_out = std::format(R"(invalid SPIR-V "{}": {})", PathUtf8(path), spv_error);
        return false;
    }
    return true;
}

#if !defined(__ANDROID__) && !defined(_WIN32)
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
    const std::string_view path_env(raw_path);
    std::size_t start = 0U;
    while (start <= path_env.size())
    {
        const std::size_t sep = path_env.find(':', start);
        const std::string_view entry = sep == std::string_view::npos
                                           ? path_env.substr(start)
                                           : path_env.substr(start, sep - start);
        const std::filesystem::path candidate = std::filesystem::path(entry) / name;
        std::error_code ec;
        if (!entry.empty() && std::filesystem::is_regular_file(candidate, ec) &&
            ::access(candidate.c_str(), X_OK) == 0)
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

struct ShaderCompiler
{
    std::filesystem::path path;
    bool is_glslc = false;
};

ShaderCompiler FindGlslCompiler()
{
    std::filesystem::path path = FindExecutableOnPath("glslc");
    if (!path.empty())
    {
        return {.path = std::move(path), .is_glslc = true};
    }
    return {.path = FindExecutableOnPath("glslangValidator"), .is_glslc = false};
}

std::string ReadAllFromFd(int fd)
{
    constexpr std::size_t kChunkBytes = 256U;
    std::string output;
    std::array<char, kChunkBytes> buf{};
    for (;;)
    {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n > 0)
        {
            output.append(buf.data(), static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        break;
    }
    return output;
}

[[noreturn]] void ExecChildProcess(const std::vector<std::string>& args, int read_fd, int write_fd)
{
    constexpr int kExecFailCode = 127;
    ::dup2(write_fd, STDOUT_FILENO);
    ::dup2(write_fd, STDERR_FILENO);
    ::close(read_fd);
    ::close(write_fd);
    std::vector<char*> argv;
    argv.reserve(args.size() + 1U);
    for (const std::string& arg : args)
    {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    ::execv(argv[0], argv.data());
    ::_exit(kExecFailCode);
}

bool RunProcessCaptureOutput(const std::vector<std::string>& args, int& exit_code_out,
                             std::string& output_out, std::string& error_out)
{
    std::array<int, 2> pipe_fds{-1, -1};
    if (::pipe(pipe_fds.data()) != 0)
    {
        error_out = "failed to create pipe for shader compiler";
        return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0)
    {
        ::close(pipe_fds[0]);
        ::close(pipe_fds[1]);
        error_out = "failed to fork shader compiler process";
        return false;
    }
    if (pid == 0)
    {
        ExecChildProcess(args, pipe_fds[0], pipe_fds[1]);
    }
    ::close(pipe_fds[1]);
    output_out = ReadAllFromFd(pipe_fds[0]);
    ::close(pipe_fds[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    exit_code_out = WIFEXITED(status) ? WEXITSTATUS(status) : -1; // NOLINT(misc-include-cleaner)
    return true;
}

std::vector<std::string> BuildCompilerArgs(const ShaderCompiler& compiler, std::string_view stage,
                                           const std::filesystem::path& glsl_path,
                                           const std::filesystem::path& spv_out)
{
    const std::string inc_flag = "-I" + PathUtf8(glsl_path.parent_path());
    if (compiler.is_glslc)
    {
        return {PathUtf8(compiler.path),
                "--target-env=vulkan1.0",
                std::format("-fshader-stage={}", stage),
                inc_flag,
                PathUtf8(glsl_path),
                "-o",
                PathUtf8(spv_out)};
    }
    return {PathUtf8(compiler.path), "-V",     "--target-env",      "vulkan1.0", "-S",
            std::string(stage),      inc_flag, PathUtf8(glsl_path), "-o",        PathUtf8(spv_out)};
}

bool CompileGlslToSpvBytes(std::string_view stem, const std::filesystem::path& glsl_path,
                           std::vector<std::uint8_t>& out, std::string& error_out)
{
    const std::string_view stage = ExtractStage(stem);
    const ShaderCompiler compiler = FindGlslCompiler();
    if (stage.empty() || compiler.path.empty())
    {
        error_out =
            stage.empty()
                ? std::format(R"(cannot infer shader stage from "{}")", stem)
                : std::format(R"(cannot compile "{}": glslc or glslangValidator not found on PATH)",
                              PathUtf8(glsl_path));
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
    const std::vector<std::string> args = BuildCompilerArgs(compiler, stage, glsl_path, temp_spv);
    int exit_code = -1;
    std::string output;
    if (!RunProcessCaptureOutput(args, exit_code, output, error_out))
    {
        return false;
    }
    if (exit_code != 0)
    {
        error_out = std::format(R"(failed to compile "{}": {})", PathUtf8(glsl_path), output);
        std::filesystem::remove(temp_spv, ec);
        return false;
    }
    const bool loaded = LoadAndValidateSpvFile(temp_spv, out, error_out);
    std::filesystem::remove(temp_spv, ec);
    return loaded;
}

bool ShouldCompileGlsl(const std::filesystem::path& glsl_path,
                       const std::filesystem::path& spv_path) noexcept
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(glsl_path, ec))
    {
        return false;
    }
    if (!std::filesystem::is_regular_file(spv_path, ec))
    {
        return true;
    }
    const auto glsl_time = std::filesystem::last_write_time(glsl_path, ec);
    if (ec)
    {
        return false;
    }
    const auto spv_time = std::filesystem::last_write_time(spv_path, ec);
    return !ec && glsl_time > spv_time;
}
#endif

bool LoadOverrideStem(const std::filesystem::path& dir, std::string_view stem,
                      std::vector<std::uint8_t>& out, bool& found_out, std::string& error_out)
{
    found_out = false;
    const std::filesystem::path spv_path = dir / (std::string(stem) + std::string(kSpvSuffix));
#if !defined(__ANDROID__) && !defined(_WIN32)
    const std::filesystem::path glsl_path = dir / (std::string(stem) + std::string(kGlslSuffix));
    if (ShouldCompileGlsl(glsl_path, spv_path))
    {
        found_out = true;
        return CompileGlslToSpvBytes(stem, glsl_path, out, error_out);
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
    if (EndsWith(filename, kSpvSuffix))
    {
        const std::string_view stem = filename.substr(0U, filename.size() - kSpvSuffix.size());
        if (IsShaderStageSuffix(stem))
        {
            stem_out = stem;
            return true;
        }
    }
#if !defined(__ANDROID__) && !defined(_WIN32)
    if (EndsWith(filename, kGlslSuffix))
    {
        const std::string_view stem = filename.substr(0U, filename.size() - kGlslSuffix.size());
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
                           gpu_detail::CompiledShaderCache* cache_out, std::string& error_out)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec))
    {
        return true;
    }
    const std::string filename = PathUtf8(entry.path().filename());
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

namespace gpu_detail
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
        error_out = std::format(R"(shader override directory "{}" does not exist)", PathUtf8(dir));
        return false;
    }
    std::unordered_set<std::string> seen;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
        {
            error_out = std::format(R"(failed to scan shader override directory "{}": {})",
                                    PathUtf8(dir), ec.message());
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

} // namespace gpu_detail

} // namespace frontend
