#include "engine/platform/video/shader_hot_reload.h"

#include "engine/core/fs/fs.h"
#include "engine/core/memory/string_map.h"
#include "engine/platform/video/shader_compiler.h"
#include "engine/platform/video/video.h"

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
#include <utility>
#include <vector>

namespace platform::gfx
{
namespace
{
constexpr std::string_view kSpvSuffix = ".spv";
constexpr std::string_view kSlangSuffix = ".slang";

std::mutex s_override_mutex;
std::filesystem::path s_override_dir;
std::atomic<std::size_t> s_reload_generation{0U};

bool IsShaderStageSuffix(std::string_view stem) noexcept
{
    return stem.ends_with(".vert") || stem.ends_with(".frag") || stem.ends_with(".comp");
}

bool LoadOverrideStem(const std::filesystem::path& dir, std::string_view stem,
                      std::vector<std::uint8_t>& out, bool& found_out, std::string& error_out)
{
    found_out = false;
    const std::filesystem::path spv_path = dir / (std::string(stem) + std::string(kSpvSuffix));
    if (detail::SupportsRuntimeShaderCompilation())
    {
        const std::filesystem::path slang_path =
            dir / (std::string(stem) + std::string(kSlangSuffix));
        if (detail::ShouldCompileSlangOverride(slang_path, spv_path))
        {
            found_out = true;
            return detail::CompileSlangToSpvBytes(stem, slang_path, out, error_out);
        }
    }
    if (core::fs::IsRegularFile(spv_path))
    {
        found_out = true;
        return detail::LoadAndValidateSpvFile(spv_path, out, error_out);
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
    if (detail::SupportsRuntimeShaderCompilation() && filename.ends_with(kSlangSuffix))
    {
        const std::string_view stem = filename.substr(0U, filename.size() - kSlangSuffix.size());
        if (IsShaderStageSuffix(stem))
        {
            stem_out = stem;
            return true;
        }
    }
    return false;
}

bool ValidateOverrideEntry(const std::filesystem::path& dir,
                           const std::filesystem::directory_entry& entry,
                           core::memory::StringSet& seen, std::size_t& valid_count_out,
                           platform::gfx::detail::CompiledShaderCache* cache_out,
                           std::string& error_out)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec))
    {
        return true;
    }
    const std::string filename = core::fs::PathUTF8(entry.path().filename());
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

bool LoadAndValidateSpvFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                            std::string& error_out)
{
    auto bytes = core::fs::ReadFileBytes(path, &error_out);
    if (!bytes)
    {
        error_out = std::format(R"(failed to read shader file "{}": {})", core::fs::PathUTF8(path),
                                error_out);
        return false;
    }
    std::string spv_error;
    if (!ValidateSpirvBytes(*bytes, spv_error))
    {
        out.clear();
        error_out = std::format(R"(invalid SPIR-V "{}": {})", core::fs::PathUTF8(path), spv_error);
        return false;
    }
    out = std::move(*bytes);
    return true;
}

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
        if (const auto it = cache->find(stem); it != cache->end())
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
    if (!core::fs::IsDirectory(dir))
    {
        error_out = std::format(R"(shader override directory "{}" does not exist)",
                                core::fs::PathUTF8(dir));
        return false;
    }
    std::error_code ec;
    core::memory::StringSet seen;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
        {
            error_out = std::format(R"(failed to scan shader override directory "{}": {})",
                                    core::fs::PathUTF8(dir), ec.message());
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
