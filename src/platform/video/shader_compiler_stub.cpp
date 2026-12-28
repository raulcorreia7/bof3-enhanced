#include "platform/video/shader_compiler.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace platform::gfx::detail
{

bool SupportsRuntimeShaderCompilation() noexcept
{
    return false;
}

bool ShouldCompileSlangOverride(const std::filesystem::path&,
                                const std::filesystem::path&) noexcept
{
    return false;
}

bool CompileSlangToSpvBytes(std::string_view, const std::filesystem::path&,
                            std::vector<std::uint8_t>&, std::string& error_out)
{
    error_out = "runtime shader compilation is not supported on this platform";
    return false;
}

} // namespace platform::gfx::detail
