#pragma once

#include "engine/core/memory/string_map.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform::gfx
{
void SetShaderOverrideDirectory(const std::filesystem::path& dir);
[[nodiscard]] std::filesystem::path ShaderOverrideDirectory();
} // namespace platform::gfx

namespace platform::gfx::detail
{

inline constexpr std::uint32_t kSpirvMagic = 0x07230203U;
inline constexpr std::size_t kSpirvWordBytes = 4U;
inline constexpr std::size_t kSpirvHeaderWords = 5U;
inline constexpr std::size_t kSpirvHeaderBytes = kSpirvWordBytes * kSpirvHeaderWords;

struct ShaderSpvView
{
    const std::uint8_t* data = nullptr;
    std::size_t size = 0U;
    bool from_override = false;
};

using CompiledShaderCache = core::memory::StringMap<std::vector<std::uint8_t>>;

[[nodiscard]] bool ValidateSpirvBytes(std::span<const std::uint8_t> bytes, std::string& error_out);

[[nodiscard]] bool ResolveShaderSpv(std::string_view stem, const std::uint8_t* fallback_bytes,
                                    std::size_t fallback_len,
                                    std::vector<std::uint8_t>& override_bytes_out,
                                    ShaderSpvView& view_out, std::string& error_out,
                                    const CompiledShaderCache* cache = nullptr);

[[nodiscard]] bool ValidateShaderOverrideDirectory(const std::filesystem::path& dir,
                                                   std::size_t& valid_count_out,
                                                   CompiledShaderCache* cache_out,
                                                   std::string& error_out);

void BumpShaderReloadGeneration() noexcept;

} // namespace platform::gfx::detail
