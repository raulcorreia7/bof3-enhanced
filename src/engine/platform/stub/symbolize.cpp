#include "engine/platform/os/os.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace core::os
{

std::string ReadBinaryBuildID(const std::filesystem::path& /*binary_path*/)
{
    return {};
}

SymbolizeResult SymbolizeAddressesPlatform(const std::filesystem::path& /*binary_path*/,
                                           std::string_view /*expected_build_id*/,
                                           std::uintptr_t /*module_base*/,
                                           std::span<const std::uintptr_t> /*addresses*/)
{
    SymbolizeResult result;
    result.status = "not supported yet";
    return result;
}

} // namespace core::os
