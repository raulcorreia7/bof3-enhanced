#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace platform::gfx::detail
{

[[nodiscard]] bool LoadAndValidateSpvFile(const std::filesystem::path& path,
                                          std::vector<std::uint8_t>& out, std::string& error_out);

[[nodiscard]] bool SupportsRuntimeShaderCompilation() noexcept;

[[nodiscard]] bool ShouldCompileSlangOverride(const std::filesystem::path& slang_path,
                                              const std::filesystem::path& spv_path) noexcept;

[[nodiscard]] bool CompileSlangToSpvBytes(std::string_view stem,
                                          const std::filesystem::path& slang_path,
                                          std::vector<std::uint8_t>& out, std::string& error_out);

} // namespace platform::gfx::detail
